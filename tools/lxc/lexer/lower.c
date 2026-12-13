/*
 * lower.c
 *
 * A compiled Spec (spec.h) as tables (lxc_lower, lexer.h; src/internal/msf/lexer_tables.h): plain
 * arrays and indices into them.
 *
 *   THE LOWERING      the arrays being built, and the memo of what is already in them
 *   DFAS              a Dfa compressed to byte classes, states with the same row sharing it
 *   PATTERNS          the patterns the matcher runs, the mode parameters they count by
 *   EXPRESSIONS       guards, predicates, decision rows, numbers; `prev is` token matches
 *   RULES             a rule, its guards, its actions and the positions they name
 *   THE VOCABULARY    token kinds, trivia, `leading_newline`, keywords, marks, tables of
 *                     entries, diagnostics
 *   PREDICATES AND DECISION TABLES
 *   MODES             a mode's DFA, its rules, eager states, plain run, stop bytes, parameters
 *   MARGINS AND LINES
 *   THE TABLES        lxc_lower: the parts in order, then the arrays handed over
 *
 * Each add_* function lowers a compiler object (a Dfa, a Pattern, a Guard, a Rule) once and
 * gives its index. It lowers what the object refers to first, then appends the object's own
 * slices (kids, guards, actions, arguments), so each slice is contiguous. The order of the
 * appends is the tables' order: an object is numbered when it is first met.
 */

#include "lexer.h"

#include <stdlib.h>
#include <string.h>


/* ============================================================
 * THE LOWERING
 * ============================================================ */

/* A compiler object already lowered, and its index in its array. */
typedef struct {
    const void *key;
    int32_t index;
} Memo;

typedef VEC(Memo) MemoList;


/* The arrays being built, each with the memo of the objects already in it. The arrays keep
   the tables' names (MsfLexerTables). */
typedef struct {
    const Spec *spec;

    VEC(MsfLexerDfa) dfas;
    MemoList dfa_memo;

    VEC(MsfLexerPat) pats;
    MemoList pat_memo;
    VEC(uint32_t) pat_kids;
    VEC(uint8_t) pat_bytes;
    VEC(uint32_t) pat_ranges;

    VEC(MsfLexerExpr) exprs;
    MemoList expr_memo;
    VEC(MsfLexerTokMatch) tokmatches;

    VEC(MsfLexerGuardRef) guards;
    VEC(MsfLexerAct) acts;
    VEC(MsfLexerRule) rules;
    MemoList rule_memo;

    VEC(uint32_t) mode_rules;
    VEC(int32_t) ints;          /* slices of numbers: arguments, row forms, decision rows,
                                   eager-state bitmaps, mode parameters */
    VEC(const char *) params;   /* parameter id → name */
} Lowering;


/* The index the object was lowered to; -1: not lowered yet. */
static int32_t memo_find(const MemoList *memo, const void *key) {
    for (size_t index = 0; index < memo->n; index++) {
        if (memo->v[index].key == key) {
            return memo->v[index].index;
        }
    }

    return -1;
}


/* Remembers that the object was lowered to `index`: index. */
static int32_t memo_remember(MemoList *memo, const void *key, int32_t index) {
    Memo remembered = { key, index };

    VPUSH(*memo, remembered);
    return index;
}


/* ============================================================
 * DFAS
 * ============================================================ */

/* FNV-1a, 64 bits: its starting value, and one value mixed in. */
static const uint64_t FNV_OFFSET_BASIS = 1469598103934665603ull;


static uint64_t fnv_mix(uint64_t hash, uint64_t value) {
    return (hash ^ value) * 1099511628211ull;
}


/* The state after `byte` from `state` (Dfa.next: nstates × 256). */
static uint32_t dfa_next(const Dfa *dfa, uint32_t state, unsigned byte) {
    return dfa->next[(size_t)state * 256 + byte];
}


/* A byte's column, the state after it from every state, hashed. */
static uint64_t column_hash(const Dfa *dfa, unsigned byte) {
    uint64_t hash = FNV_OFFSET_BASIS;

    for (uint32_t state = 0; state < dfa->nstates; state++) {
        hash = fnv_mix(hash, dfa_next(dfa, state, byte));
    }

    return hash;
}


/* Whether two bytes move every state to the same state. */
static bool same_column(const Dfa *dfa, unsigned left, unsigned right) {
    uint32_t state = 0;

    while (state < dfa->nstates && dfa_next(dfa, state, left) == dfa_next(dfa, state, right)) {
        state++;
    }

    return state == dfa->nstates;
}


/*
 * The byte classes: bytes with the same column share one, numbered in the order of their
 * first byte. class_of[byte] gets the byte's class, representative[class] the class's first
 * byte; the number of classes.
 */
static uint32_t byte_classes(const Dfa *dfa, uint8_t *class_of, unsigned representative[256]) {
    uint64_t hash_of[256];
    uint32_t class_count = 0;

    for (unsigned byte = 0; byte < 256; byte++) {
        uint64_t hash = column_hash(dfa, byte);

        hash_of[byte] = hash;

        uint32_t found = 0;

        for (; found < class_count; found++) {
            unsigned first = representative[found];

            if (hash_of[first] == hash && same_column(dfa, first, byte)) {
                break;
            }
        }

        if (found == class_count) {
            representative[class_count++] = byte;
        }

        class_of[byte] = (uint8_t)found;
    }

    return class_count;
}


/*
 * Each state's row over the classes; states with the same row share it. next gets the rows
 * kept, back to back; rows[state] where the state's row begins in next; the number of rows
 * kept. A state's row is written after the last row kept: kept when new, else overwritten by
 * the next state's.
 */
static uint32_t shared_rows(const Dfa *dfa, const unsigned *representative, uint32_t class_count,
                            uint16_t *next, uint32_t *rows) {
    uint64_t *row_hash = xcalloc(dfa->nstates, sizeof *row_hash);
    uint32_t row_count = 0;

    for (uint32_t state = 0; state < dfa->nstates; state++) {
        uint16_t *row = &next[(size_t)row_count * class_count];
        uint64_t hash = FNV_OFFSET_BASIS;

        for (uint32_t byte_class = 0; byte_class < class_count; byte_class++) {
            row[byte_class] = (uint16_t)dfa_next(dfa, state, representative[byte_class]);
            hash = fnv_mix(hash, row[byte_class]);
        }

        uint32_t same = 0;

        for (; same < row_count; same++) {
            const uint16_t *kept = &next[(size_t)same * class_count];

            if (row_hash[same] == hash && memcmp(kept, row, class_count * sizeof *row) == 0) {
                break;
            }
        }

        if (same == row_count) {
            row_hash[row_count++] = hash;
        }

        rows[state] = same * class_count;
    }

    free(row_hash);
    return row_count;
}


/* The DFA's index in the tables; added, compressed, when new. Exits on a DFA whose states the
   tables' 16-bit rows cannot number. */
static int32_t add_dfa(Lowering *lowering, const Dfa *dfa) {
    int32_t known = memo_find(&lowering->dfa_memo, dfa);

    if (known >= 0) {
        return known;
    }

    if (dfa->nstates > 65535) {
        die("a DFA of %u states: more than the tables' 16 bits", dfa->nstates);
    }

    uint8_t *class_of = xcalloc(256, 1);
    unsigned representative[256];
    uint32_t class_count = byte_classes(dfa, class_of, representative);

    uint16_t *next = xcalloc((size_t)dfa->nstates * class_count, sizeof *next);
    uint32_t *rows = xcalloc(dfa->nstates, sizeof *rows);
    uint32_t row_count = shared_rows(dfa, representative, class_count, next, rows);

    MsfLexerDfa lowered = { .cls = class_of, .next = next, .rows = rows, .nrows = row_count,
                            .acc_off = dfa->acc_off, .acc = dfa->acc, .nstates = dfa->nstates,
                            .ncls = class_count, .start = dfa->start };

    VPUSH(lowering->dfas, lowered);
    return memo_remember(&lowering->dfa_memo, dfa, (int32_t)lowering->dfas.n - 1);
}


/* ============================================================
 * PATTERNS
 * ============================================================ */

/* A mode parameter's id: its index in the tables' params, added when new. */
static int32_t parameter_id(Lowering *lowering, const char *name) {
    for (size_t index = 0; index < lowering->params.n; index++) {
        if (strcmp(lowering->params.v[index], name) == 0) {
            return (int32_t)index;
        }
    }

    VPUSH(lowering->params, name);
    return (int32_t)lowering->params.n - 1;
}


static int32_t add_pattern(Lowering *lowering, const Pattern *written);


/* The pattern's kids added, then their slice of pat_kids: where it begins. */
static uint32_t add_pattern_kids(Lowering *lowering, const Pattern *pattern, uint32_t count) {
    int32_t *kids = xcalloc(count, sizeof *kids);

    for (uint32_t index = 0; index < count; index++) {
        kids[index] = add_pattern(lowering, pattern->kids[index]);
    }

    uint32_t first = (uint32_t)lowering->pat_kids.n;

    for (uint32_t index = 0; index < count; index++) {
        VPUSH(lowering->pat_kids, (uint32_t)kids[index]);
    }

    free(kids);
    return first;
}


/* What the pattern's kind adds: a literal's bytes, a class's ranges (lo, hi pairs), the id of
   the mode parameter a counted repeat counts by (count_kind 0). */
static void add_pattern_payload(Lowering *lowering, const Pattern *pattern, MsfLexerPat *lowered) {
    if (pattern->kind == P_LIT) {
        lowered->bytes = (uint32_t)lowering->pat_bytes.n;
        lowered->nbytes = pattern->nbytes;

        for (uint32_t index = 0; index < pattern->nbytes; index++) {
            VPUSH(lowering->pat_bytes, pattern->bytes[index]);
        }
    } else if (pattern->kind == P_CLASS) {
        lowered->ranges = (uint32_t)lowering->pat_ranges.n / 2;
        lowered->nranges = (uint32_t)pattern->set->n;

        for (size_t index = 0; index < pattern->set->n; index++) {
            VPUSH(lowering->pat_ranges, pattern->set->ranges[index].lo);
            VPUSH(lowering->pat_ranges, pattern->set->ranges[index].hi);
        }
    } else if (pattern->kind == P_WITHOUT) {
        Dfa *excluded = xcalloc(1, sizeof *excluded);
        dfa_build_containing(excluded, pattern->kids[1]);
        lowered->slot = add_dfa(lowering, excluded);
    } else if (pattern->kind == P_PARAMREP && pattern->count_kind == 0) {
        lowered->slot = parameter_id(lowering, pattern->name);
    }
}


/* Single-unit repeats have only one way to match each unit. */
static int16_t unit_width(const Pattern *pattern) {
    if (pattern->kind == P_LIT && pattern->nbytes <= UINT8_MAX) {
        return (int16_t)pattern->nbytes;
    }
    if (pattern->kind == P_BYTES) {
        return 1;
    }
    if (pattern->kind == P_CLASS) {
        size_t count = pattern->set->n;
        return count == 0 || pattern->set->ranges[count - 1].hi < 0x80 ? 1 : -1;
    }
    return 0;
}


/* All static repeats use the same instruction in the matcher. */
static void lower_repeat(MsfLexerPat *pattern) {
    switch ((PKind)pattern->kind) {
        case P_STAR:
            pattern->min = 0;
            pattern->max = -1;
            break;
        case P_PLUS:
            pattern->min = 1;
            pattern->max = -1;
            break;
        case P_OPT:
            pattern->min = 0;
            pattern->max = 1;
            break;
        default:
            return;
    }
    pattern->kind = P_REP;
}


/* The pattern's index in the tables (a reference's: the named pattern's); added, after its
   kids, when new. */
static int32_t add_pattern(Lowering *lowering, const Pattern *written) {
    const Pattern *pattern = written;

    while (pattern->kind == P_REF) {
        pattern = pattern->target;
    }

    int32_t known = memo_find(&lowering->pat_memo, pattern);

    if (known >= 0) {
        return known;
    }

    uint32_t count = pattern->kind == P_WITHOUT ? 1 : pattern->nkids;
    uint32_t kids = add_pattern_kids(lowering, pattern, count);

    MsfLexerPat lowered = { .kind = (uint8_t)pattern->kind,
                            .count_kind = (uint8_t)pattern->count_kind, .blo = pattern->blo,
                            .bhi = pattern->bhi, .min = pattern->min, .max = pattern->max,
                            .slot = pattern->slot, .kids = kids, .nkids = count };

    add_pattern_payload(lowering, pattern, &lowered);
    lowered.unit_width = unit_width(pattern);
    lower_repeat(&lowered);

    VPUSH(lowering->pats, lowered);
    return memo_remember(&lowering->pat_memo, pattern, (int32_t)lowering->pats.n - 1);
}


/* ============================================================
 * EXPRESSIONS
 * ============================================================ */

/* `prev is`: its token descriptions, a slice of tokmatches. */
static void add_token_matches(Lowering *lowering, const Guard *guard, MsfLexerExpr *lowered) {
    lowered->prev = (uint32_t)lowering->tokmatches.n;
    lowered->nprev = (uint32_t)guard->prev.n;

    for (size_t index = 0; index < guard->prev.n; index++) {
        const TokenMatch *match = &guard->prev.v[index];
        MsfLexerTokMatch token = { match->nothing, (int16_t)match->kind, (int16_t)match->form,
                                   match->flags, (int16_t)match->aux_table, match->aux };

        VPUSH(lowering->tokmatches, token);
    }
}


/* The guard's index in the tables' expressions; added, after its operands, automata and
   pattern, when new. NULL: -1. */
static int32_t add_expression(Lowering *lowering, const Guard *guard) {
    if (guard == NULL) {
        return -1;
    }

    int32_t known = memo_find(&lowering->expr_memo, guard);

    if (known >= 0) {
        return known;
    }

    MsfLexerExpr lowered = { .kind = (uint8_t)guard->kind, .name_kind = (uint8_t)guard->name_kind,
                             .at_edge = guard->at_edge, .has_free = guard->has_free,
                             .has_anchored = guard->has_anchored, .dynamic = guard->dynamic,
                             .ref = guard->ref, .val = guard->value, .a = -1, .b = -1,
                             .free_dfa = -1, .anchored_dfa = -1, .pat = -1 };

    lowered.a = add_expression(lowering, guard->a);
    lowered.b = add_expression(lowering, guard->b);

    if (guard->kind == G_NAME) {
        switch (guard->name_kind) {
            case NK_PARAM:
                lowered.kind = G_PARAM;
                lowered.ref = parameter_id(lowering, guard->name);
                break;
            case NK_MARK:
                lowered.kind = G_MARK;
                break;
            case NK_PRED:
                lowered.kind = G_PRED;
                lowered.ref = add_expression(lowering, lowering->spec->predicates.v[guard->ref].guard);
                break;
        }
    }

    if ((guard->kind == G_EQ || guard->kind == G_NE) && guard->a->type == TY_INT) {
        lowered.kind = guard->kind == G_EQ ? G_EQ_NUMBER : G_NE_NUMBER;
    }

    if (guard->has_free || guard->kind == G_CAP_IS) {
        lowered.free_dfa = add_dfa(lowering, &guard->free);
    }

    if (guard->has_anchored) {
        lowered.anchored_dfa = add_dfa(lowering, &guard->anchored);
    }

    if (guard->dynamic) {
        lowered.pat = add_pattern(lowering, guard->pattern);
    }

    if (guard->kind == G_PREV) {
        add_token_matches(lowering, guard, &lowered);
    }

    VPUSH(lowering->exprs, lowered);
    return memo_remember(&lowering->expr_memo, guard, (int32_t)lowering->exprs.n - 1);
}


/* ============================================================
 * RULES
 * ============================================================ */

/* A position an action names; `first(P)`: P's DFA added. */
static MsfLexerPos add_position(Lowering *lowering, const Position *position) {
    MsfLexerPos lowered = { (uint8_t)position->base, position->off, position->ref, -1 };

    if (position->base == POS_FIRST) {
        lowered.dfa = add_dfa(lowering, &position->dfa);
    }

    return lowered;
}


/* A push's arguments: their expressions added, then their slice of ints: where it begins. */
static uint32_t add_action_args(Lowering *lowering, const Action *action) {
    int32_t *args = xcalloc(action->args.n, sizeof *args);

    for (size_t index = 0; index < action->args.n; index++) {
        args[index] = add_expression(lowering, action->args.v[index]);
    }

    uint32_t first = (uint32_t)lowering->ints.n;

    for (size_t index = 0; index < action->args.n; index++) {
        VPUSH(lowering->ints, args[index]);
    }

    free(args);
    return first;
}


/* `emit … form=TABLE`: the form of each of the table's rows, a slice of ints: where it begins. */
static uint32_t add_row_forms(Lowering *lowering, const Action *action) {
    const DecisionTable *table = &lowering->spec->decision_tables.v[action->form_table];
    uint32_t first = (uint32_t)lowering->ints.n;

    for (size_t row = 0; row < table->rows.n; row++) {
        VPUSH(lowering->ints, action->row_form[row]);
    }

    return first;
}


/* One action, after what it refers to: its value and condition, its positions, its
   arguments, its row forms. */
static MsfLexerAct add_action(Lowering *lowering, const Action *action) {
    const TokenSpec *token = &action->token;

    /* In this order: the value's expressions are numbered before the condition's. */
    int32_t value = add_expression(lowering, action->value);
    int32_t cond = add_expression(lowering, action->cond);

    MsfLexerAct lowered = { .kind = (uint8_t)action->kind, .merge = action->merge,
                            .empty = action->empty, .region = action->region,
                            .has_open = action->has_open, .has_as = action->has_as,
                            .unterminated = action->unterminated,
                            .arg_kind = (uint8_t)action->arg_kind,
                            .tok_kind = (int16_t)token->kind, .tok_form = (int16_t)token->form,
                            .tok_flags = token->flags,
                            .unterminated_flag = action->unterminated_flag,
                            .aux_kind = (int8_t)token->aux_kind,
                            .aux_table = (int16_t)token->aux_table, .aux = token->aux,
                            .value = value, .cond = cond, .mode = (int16_t)action->mode,
                            .diag = (int16_t)action->diag, .mark = (int16_t)action->mark,
                            .form_table = (int16_t)action->form_table,
                            .margin = (int16_t)action->margin };

    lowered.open = add_position(lowering, &action->open);
    lowered.at = add_position(lowering, &action->at);
    lowered.arg_pos = add_position(lowering, &action->arg_pos);

    lowered.args = add_action_args(lowering, action);
    lowered.nargs = (uint32_t)action->args.n;

    if (action->form_table >= 0) {
        lowered.row_forms = add_row_forms(lowering, action);
    }

    return lowered;
}


/* The rule's `when` / `unless`: their expressions added, then their slice of guards. */
static void add_rule_guards(Lowering *lowering, const Rule *rule, MsfLexerRule *lowered) {
    VEC(MsfLexerGuardRef) guards = { 0 };

    for (size_t index = 0; index < rule->guards.n; index++) {
        const RuleGuard *written = &rule->guards.v[index];
        MsfLexerGuardRef guard = { add_expression(lowering, written->guard), written->negate };

        VPUSH(guards, guard);
    }

    lowered->guards = (uint32_t)lowering->guards.n;
    lowered->nguards = (uint32_t)guards.n;

    for (size_t index = 0; index < guards.n; index++) {
        VPUSH(lowering->guards, guards.v[index]);
    }

    free(guards.v);
}


/* A literal rule that emits its whole match already has a known lookup spelling. */
static void lower_literal_lookup(
    const Spec *spec, const Rule *rule, const Action *action, MsfLexerAct *lowered
) {
    if (action->kind != A_EMIT || action->empty || action->token.aux_kind != AUX_LOOKUP) {
        return;
    }

    const Pattern *pattern = rule->pattern;
    while (pattern != NULL && pattern->kind == P_REF) {
        pattern = pattern->target;
    }
    if (pattern == NULL || pattern->kind != P_LIT) {
        return;
    }

    const Table *table = &spec->tables.v[action->token.aux_table];
    lowered->aux_kind = AUX_FIXED;
    lowered->aux = -1;
    for (size_t index = 0; index < table->entries.n; index++) {
        const char *spelling = table->entries.v[index].spelling;
        if (strlen(spelling) == pattern->nbytes &&
            memcmp(spelling, pattern->bytes, pattern->nbytes) == 0) {
            lowered->aux = (int32_t)index;
            break;
        }
    }
}


/* The rule's actions, each after what it refers to, then their slice of acts. */
static void add_rule_actions(Lowering *lowering, const Rule *rule, MsfLexerRule *lowered) {
    VEC(MsfLexerAct) actions = { 0 };

    for (size_t index = 0; index < rule->actions.n; index++) {
        const Action *action = &rule->actions.v[index];
        if (action->kind == A_RESCAN || (action->kind == A_CONTINUE && action->cond == NULL)) {
            continue;
        }
        MsfLexerAct lowered_action = add_action(lowering, action);
        lower_literal_lookup(lowering->spec, rule, action, &lowered_action);
        VPUSH(actions, lowered_action);
    }

    lowered->acts = (uint32_t)lowering->acts.n;
    lowered->nacts = (uint32_t)actions.n;

    for (size_t index = 0; index < actions.n; index++) {
        VPUSH(lowering->acts, actions.v[index]);
    }

    free(actions.v);
}


/* Only a non-negated "hinted" guard, alone or in a conjunction, can take a mark. */
static bool guard_asks_hint(const Guard *guard) {
    return guard->kind == G_HINTED ||
           (guard->kind == G_AND && (guard_asks_hint(guard->a) || guard_asks_hint(guard->b)));
}

static bool rule_asks_hint(const Rule *rule) {
    for (size_t index = 0; index < rule->guards.n; index++) {
        if (!rule->guards.v[index].negate && guard_asks_hint(rule->guards.v[index].guard)) {
            return true;
        }
    }
    return false;
}


/* The rule's index in the tables; added, after its pattern, `cut_at` DFA, guards and actions,
   when new. */
static int32_t add_rule(Lowering *lowering, const Rule *rule) {
    int32_t known = memo_find(&lowering->rule_memo, rule);

    if (known >= 0) {
        return known;
    }

    int32_t pattern_index = rule->needs_match ? add_pattern(lowering, rule->pattern) : -1;
    int32_t cut_dfa_index = rule->cut ? add_dfa(lowering, &rule->cut_dfa) : -1;

    MsfLexerRule lowered = { .is_eof = rule->is_eof, .eager = rule->eager,
                             .fallback = rule->fallback, .rescan = rule->rescan,
                             .needs_match = rule->needs_match, .asks_hint = rule_asks_hint(rule),
                             .ncaps = (uint8_t)rule->captures.n, .pat = pattern_index,
                             .cut_dfa = cut_dfa_index, .line = rule->line,
                             .capture_base = rule->capture_base,
                             .capture_begin = rule->capture_begin, .capture_end = rule->capture_end };

    add_rule_guards(lowering, rule, &lowered);
    add_rule_actions(lowering, rule, &lowered);

    VPUSH(lowering->rules, lowered);
    return memo_remember(&lowering->rule_memo, rule, (int32_t)lowering->rules.n - 1);
}


/* ============================================================
 * THE VOCABULARY
 * ============================================================ */

/* The token kinds, and which of them are trivia. */
static void lower_kinds(const Spec *spec, MsfLexerTables *tables) {
    MsfLexerKind *kinds = xcalloc(spec->kinds.n, sizeof *kinds);
    uint8_t *trivia = xcalloc(spec->kinds.n, 1);

    for (size_t index = 0; index < spec->kinds.n; index++) {
        const TokenKind *kind = &spec->kinds.v[index];

        kinds[index] = (MsfLexerKind) { kind->name, (const char *const *)kind->forms.v,
                                        (const char *const *)kind->flags.v,
                                        (uint16_t)kind->forms.n, (uint16_t)kind->flags.n,
                                        kind->value_name };
        trivia[index] = spec->is_trivia[index];
    }

    tables->kinds = kinds;
    tables->nkinds = (uint32_t)spec->kinds.n;
    tables->trivia = trivia;
}


/* The newline test for each token kind: never, always, or a search automaton. */
static void lower_leading(Lowering *lowering, MsfLexerTables *tables) {
    const Spec *spec = lowering->spec;
    int32_t *leading = xcalloc(spec->kinds.n, sizeof *leading);

    for (size_t kind = 0; kind < spec->kinds.n; kind++) {
        leading[kind] = -2;
    }

    for (size_t index = 0; index < spec->leading.n; index++) {
        const LeadRule *lead = &spec->leading.v[index];
        leading[lead->kind] = lead->containing != NULL ? add_dfa(lowering, &lead->dfa) : -1;
    }

    tables->leading_dfas = leading;
}



/* Keyword id → name and mark slot → name: the spec's own arrays. */
static void lower_names(const Spec *spec, MsfLexerTables *tables) {
    tables->keywords = (const char *const *)spec->keyword_ids.v;
    tables->nkeywords = (uint32_t)spec->keyword_ids.n;
    tables->marks = (const char *const *)spec->marks.v;
    tables->nmarks = (uint32_t)spec->marks.n;
}


/* The tables of entries (`keywords`, `operators`, …): each a slice of one array of entries. */
static void lower_entry_tables(const Spec *spec, MsfLexerTables *tables) {
    MsfLexerTable *lowered = xcalloc(spec->tables.n, sizeof *lowered);
    VEC(MsfLexerEntry) entries = { 0 };

    for (size_t index = 0; index < spec->tables.n; index++) {
        const Table *table = &spec->tables.v[index];

        lowered[index] = (MsfLexerTable) { table->name, (uint32_t)entries.n,
                                           (uint32_t)table->entries.n };

        for (size_t number = 0; number < table->entries.n; number++) {
            const TableEntry *written = &table->entries.v[number];
            MsfLexerEntry entry = { written->key, written->spelling,
                                    (uint32_t)strlen(written->spelling) };

            VPUSH(entries, entry);
        }
    }

    tables->tables = lowered;
    tables->ntables = (uint32_t)spec->tables.n;
    tables->entries = entries.v;
    tables->nentries = (uint32_t)entries.n;
}


/* `diag NAME error|warning "message"` */
static void lower_diagnostics(const Spec *spec, MsfLexerTables *tables) {
    MsfLexerDiagDef *diags = xcalloc(spec->diags.n, sizeof *diags);

    for (size_t index = 0; index < spec->diags.n; index++) {
        const DiagDef *diag = &spec->diags.v[index];

        diags[index] = (MsfLexerDiagDef) { .name = diag->name, .msg = diag->message,
                                          .warning = diag->warning, .arg_at = diag->arg_at };
    }

    tables->diags = diags;
    tables->ndiags = (uint32_t)spec->diags.n;
}


/* ============================================================
 * PREDICATES AND DECISION TABLES
 * ============================================================ */

/* Each predicate's expression. */
static void lower_predicates(Lowering *lowering, MsfLexerTables *tables) {
    const Spec *spec = lowering->spec;
    int32_t *predicates = xcalloc(spec->predicates.n, sizeof *predicates);

    for (size_t index = 0; index < spec->predicates.n; index++) {
        predicates[index] = add_expression(lowering, spec->predicates.v[index].guard);
    }

    tables->preds = predicates;
    tables->npreds = (uint32_t)spec->predicates.n;
}


/* A decision table: its rows' expressions added (-1 for `else`), then their slice of ints. */
static MsfLexerDecision add_decision(Lowering *lowering, const DecisionTable *table) {
    int32_t *rows = xcalloc(table->rows.n, sizeof *rows);

    for (size_t row = 0; row < table->rows.n; row++) {
        rows[row] = add_expression(lowering, table->rows.v[row].guard);
    }

    MsfLexerDecision decision = { (uint32_t)lowering->ints.n, (uint32_t)table->rows.n };

    for (size_t row = 0; row < table->rows.n; row++) {
        VPUSH(lowering->ints, rows[row]);
    }

    free(rows);
    return decision;
}


/* Every decision table (`table NAME`): its rows, a slice of ints. */
static void lower_decisions(Lowering *lowering, MsfLexerTables *tables) {
    const Spec *spec = lowering->spec;
    MsfLexerDecision *decisions = xcalloc(spec->decision_tables.n, sizeof *decisions);

    for (size_t index = 0; index < spec->decision_tables.n; index++) {
        decisions[index] = add_decision(lowering, &spec->decision_tables.v[index]);
    }

    tables->decisions = decisions;
    tables->ndecisions = (uint32_t)spec->decision_tables.n;
}


/* ============================================================
 * MODES
 * ============================================================ */

/* The ids of a mode's rules, in the order of the shared DFA's rule numbers. */
typedef VEC(uint32_t) RuleIds;


/* Whether the rule is one of the mode's own (a shared DFA has other modes' rules too). */
static bool mode_has_rule(const Mode *mode, const Rule *rule) {
    for (size_t index = 0; index < mode->rules.n; index++) {
        if (mode->rules.v[index] == rule) {
            return true;
        }
    }

    return false;
}


/* The shared DFA's rule numbers as rule ids (this mode's rules added, MSF_LEXER_NO_RULE for
   the others'), then the mode's eof rules' ids. */
static void add_mode_rule_ids(Lowering *lowering, const Mode *mode, const DfaGroup *group,
                              RuleIds *rule_ids) {
    for (size_t number = 0; number < group->rules.n; number++) {
        const Rule *rule = group->rules.v[number];
        uint32_t id = mode_has_rule(mode, rule) ? (uint32_t)add_rule(lowering, rule)
                                                : MSF_LEXER_NO_RULE;

        VPUSH(*rule_ids, id);
    }

    for (size_t index = 0; index < mode->eof_rules.n; index++) {
        VPUSH(*rule_ids, (uint32_t)add_rule(lowering, mode->eof_rules.v[index]));
    }
}


/*
 * A bitmap over a DFA's states appended to ints (bit state % 32 of word state / 32): where it
 * begins. Used for a mode's eager, accepting and live state sets on a shared DFA.
 */
static int32_t add_state_bitmap(Lowering *lowering, uint32_t nstates, const bool *states) {
    int32_t first = (int32_t)lowering->ints.n;
    uint32_t words = (nstates + 31) / 32;

    for (uint32_t word = 0; word < words; word++) {
        VPUSH(lowering->ints, 0);
    }

    for (uint32_t state = 0; state < nstates; state++) {
        if (states[state]) {
            lowering->ints.v[first + state / 32] |= (int32_t)(1u << (state % 32));
        }
    }

    return first;
}


/*
 * A mode's state bitmaps on its (possibly shared) DFA: `accepting_states` (states where at
 * least one rule of this mode accepts), `live_states` (states that can reach one of them), and
 * `eager_states` when the mode has eager rules.
 */
static void add_mode_state_bitmaps(Lowering *lowering, const Mode *mode, const DfaGroup *group,
                                   const uint32_t *rule_ids, MsfLexerMode *lowered) {
    const Dfa *dfa = &group->dfa;
    bool *own_accepting = xcalloc(dfa->nstates, sizeof *own_accepting);
    bool *own_eager = mode->has_eager ? xcalloc(dfa->nstates, sizeof *own_eager) : NULL;
    bool *live = xcalloc(dfa->nstates, sizeof *live);

    for (uint32_t state = 0; state < dfa->nstates; state++) {
        for (uint32_t accept = dfa->acc_off[state]; accept < dfa->acc_off[state + 1]; accept++) {
            uint16_t number = dfa->acc[accept];

            if (rule_ids[number] == MSF_LEXER_NO_RULE) {
                continue;
            }

            own_accepting[state] = true;

            if (own_eager != NULL && group->rules.v[number]->eager) {
                own_eager[state] = true;
            }
        }
    }

    dfa_live_states(dfa, own_accepting, live);

    if (own_eager != NULL) {
        lowered->eager_states = add_state_bitmap(lowering, dfa->nstates, own_eager);
    }

    lowered->accepting_states = add_state_bitmap(lowering, dfa->nstates, own_accepting);
    lowered->live_states = add_state_bitmap(lowering, dfa->nstates, live);

    free(own_accepting);
    free(own_eager);
    free(live);
}


/* The plain run's rule (Mode.plain) as a number of the shared DFA; -1 none. */
static int32_t plain_rule_number(const Mode *mode, const DfaGroup *group) {
    int32_t plain = -1;

    if (mode->plain < 0) {
        return plain;
    }

    for (size_t number = 0; number < group->rules.n; number++) {
        if (group->rules.v[number] == mode->rules.v[mode->plain]) {
            plain = (int32_t)number;
        }
    }

    return plain;
}


/* The bytes that end the plain run, [0] on any input, [1] on well-formed UTF-8: the ASCII
   bits, and whether the bytes 0x80..0xFF stop (all of them or none: compile.c). */
static void lower_stop_bytes(const Mode *mode, MsfLexerMode *lowered) {
    for (int valid = 0; valid < 2; valid++) {
        lowered->stop_ascii[valid][0] = mode->stop_bytes[valid].words[0];
        lowered->stop_ascii[valid][1] = mode->stop_bytes[valid].words[1];
        lowered->stop_high[valid] = mode->stop_bytes[valid].words[2] != 0;
    }
}


/* A mode that runs (not a fragment): the DFA it shares, its slice of mode_rules (the DFA's
   rule numbers, then its eof rules), its eager states, its plain run, its stop bytes. */
static void lower_mode_dfa(Lowering *lowering, const Mode *mode, MsfLexerMode *lowered) {
    const DfaGroup *group = &lowering->spec->groups.v[mode->group];
    RuleIds rule_ids = { 0 };

    lowered->dfa = add_dfa(lowering, &group->dfa);
    add_mode_rule_ids(lowering, mode, group, &rule_ids);

    lowered->rules = (uint32_t)lowering->mode_rules.n;
    lowered->nrules = (uint32_t)group->rules.n;

    add_mode_state_bitmaps(lowering, mode, group, rule_ids.v, lowered);

    lowered->eofs = lowered->rules + lowered->nrules;
    lowered->neof = (uint32_t)mode->eof_rules.n;

    for (size_t index = 0; index < rule_ids.n; index++) {
        VPUSH(lowering->mode_rules, rule_ids.v[index]);
    }

    free(rule_ids.v);

    int32_t plain = plain_rule_number(mode, group);
    lowered->plain = plain >= 0 ? (int32_t)lowering->mode_rules.v[lowered->rules + (uint32_t)plain] : -1;
    lower_stop_bytes(mode, lowered);
}


/* The longest acceptance is sufficient when a rule can neither reject it nor win early. */
static bool mode_accepts_longest(const Mode *mode) {
    for (size_t index = 0; index < mode->rules.n; index++) {
        const Rule *rule = mode->rules.v[index];
        if (rule->eager || rule->guards.n || rule->needs_match || rule->cut) {
            return false;
        }
    }
    return true;
}


/* A mode, or a fragment (no DFA, no rules of its own); then its parameters' ids, a slice of
   ints. */
static MsfLexerMode lower_mode(Lowering *lowering, const Mode *mode) {
    MsfLexerMode lowered = { .name = mode->name, .fragment = mode->fragment,
                             .holds = mode->holds, .dfa = -1, .eager_states = -1,
                             .accepting_states = -1, .live_states = -1, .plain = -1 };

    if (!mode->fragment) {
        lowered.longest_only = mode_accepts_longest(mode);
        lower_mode_dfa(lowering, mode, &lowered);
    }

    lowered.params = (uint32_t)lowering->ints.n;
    lowered.nparams = (uint32_t)mode->params.n;

    for (size_t index = 0; index < mode->params.n; index++) {
        int32_t id = parameter_id(lowering, mode->params.v[index]);

        VPUSH(lowering->ints, id);
    }

    return lowered;
}


/* Every mode, and the one the lexer starts in: `code` (compile.c requires it). */
static void lower_modes(Lowering *lowering, MsfLexerTables *tables) {
    const Spec *spec = lowering->spec;
    MsfLexerMode *modes = xcalloc(spec->modes.n, sizeof *modes);

    for (size_t index = 0; index < spec->modes.n; index++) {
        modes[index] = lower_mode(lowering, &spec->modes.v[index]);
    }

    tables->modes = modes;
    tables->nmodes = (uint32_t)spec->modes.n;
    tables->start_mode = (uint32_t)spec_find_mode(spec, "code");
}


/* ============================================================
 * MARGINS AND LINES
 * ============================================================ */

/* `margin NAME = P`: P's DFA, the `after` DFA (-1 none), the closer's diagnostic, and its
   rows, a slice of one array of rows. */
static void lower_margins(Lowering *lowering, MsfLexerTables *tables) {
    const Spec *spec = lowering->spec;
    MsfLexerMargin *margins = xcalloc(spec->margins.n, sizeof *margins);
    VEC(MsfLexerMarginRow) rows = { 0 };

    for (size_t index = 0; index < spec->margins.n; index++) {
        const MarginDef *margin = &spec->margins.v[index];

        /* In this order: the pattern's DFA is numbered before the `after` one. */
        int32_t dfa = add_dfa(lowering, &margin->dfa);
        int32_t rev_dfa = add_dfa(lowering, &margin->rev_dfa);
        int32_t after_dfa = margin->after ? add_dfa(lowering, &margin->after_dfa) : -1;

        margins[index] = (MsfLexerMargin) { dfa, rev_dfa, after_dfa, (int16_t)margin->closer,
                                            (uint32_t)rows.n, (uint32_t)margin->rows.n };

        for (size_t number = 0; number < margin->rows.n; number++) {
            const MarginRow *written = &margin->rows.v[number];
            MsfLexerMarginRow row = { add_dfa(lowering, &written->dfa), (int16_t)written->diag,
                                      (int16_t)written->diag_lines };

            VPUSH(rows, row);
        }
    }

    tables->margins = margins;
    tables->nmargins = (uint32_t)spec->margins.n;
    tables->margin_rows = rows.v;
    tables->nmargin_rows = (uint32_t)rows.n;
}


/* What a line break is: its DFA, and the bytes it can begin with (the ASCII bits; whether
   any of 0x80..0xFF can). */
static void lower_lines(Lowering *lowering, MsfLexerTables *tables) {
    const Spec *spec = lowering->spec;

    tables->lines_dfa = add_dfa(lowering, &spec->lines_dfa);
    tables->lines_first[0] = spec->lines_first.words[0];
    tables->lines_first[1] = spec->lines_first.words[1];
    tables->lines_first_high = spec->lines_first.words[2] || spec->lines_first.words[3];
}


/* ============================================================
 * THE TABLES
 * ============================================================ */

/* The arrays built along the way, and their lengths. */
static void hand_over(const Lowering *lowering, MsfLexerTables *tables) {
    tables->dfas = lowering->dfas.v;
    tables->ndfas = (uint32_t)lowering->dfas.n;

    tables->pats = lowering->pats.v;
    tables->npats = (uint32_t)lowering->pats.n;
    tables->pat_kids = lowering->pat_kids.v;
    tables->npat_kids = (uint32_t)lowering->pat_kids.n;
    tables->pat_bytes = lowering->pat_bytes.v;
    tables->npat_bytes = (uint32_t)lowering->pat_bytes.n;
    tables->pat_ranges = lowering->pat_ranges.v;
    tables->npat_ranges = (uint32_t)lowering->pat_ranges.n;

    tables->exprs = lowering->exprs.v;
    tables->nexprs = (uint32_t)lowering->exprs.n;
    tables->tokmatches = lowering->tokmatches.v;
    tables->ntokmatches = (uint32_t)lowering->tokmatches.n;

    tables->guards = lowering->guards.v;
    tables->nguards = (uint32_t)lowering->guards.n;
    tables->acts = lowering->acts.v;
    tables->nacts = (uint32_t)lowering->acts.n;
    tables->rules = lowering->rules.v;
    tables->nrules = (uint32_t)lowering->rules.n;

    tables->mode_rules = lowering->mode_rules.v;
    tables->nmode_rules = (uint32_t)lowering->mode_rules.n;
    tables->ints = lowering->ints.v;
    tables->nints = (uint32_t)lowering->ints.n;
    tables->params = (const char *const *)lowering->params.v;
    tables->nparams = (uint32_t)lowering->params.n;
}


const MsfLexerTables *lxc_lower(const Spec *spec) {
    Lowering lowering = { .spec = spec };
    MsfLexerTables *tables = xcalloc(1, sizeof *tables);

    tables->name = spec->file;

    /* In this order: the DFAs, patterns, expressions and rules are numbered as first met. */
    lower_kinds(spec, tables);
    lower_leading(&lowering, tables);
    lower_names(spec, tables);
    lower_entry_tables(spec, tables);
    lower_diagnostics(spec, tables);
    lower_predicates(&lowering, tables);
    lower_decisions(&lowering, tables);
    lower_modes(&lowering, tables);
    lower_margins(&lowering, tables);
    lower_lines(&lowering, tables);

    hand_over(&lowering, tables);
    return tables;
}
