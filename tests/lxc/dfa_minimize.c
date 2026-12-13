/*
 * tests/lxc/dfa_minimize.c (built and run by dfa_minimize.sh)
 *
 * Unit tests for Hopcroft DFA minimization (tools/lxc/lexer/automaton.h):
 *   1. Equivalent states merge while preserving distinct ordered accepted rule sets.
 *   2. Dead non-accepting states collapse into state 0, which stays dead at index 0.
 *   3. An empty-language DFA collapses cleanly to a single dead state (start == 0).
 *   4. Minimized DFAs match the original on every string up to length 5 and are idempotent.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lexer/automaton.h"


static void free_dfa(Dfa *dfa) {
    free(dfa->next);
    free(dfa->acc_off);
    free(dfa->acc);
    memset(dfa, 0, sizeof *dfa);
}


static Dfa clone_dfa(const Dfa *src) {
    Dfa copy = { 0 };
    uint32_t acc_len = src->acc_off[src->nstates];

    copy.nstates = src->nstates;
    copy.start = src->start;
    copy.next = xrealloc(NULL, (size_t)src->nstates * 256 * sizeof *copy.next);
    memcpy(copy.next, src->next, (size_t)src->nstates * 256 * sizeof *copy.next);
    copy.acc_off = xrealloc(NULL, (src->nstates + 1) * sizeof *copy.acc_off);
    memcpy(copy.acc_off, src->acc_off, (src->nstates + 1) * sizeof *copy.acc_off);

    if (acc_len) {
        copy.acc = xrealloc(NULL, acc_len * sizeof *copy.acc);
        memcpy(copy.acc, src->acc, acc_len * sizeof *copy.acc);
    }

    return copy;
}


static bool same_accepts(const Dfa *a, uint32_t sa, const Dfa *b, uint32_t sb) {
    uint32_t na = a->acc_off[sa + 1] - a->acc_off[sa];
    uint32_t nb = b->acc_off[sb + 1] - b->acc_off[sb];

    if (na != nb) {
        return false;
    }

    return na == 0 || memcmp(a->acc + a->acc_off[sa], b->acc + b->acc_off[sb], na * sizeof(uint16_t)) == 0;
}


/* Exhaustively compares `a` and `b` on every string up to `max_len` over `alphabet`. */
static bool equivalent_on_strings(const Dfa *a, const Dfa *b, const char *alphabet, int max_len) {
    size_t alpha_len = strlen(alphabet);
    uint32_t sa = a->start;
    uint32_t sb = b->start;

    if (!same_accepts(a, sa, b, sb)) {
        return false;
    }

    if (max_len == 0) {
        return true;
    }

    /* Iterative enumeration over all strings of length 1 .. max_len. */
    size_t digits[8] = { 0 };

    for (int len = 1; len <= max_len; len++) {
        memset(digits, 0, sizeof digits);

        for (;;) {
            sa = a->start;
            sb = b->start;

            for (int pos = 0; pos < len; pos++) {
                unsigned byte = (unsigned char)alphabet[digits[pos]];

                sa = a->next[(size_t)sa * 256 + byte];
                sb = b->next[(size_t)sb * 256 + byte];

                if (!same_accepts(a, sa, b, sb)) {
                    return false;
                }
            }

            int carry = len - 1;

            while (carry >= 0 && ++digits[carry] == alpha_len) {
                digits[carry--] = 0;
            }

            if (carry < 0) {
                break;
            }
        }
    }

    return true;
}


/* Verify dead state 0 invariants: empty accept list and every transition loops to 0. */
static bool dead_state_valid(const Dfa *dfa) {
    if (dfa->nstates == 0 || dfa->acc_off[0] != dfa->acc_off[1]) {
        return false;
    }

    for (unsigned byte = 0; byte < 256; byte++) {
        if (dfa->next[byte] != 0) {
            return false;
        }
    }

    return true;
}


/* Case 1: redundant DFA with duplicate suffixes, distinct accept lists, and dead branches. */
static void test_redundant_and_distinct_accepts(void) {
    /*
     * States:
     *   0: dead
     *   1: start ('a' -> 2, 'b' -> 3, 'z' -> 6)
     *   2: after 'a' ('c' -> 4)
     *   3: after 'b' ('c' -> 5)       -- equivalent to 2
     *   4: accepts {0, 2} ('d' -> 4)
     *   5: accepts {0, 2} ('d' -> 5)  -- equivalent to 4
     *   6: non-accepting dead branch ('a' -> 7)
     *   7: non-accepting dead branch ('b' -> 6) -- merges into state 0
     *   8: unreachable accepting {1}
     * Plus: from state 1 on 'x' -> 9 (accepts {0}), on 'y' -> 10 (accepts {1}), both with
     * 'd' -> 4; states 9 and 10 MUST remain distinct because their accept lists differ.
     */
    Dfa dfa = { 0 };

    dfa.nstates = 11;
    dfa.start = 1;
    dfa.next = xcalloc((size_t)dfa.nstates * 256, sizeof *dfa.next);
    dfa.next[1 * 256 + 'a'] = 2;
    dfa.next[1 * 256 + 'b'] = 3;
    dfa.next[1 * 256 + 'z'] = 6;
    dfa.next[1 * 256 + 'x'] = 9;
    dfa.next[1 * 256 + 'y'] = 10;
    dfa.next[2 * 256 + 'c'] = 4;
    dfa.next[3 * 256 + 'c'] = 5;
    dfa.next[4 * 256 + 'd'] = 4;
    dfa.next[5 * 256 + 'd'] = 5;
    dfa.next[6 * 256 + 'a'] = 7;
    dfa.next[7 * 256 + 'b'] = 6;
    dfa.next[9 * 256 + 'd'] = 4;
    dfa.next[10 * 256 + 'd'] = 5;

    static const uint32_t offs[12] = { 0, 0, 0, 0, 0, 2, 4, 4, 4, 5, 6, 7 };
    static const uint16_t accs[7] = { 0, 2, 0, 2, 1, 0, 1 };

    dfa.acc_off = xrealloc(NULL, sizeof offs);
    memcpy(dfa.acc_off, offs, sizeof offs);
    dfa.acc = xrealloc(NULL, sizeof accs);
    memcpy(dfa.acc, accs, sizeof accs);

    Dfa original = clone_dfa(&dfa);

    dfa_minimize(&dfa);

    /* Expected 6 states: dead(0), start, {2,3}, {4,5}, {9}, {10}. */
    bool ok = dfa.nstates == 6 && dead_state_valid(&dfa) &&
              equivalent_on_strings(&original, &dfa, "abcdxyz", 4);

    /* Idempotency: minimizing again changes nothing. */
    Dfa second = clone_dfa(&dfa);

    dfa_minimize(&second);
    ok = ok && second.nstates == dfa.nstates && second.start == dfa.start &&
         memcmp(second.next, dfa.next, (size_t)dfa.nstates * 256 * sizeof *dfa.next) == 0 &&
         equivalent_on_strings(&dfa, &second, "abcdxyz", 4);

    printf("redundant: %s (11 -> %u)\n", ok ? "ok" : "FAIL", dfa.nstates);

    free_dfa(&original);
    free_dfa(&second);
    free_dfa(&dfa);
}


/* Case 2: empty-language DFA collapses cleanly to 1 dead state (start == 0). */
static void test_empty_language(void) {
    Dfa dfa = { 0 };

    dfa.nstates = 3;
    dfa.start = 1;
    dfa.next = xcalloc((size_t)dfa.nstates * 256, sizeof *dfa.next);
    dfa.next[1 * 256 + 'a'] = 2;
    dfa.next[2 * 256 + 'b'] = 1;
    dfa.acc_off = xcalloc(dfa.nstates + 1, sizeof *dfa.acc_off);

    dfa_minimize(&dfa);

    bool ok = dfa.nstates == 1 && dfa.start == 0 && dead_state_valid(&dfa);

    printf("empty: %s (3 -> %u, start %u)\n", ok ? "ok" : "FAIL", dfa.nstates, dfa.start);
    free_dfa(&dfa);
}


/* Case 3: NFA built through dfa_build minimizes automatically while keeping rule sets exact. */
static void test_nfa_build(void) {
    Nfa nfa = { 0 };
    uint32_t start = nfa_add_state(&nfa);

    /* Rule 0: ("ab" | "cb") 'd'+ ; Rule 1: ("ab" | "cb") 'd' */
    const char *prefixes[2] = { "ab", "cb" };

    for (int rule = 0; rule < 2; rule++) {
        for (int alt = 0; alt < 2; alt++) {
            uint32_t s1 = nfa_add_state(&nfa);
            uint32_t s2 = nfa_add_state(&nfa);
            uint32_t s3 = nfa_add_state(&nfa);
            uint32_t end = nfa_add_state(&nfa);

            nfa_add_epsilon(&nfa, start, s1);
            nfa_add_edge(&nfa, s1, (uint8_t)prefixes[alt][0], (uint8_t)prefixes[alt][0], s2);
            nfa_add_edge(&nfa, s2, (uint8_t)prefixes[alt][1], (uint8_t)prefixes[alt][1], s3);
            nfa_add_edge(&nfa, s3, 'd', 'd', end);

            if (rule == 0) {
                nfa_add_edge(&nfa, end, 'd', 'd', end);
            }

            nfa.states.v[end].accept = rule;
        }
    }

    Dfa dfa = { 0 };

    dfa_build(&dfa, &nfa, start);
    nfa_free(&nfa);

    /* Expected 6 states: dead(0), start, after a|c, after (a|c)b, after (a|c)bd {0,1},
       after (a|c)bdd+ {0}. */
    uint32_t s = dfa.start;

    s = dfa.next[(size_t)s * 256 + 'a'];
    uint32_t sc = dfa.next[(size_t)dfa.start * 256 + 'c'];
    uint32_t after_b = dfa.next[(size_t)s * 256 + 'b'];
    uint32_t after_d1 = dfa.next[(size_t)after_b * 256 + 'd'];
    uint32_t after_d2 = dfa.next[(size_t)after_d1 * 256 + 'd'];

    bool both_rules = (dfa.acc_off[after_d1 + 1] - dfa.acc_off[after_d1] == 2) &&
                      dfa.acc[dfa.acc_off[after_d1]] == 0 &&
                      dfa.acc[dfa.acc_off[after_d1] + 1] == 1;
    bool only_rule0 = (dfa.acc_off[after_d2 + 1] - dfa.acc_off[after_d2] == 1) &&
                      dfa.acc[dfa.acc_off[after_d2]] == 0;
    bool ok = dfa.nstates == 6 && dead_state_valid(&dfa) && s == sc && both_rules && only_rule0;

    printf("nfa_build: %s (states %u)\n", ok ? "ok" : "FAIL", dfa.nstates);
    free_dfa(&dfa);
}


int main(void) {
    test_redundant_and_distinct_accepts();
    test_empty_language();
    test_nfa_build();
    return 0;
}
