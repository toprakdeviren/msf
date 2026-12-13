/*
 * automaton.h
 *
 * Patterns to a byte NFA (Thompson's construction), an NFA to a byte DFA (subset
 * construction).
 *
 * A DFA state keeps the SET of rules that accept there, not only the earliest one: a rule may
 * lose to its guard, and then another rule of the same length, or a shorter candidate, must
 * still be known.
 *
 * A class's code point ranges become UTF-8 byte sequences through the Decoder
 * (decoder_utf8_range_sequences): the automata read bytes, never code points.
 *
 *   Nfa                                       states, byte-range edges, empty (epsilon) edges
 *   nfa_add_state, nfa_add_edge,
 *   nfa_add_epsilon                           built by hand
 *   nfa_add_pattern                           a pattern's paths between two states
 *   nfa_reverse                               every edge turned around (for `before is`)
 *   Dfa, dfa_build                            the subset construction
 *
 * The Dfa's fields keep the tables' names (MsfLexerDfa: next, acc_off, acc, nstates, start):
 * lower.c compresses one into the other.
 */

#ifndef LX_AUTOMATON_H
#define LX_AUTOMATON_H

#include "pattern.h"


/* ============================================================
 * NFA
 * ============================================================ */

/* An edge that reads one byte between lo and hi. */
typedef struct {
    uint8_t lo, hi;
    uint32_t to;
} NfaEdge;


typedef struct {
    VEC(NfaEdge) edges;
    VEC(uint32_t) epsilons;     /* the states reached reading nothing */
    int32_t accept;             /* the rule number it accepts; -1 none */
} NfaState;


typedef struct {
    VEC(NfaState) states;
} Nfa;


/* A new state, accepting nothing: its number. */
uint32_t nfa_add_state(Nfa *nfa);

void nfa_add_edge(Nfa *nfa, uint32_t from, uint8_t lo, uint8_t hi, uint32_t to);
void nfa_add_epsilon(Nfa *nfa, uint32_t from, uint32_t to);

/*
 * Paths from `from` to `to` that read the pattern's language. Exits on a pattern no automaton
 * can hold (`eof` or `bof` inside a pattern).
 *
 * Exactly the language for a static pattern. A dynamic one (a capture, a counted repeat
 * `{h}`, `{#x}`) gets a superset, its candidates: a capture is left out, a counted repeat reads
 * any number; the matcher (src/lexer/match.c) then checks each candidate. The contract is
 * that the automaton loses no match the matcher would make. compile.c lets a dynamic pattern
 * reach an automaton only where the matcher checks the candidates (a rule's pattern, a
 * counting `after is`); never as `without`'s B, whose widening would exclude too much.
 */
void nfa_add_pattern(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to);

/*
 * The reversed NFA, into `out`: every edge turned around; a new start reaches the old ends,
 * the old start accepts (rule 0). For `before is`: the result runs backwards from a position.
 */
void nfa_reverse(const Nfa *in, Nfa *out, uint32_t old_start, const uint32_t *ends,
                 size_t end_count, uint32_t *new_start);

void nfa_free(Nfa *nfa);


/* ============================================================
 * DFA
 * ============================================================ */

typedef struct {
    uint32_t *next;     /* nstates × 256: the state after a byte; state 0 is dead */
    uint32_t *acc_off;  /* nstates + 1: state s accepts acc[acc_off[s] .. acc_off[s + 1]) */
    uint16_t *acc;      /* the accepted rule numbers, ascending, each once */
    uint32_t nstates, start;
} Dfa;


/* The DFA of the NFA from `start`, minimized while preserving state 0 (dead) and each state's
   ordered list of accepted rules. */
void dfa_build(Dfa *dfa, const Nfa *nfa, uint32_t start);

/* Hopcroft minimization of `dfa` in place: merges states with identical accepted rule lists and
   equivalent transitions, keeping state 0 dead and numbering reachable states in BFS order. */
void dfa_minimize(Dfa *dfa);

/* A span containing at least one nonempty match of the pattern. */
void dfa_build_containing(Dfa *dfa, const Pattern *pattern);

/* Reverse reachability on `dfa`: sets live[state] = true for every state > 0 from which some
   state > 0 with accepting[state] == true is reachable along transitions > 0. live[0] is always
   false. `accepting` and `live` each have dfa->nstates entries. */
void dfa_live_states(const Dfa *dfa, const bool *accepting, bool *live);


static inline bool dfa_accepts(const Dfa *dfa, uint32_t state) {
    return dfa->acc_off[state] != dfa->acc_off[state + 1];
}

#endif
