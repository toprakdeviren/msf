/*
 * select.c
 *
 * Decides which rule wins at a position.
 *
 * The mode's DFA gives every length at which some rule accepts at the position. Each such length
 * is a candidate. Among the rules that apply there (guard.c):
 *
 *   1. An eager rule wins outright, whatever the length of the others. Of several, the longest.
 *   2. Otherwise the longest match wins.
 *   3. At the same length, a fallback rule loses to every other rule.
 *   4. Then the rule written first wins (the DFA's rule numbers ascend in the order written).
 *
 * The caller may mark positions (msf_lexer_run_hinted). A mark inside the winner's match cuts
 * it there when a rule that asks for the mark wins at the mark.
 *
 * This file owns run->candidates and run->cuts. It does NOT run any action: what the winning
 * rule does belongs to action.c.
 */

#include "internal.h"


/* ============================================================
 * CANDIDATES
 * ============================================================ */

/*
 * The rule of a DFA rule number in this mode, or NULL when the mode does not have it: a DFA
 * shared by several modes accepts rules of the other modes too.
 */
static const MsfLexerRule *mode_rule(const Run *run, const MsfLexerMode *mode, uint16_t number) {
    uint32_t rule_id = run->tables->mode_rules[mode->rules + number];

    if (rule_id == MSF_LEXER_NO_RULE) {
        return NULL;
    }

    return &run->tables->rules[rule_id];
}


/* A bitmap over a mode's DFA states stored in tables->ints at `offset`. */
static const uint32_t *mode_state_bitmap(const Run *run, int32_t offset) {
    return (const uint32_t *)&run->tables->ints[offset];
}


/*
 * Whether one of the mode's eager rules accepts in the DFA state: a bitmap in the tables' ints.
 * The caller checks that the mode has one (eager_states >= 0).
 */
static bool eager_rule_accepts(const Run *run, const MsfLexerMode *mode, uint32_t state) {
    return bit_is_set(mode_state_bitmap(run, mode->eager_states), state);
}


/*
 * Collects the accepting lengths in ascending order, or just the longest when no rule
 * can prefer a shorter candidate. Reads no byte at or past `limit`.
 *
 * A DFA shared by several modes may stay alive for another mode's longer rule after none of
 * this mode's rules can still match: live_states stops the scan as soon as no state accepting
 * one of this mode's rules is reachable (bit 0 is always clear, so dead state 0 stops too).
 */
static void collect_candidates(
    Run *run,
    const MsfLexerMode *mode,
    const MsfLexerDfa *dfa,
    uint32_t start,
    uint32_t limit
) {
    run->candidate_count = 0;

    const uint32_t *accepting_states = mode_state_bitmap(run, mode->accepting_states);
    const uint32_t *live_states = mode_state_bitmap(run, mode->live_states);
    uint32_t mode_tag = ((uint32_t)(mode - run->tables->modes)) << 1;
    bool has_memo = run->dfa_memo.entries != NULL;
    uint32_t state = dfa->start;
    uint32_t last_accept_position = start;
    uint32_t last_accept_state = state;
    uint32_t stopped_position = start;

    for (uint32_t position = start; position < limit; position++) {
        state = msf_lexer_dfa_step(dfa, state, run->source[position]);

        if (!bit_is_set(live_states, state)) {
            stopped_position = position;
            break;
        }

        if (has_memo
            && dfa_memo_lookup(&run->dfa_memo, mode_tag, state, position + 1) == DFA_MEMO_DEAD) {
            stopped_position = position + 1;
            break;
        }

        if (bit_is_set(accepting_states, state)) {
            last_accept_position = position + 1;
            last_accept_state = state;

            if (!mode->longest_only) {
                Candidate candidate = { .length = position + 1 - start, .state = state };
                PUSH(run, run->candidates, run->candidate_count, run->candidate_cap, candidate);
                if (run->out_of_memory) {
                    return;
                }
            }
        }

        stopped_position = position + 1;
    }

    if (mode->longest_only && last_accept_position > start) {
        Candidate candidate = { .length = last_accept_position - start, .state = last_accept_state };
        PUSH(run, run->candidates, run->candidate_count, run->candidate_cap, candidate);
        if (run->out_of_memory) {
            return;
        }
    }

    if (limit == run->source_length
        && stopped_position - last_accept_position >= DFA_MEMO_THRESHOLD) {
        uint32_t dead_state = last_accept_state;

        for (uint32_t position = last_accept_position;
             position < stopped_position && !run->dfa_memo.insert_disabled; position++) {
            dead_state = msf_lexer_dfa_step(dfa, dead_state, run->source[position]);

            if (!bit_is_set(live_states, dead_state)) {
                break;
            }

            dfa_memo_insert(&run->dfa_memo, mode_tag, dead_state, position + 1, DFA_MEMO_DEAD);
        }
    }
}


/* ============================================================
 * CHOOSING
 * ============================================================ */

/* The rules tried at a candidate, in the order §2 tries them. */
typedef enum {
    EAGER_RULES,
    ORDINARY_RULES,
    FALLBACK_RULES,
} RuleGroup;


static bool rule_in_group(const MsfLexerRule *rule, RuleGroup group) {
    switch (group) {

        case EAGER_RULES:
            return rule->eager;

        case ORDINARY_RULES:
            return !rule->eager && !rule->fallback;

        case FALLBACK_RULES:
            return !rule->eager && rule->fallback;
    }

    return false;
}


/*
 * Finds the first rule accepted in the candidate's DFA state that belongs to the mode, is in
 * the group, and applies.
 */
static Choice first_applying_rule(
    Run *run,
    const MsfLexerMode *mode,
    const MsfLexerDfa *dfa,
    uint32_t start,
    const Candidate *candidate,
    RuleGroup group
) {
    uint32_t end = start + candidate->length;

    uint32_t first = dfa->acc_off[candidate->state];
    uint32_t last = dfa->acc_off[candidate->state + 1];

    for (uint32_t index = first; index < last && !matcher_gave_up(run); index++) {
        const MsfLexerRule *rule = mode_rule(run, mode, dfa->acc[index]);

        bool belongs_to_mode = rule != NULL;

        if (!belongs_to_mode || !rule_in_group(rule, group)) {
            continue;
        }

        if (rule_applies(run, rule, start, end)) {
            return (Choice) {
                .rule = rule,
                .end = end
            };
        }
    }

    return (Choice) {0};
}


/* The rule that wins at `start` among the matches that end by `limit`. */
static Choice choose_within(Run *run, const MsfLexerMode *mode, uint32_t start, uint32_t limit) {
    const MsfLexerDfa *dfa = &run->tables->dfas[mode->dfa];

    collect_candidates(run, mode, dfa, start, limit);

    /* An eager rule that applies wins outright. Of several, the longest. */
    bool mode_has_eager_rules = mode->eager_states >= 0;

    if (mode_has_eager_rules) {
        for (size_t index = run->candidate_count; index > 0 && !matcher_gave_up(run); index--) {
            const Candidate *candidate = &run->candidates[index - 1];

            if (!eager_rule_accepts(run, mode, candidate->state)) {
                continue;
            }

            Choice eager = first_applying_rule(run, mode, dfa, start, candidate, EAGER_RULES);

            if (eager.rule != NULL) {
                return eager;
            }
        }
    }

    /* Otherwise the longest match wins; at its length, a fallback rule after every other. */
    for (size_t index = run->candidate_count; index > 0 && !matcher_gave_up(run); index--) {
        const Candidate *candidate = &run->candidates[index - 1];

        Choice ordinary = first_applying_rule(run, mode, dfa, start, candidate, ORDINARY_RULES);

        if (ordinary.rule != NULL) {
            return ordinary;
        }

        if (matcher_gave_up(run)) {
            break;
        }

        Choice fallback = first_applying_rule(run, mode, dfa, start, candidate, FALLBACK_RULES);

        if (fallback.rule != NULL) {
            return fallback;
        }
    }

    return (Choice) {0};
}


/* ============================================================
 * THE CALLER'S MARKS
 * ============================================================ */

static bool rule_asks_hint(const MsfLexerRule *rule) {
    return rule != NULL && rule->asks_hint;
}


/*
 * The rule that wins at `start`, and where its match ends.
 *
 * The first position the caller marked inside the match cuts the token there, when a rule that
 * asks for the mark wins at it (a bare regex starts there). Otherwise that mark and those after
 * it are let be, and the token is as it would be without them (swiftc: a regex it cannot lex
 * leaves the operator as it was, `!/a"// c`).
 *
 * A token that is itself a mark's (a regex here) is cut by no later mark: reading left to
 * right, it comes first (`/[/]x/`).
 *
 * The mark is always past `start`, so the test at it ends whatever the marks are: with a
 * repeated or unordered list, one too many loses a mark but never loops.
 */
struct HintProbe {
    Choice whole;
    uint32_t start;
};

Choice choose_rule(Run *run, const MsfLexerMode *mode, uint32_t start) {
    uint32_t limit = run->source_length;
    size_t depth = 0;
    Choice choice;

    for (;;) {
        choice = choose_within(run, mode, start, limit);
        choice.cut = limit;
        if (matcher_gave_up(run) || choice.rule == NULL || rule_asks_hint(choice.rule)) {
            break;
        }

        uint32_t mark = positions_next(run->hints, run->hint_count, start, limit);
        if (mark <= start || mark >= choice.end) {
            break;
        }

        PUSH(run, run->hint_probes, depth, run->hint_probe_cap,
             (struct HintProbe){ .whole = choice, .start = start });
        if (run->out_of_memory) {
            break;
        }
        start = mark;
    }

    while (depth > 0 && !matcher_gave_up(run)) {
        const struct HintProbe *probe = &run->hint_probes[--depth];
        if (rule_asks_hint(choice.rule)) {
            choice = choose_within(run, mode, probe->start, start);
            choice.cut = start;
        } else {
            /* The probe overwrote the captures of the uncut match. Restore them. */
            choice = probe->whole;
            rule_applies(run, choice.rule, probe->start, choice.end);
        }
        start = probe->start;
    }

    return choice;
}


void remember_cut(Run *run, uint32_t cut) {
    bool was_cut = cut < run->source_length;

    /* The cuts ascend: the next one is past the cursor. */
    bool already_kept = run->cut_count > 0 && run->cuts[run->cut_count - 1] == cut;

    if (was_cut && !already_kept) {
        PUSH(run, run->cuts, run->cut_count, run->cut_cap, cut);
    }
}


/*
 * Something after a cut swallowed the mark: the cut token's own region (`///` cut to `//`), or
 * a token that opens one (a block comment). Counted, not undone
 * so an unmet regex hint is still counted accurately.
 */
void count_unmet_hints(Run *run) {
    MsfLexerResult *result = run->result;
    size_t token = 0;

    /* A region suppresses its inner tokens, so its opening position preserves token order. */
    for (size_t index = 0; index < run->cut_count; index++) {
        uint32_t cut = run->cuts[index];
        while (token < result->ntoks && result->toks[token].pos < cut) {
            token++;
        }
        result->hints_unmet += token == result->ntoks || result->toks[token].pos != cut;
    }
}


/* ============================================================
 * THE END OF THE INPUT
 * ============================================================ */

const MsfLexerRule *find_eof_rule(Run *run, const MsfLexerMode *mode, uint32_t position) {
    for (uint32_t index = 0; index < mode->neof && !matcher_gave_up(run); index++) {
        uint32_t rule_id = run->tables->mode_rules[mode->eofs + index];
        const MsfLexerRule *rule = &run->tables->rules[rule_id];

        if (rule_applies(run, rule, position, position)) {
            return rule;
        }
    }

    return NULL;
}
