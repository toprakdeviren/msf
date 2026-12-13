/*
 * compile.c
 *
 * A parsed Spec compiled (spec_compile, spec.h): names resolved, modes flattened, guards typed
 * and compiled, one DFA per group of modes, the stop sets of the plain runs derived from the
 * rules, and the checks on the spec. An error in the spec ends the
 * program (die).
 *
 *   CLASSES            class expressions evaluated into code point sets; a class that refers
 *                      to itself
 *   PATTERNS           the names in a pattern resolved: `any`, classes, named patterns
 *   DFAS               a list of rules, one pattern, or a guard's alternatives made one DFA
 *   PLAIN RUNS         the first bytes of a pattern; a mode's plain run and its stop sets
 *   MODES              a mode's includes flattened into its rules
 *   SHARED DFAS        modes with nearly the same rules put in one group, one DFA
 *   NAMES              marks, captures and forms found by name (a declaration's: spec_find_*,
 *                      parse.c)
 *   CAPTURES, COUNTS   a rule's captures numbered, its counted repeats resolved
 *   GUARDS             names resolved and types checked; `before is` / `after is` compiled;
 *                      predicates that depend on themselves
 *   RULES              a rule's pattern, guards, `cut_at` and actions compiled
 *   THE WHOLE          spec_compile: the steps in their order
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <encoding.h>

#include "spec.h"


/* ============================================================
 * CLASSES
 * ============================================================ */

static void resolve_class(Spec *spec, size_t index);


/* The code points of one item of a class step: every scalar or a range (made into `own`), or
   a named class's set, resolved first. */
static const CpSet *class_item_set(Spec *spec, const ClassExpr *expression,
                                   const ClassItem *item, CpSet *own) {
    if (item->is_scalar) {
        cpset_add_scalars(own);
        return own;
    }

    if (!item->is_name) {
        cpset_add(own, item->lo, item->hi);
        return own;
    }

    int named = spec_find_class(spec, item->name);

    if (named < 0) {
        die("%s:%d: unknown class '%s'", spec->file, expression->line, item->name);
    }

    resolve_class(spec, (size_t)named);
    return &spec->classes.v[named].set;
}


/* A class expression's steps applied to `out` in the order written: each item's code points
   added, or removed after `except`. */
static void evaluate_class(Spec *spec, const ClassExpr *expression, CpSet *out) {
    for (size_t step_index = 0; step_index < expression->steps.n; step_index++) {
        const ClassStep *step = &expression->steps.v[step_index];

        for (size_t item_index = 0; item_index < step->items.n; item_index++) {
            CpSet own = { 0 };
            const CpSet *item_set = class_item_set(spec, expression, &step->items.v[item_index],
                                                   &own);

            if (step->remove) {
                cpset_remove_set(out, item_set);
            } else {
                cpset_add_set(out, item_set);
            }

            free(own.ranges);
        }
    }
}


/* A class's set, made once from its expression. A class met again while its own expression
   is evaluated refers to itself. */
static void resolve_class(Spec *spec, size_t index) {
    ClassDef *definition = &spec->classes.v[index];

    if (definition->state == DEF_RESOLVED) {
        return;
    }

    if (definition->state == DEF_RESOLVING) {
        die("%s:%d: class '%s' refers to itself", spec->file, definition->expr.line,
            definition->name);
    }

    definition->state = DEF_RESOLVING;

    CpSet set = { 0 };

    evaluate_class(spec, &definition->expr, &set);

    definition->set = set;
    definition->state = DEF_RESOLVED;
}


/* ============================================================
 * PATTERNS
 * ============================================================ */

/* A new P_CLASS pattern over `set`. */
static Pattern *new_class_pattern(const CpSet *set, int line) {
    Pattern *pattern = xcalloc(1, sizeof *pattern);

    pattern->kind = P_CLASS;
    pattern->line = line;
    pattern->set = set;
    return pattern;
}


static void resolve_pattern(Spec *spec, Pattern *pattern);


/* A named pattern resolved, once. While it is RESOLVING a reference to it is a cycle (the
   caller says so). */
static void resolve_named_pattern(Spec *spec, PatternDef *definition) {
    if (definition->state != DEF_UNRESOLVED) {
        return;
    }

    definition->state = DEF_RESOLVING;
    resolve_pattern(spec, definition->pattern);
    definition->state = DEF_RESOLVED;
}


/* A name in a pattern: a class (its P_CLASS pattern, made once and shared), or a named pattern
   (resolved first); never both (spec_parse). */
static void resolve_reference(Spec *spec, Pattern *pattern) {
    if (pattern->target) {
        return;
    }

    int class_index = spec_find_class(spec, pattern->name);

    if (class_index >= 0) {
        ClassDef *class_definition = &spec->classes.v[class_index];

        if (!class_definition->node) {
            class_definition->node = new_class_pattern(&class_definition->set, pattern->line);
        }

        pattern->target = class_definition->node;
        return;
    }

    int pattern_index = spec_find_pattern(spec, pattern->name);

    if (pattern_index < 0) {
        die("%s:%d: unknown name '%s'", spec->file, pattern->line, pattern->name);
    }

    PatternDef *definition = &spec->patterns.v[pattern_index];

    if (definition->state == DEF_RESOLVING) {
        die("%s:%d: pattern '%s' refers to itself (recursion is not supported yet)", spec->file,
            pattern->line, definition->name);
    }

    resolve_named_pattern(spec, definition);
    pattern->target = definition->pattern;
}


static bool has_dynamic(const Pattern *pattern);
static bool first_bytes(const Pattern *pattern, ByteSet *first);


/* A pattern an automaton alone decides (no matcher checks its candidates, automaton.h): it
   may not capture or count. */
static void require_static(Spec *spec, const Pattern *pattern, int line, const char *what) {
    if (has_dynamic(pattern)) {
        die("%s:%d: %s may not capture or count ({h}, {#x})", spec->file, line, what);
    }
}


/* `A without B`: B is matched by the automaton alone (the product, automaton.c), so it may not
   capture or count; and it must match something, or every text would contain it. */
static void check_excluded(Spec *spec, const Pattern *excluded) {
    require_static(spec, excluded, excluded->line, "the pattern after `without`");

    ByteSet unused = { 0 };

    if (first_bytes(excluded, &unused)) {
        die("%s:%d: the pattern after `without` matches the empty string: it would exclude "
            "everything", spec->file, excluded->line);
    }
}


/* The names of a pattern resolved (`any` becomes a reference to Spec.any_node) and its inline
   classes evaluated, through every kid; `without` checked. */
static void resolve_pattern(Spec *spec, Pattern *pattern) {
    switch (pattern->kind) {

        case P_WITHOUT:
            resolve_pattern(spec, pattern->kids[0]);
            resolve_pattern(spec, pattern->kids[1]);
            check_excluded(spec, pattern->kids[1]);
            return;

        case P_ANY:
            pattern->kind = P_REF;
            pattern->target = spec->any_node;
            return;

        case P_REF:
            resolve_reference(spec, pattern);
            return;

        case P_CLASS:
            if (pattern->class_expr) {
                evaluate_class(spec, pattern->class_expr, &pattern->own_set);
                pattern->set = &pattern->own_set;
            }
            return;

        default:
            for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
                resolve_pattern(spec, pattern->kids[kid]);
            }
            return;
    }
}


/* ============================================================
 * DFAS
 * ============================================================ */

/* One DFA over the rules' patterns, rule i accepting as i. No rule may match the empty
   string; `what` names the DFA in the errors. */
static void build_rules_dfa(Spec *spec, Dfa *dfa, Rule **rules, size_t count, const char *what) {
    if (count > 65535) {
        die("%s: more than 65535 rules", what);
    }

    Nfa nfa = { 0 };
    uint32_t start = nfa_add_state(&nfa);

    for (size_t index = 0; index < count; index++) {
        uint32_t rule_start = nfa_add_state(&nfa);
        uint32_t rule_end = nfa_add_state(&nfa);

        nfa_add_epsilon(&nfa, start, rule_start);
        nfa_add_pattern(&nfa, rules[index]->pattern, rule_start, rule_end);
        nfa.states.v[rule_end].accept = (int32_t)index;
    }

    dfa_build(dfa, &nfa, start);
    nfa_free(&nfa);

    if (dfa_accepts(dfa, dfa->start)) {
        die("%s:%d: %s: this rule matches the empty string", spec->file,
            rules[dfa->acc[dfa->acc_off[dfa->start]]]->line, what);
    }
}


/* The DFA of one pattern, as a rule of its own. */
static void build_pattern_dfa(Spec *spec, Dfa *dfa, Pattern *pattern, const char *what) {
    Rule rule = { .pattern = pattern, .line = pattern->line };
    Rule *rules = &rule;

    build_rules_dfa(spec, dfa, &rules, 1, what);
}


/* One DFA over alternatives, each accepting as 0; `reversed`: built from the reversed NFA, to
   be run backwards. A guard's (line > 0) may not match the empty string: it would always
   hold. */
static void build_alternatives_dfa(Spec *spec, Dfa *dfa, Pattern **alternatives, size_t count,
                                   bool reversed, int line) {
    Nfa nfa = { 0 };
    uint32_t start = nfa_add_state(&nfa);
    uint32_t *ends = xcalloc(count, sizeof *ends);

    for (size_t index = 0; index < count; index++) {
        uint32_t alternative_start = nfa_add_state(&nfa);
        uint32_t alternative_end = nfa_add_state(&nfa);

        nfa_add_epsilon(&nfa, start, alternative_start);
        nfa_add_pattern(&nfa, alternatives[index], alternative_start, alternative_end);
        nfa.states.v[alternative_end].accept = 0;
        ends[index] = alternative_end;
    }

    if (reversed) {
        Nfa reversed_nfa;
        uint32_t reversed_start;

        nfa_reverse(&nfa, &reversed_nfa, start, ends, count, &reversed_start);
        dfa_build(dfa, &reversed_nfa, reversed_start);
        nfa_free(&reversed_nfa);
    } else {
        dfa_build(dfa, &nfa, start);
    }

    nfa_free(&nfa);
    free(ends);

    if (line > 0 && dfa_accepts(dfa, dfa->start)) {
        die("%s:%d: a guard pattern that matches the empty string (always true)", spec->file,
            line);
    }
}


/* ============================================================
 * PLAIN RUNS
 * ============================================================ */

/* The first bytes of a class's matches: the first byte of each UTF-8 sequence its ranges
   are, into `first`. */
static void add_class_first_bytes(const CpSet *set, ByteSet *first) {
    for (size_t index = 0; index < set->n; index++) {
        decoder_utf8_range_seq_t sequences[DECODER_UTF8_RANGE_SEQUENCES_MAX];
        size_t count = 0;

        decoder_utf8_range_sequences(set->ranges[index].lo, set->ranges[index].hi, sequences,
                                     DECODER_UTF8_RANGE_SEQUENCES_MAX, &count);

        for (size_t sequence = 0; sequence < count; sequence++) {
            byte_set_add_range(first, sequences[sequence].lo[0], sequences[sequence].hi[0]);
        }
    }
}


/* The bytes a match can start with, into `first`; whether the pattern can match nothing. */
static bool first_bytes(const Pattern *pattern, ByteSet *first) {
    switch (pattern->kind) {

        case P_REF:
            return first_bytes(pattern->target, first);

        case P_LIT:
            if (pattern->nbytes == 0) {
                return true;
            }

            byte_set_add(first, pattern->bytes[0]);
            return false;

        case P_CLASS:
            add_class_first_bytes(pattern->set, first);
            return false;

        case P_BYTES:
            byte_set_add_range(first, pattern->blo, pattern->bhi);
            return false;

        /* The kids up to the first that cannot match nothing. */
        case P_SEQ:
            for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
                if (!first_bytes(pattern->kids[kid], first)) {
                    return false;
                }
            }
            return true;

        case P_ALT: {
            bool nullable = false;

            for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
                nullable |= first_bytes(pattern->kids[kid], first);
            }
            return nullable;
        }

        case P_STAR:
        case P_OPT:
            first_bytes(pattern->kids[0], first);
            return true;

        case P_PLUS:
            return first_bytes(pattern->kids[0], first);

        case P_REP:
            return first_bytes(pattern->kids[0], first) || pattern->min == 0;

        case P_EOF:
        case P_BOF:
            return true;

        case P_ANY:
            die("line %d: internal: `any` not resolved", pattern->line);

        case P_CAPTURE:
            return first_bytes(pattern->kids[0], first);

        /* The count may be 0. */
        case P_PARAMREP:
            first_bytes(pattern->kids[0], first);
            return true;

        case P_WITHOUT:
            return first_bytes(pattern->kids[0], first);
    }

    return true;
}


/* A class's units: its ASCII code points as bytes into `image`; *class_high when it holds
   every non-ASCII scalar. */
static void add_class_units(const CpSet *set, ByteSet *image, bool *class_high) {
    for (size_t index = 0; index < set->n; index++) {
        const CpRange *range = &set->ranges[index];

        if (range->lo < 0x80) {
            byte_set_add_range(image, range->lo, range->hi < 0x80 ? range->hi : 0x7F);
        }
    }

    if (cpset_covers_non_ascii(set)) {
        *class_high = true;
    }
}


/* A pattern whose matches are runs of single units (a class scalar, a one-byte literal, a
   byte): the bytes of those units into `image`; *class_high: some class unit holds every
   non-ASCII scalar (its bytes count only in well-formed input). False for any other
   pattern. */
static bool unit_image(const Pattern *pattern, ByteSet *image, bool *class_high) {
    switch (pattern->kind) {

        case P_REF:
            return unit_image(pattern->target, image, class_high);

        case P_CLASS:
            add_class_units(pattern->set, image, class_high);
            return true;

        case P_LIT:
            if (pattern->nbytes == 1 && pattern->bytes[0] < 0x80) {
                byte_set_add(image, pattern->bytes[0]);
                return true;
            }
            return false;

        case P_BYTES:
            byte_set_add_range(image, pattern->blo, pattern->bhi);
            return true;

        case P_ALT:
            for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
                if (!unit_image(pattern->kids[kid], image, class_high)) {
                    return false;
                }
            }
            return true;

        case P_STAR:
        case P_PLUS:
            return unit_image(pattern->kids[0], image, class_high);

        default:
            return false;
    }
}


/* Whether a rule could be in a plain run: plain (not eager, fallback, eof or rescan; no
   guard, no `cut_at`, nothing for the matcher to check) with one unconditional action,
   `continue` or an `emit` that merges (not empty, no table lookup, no form table). */
static bool is_plain_candidate(const Rule *rule) {
    if (rule->eager || rule->fallback || rule->is_eof || rule->rescan || rule->actions.n != 1 ||
        rule->guards.n || rule->cut || rule->needs_match || rule->captures.n) {
        return false;
    }

    const Action *action = &rule->actions.v[0];

    if (action->cond || action->value) {
        return false;
    }

    return action->kind == A_CONTINUE ||
           (action->kind == A_EMIT && action->merge && !action->empty &&
            action->token.aux_kind != AUX_LOOKUP && action->form_table < 0);
}


/* Whether two plain candidates act the same: both `continue`, or both emit the same token. */
static bool same_plain_action(const Rule *first, const Rule *second) {
    const Action *first_action = &first->actions.v[0];
    const Action *second_action = &second->actions.v[0];

    if (first_action->kind != second_action->kind) {
        return false;
    }

    if (first_action->kind == A_CONTINUE) {
        return true;
    }

    const TokenSpec *first_token = &first_action->token;
    const TokenSpec *second_token = &second_action->token;

    return first_token->kind == second_token->kind && first_token->form == second_token->form &&
           first_token->flags == second_token->flags &&
           first_token->aux_kind == second_token->aux_kind &&
           first_token->aux == second_token->aux;
}


/* Whether the set has every byte 0x80..0xFF. */
static bool has_every_high_byte(const ByteSet *set) {
    for (unsigned byte = 0x80; byte < 0x100; byte++) {
        if (!byte_set_has(set, byte)) {
            return false;
        }
    }

    return true;
}


/* Whether the set has some byte 0x80..0xFF. */
static bool has_some_high_byte(const ByteSet *set) {
    return set->words[2] || set->words[3];
}


/* A stop set: the ASCII bytes of `ascii`, and every byte 0x80..0xFF when `high`. */
static void make_stop_set(ByteSet *stop, const ByteSet *ascii, bool high) {
    *stop = (ByteSet){ { ascii->words[0], ascii->words[1], high ? ~0ull : 0, high ? ~0ull : 0 } };
}


/* Whether a DFA state goes on after some byte (state 0 is dead). */
static bool has_a_move(const Dfa *dfa, uint32_t state) {
    for (unsigned byte = 0; byte < 256; byte++) {
        if (dfa->next[(size_t)state * 256 + byte]) {
            return true;
        }
    }

    return false;
}


/* The bytes after which the DFA goes on: the first bytes of its matches longer than one
   byte. */
static void longer_than_a_byte(const Dfa *dfa, ByteSet *first) {
    for (unsigned byte = 0; byte < 256; byte++) {
        uint32_t after_byte = dfa->next[(size_t)dfa->start * 256 + byte];

        if (after_byte != 0 && has_a_move(dfa, after_byte)) {
            byte_set_add(first, byte);
        }
    }
}


/* The states reached from `from` reading one byte of lo..hi, into `to` (cleared first). */
static void step_states(const Dfa *dfa, const bool *from, unsigned lo, unsigned hi, bool *to) {
    memset(to, 0, dfa->nstates * sizeof *to);

    for (uint32_t state = 1; state < dfa->nstates; state++) {
        if (!from[state]) {
            continue;
        }

        for (unsigned byte = lo; byte <= hi; byte++) {
            to[dfa->next[(size_t)state * 256 + byte]] = true;
        }
    }

    to[0] = false;
}


/* Whether the DFA goes on after one well-formed scalar of the sequence's forms that begins
   with `lead`. */
static bool goes_on_after_scalar(const Dfa *dfa, const decoder_utf8_range_seq_t *sequence,
                                 unsigned lead, bool *states, bool *scratch) {
    memset(states, 0, dfa->nstates * sizeof *states);
    states[dfa->next[(size_t)dfa->start * 256 + lead]] = true;
    states[0] = false;

    for (unsigned index = 1; index < sequence->length; index++) {
        step_states(dfa, states, sequence->lo[index], sequence->hi[index], scratch);
        memcpy(states, scratch, dfa->nstates * sizeof *states);
    }

    for (uint32_t state = 1; state < dfa->nstates; state++) {
        if (states[state] && has_a_move(dfa, state)) {
            return true;
        }
    }

    return false;
}


/* The lead bytes of the DFA's matches longer than the whole scalar they begin with
   (well-formed UTF-8). */
static void longer_than_a_scalar(const Dfa *dfa, ByteSet *first) {
    decoder_utf8_range_seq_t sequences[DECODER_UTF8_RANGE_SEQUENCES_MAX];
    size_t count = 0;

    decoder_utf8_range_sequences(0x80, 0x10FFFF, sequences, DECODER_UTF8_RANGE_SEQUENCES_MAX,
                                 &count);

    bool *states = xcalloc(dfa->nstates, sizeof *states);
    bool *scratch = xcalloc(dfa->nstates, sizeof *scratch);

    for (size_t index = 0; index < count; index++) {
        for (unsigned lead = sequences[index].lo[0]; lead <= sequences[index].hi[0]; lead++) {
            if (goes_on_after_scalar(dfa, &sequences[index], lead, states, scratch)) {
                byte_set_add(first, lead);
            }
        }
    }

    free(states);
    free(scratch);
}


/*
 * Where a fallback rule could win against the plain run, into others[0] (any input) and
 * others[1] (well-formed UTF-8). A fallback rule loses a tie, and where the plain run takes a
 * unit it matches at least that unit: only a longer match could win. A unit is a byte, but in
 * well-formed UTF-8 with a plain class that holds every non-ASCII scalar (class_high) a
 * non-ASCII byte begins a whole scalar the plain run takes. (`any fallback` stops no ASCII
 * byte.)
 */
static void fallback_first_bytes(Spec *spec, const Rule *rule, bool class_high, ByteSet others[2]) {
    Dfa dfa = { 0 };

    build_pattern_dfa(spec, &dfa, rule->pattern, "fallback");

    ByteSet after_byte = { 0 };

    longer_than_a_byte(&dfa, &after_byte);
    byte_set_union(&others[0], &after_byte);

    if (class_high) {
        ByteSet after_scalar = { { after_byte.words[0], after_byte.words[1], 0, 0 } };

        longer_than_a_scalar(&dfa, &after_scalar);
        byte_set_union(&others[1], &after_scalar);
    } else {
        byte_set_union(&others[1], &after_byte);
    }

    free(dfa.next);
    free(dfa.acc_off);
    free(dfa.acc);
}


/* The plain run's rules: each plain candidate that acts like the first, whose pattern is a run
   of single units. They are marked in `member`, mode->plain is the first, and their units go
   into `image` (and class_high). */
static void find_plain_rules(Mode *mode, bool *member, ByteSet *image, bool *class_high) {
    for (size_t index = 0; index < mode->rules.n; index++) {
        Rule *rule = mode->rules.v[index];

        bool joins = is_plain_candidate(rule) &&
                     (mode->plain < 0 || same_plain_action(mode->rules.v[mode->plain], rule));

        if (!joins) {
            continue;
        }

        ByteSet rule_image = { 0 };
        bool rule_class_high = false;

        if (!unit_image(rule->pattern, &rule_image, &rule_class_high)) {
            continue;
        }

        if (mode->plain < 0) {
            mode->plain = (int)index;
        }

        member[index] = true;
        byte_set_union(image, &rule_image);
        *class_high |= rule_class_high;
    }
}


/* The first bytes of the mode's rules outside the plain run, into others[0] (any input) and
   others[1] (well-formed UTF-8); of a fallback rule, only where it could win. */
static void other_first_bytes(Spec *spec, const Mode *mode, const bool *member, bool class_high,
                              ByteSet others[2]) {
    for (size_t index = 0; index < mode->rules.n; index++) {
        const Rule *rule = mode->rules.v[index];

        if (member[index]) {
            continue;
        }

        if (rule->fallback) {
            fallback_first_bytes(spec, rule, class_high, others);
            continue;
        }

        ByteSet first = { 0 };

        first_bytes(rule->pattern, &first);
        byte_set_union(&others[0], &first);
        byte_set_union(&others[1], &first);
    }
}


/* mode->stop_bytes[well_formed]: an ASCII byte stops when no plain unit is it or another rule
   can start with it; the bytes 0x80..0xFF stop together unless the plain run holds them all
   and no other rule starts with one. When every byte stops in well-formed input there is no
   run to skip: mode->plain is -1 again. */
static void compute_stop_set(Mode *mode, const ByteSet *others, const ByteSet *image,
                             bool class_high, int well_formed) {
    ByteSet stop = { 0 };

    for (unsigned byte = 0; byte < 0x80; byte++) {
        if (!byte_set_has(image, byte) || byte_set_has(others, byte)) {
            byte_set_add(&stop, byte);
        }
    }

    bool high_plain = has_every_high_byte(image) || (well_formed && class_high);
    bool stop_high = !high_plain || has_some_high_byte(others);

    make_stop_set(&mode->stop_bytes[well_formed], &stop, stop_high);

    bool every_byte_stops = stop_high && stop.words[0] == ~0ull && stop.words[1] == ~0ull;

    /* Code mode: every byte starts a rule. */
    if (well_formed && every_byte_stops) {
        mode->plain = -1;
    }
}


/*
 * A mode's plain run and its stop sets: stop = (first bytes of every other
 * rule) ∪ (bytes outside the plain units); of a fallback rule, only where its match is longer
 * than the plain run's unit. [1] assumes well-formed UTF-8: a non-ASCII byte starts a whole
 * scalar, and where a plain class holds every non-ASCII scalar (class_high) a fallback stops
 * the run only with a match longer than that scalar.
 */
static void compute_plain_run(Spec *spec, Mode *mode) {
    mode->plain = -1;

    ByteSet image = { 0 };
    bool class_high = false;
    bool *member = xcalloc(mode->rules.n, sizeof *member);

    find_plain_rules(mode, member, &image, &class_high);

    if (mode->plain < 0) {
        free(member);
        return;
    }

    ByteSet others[2] = { { { 0 } }, { { 0 } } };

    other_first_bytes(spec, mode, member, class_high, others);

    for (int well_formed = 0; well_formed < 2; well_formed++) {
        compute_stop_set(mode, &others[well_formed], &image, class_high, well_formed);
    }

    free(member);
}


/* ============================================================
 * MODES
 * ============================================================ */

/* Whether the mode has a parameter of that name. */
static bool has_param(const Mode *mode, const char *name) {
    for (size_t index = 0; index < mode->params.n; index++) {
        if (strcmp(mode->params.v[index], name) == 0) {
            return true;
        }
    }

    return false;
}


static void flatten(Spec *spec, Mode *mode, const Mode *source, int depth);


/* `include RULES(args)`: the included rules flattened into the mode. Parameters are passed on
   by name: `include escapes(h)` needs `rules escapes(h)` and an h in the mode. */
static void flatten_include(Spec *spec, Mode *mode, const ModeItem *item, int depth) {
    int included_index = spec_find_mode(spec, item->include);

    if (included_index < 0) {
        die("%s:%d: unknown rules '%s'", spec->file, item->line, item->include);
    }

    const Mode *included = &spec->modes.v[included_index];

    if (item->include_args.n != included->params.n) {
        die("%s:%d: rules %s take %zu parameters, given %zu", spec->file, item->line,
            included->name, included->params.n, item->include_args.n);
    }

    for (size_t param = 0; param < included->params.n; param++) {
        const char *name = included->params.v[param];

        bool passed_by_name = strcmp(item->include_args.v[param], name) == 0 &&
                              has_param(mode, name);

        if (!passed_by_name) {
            die("%s:%d: include %s(…): pass the parameter %s of mode %s by its name", spec->file,
                item->line, included->name, name, mode->name);
        }
    }

    flatten(spec, mode, included, depth + 1);
}


/* A rule of the mode, once the mode has every parameter it uses: into the mode's rules, or
   its eof rules. */
static void add_flat_rule(Spec *spec, Mode *mode, Rule *rule) {
    for (size_t index = 0; index < rule->param_refs.n; index++) {
        if (!has_param(mode, rule->param_refs.v[index])) {
            die("%s:%d: '%s' is no predicate, mark or parameter of mode %s", spec->file,
                rule->line, rule->param_refs.v[index], mode->name);
        }
    }

    if (rule->is_eof) {
        VPUSH(mode->eof_rules, rule);
    } else {
        VPUSH(mode->rules, rule);
    }
}


/* The items of `source` (the mode itself, or rules it includes) into the mode's rules, in the
   order written. Includes nest at most 16 deep: deeper is taken for a cycle. */
static void flatten(Spec *spec, Mode *mode, const Mode *source, int depth) {
    if (depth > 16) {
        die("%s:%d: includes nest too deep (a cycle?)", spec->file, source->line);
    }

    for (size_t index = 0; index < source->items.n; index++) {
        const ModeItem *item = &source->items.v[index];

        if (item->is_include) {
            flatten_include(spec, mode, item, depth);
        } else {
            add_flat_rule(spec, mode, item->rule);
        }
    }
}


/* ============================================================
 * SHARED DFAS
 * ============================================================ */

/*
 * Modes with nearly the same rules (the file's code and the code inside an interpolation)
 * share one DFA over the union of their rules; a mode maps the union's rule numbers to its own
 * and skips the others. Ties go to the rule written first, so the union's order keeps every
 * member's order; two modes that order two rules differently do not share.
 */

/* The index of the rule in rules[0 .. count); -1: none. */
static long rule_index(Rule *const *rules, size_t count, const Rule *rule) {
    for (size_t index = 0; index < count; index++) {
        if (rules[index] == rule) {
            return (long)index;
        }
    }

    return -1;
}


/* An edge of the order graph: the node `before` must come before the node `after`. */
typedef struct {
    size_t before, after;
} OrderEdge;


/* The edges of both orders over the nodes (`first`'s rules, then the rest of `second`'s):
   each rule before its successor in its own list. Each edge counted in in_degree; how many. */
static size_t add_order_edges(size_t first_count, Rule *const *second, size_t second_count,
                              Rule *const *nodes, size_t node_count, OrderEdge *edges,
                              uint32_t *in_degree) {
    size_t edge_count = 0;

    for (size_t index = 0; index + 1 < first_count; index++) {
        edges[edge_count++] = (OrderEdge){ index, index + 1 };
        in_degree[index + 1]++;
    }

    for (size_t index = 0; index + 1 < second_count; index++) {
        size_t before = (size_t)rule_index(nodes, node_count, second[index]);
        size_t after = (size_t)rule_index(nodes, node_count, second[index + 1]);

        edges[edge_count++] = (OrderEdge){ before, after };
        in_degree[after]++;
    }

    return edge_count;
}


/* The nodes into `order` as the edges allow, the earliest ready node first (Kahn's
   algorithm): how many were placed. Fewer than node_count: the edges make a cycle. */
static size_t topological_order(Rule *const *nodes, size_t node_count, const OrderEdge *edges,
                                size_t edge_count, uint32_t *in_degree, bool *placed,
                                Rule **order) {
    size_t placed_count = 0;

    for (; placed_count < node_count; placed_count++) {
        size_t ready = 0;

        while (ready < node_count && (placed[ready] || in_degree[ready])) {
            ready++;
        }

        /* A cycle: the orders disagree. */
        if (ready == node_count) {
            break;
        }

        placed[ready] = true;
        order[placed_count] = nodes[ready];

        for (size_t edge = 0; edge < edge_count; edge++) {
            if (edges[edge].before == ready) {
                in_degree[edges[edge].after]--;
            }
        }
    }

    return placed_count;
}


/* The rules of `first` and `second` in one order that keeps both (the earliest first where
   both allow), and in *count how many; NULL when there is none. */
static Rule **merge_order(Rule *const *first, size_t first_count, Rule *const *second,
                          size_t second_count, size_t *count) {
    Rule **nodes = xcalloc(first_count + second_count, sizeof *nodes);
    size_t node_count = 0;

    for (size_t index = 0; index < first_count; index++) {
        nodes[node_count++] = first[index];
    }

    for (size_t index = 0; index < second_count; index++) {
        if (rule_index(first, first_count, second[index]) < 0) {
            nodes[node_count++] = second[index];
        }
    }

    OrderEdge *edges = xcalloc(first_count + second_count, sizeof *edges);
    uint32_t *in_degree = xcalloc(node_count, sizeof *in_degree);
    size_t edge_count = add_order_edges(first_count, second, second_count, nodes, node_count,
                                        edges, in_degree);

    Rule **order = xcalloc(node_count, sizeof *order);
    bool *placed = xcalloc(node_count, sizeof *placed);
    size_t placed_count = topological_order(nodes, node_count, edges, edge_count, in_degree,
                                            placed, order);

    free(nodes);
    free(edges);
    free(in_degree);
    free(placed);

    if (placed_count < node_count) {
        free(order);
        return NULL;
    }

    *count = node_count;
    return order;
}


/* Whether the mode has at least 80% of the rules it and the group have together. */
static bool shares_most_rules(const DfaGroup *group, const Mode *mode) {
    size_t shared = 0;

    for (size_t index = 0; index < mode->rules.n; index++) {
        shared += rule_index(group->rules.v, group->rules.n, mode->rules.v[index]) >= 0;
    }

    size_t together = group->rules.n + mode->rules.n - shared;

    return shared * 5 >= together * 4;
}


/* A mode joins the first group that has at least 80% of the rules they have together and an
   order both keep, or starts its own. */
static void join_group(Spec *spec, Mode *mode) {
    for (size_t group_index = 0; group_index < spec->groups.n; group_index++) {
        DfaGroup *group = &spec->groups.v[group_index];
        size_t merged_count;

        if (!shares_most_rules(group, mode)) {
            continue;
        }

        Rule **order = merge_order(group->rules.v, group->rules.n, mode->rules.v, mode->rules.n,
                                   &merged_count);

        if (!order) {
            continue;
        }

        free(group->rules.v);
        group->rules.v = order;
        group->rules.n = group->rules.cap = merged_count;
        mode->group = (int)group_index;
        return;
    }

    DfaGroup group = { 0 };

    for (size_t index = 0; index < mode->rules.n; index++) {
        VPUSH(group.rules, mode->rules.v[index]);
    }

    VPUSH(spec->groups, group);
    mode->group = (int)spec->groups.n - 1;
}


/* ============================================================
 * NAMES
 * ============================================================ */

/* What a guard is read in: a rule (its captures and parameters), or none (a predicate, a
   table: no captures, no parameters). */
typedef struct {
    Spec *spec;
    Rule *rule;
} Context;


/* The slot of the mark of that name; -1: none. */
static int find_mark(const Spec *spec, const char *name) {
    for (size_t index = 0; index < spec->marks.n; index++) {
        if (strcmp(spec->marks.v[index], name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* The slot of the rule's capture of that name; -1: none, or no rule. */
static int find_capture(const Rule *rule, const char *name) {
    if (!rule) {
        return -1;
    }

    for (size_t index = 0; index < rule->captures.n; index++) {
        if (strcmp(rule->captures.v[index], name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* The form of the kind with that name (a kind's forms are declared once); -1: none. */
static int find_form(const TokenKind *kind, const char *name) {
    for (size_t index = 0; index < kind->forms.n; index++) {
        if (strcmp(kind->forms.v[index], name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* The mode parameter of that name recorded as used by the rule, once. */
static void add_param_ref(Rule *rule, const char *name) {
    for (size_t index = 0; index < rule->param_refs.n; index++) {
        if (strcmp(rule->param_refs.v[index], name) == 0) {
            return;
        }
    }

    VPUSH(rule->param_refs, (char *)name);
}


/* ============================================================
 * CAPTURES, COUNTS
 * ============================================================ */

/* Whether the pattern has a capture (P_CAPTURE), not looking through references. */
static bool has_capture(const Pattern *pattern) {
    if (pattern->kind == P_CAPTURE) {
        return true;
    }

    for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
        if (has_capture(pattern->kids[kid])) {
            return true;
        }
    }

    return false;
}


/* Whether the pattern captures or counts (P_CAPTURE, P_PARAMREP), not looking through
   references. Captures and counted repeats are written in the rule itself, never inside a
   named pattern (whose nodes every rule shares). */
static bool has_dynamic(const Pattern *pattern) {
    if (pattern->kind == P_CAPTURE || pattern->kind == P_PARAMREP) {
        return true;
    }

    for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
        if (has_dynamic(pattern->kids[kid])) {
            return true;
        }
    }

    return false;
}

static uint32_t add_widths(uint32_t left, uint32_t right) {
    return right < UINT32_MAX - left ? left + right : UINT32_MAX;
}

/* A proof of one byte width for every match. UINT32_MAX means no proof. */
static uint32_t fixed_byte_width(const Pattern *pattern) {
    switch (pattern->kind) {
        case P_REF:
            return fixed_byte_width(pattern->target);
        case P_LIT:
            return pattern->nbytes;
        case P_BYTES:
            return 1;
        case P_CLASS: {
            size_t width = 0;
            for (size_t i = 0; i < pattern->set->n; i++) {
                const CpRange *range = &pattern->set->ranges[i];
                uint8_t encoded[4];
                size_t lo = decoder_utf8_encode_scalar(range->lo, encoded);
                size_t hi = decoder_utf8_encode_scalar(range->hi, encoded);
                if (lo == 0 || lo != hi || (width && lo != width)) {
                    return UINT32_MAX;
                }
                width = lo;
            }
            return width ? (uint32_t)width : UINT32_MAX;
        }
        case P_SEQ: {
            uint32_t width = 0;
            for (uint32_t i = 0; i < pattern->nkids && width != UINT32_MAX; i++) {
                width = add_widths(width, fixed_byte_width(pattern->kids[i]));
            }
            return width;
        }
        case P_ALT: {
            uint32_t width = fixed_byte_width(pattern->kids[0]);
            for (uint32_t i = 1; i < pattern->nkids && width != UINT32_MAX; i++) {
                if (width != fixed_byte_width(pattern->kids[i])) {
                    return UINT32_MAX;
                }
            }
            return width;
        }
        case P_REP: {
            if (pattern->max == 0) {
                return 0;
            }
            uint32_t width = fixed_byte_width(pattern->kids[0]);
            uint64_t total = (uint64_t)width * (uint32_t)pattern->min;
            return width == 0 || (width != UINT32_MAX && pattern->min == pattern->max &&
                                  total < UINT32_MAX) ? (uint32_t)total : UINT32_MAX;
        }
        case P_OPT:
        case P_STAR:
        case P_PLUS:
            return fixed_byte_width(pattern->kids[0]) == 0 ? 0 : UINT32_MAX;
        case P_WITHOUT:
            return fixed_byte_width(pattern->kids[0]);
        default:
            return UINT32_MAX;
    }
}

/* A direct capture in a static sequence can be located whenever two of its
   prefix, body and suffix have a fixed byte width. */
static bool plan_capture(Rule *rule) {
    const Pattern *pattern = rule->pattern;
    if (pattern->kind == P_CAPTURE) {
        return !has_dynamic(pattern->kids[0]);
    }
    if (pattern->kind != P_SEQ || rule->captures.n != 1) {
        return false;
    }

    const Pattern *body = NULL;
    uint32_t before = 0, after = 0;
    for (uint32_t i = 0; i < pattern->nkids; i++) {
        const Pattern *child = pattern->kids[i];
        if (child->kind == P_CAPTURE) {
            body = child->kids[0];
            if (has_dynamic(body)) {
                return false;
            }
            continue;
        }
        if (has_dynamic(child)) {
            return false;
        }
        uint32_t *width = body ? &after : &before;
        if (*width != UINT32_MAX) {
            *width = add_widths(*width, fixed_byte_width(child));
        }
    }
    if (body == NULL) {
        return false;
    }
    if (before != UINT32_MAX && after != UINT32_MAX) {
        rule->capture_begin = before;
        rule->capture_end = after;
        return true;
    }

    uint32_t width = fixed_byte_width(body);
    uint32_t from_start = add_widths(before, width);
    uint32_t from_end = add_widths(after, width);
    if (from_start != UINT32_MAX) {
        rule->capture_base = MSF_LEXER_CAPTURE_FROM_START;
        rule->capture_begin = before;
        rule->capture_end = from_start;
        return true;
    }
    if (from_end != UINT32_MAX) {
        rule->capture_base = MSF_LEXER_CAPTURE_FROM_END;
        rule->capture_begin = from_end;
        rule->capture_end = after;
        return true;
    }
    return false;
}


/* One counted repeat: {#h} the slot of the capture h, {h} the mode parameter h (recorded as
   used). Either needs a rule. */
static void resolve_count(Context *context, Pattern *pattern, int line) {
    if (!context->rule) {
        die("%s:%d: {%s%s} needs a rule (a parameter or a capture)", context->spec->file, line,
            pattern->count_kind ? "#" : "", pattern->name);
    }

    if (pattern->count_kind) {
        pattern->slot = find_capture(context->rule, pattern->name);

        if (pattern->slot < 0) {
            die("%s:%d: {#%s}: no capture '%s' in this rule", context->spec->file, line,
                pattern->name, pattern->name);
        }
        return;
    }

    add_param_ref(context->rule, pattern->name);
}


/* The counted repeats of a pattern in a rule: {h} a parameter, {#h} a capture's length. */
static void resolve_counts(Context *context, Pattern *pattern, int line) {
    if (pattern->kind == P_PARAMREP) {
        resolve_count(context, pattern, line);
    }

    for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
        resolve_counts(context, pattern->kids[kid], line);
    }
}


/* The rule's captures, in the order written: each given the next slot (at most
   MSF_LEXER_MAX_CAPS, each name once). */
static void collect_captures(Spec *spec, Rule *rule, Pattern *pattern) {
    if (pattern->kind == P_CAPTURE) {
        if (find_capture(rule, pattern->name) >= 0) {
            die("%s:%d: capture '%s' twice in one rule", spec->file, rule->line, pattern->name);
        }

        if (rule->captures.n == MSF_LEXER_MAX_CAPS) {
            die("%s:%d: at most %d captures in a rule", spec->file, rule->line,
                MSF_LEXER_MAX_CAPS);
        }

        pattern->slot = (int)rule->captures.n;
        VPUSH(rule->captures, pattern->name);
    }

    for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
        collect_captures(spec, rule, pattern->kids[kid]);
    }
}


/* ============================================================
 * GUARDS
 * ============================================================ */

typedef VEC(Pattern *) PatternList;


/* The pattern a chain of references ends at. */
static Pattern *follow_references(Pattern *pattern) {
    while (pattern->kind == P_REF) {
        pattern = pattern->target;
    }

    return pattern;
}


/* What follows the `bof` of a `bof R` alternative: its second kid, or a new sequence of the
   kids after the first (sharing the alternative's kids). */
static Pattern *after_bof(Pattern *sequence) {
    Pattern *rest = sequence->kids[1];

    if (sequence->nkids > 2) {
        rest = xcalloc(1, sizeof *rest);
        rest->kind = P_SEQ;
        rest->line = sequence->line;
        rest->kids = sequence->kids + 1;
        rest->nkids = sequence->nkids - 1;
    }

    return rest;
}


/* One alternative of a look, sorted by its anchor. `after is`: `eof` (at the edge), or free.
   `before is`: a bare `bof` (at the edge), `bof R` (R anchored), or free. */
static void sort_look_alternative(Guard *guard, Pattern *alternative,
                                  PatternList *free_alternatives, PatternList *anchored) {
    if (guard->kind == G_AFTER) {
        if (alternative->kind == P_EOF) {
            guard->at_edge = true;
        } else {
            VPUSH(*free_alternatives, alternative);
        }
        return;
    }

    bool starts_with_bof = alternative->kind == P_SEQ &&
                           follow_references(alternative->kids[0])->kind == P_BOF;

    if (alternative->kind == P_BOF) {
        guard->at_edge = true;
    } else if (starts_with_bof) {
        Pattern *rest = after_bof(alternative);

        VPUSH(*anchored, rest);
    } else {
        VPUSH(*free_alternatives, alternative);
    }
}


/* before is / after is: the alternatives split by their anchor (bof, eof), the free ones and
   the anchored ones each made one DFA. An `after is` that counts (a parameter, a capture's
   length) is matched by the matcher instead. */
static void compile_look(Context *context, Guard *guard) {
    Spec *spec = context->spec;

    resolve_pattern(spec, guard->pattern);

    if (has_capture(guard->pattern)) {
        die("%s:%d: captures are written in the rule's pattern, not in `%s is`", spec->file,
            guard->line, guard->kind == G_AFTER ? "after" : "before");
    }

    if (has_dynamic(guard->pattern)) {
        if (guard->kind != G_AFTER) {
            die("%s:%d: only `after is` may count with {…}", spec->file, guard->line);
        }

        resolve_counts(context, guard->pattern, guard->line);
        guard->dynamic = true;
        return;
    }

    Pattern *top = follow_references(guard->pattern);
    Pattern *only[1] = { top };
    Pattern **alternatives = top->kind == P_ALT ? top->kids : only;
    size_t count = top->kind == P_ALT ? top->nkids : 1;
    PatternList free_alternatives = { 0 };
    PatternList anchored = { 0 };

    for (size_t index = 0; index < count; index++) {
        sort_look_alternative(guard, follow_references(alternatives[index]), &free_alternatives,
                              &anchored);
    }

    if (free_alternatives.n) {
        guard->has_free = true;
        build_alternatives_dfa(spec, &guard->free, free_alternatives.v, free_alternatives.n,
                               guard->kind == G_BEFORE, guard->line);
    }

    if (anchored.n) {
        guard->has_anchored = true;
        build_alternatives_dfa(spec, &guard->anchored, anchored.v, anchored.n, true, guard->line);
    }

    free(free_alternatives.v);
    free(anchored.v);
}


static int guard_type(Context *context, Guard *guard);


/* The guard compiled, and of the type `type`; `where` says in the error what the guard is. */
static void require_type(Context *context, Guard *guard, int type, const char *where) {
    if (guard_type(context, guard) != type) {
        die("%s:%d: %s must be %s", context->spec->file, guard->line, where,
            type == TY_BOOL ? "true or false (a guard)" : "a number");
    }
}


/* The slot of the rule's capture the guard names. */
static int capture_of(Context *context, Guard *guard) {
    int slot = find_capture(context->rule, guard->name);

    if (slot < 0) {
        die("%s:%d: '%s' is no capture of this rule", context->spec->file, guard->line,
            guard->name);
    }

    return slot;
}


/* A name in a guard: a mark or a predicate (a truth), or in a rule a mode parameter (a
   number); never a capture. Its type. */
static int resolve_guard_name(Context *context, Guard *guard) {
    Spec *spec = context->spec;

    if (find_capture(context->rule, guard->name) >= 0) {
        die("%s:%d: '%s' is a capture: use #%s, hex(%s) or `%s is …`", spec->file, guard->line,
            guard->name, guard->name, guard->name, guard->name);
    }

    if ((guard->ref = find_mark(spec, guard->name)) >= 0) {
        guard->name_kind = NK_MARK;
        return TY_BOOL;
    }

    if ((guard->ref = spec_find_predicate(spec, guard->name)) >= 0) {
        guard->name_kind = NK_PRED;
        return TY_BOOL;
    }

    /* A mode parameter: every mode the rule is in must have it. */
    if (context->rule) {
        guard->name_kind = NK_PARAM;
        add_param_ref(context->rule, guard->name);
        return TY_INT;
    }

    die("%s:%d: unknown name '%s' (no predicate or mark)", spec->file, guard->line, guard->name);
}


/* A guard compiled by its kind, its operands checked first: its type. */
static int compile_guard(Context *context, Guard *guard) {
    switch (guard->kind) {

        case G_PRED:
        case G_MARK:
        case G_PARAM:
        case G_EQ_NUMBER:
        case G_NE_NUMBER:
            break;

        case G_BEFORE:
        case G_AFTER:
            compile_look(context, guard);
            return TY_BOOL;

        case G_PREV:
            return TY_BOOL;

        case G_NOT:
            require_type(context, guard->a, TY_BOOL, "the operand of `not`");
            return TY_BOOL;

        case G_AND:
        case G_OR:
            require_type(context, guard->a, TY_BOOL, "an operand of `and`/`or`");
            require_type(context, guard->b, TY_BOOL, "an operand of `and`/`or`");
            return TY_BOOL;

        case G_EQ:
        case G_NE:
            if (guard_type(context, guard->a) != guard_type(context, guard->b)) {
                die("%s:%d: == and != compare two numbers or two truths", context->spec->file,
                    guard->line);
            }
            return TY_BOOL;

        case G_LT:
        case G_LE:
        case G_GT:
        case G_GE:
            require_type(context, guard->a, TY_INT, "an operand of < <= > >=");
            require_type(context, guard->b, TY_INT, "an operand of < <= > >=");
            return TY_BOOL;

        case G_NAME:
            return resolve_guard_name(context, guard);

        case G_INT:
            return TY_INT;

        case G_LEN:
        case G_HEX:
            guard->ref = capture_of(context, guard);
            return TY_INT;

        case G_IS_SCALAR:
            require_type(context, guard->a, TY_INT, "the operand of is_scalar");
            return TY_BOOL;

        case G_HINTED:
            return TY_BOOL;

        case G_CAP_IS:
            guard->ref = capture_of(context, guard);
            resolve_pattern(context->spec, guard->pattern);
            require_static(context->spec, guard->pattern, guard->line, "`is`");
            build_pattern_dfa(context->spec, &guard->free, guard->pattern, "is");
            return TY_BOOL;
    }

    return TY_BOOL;
}


/* Resolves a guard's names and checks its types: a number where a number goes, a truth where
   a truth goes. Returns its type; a guard is compiled once. */
static int guard_type(Context *context, Guard *guard) {
    if (guard->compiled) {
        return guard->type;
    }

    guard->compiled = true;
    guard->type = compile_guard(context, guard);
    return guard->type;
}


static void check_predicate_cycles(Spec *spec, const Guard *guard);


/* A predicate walked for cycles, once. Met again while its own guard is walked, it depends on
   itself. */
static void visit_predicate(Spec *spec, int index) {
    PredicateDef *definition = &spec->predicates.v[index];

    if (definition->state == DEF_RESOLVED) {
        return;
    }

    if (definition->state == DEF_RESOLVING) {
        die("%s:%d: predicate '%s' depends on itself", spec->file, definition->line,
            definition->name);
    }

    definition->state = DEF_RESOLVING;
    check_predicate_cycles(spec, definition->guard);
    definition->state = DEF_RESOLVED;
}


/* A predicate may use others, never itself through them: every predicate the guard names,
   visited. */
static void check_predicate_cycles(Spec *spec, const Guard *guard) {
    if (!guard) {
        return;
    }

    if (guard->kind == G_NAME && guard->name_kind == NK_PRED) {
        visit_predicate(spec, guard->ref);
    }

    check_predicate_cycles(spec, guard->a);
    check_predicate_cycles(spec, guard->b);
}


/* ============================================================
 * RULES
 * ============================================================ */

/* A position an action names: a capture of the rule, else a mark; `first(P)`: its DFA, made
   once. */
static void resolve_position(Context *context, Position *position, int line) {
    if (position->base == POS_CAP && position->name) {
        if ((position->ref = find_capture(context->rule, position->name)) >= 0) {
            return;
        }

        if ((position->ref = find_mark(context->spec, position->name)) >= 0) {
            position->base = POS_MARK;
            return;
        }

        die("%s:%d: '%s' is no capture of this rule and no mark", context->spec->file, line,
            position->name);
    }

    if (position->base == POS_FIRST && !position->dfa.next) {
        resolve_pattern(context->spec, position->pattern);
        require_static(context->spec, position->pattern, line, "first(…)");
        build_pattern_dfa(context->spec, &position->dfa, position->pattern, "first");
    }
}


/* The rule's pattern: its names resolved, its captures numbered, its counted repeats
   resolved; whether the matcher checks a candidate. */
static void compile_rule_pattern(Context *context) {
    Spec *spec = context->spec;
    Rule *rule = context->rule;

    resolve_pattern(spec, rule->pattern);
    collect_captures(spec, rule, rule->pattern);
    resolve_counts(context, rule->pattern, rule->line);
    rule->needs_match = has_dynamic(rule->pattern) && !plan_capture(rule);
}


/* `push MODE(args)`: a mode (not rules only included), given a number for each parameter. */
static void resolve_push(Context *context, Action *action) {
    Spec *spec = context->spec;
    int line = context->rule->line;

    action->mode = spec_find_mode(spec, action->mode_name);

    if (action->mode < 0 || spec->modes.v[action->mode].fragment) {
        die("%s:%d: '%s' is no mode", spec->file, line, action->mode_name);
    }

    const Mode *pushed = &spec->modes.v[action->mode];

    if (action->args.n != pushed->params.n) {
        die("%s:%d: mode %s takes %zu parameters, given %zu", spec->file, line, action->mode_name,
            pushed->params.n, action->args.n);
    }

    for (size_t index = 0; index < action->args.n; index++) {
        require_type(context, action->args.v[index], TY_INT, "a mode parameter");
    }
}


/* `check MARGIN`: the margin found. */
static void resolve_check(Spec *spec, const Rule *rule, Action *action) {
    action->margin = spec_find_margin(spec, action->margin_name);

    if (action->margin < 0) {
        die("%s:%d: unknown margin '%s'", spec->file, rule->line, action->margin_name);
    }
}


/* `emit … form=TABLE`: the decision table found, and each of its rows' values as a form of
   the emitted kind. */
static void resolve_form_table(Spec *spec, const Rule *rule, Action *action) {
    action->form_table = spec_find_decision_table(spec, action->form_table_name);

    if (action->form_table < 0) {
        die("%s:%d: unknown table '%s'", spec->file, rule->line, action->form_table_name);
    }

    const DecisionTable *table = &spec->decision_tables.v[action->form_table];
    const TokenKind *kind = &spec->kinds.v[action->token.kind];

    action->row_form = xcalloc(table->rows.n, sizeof *action->row_form);

    for (size_t row = 0; row < table->rows.n; row++) {
        int form = find_form(kind, table->rows.v[row].value);

        if (form < 0) {
            die("%s:%d: table %s gives '%s', which is no form of %s", spec->file, table->line,
                table->name, table->rows.v[row].value, kind->name);
        }

        action->row_form[row] = form;
    }
}


/* The bit of a kind's flag of that name (1u << index); 0 when the kind has no such flag. */
static uint32_t find_flag_bit(const TokenKind *kind, const char *name) {
    for (size_t index = 0; index < kind->flags.n; index++) {
        if (strcmp(kind->flags.v[index], name) == 0) {
            return 1u << index;
        }
    }

    return 0;
}


static void require_diagnostic_argument(const Spec *spec, int id, int line) {
    const DiagDef *diagnostic = &spec->diags.v[id];
    if (diagnostic->arg_at == 0) {
        die("%s:%d: diagnostic '%s' needs an {arg} placeholder to take an argument",
            spec->file, line, diagnostic->name);
    }
}


/* One action of a rule: its guards typed, its positions resolved, and the names its kind uses
   (a mode, a mark, a margin, a form table) found. */
static void compile_action(Context *context, Action *action) {
    Spec *spec = context->spec;
    const Rule *rule = context->rule;

    if (action->cond) {
        require_type(context, action->cond, TY_BOOL, "an `if` condition");
    }

    if (action->value) {
        require_type(context, action->value, TY_INT, "a token's value");
    }

    if (action->kind == A_DIAG && action->arg_kind != ARG_NONE) {
        require_diagnostic_argument(spec, action->diag, rule->line);
    }

    resolve_position(context, &action->at, rule->line);
    resolve_position(context, &action->arg_pos, rule->line);
    resolve_position(context, &action->open, rule->line);

    if (action->kind == A_PUSH) {
        resolve_push(context, action);

        if (action->region) {
            action->unterminated_flag =
                find_flag_bit(&spec->kinds.v[action->token.kind], "unterminated");
        }
    }

    if (action->kind == A_END_REGION && action->has_as && action->unterminated) {
        const TokenKind *kind = &spec->kinds.v[action->token.kind];
        uint32_t bit = find_flag_bit(kind, "unterminated");

        if (bit == 0) {
            die("%s:%d: token kind '%s' has no flag 'unterminated'", spec->file, rule->line,
                kind->name);
        }

        action->token.flags |= bit;
    }

    if (action->kind == A_MARK) {
        action->mark = find_mark(spec, action->mark_name);
    }

    if (action->kind == A_CHECK) {
        resolve_check(spec, rule, action);
    }

    if (action->form_table_name && action->form_table < 0) {
        resolve_form_table(spec, rule, action);
    }
}


/* Whether the pattern counts a capture's length ({#x}): its name, else NULL. */
static const char *counted_capture(const Pattern *pattern) {
    if (pattern->kind == P_PARAMREP && pattern->count_kind) {
        return pattern->name;
    }

    for (uint32_t kid = 0; kid < pattern->nkids; kid++) {
        const char *name = counted_capture(pattern->kids[kid]);

        if (name) {
            return name;
        }
    }

    return NULL;
}


/* The capture a compiled guard reads (#x, hex(x), `x is P`, {#x} in `after is`), else NULL. */
static const char *guard_capture(const Guard *guard) {
    if (!guard) {
        return NULL;
    }

    if (guard->kind == G_LEN || guard->kind == G_HEX || guard->kind == G_CAP_IS) {
        return guard->name;
    }

    if (guard->dynamic) {
        const char *name = counted_capture(guard->pattern);

        if (name) {
            return name;
        }
    }

    const char *name = guard_capture(guard->a);

    return name ? name : guard_capture(guard->b);
}


/* The capture a compiled action reads (its condition, value, arguments, positions), else
   NULL. */
static const char *action_capture(const Action *action) {
    const Guard *guards[] = { action->cond, action->value };
    const Position *positions[] = { &action->at, &action->arg_pos, &action->open };

    for (size_t index = 0; index < 2; index++) {
        const char *name = guard_capture(guards[index]);

        if (name) {
            return name;
        }
    }

    for (size_t index = 0; index < action->args.n; index++) {
        const char *name = guard_capture(action->args.v[index]);

        if (name) {
            return name;
        }
    }

    for (size_t index = 0; index < 3; index++) {
        if (positions[index]->base == POS_CAP && positions[index]->name) {
            return positions[index]->name;
        }
    }

    return NULL;
}


/* The eof rule of `P | eof`: its guards and actions are its source rule's, compiled there. At
   eof nothing is captured: they may read no capture. It uses the parameters its source uses. */
static void compile_eof_alternative(Spec *spec, Rule *rule) {
    const char *capture = NULL;

    for (size_t index = 0; index < rule->guards.n && !capture; index++) {
        capture = guard_capture(rule->guards.v[index].guard);
    }

    for (size_t index = 0; index < rule->actions.n && !capture; index++) {
        capture = action_capture(&rule->actions.v[index]);
    }

    if (capture) {
        die("%s:%d: '%s' is read at `eof`, where nothing is captured", spec->file, rule->line,
            capture);
    }

    rule->param_refs = rule->split_from->param_refs;
}


/* Whether a compiled guard (or any predicate it invokes) contains a node of `kind`. */
static bool guard_has_kind(const Spec *spec, const Guard *guard, GKind kind) {
    if (!guard) {
        return false;
    }

    if (guard->kind == kind) {
        return true;
    }

    if (guard->kind == G_NAME && guard->name_kind == NK_PRED) {
        return guard_has_kind(spec, spec->predicates.v[guard->ref].guard, kind);
    }

    return guard_has_kind(spec, guard->a, kind) || guard_has_kind(spec, guard->b, kind);
}


/* A rule compiled: its pattern, its `when`/`unless` guards (truths), its `cut_at` DFA (made
   once), its actions. */
static void compile_rule(Spec *spec, Rule *rule) {
    Context context = { spec, rule };

    if (rule->split_from) {
        compile_eof_alternative(spec, rule);
        return;
    }

    if (rule->pattern) {
        compile_rule_pattern(&context);
    }

    bool asks_hinted = false;
    bool tests_prev = false;

    for (size_t index = 0; index < rule->guards.n; index++) {
        Guard *guard = rule->guards.v[index].guard;

        require_type(&context, guard, TY_BOOL, "a when/unless guard");
        asks_hinted |= guard_has_kind(spec, guard, G_HINTED);
        tests_prev |= guard_has_kind(spec, guard, G_PREV);
    }

    if (asks_hinted && tests_prev) {
        die("%s:%d: a rule that asks for 'hinted' cannot test 'prev is'", spec->file, rule->line);
    }

    if (rule->cut && !rule->cut_dfa.next) {
        resolve_pattern(spec, rule->cut);
        require_static(spec, rule->cut, rule->line, "cut_at");
        build_pattern_dfa(spec, &rule->cut_dfa, rule->cut, "cut_at");
    }

    for (size_t index = 0; index < rule->actions.n; index++) {
        compile_action(&context, &rule->actions.v[index]);
    }
}


/* ============================================================
 * THE WHOLE
 * ============================================================ */

/* Every class resolved; `any` made (a P_CLASS of every scalar, shared); every named pattern
   resolved. */
static void resolve_definitions(Spec *spec) {
    for (size_t index = 0; index < spec->classes.n; index++) {
        resolve_class(spec, index);
    }

    CpSet *every_scalar = xcalloc(1, sizeof *every_scalar);

    cpset_add_scalars(every_scalar);
    spec->any_node = new_class_pattern(every_scalar, 0);

    for (size_t index = 0; index < spec->patterns.n; index++) {
        resolve_named_pattern(spec, &spec->patterns.v[index]);
    }
}


/* `lines` (required): its DFA and its first bytes; each `leading_newline … containing P`: its
   DFA. */
static void compile_lines(Spec *spec) {
    if (!spec->lines) {
        die("%s: a `lines` declaration is required (what a line break is)", spec->file);
    }

    resolve_pattern(spec, spec->lines);
    require_static(spec, spec->lines, spec->lines->line, "lines");
    build_pattern_dfa(spec, &spec->lines_dfa, spec->lines, "lines");
    first_bytes(spec->lines, &spec->lines_first);

    for (size_t index = 0; index < spec->leading.n; index++) {
        LeadRule *leading = &spec->leading.v[index];

        if (leading->containing) {
            resolve_pattern(spec, leading->containing);
            require_static(spec, leading->containing, leading->containing->line, "containing");
            dfa_build_containing(&leading->dfa, leading->containing);
        }
    }
}


/* A margin's DFAs: its pattern (which may match nothing), `after P`, each `differ` row. */
static void compile_margin(Spec *spec, MarginDef *margin) {
    resolve_pattern(spec, margin->pattern);
    require_static(spec, margin->pattern, margin->pattern->line, "a margin");
    build_alternatives_dfa(spec, &margin->dfa, &margin->pattern, 1, false, 0);
    build_alternatives_dfa(spec, &margin->rev_dfa, &margin->pattern, 1, true, 0);

    if (margin->after) {
        resolve_pattern(spec, margin->after);
        require_static(spec, margin->after, margin->after->line, "after");
        build_pattern_dfa(spec, &margin->after_dfa, margin->after, "after");
    }

    for (size_t index = 0; index < margin->rows.n; index++) {
        MarginRow *row = &margin->rows.v[index];

        require_diagnostic_argument(spec, row->diag_lines, row->pattern->line);
        resolve_pattern(spec, row->pattern);
        require_static(spec, row->pattern, row->pattern->line, "differ");
        build_pattern_dfa(spec, &row->dfa, row->pattern, "differ");
    }
}


/* Spec.is_trivia: by kind, whether it is trivia. */
static void mark_trivia(Spec *spec) {
    spec->is_trivia = xcalloc(spec->kinds.n, sizeof *spec->is_trivia);

    for (size_t index = 0; index < spec->trivia.n; index++) {
        spec->is_trivia[spec->trivia.v[index]] = true;
    }
}


/* No named pattern captures or counts: those are written in a rule. */
static void check_named_patterns(const Spec *spec) {
    for (size_t index = 0; index < spec->patterns.n; index++) {
        if (has_dynamic(spec->patterns.v[index].pattern)) {
            die("%s: pattern %s: captures and {…} counts are written in a rule, not in a named "
                "pattern", spec->file, spec->patterns.v[index].name);
        }
    }
}


/* The rule's `mark` names not yet in Spec.marks, added in the order met. */
static void collect_rule_marks(Spec *spec, const Rule *rule) {
    for (size_t index = 0; index < rule->actions.n; index++) {
        const Action *action = &rule->actions.v[index];

        if (action->kind != A_MARK || find_mark(spec, action->mark_name) >= 0) {
            continue;
        }

        if (spec->marks.n == MSF_LEXER_MAX_MARKS) {
            die("%s: at most %d marks", spec->file, MSF_LEXER_MAX_MARKS);
        }

        VPUSH(spec->marks, action->mark_name);
    }
}


/* Spec.marks: every name a `mark` action uses, by slot. */
static void collect_marks(Spec *spec) {
    for (size_t mode_index = 0; mode_index < spec->modes.n; mode_index++) {
        const Mode *mode = &spec->modes.v[mode_index];

        for (size_t item_index = 0; item_index < mode->items.n; item_index++) {
            const ModeItem *item = &mode->items.v[item_index];

            if (!item->is_include) {
                collect_rule_marks(spec, item->rule);
            }
        }
    }
}


/* Every predicate typed (a truth, outside any rule), then walked for cycles; every row of a
   decision table typed (a truth). */
static void compile_predicates_and_tables(Spec *spec) {
    Context none = { spec, NULL };

    for (size_t index = 0; index < spec->predicates.n; index++) {
        require_type(&none, spec->predicates.v[index].guard, TY_BOOL, "a predicate");
    }

    for (size_t index = 0; index < spec->predicates.n; index++) {
        visit_predicate(spec, (int)index);
    }

    for (size_t table = 0; table < spec->decision_tables.n; table++) {
        const DecisionTable *decision_table = &spec->decision_tables.v[table];

        for (size_t row = 0; row < decision_table->rows.n; row++) {
            if (decision_table->rows.v[row].guard) {
                require_type(&none, decision_table->rows.v[row].guard, TY_BOOL, "a table row");
            }
        }
    }
}


/* Every rule written in a mode or in included rules compiled, in the order written. */
static void compile_rules(Spec *spec) {
    for (size_t mode_index = 0; mode_index < spec->modes.n; mode_index++) {
        Mode *mode = &spec->modes.v[mode_index];

        for (size_t item_index = 0; item_index < mode->items.n; item_index++) {
            if (!mode->items.v[item_index].is_include) {
                compile_rule(spec, mode->items.v[item_index].rule);
            }
        }
    }
}


/* Each mode (not rules only included) flattened, its eager rules noted, its plain run found,
   and put in a group. */
static void compile_modes(Spec *spec) {
    for (size_t index = 0; index < spec->modes.n; index++) {
        Mode *mode = &spec->modes.v[index];

        if (mode->fragment) {
            continue;
        }

        flatten(spec, mode, mode, 0);

        for (size_t rule = 0; rule < mode->rules.n; rule++) {
            mode->has_eager |= mode->rules.v[rule]->eager;
        }

        compute_plain_run(spec, mode);
        join_group(spec, mode);
    }
}


/* The name of a group's DFA in its errors, `mode NAME` of its first mode, into `what` (left
   as it is when no mode has the group). */
static void describe_group(const Spec *spec, size_t group, char *what, size_t room) {
    for (size_t index = 0; index < spec->modes.n; index++) {
        const Mode *mode = &spec->modes.v[index];

        if (!mode->fragment && mode->group == (int)group) {
            snprintf(what, room, "mode %s", mode->name);
            return;
        }
    }
}


/* Each group's DFA, over its rules in their merged order. */
static void build_group_dfas(Spec *spec) {
    for (size_t index = 0; index < spec->groups.n; index++) {
        DfaGroup *group = &spec->groups.v[index];
        char what[128] = "a DFA";

        describe_group(spec, index, what, sizeof what);
        build_rules_dfa(spec, &group->dfa, group->rules.v, group->rules.n, what);
    }
}


/* Checks that every `end region unterminated` without `as` closes a region whose token kind
   declares the flag `unterminated`. */
static void check_region_unterminated(const Spec *spec, int start_mode, const TokenKind *kind,
                                      uint32_t flag) {
    if (flag != 0) {
        return;
    }

    size_t count = spec->modes.n;
    bool *visited = xcalloc(count, sizeof *visited);
    int *queue = xrealloc(NULL, count * sizeof *queue);
    size_t head = 0;
    size_t tail = 0;

    visited[start_mode] = true;
    queue[tail++] = start_mode;

    while (head < tail) {
        const Mode *mode = &spec->modes.v[queue[head++]];

        for (int list = 0; list < 2; list++) {
            Rule *const *rules = list == 0 ? mode->rules.v : mode->eof_rules.v;
            size_t nrules = list == 0 ? mode->rules.n : mode->eof_rules.n;

            for (size_t rule_index = 0; rule_index < nrules; rule_index++) {
                const Rule *rule = rules[rule_index];

                for (size_t act = 0; act < rule->actions.n; act++) {
                    const Action *action = &rule->actions.v[act];

                    if (action->kind == A_END_REGION && action->unterminated && !action->has_as) {
                        free(visited);
                        free(queue);
                        die("%s:%d: 'end region unterminated' closes region '%s', which has no "
                            "flag 'unterminated'", spec->file, rule->line, kind->name);
                    }

                    if (action->kind == A_PUSH && !action->region && !visited[action->mode]) {
                        visited[action->mode] = true;
                        queue[tail++] = action->mode;
                    }
                }
            }
        }
    }

    free(visited);
    free(queue);
}


/* For every `push M region KIND`, validates that any reachable `end region unterminated`
   (without `as`) has a resolved `unterminated` flag on KIND. */
static void check_unterminated_regions(const Spec *spec) {
    for (size_t mode_index = 0; mode_index < spec->modes.n; mode_index++) {
        const Mode *mode = &spec->modes.v[mode_index];

        if (mode->fragment) {
            continue;
        }

        for (size_t rule_index = 0; rule_index < mode->rules.n; rule_index++) {
            const Rule *rule = mode->rules.v[rule_index];

            for (size_t act = 0; act < rule->actions.n; act++) {
                const Action *action = &rule->actions.v[act];

                if (action->kind == A_PUSH && action->region) {
                    check_region_unterminated(spec, action->mode,
                                              &spec->kinds.v[action->token.kind],
                                              action->unterminated_flag);
                }
            }
        }
    }
}


/* These namespaces are indexed in signed 16-bit table fields (-1 means absent). */
static void check_table_ids(const Spec *spec) {
    struct { size_t count; const char *name; } domains[] = {
        { spec->kinds.n, "token kinds" },
        { spec->modes.n, "modes" },
        { spec->diags.n, "diagnostics" },
        { spec->tables.n, "token tables" },
        { spec->decision_tables.n, "decision tables" },
        { spec->margins.n, "margins" }
    };

    for (size_t index = 0; index < sizeof domains / sizeof domains[0]; index++) {
        if (domains[index].count > (size_t)INT16_MAX + 1) {
            die("%s: too many %s for the lexer table", spec->file, domains[index].name);
        }
    }
    for (size_t index = 0; index < spec->kinds.n; index++) {
        const TokenKind *kind = &spec->kinds.v[index];
        if (kind->forms.n > (size_t)INT16_MAX + 1) {
            die("%s: too many forms of token kind '%s' for the lexer table", spec->file,
                kind->name);
        }
    }
}


void spec_compile(Spec *spec) {
    check_table_ids(spec);
    check_named_patterns(spec);
    resolve_definitions(spec);
    compile_lines(spec);

    for (size_t index = 0; index < spec->margins.n; index++) {
        compile_margin(spec, &spec->margins.v[index]);
    }

    mark_trivia(spec);
    collect_marks(spec);
    compile_predicates_and_tables(spec);
    compile_rules(spec);
    compile_modes(spec);
    check_unterminated_regions(spec);
    build_group_dfas(spec);

    if (spec_find_mode(spec, "code") < 0) {
        die("%s: no `mode code` (the mode a file starts in)", spec->file);
    }
}
