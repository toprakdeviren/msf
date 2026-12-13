/*
 * automaton.c
 *
 * Patterns to NFAs, NFAs to DFAs (automaton.h).
 *
 *   NFA        its states and edges; a pattern's paths, one function per kind of pattern
 *   WITHOUT    `A without B`, the product of two DFAs written back into the NFA
 *   REVERSE    the NFA turned around, for `before is`
 *   DFA        the subset construction: interned state sets, one move per byte interval,
 *              each state's accepted rules; Hopcroft minimization preserving state 0 (dead)
 *              and ordered accepted rule sets
 */

#include "automaton.h"

#include <encoding.h>
#include <stdlib.h>
#include <string.h>


/* ============================================================
 * NFA
 * ============================================================ */

uint32_t nfa_add_state(Nfa *nfa) {
    NfaState state = { .accept = -1 };

    VPUSH(nfa->states, state);
    return (uint32_t)(nfa->states.n - 1);
}


void nfa_add_edge(Nfa *nfa, uint32_t from, uint8_t lo, uint8_t hi, uint32_t to) {
    NfaEdge edge = { lo, hi, to };

    VPUSH(nfa->states.v[from].edges, edge);
}


void nfa_add_epsilon(Nfa *nfa, uint32_t from, uint32_t to) {
    VPUSH(nfa->states.v[from].epsilons, to);
}


void nfa_free(Nfa *nfa) {
    for (size_t index = 0; index < nfa->states.n; index++) {
        free(nfa->states.v[index].edges.v);
        free(nfa->states.v[index].epsilons.v);
    }

    free(nfa->states.v);
    memset(nfa, 0, sizeof *nfa);
}


/* A path from `from` to `to` reading `length` bytes, the k-th one between lo[k] and hi[k]. */
static void add_byte_chain(Nfa *nfa, uint32_t from, uint32_t to, const uint8_t *lo,
                           const uint8_t *hi, uint32_t length) {
    uint32_t current = from;

    for (uint32_t index = 0; index + 1 < length; index++) {
        uint32_t next = nfa_add_state(nfa);

        nfa_add_edge(nfa, current, lo[index], hi[index], next);
        current = next;
    }

    nfa_add_edge(nfa, current, lo[length - 1], hi[length - 1], to);
}


/*
 * A class: for each range, the UTF-8 byte sequences the Decoder says it is (the surrogates in a
 * range are no scalars, and have none). Every range is one the Decoder takes: the reader lets
 * only scalars through, ranges in order (reader.c, parse.c), and cpset keeps them so.
 */
static void add_class(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to) {
    for (size_t index = 0; index < pattern->set->n; index++) {
        const CpRange *range = &pattern->set->ranges[index];
        decoder_utf8_range_seq_t sequences[DECODER_UTF8_RANGE_SEQUENCES_MAX];
        size_t count = 0;

        bool failed = decoder_utf8_range_sequences(range->lo, range->hi, sequences,
                                                   DECODER_UTF8_RANGE_SEQUENCES_MAX, &count) != 0;

        if (failed) {
            die("internal: line %d: U+%04X..U+%04X is no code point range (the reader lets "
                "only scalars through, in order)", pattern->line, range->lo, range->hi);
        }

        for (size_t sequence = 0; sequence < count; sequence++) {
            add_byte_chain(nfa, from, to, sequences[sequence].lo, sequences[sequence].hi,
                           sequences[sequence].length);
        }
    }
}


/* A sequence: its kids one after another, through a new state between each two. */
static void add_sequence(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to) {
    uint32_t current = from;

    for (uint32_t index = 0; index + 1 < pattern->nkids; index++) {
        uint32_t next = nfa_add_state(nfa);

        nfa_add_pattern(nfa, pattern->kids[index], current, next);
        current = next;
    }

    nfa_add_pattern(nfa, pattern->kids[pattern->nkids - 1], current, to);
}


/* Alternatives: each kid between two states of its own. */
static void add_alternatives(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to) {
    for (uint32_t index = 0; index < pattern->nkids; index++) {
        uint32_t kid_start = nfa_add_state(nfa);
        uint32_t kid_end = nfa_add_state(nfa);

        nfa_add_epsilon(nfa, from, kid_start);
        nfa_add_pattern(nfa, pattern->kids[index], kid_start, kid_end);
        nfa_add_epsilon(nfa, kid_end, to);
    }
}


/* `*`, `+`, `?`: the kid once, then a way around it (not for `+`) and a way back (not for
   `?`). */
static void add_star_plus_optional(Nfa *nfa, const Pattern *pattern, uint32_t from,
                                   uint32_t to) {
    uint32_t kid_start = nfa_add_state(nfa);
    uint32_t kid_end = nfa_add_state(nfa);

    nfa_add_epsilon(nfa, from, kid_start);
    nfa_add_pattern(nfa, pattern->kids[0], kid_start, kid_end);
    nfa_add_epsilon(nfa, kid_end, to);

    if (pattern->kind != P_PLUS) {
        nfa_add_epsilon(nfa, from, to);
    }

    if (pattern->kind != P_OPT) {
        nfa_add_epsilon(nfa, kid_end, kid_start);
    }
}


/*
 * `{min, max}`: min copies of the kid in a row; then, with no upper bound, a loop; else
 * max - min more copies, each of which may be skipped to the end.
 */
static void add_bounded_repeat(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to) {
    uint32_t current = from;

    for (int copy = 0; copy < pattern->min; copy++) {
        uint32_t next = nfa_add_state(nfa);

        nfa_add_pattern(nfa, pattern->kids[0], current, next);
        current = next;
    }

    bool no_upper_bound = pattern->max < 0;

    if (no_upper_bound) {
        uint32_t kid_start = nfa_add_state(nfa);
        uint32_t kid_end = nfa_add_state(nfa);

        nfa_add_epsilon(nfa, current, kid_start);
        nfa_add_pattern(nfa, pattern->kids[0], kid_start, kid_end);
        nfa_add_epsilon(nfa, kid_end, kid_start);
        nfa_add_epsilon(nfa, kid_end, to);
        nfa_add_epsilon(nfa, current, to);
        return;
    }

    for (int copy = pattern->min; copy < pattern->max; copy++) {
        uint32_t next = nfa_add_state(nfa);
        uint32_t kid_start = nfa_add_state(nfa);

        nfa_add_epsilon(nfa, current, kid_start);
        nfa_add_pattern(nfa, pattern->kids[0], kid_start, next);
        nfa_add_epsilon(nfa, current, to); /* stop before this copy */
        current = next;
    }

    nfa_add_epsilon(nfa, current, to);
}


/* `kid{h}`, `kid{#x}`: any number of the kid here; the matcher checks the count. */
static void add_counted_repeat(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to) {
    uint32_t kid_start = nfa_add_state(nfa);
    uint32_t kid_end = nfa_add_state(nfa);

    nfa_add_epsilon(nfa, from, kid_start);
    nfa_add_pattern(nfa, pattern->kids[0], kid_start, kid_end);
    nfa_add_epsilon(nfa, kid_end, kid_start);
    nfa_add_epsilon(nfa, kid_end, to);
    nfa_add_epsilon(nfa, from, to);
}


static void add_without(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to);


void nfa_add_pattern(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to) {
    switch (pattern->kind) {

        case P_REF:
            nfa_add_pattern(nfa, pattern->target, from, to);
            return;

        case P_LIT:
            if (pattern->nbytes == 0) {
                nfa_add_epsilon(nfa, from, to);
            } else {
                add_byte_chain(nfa, from, to, pattern->bytes, pattern->bytes, pattern->nbytes);
            }
            return;

        case P_CLASS:
            add_class(nfa, pattern, from, to);
            return;

        case P_BYTES:
            nfa_add_edge(nfa, from, pattern->blo, pattern->bhi, to);
            return;

        case P_SEQ:
            add_sequence(nfa, pattern, from, to);
            return;

        case P_ALT:
            add_alternatives(nfa, pattern, from, to);
            return;

        case P_STAR:
        case P_PLUS:
        case P_OPT:
            add_star_plus_optional(nfa, pattern, from, to);
            return;

        case P_REP:
            add_bounded_repeat(nfa, pattern, from, to);
            return;

        case P_EOF:
            die("line %d: eof inside a pattern (a rule of its own, or an `after is` alternative)",
                pattern->line);

        case P_BOF:
            die("line %d: bof inside a pattern (only first in a `before is` alternative)",
                pattern->line);

        case P_ANY:
            die("line %d: internal: `any` not resolved", pattern->line);

        /* Invisible to the automaton: the matcher records the span. */
        case P_CAPTURE:
            nfa_add_pattern(nfa, pattern->kids[0], from, to);
            return;

        case P_PARAMREP:
            add_counted_repeat(nfa, pattern, from, to);
            return;

        case P_WITHOUT:
            add_without(nfa, pattern, from, to);
            return;
    }
}


/* ============================================================
 * WITHOUT
 * ============================================================ */

static void free_dfa(Dfa *dfa) {
    free(dfa->next);
    free(dfa->acc_off);
    free(dfa->acc);
}


/* The DFA of A, accepting as rule 0. */
static void dfa_of_pattern(Dfa *dfa, const Pattern *pattern) {
    Nfa nfa = { 0 };
    uint32_t start = nfa_add_state(&nfa);
    uint32_t end = nfa_add_state(&nfa);

    nfa_add_pattern(&nfa, pattern, start, end);
    nfa.states.v[end].accept = 0;
    dfa_build(dfa, &nfa, start);
    nfa_free(&nfa);
}


/*
 * Link the search start to the pattern's first byte transitions. It cannot reach the
 * pattern's end without reading a byte, even when the pattern itself accepts empty.
 */
static void add_nonempty_start(Nfa *nfa, uint32_t start, uint32_t before) {
    bool *seen = xcalloc(nfa->states.n, sizeof *seen);
    VEC(uint32_t) pending = { 0 };
    VPUSH(pending, before);
    seen[before] = true;

    for (size_t index = 0; index < pending.n; index++) {
        const NfaState *state = &nfa->states.v[pending.v[index]];
        for (size_t edge = 0; edge < state->edges.n; edge++) {
            NfaEdge next = state->edges.v[edge];
            nfa_add_edge(nfa, start, next.lo, next.hi, next.to);
        }
        for (size_t edge = 0; edge < state->epsilons.n; edge++) {
            uint32_t to = state->epsilons.v[edge];
            if (!seen[to]) {
                seen[to] = true;
                VPUSH(pending, to);
            }
        }
    }

    free(pending.v);
    free(seen);
}


/* The DFA of any span containing a nonempty match. */
void dfa_build_containing(Dfa *dfa, const Pattern *pattern) {
    Nfa nfa = { 0 };
    uint32_t start = nfa_add_state(&nfa);
    uint32_t before = nfa_add_state(&nfa);
    uint32_t after = nfa_add_state(&nfa);
    uint32_t end = nfa_add_state(&nfa);

    nfa_add_edge(&nfa, start, 0x00, 0xFF, start);
    nfa_add_pattern(&nfa, pattern, before, after);
    add_nonempty_start(&nfa, start, before);
    nfa_add_edge(&nfa, after, 0x00, 0xFF, after);
    nfa_add_epsilon(&nfa, after, end);
    nfa.states.v[end].accept = 0;
    dfa_build(dfa, &nfa, start);
    nfa_free(&nfa);
}


/* A pair of states of the two DFAs, as one key. */
static uint64_t pair_key(uint32_t state_of_a, uint32_t state_of_contains) {
    return (uint64_t)state_of_a << 32 | state_of_contains;
}


/*
 * A without B: the product of A's DFA and the DFA of "anything that contains B". A pair
 * accepts when A accepts and the other does not. Once the other accepts it accepts for good
 * (B was seen), so that pair is dropped: the product stays small. The reachable pairs, breadth
 * first, become NFA states with byte-range edges between `from` and `to`.
 */
static void add_without(Nfa *nfa, const Pattern *pattern, uint32_t from, uint32_t to) {
    Dfa a;
    Dfa contains;

    dfa_of_pattern(&a, pattern->kids[0]);
    dfa_build_containing(&contains, pattern->kids[1]);

    if (dfa_accepts(&contains, contains.start)) {
        die("internal: line %d: `without` over a pattern that matches the empty string",
            pattern->line);
    }

    /* The pairs met so far, and the NFA state of each. */
    VEC(uint64_t) pairs = { 0 };
    VEC(uint32_t) states = { 0 };

    VPUSH(pairs, pair_key(a.start, contains.start));
    VPUSH(states, nfa_add_state(nfa));
    nfa_add_epsilon(nfa, from, states.v[0]);

    for (size_t pair = 0; pair < pairs.n; pair++) {
        uint32_t state_of_a = (uint32_t)(pairs.v[pair] >> 32);
        uint32_t state_of_contains = (uint32_t)pairs.v[pair];
        uint32_t here = states.v[pair];

        if (dfa_accepts(&a, state_of_a)) {
            nfa_add_epsilon(nfa, here, to);
        }

        /* The bytes in runs that move both DFAs the same way: one edge per run. */
        for (unsigned low = 0; low < 256;) {
            uint32_t next_of_a = a.next[(size_t)state_of_a * 256 + low];
            uint32_t next_of_contains = contains.next[(size_t)state_of_contains * 256 + low];
            unsigned high = low;

            while (high + 1 < 256 &&
                   a.next[(size_t)state_of_a * 256 + high + 1] == next_of_a &&
                   contains.next[(size_t)state_of_contains * 256 + high + 1] == next_of_contains) {
                high++;
            }

            bool goes_on = next_of_a != 0 && !dfa_accepts(&contains, next_of_contains);

            if (goes_on) {
                uint64_t key = pair_key(next_of_a, next_of_contains);
                size_t found = 0;

                while (found < pairs.n && pairs.v[found] != key) {
                    found++;
                }

                if (found == pairs.n) {
                    VPUSH(pairs, key);
                    VPUSH(states, nfa_add_state(nfa));
                }

                nfa_add_edge(nfa, here, (uint8_t)low, (uint8_t)high, states.v[found]);
            }

            low = high + 1;
        }
    }

    free(pairs.v);
    free(states.v);
    free_dfa(&a);
    free_dfa(&contains);
}


/* ============================================================
 * REVERSE
 * ============================================================ */

void nfa_reverse(const Nfa *in, Nfa *out, uint32_t old_start, const uint32_t *ends,
                 size_t end_count, uint32_t *new_start) {
    memset(out, 0, sizeof *out);

    for (size_t index = 0; index < in->states.n; index++) {
        nfa_add_state(out);
    }

    for (size_t from = 0; from < in->states.n; from++) {
        const NfaState *state = &in->states.v[from];

        for (size_t edge = 0; edge < state->edges.n; edge++) {
            const NfaEdge *turned = &state->edges.v[edge];

            nfa_add_edge(out, turned->to, turned->lo, turned->hi, (uint32_t)from);
        }

        for (size_t epsilon = 0; epsilon < state->epsilons.n; epsilon++) {
            nfa_add_epsilon(out, state->epsilons.v[epsilon], (uint32_t)from);
        }
    }

    *new_start = nfa_add_state(out);

    for (size_t index = 0; index < end_count; index++) {
        nfa_add_epsilon(out, *new_start, ends[index]);
    }

    out->states.v[old_start].accept = 0;
}


/* ============================================================
 * DFA: THE SUBSET CONSTRUCTION
 * ============================================================ */

/*
 * The construction's state. A DFA state is a set of NFA states; the sets are kept back to back
 * in `sets` and interned in a hash table, so a set met again is the same DFA state.
 */
typedef struct {
    const Nfa *nfa;
    Dfa *dfa;

    /* The NFA states of every DFA state, back to back: DFA state d's are
       sets[set_start[d] .. set_start[d] + set_length[d]), sorted. */
    VEC(uint32_t) sets;
    VEC(uint32_t) set_start;
    VEC(uint32_t) set_length;

    /* Open addressing over the sets: a DFA state + 1; 0 empty. */
    uint32_t *slots;
    uint32_t slot_count;

    /* Scratch, one entry per NFA state: seen[s] == generation marks s as met in this pass. */
    uint32_t *seen;
    uint32_t generation;
    uint32_t *stack;
    uint32_t *closure;      /* the set being built */
    uint32_t *seeds;        /* the states one byte reaches, before their closure */

    uint32_t rows_allocated; /* rows of 256 allocated in dfa->next */
} Builder;


static int by_value(const void *left, const void *right) {
    uint32_t x = *(const uint32_t *)left;
    uint32_t y = *(const uint32_t *)right;

    return (x > y) - (x < y);
}


/* FNV-1a over the set's members, mixed with its size. */
static uint32_t hash_set(const uint32_t *members, uint32_t count) {
    uint32_t hash = 2166136261u;

    for (uint32_t index = 0; index < count; index++) {
        hash = (hash ^ members[index]) * 16777619u;
    }

    return hash ^ count;
}


/* The epsilon closure of seeds[0 .. count) into builder->closure, sorted: its size. */
static uint32_t closure(Builder *builder, const uint32_t *seeds, uint32_t count) {
    uint32_t top = 0;
    uint32_t size = 0;

    builder->generation++;

    for (uint32_t index = 0; index < count; index++) {
        if (builder->seen[seeds[index]] != builder->generation) {
            builder->seen[seeds[index]] = builder->generation;
            builder->stack[top++] = seeds[index];
        }
    }

    while (top > 0) {
        uint32_t member = builder->stack[--top];
        const NfaState *state = &builder->nfa->states.v[member];

        builder->closure[size++] = member;

        for (size_t epsilon = 0; epsilon < state->epsilons.n; epsilon++) {
            uint32_t reached = state->epsilons.v[epsilon];

            if (builder->seen[reached] != builder->generation) {
                builder->seen[reached] = builder->generation;
                builder->stack[top++] = reached;
            }
        }
    }

    qsort(builder->closure, size, sizeof *builder->closure, by_value);
    return size;
}


/* The hash table doubled (1024 slots at first), every DFA state put in again. */
static void rehash(Builder *builder) {
    uint32_t slot_count = builder->slot_count ? builder->slot_count * 2 : 1024;
    uint32_t *slots = xcalloc(slot_count, sizeof *slots);

    for (uint32_t state = 0; state < builder->dfa->nstates; state++) {
        const uint32_t *members = builder->sets.v + builder->set_start.v[state];
        uint32_t slot = hash_set(members, builder->set_length.v[state]) & (slot_count - 1);

        while (slots[slot] != 0) {
            slot = (slot + 1) & (slot_count - 1);
        }

        slots[slot] = state + 1;
    }

    free(builder->slots);
    builder->slots = slots;
    builder->slot_count = slot_count;
}


/* A new DFA state for the set builder->closure[0 .. size): a row in dfa->next, the set kept. */
static uint32_t add_dfa_state(Builder *builder, uint32_t size) {
    uint32_t state = builder->dfa->nstates++;

    if (state == builder->rows_allocated) {
        builder->rows_allocated = builder->rows_allocated ? builder->rows_allocated * 2 : 64;
        builder->dfa->next = xrealloc(builder->dfa->next,
                                      (size_t)builder->rows_allocated * 256 *
                                          sizeof *builder->dfa->next);
    }

    VPUSH(builder->set_start, (uint32_t)builder->sets.n);
    VPUSH(builder->set_length, size);

    for (uint32_t index = 0; index < size; index++) {
        VPUSH(builder->sets, builder->closure[index]);
    }

    return state;
}


/* The DFA state of the set builder->closure[0 .. size); added when new. */
static uint32_t intern(Builder *builder, uint32_t size) {
    if ((builder->dfa->nstates + 1) * 2 > builder->slot_count) {
        rehash(builder);
    }

    uint32_t mask = builder->slot_count - 1;

    for (uint32_t slot = hash_set(builder->closure, size) & mask;; slot = (slot + 1) & mask) {
        uint32_t entry = builder->slots[slot];

        if (entry == 0) {
            uint32_t state = add_dfa_state(builder, size);

            builder->slots[slot] = state + 1;
            return state;
        }

        uint32_t state = entry - 1;
        const uint32_t *members = builder->sets.v + builder->set_start.v[state];

        bool same_set = builder->set_length.v[state] == size &&
                        memcmp(members, builder->closure, size * sizeof *builder->closure) == 0;

        if (same_set) {
            return state;
        }
    }
}


/* The byte intervals no edge splits: cut[b] marks where one begins (cut[256]: the end). One
   move is computed per interval, not per byte. */
static void byte_intervals(const Nfa *nfa, bool cut[257]) {
    cut[0] = cut[256] = true;

    for (size_t state = 0; state < nfa->states.n; state++) {
        for (size_t edge = 0; edge < nfa->states.v[state].edges.n; edge++) {
            cut[nfa->states.v[state].edges.v[edge].lo] = true;
            cut[nfa->states.v[state].edges.v[edge].hi + 1] = true;
        }
    }
}


/* A DFA state's moves: for each byte interval, the closure of the NFA states its members
   reach on the interval's first byte. */
static void add_moves(Builder *builder, uint32_t state, const bool cut[257]) {
    const Nfa *nfa = builder->nfa;

    for (unsigned low = 0; low < 256;) {
        unsigned high = low + 1;

        while (!cut[high]) {
            high++;
        }

        uint32_t seed_count = 0;

        builder->generation++;

        for (uint32_t index = 0; index < builder->set_length.v[state]; index++) {
            uint32_t member = builder->sets.v[builder->set_start.v[state] + index];
            const NfaState *from = &nfa->states.v[member];

            for (size_t edge = 0; edge < from->edges.n; edge++) {
                const NfaEdge *move = &from->edges.v[edge];

                bool reads_low = move->lo <= low && low <= move->hi;

                if (reads_low && builder->seen[move->to] != builder->generation) {
                    builder->seen[move->to] = builder->generation;
                    builder->seeds[seed_count++] = move->to;
                }
            }
        }

        uint32_t to = intern(builder, closure(builder, builder->seeds, seed_count));

        for (unsigned byte = low; byte < high; byte++) {
            builder->dfa->next[(size_t)state * 256 + byte] = to;
        }

        low = high;
    }
}


/* rules[0 .. count) sorted (insertion sort: a state accepts few) and each kept once: the new
   count. */
static size_t sort_and_dedupe(uint16_t *rules, size_t count) {
    for (size_t index = 1; index < count; index++) {
        for (size_t at = index; at > 0 && rules[at - 1] > rules[at]; at--) {
            uint16_t swapped = rules[at];

            rules[at] = rules[at - 1];
            rules[at - 1] = swapped;
        }
    }

    size_t kept = 0;

    for (size_t index = 0; index < count; index++) {
        if (kept == 0 || rules[kept - 1] != rules[index]) {
            rules[kept++] = rules[index];
        }
    }

    return kept;
}


/* Each DFA state's accepted rules: those of its NFA states, ascending, each once. */
static void accepted_rules(Builder *builder) {
    Dfa *dfa = builder->dfa;
    VEC(uint16_t) accepted = { 0 };

    dfa->acc_off = xrealloc(NULL, (dfa->nstates + 1) * sizeof *dfa->acc_off);

    for (uint32_t state = 0; state < dfa->nstates; state++) {
        size_t first = accepted.n;

        dfa->acc_off[state] = (uint32_t)first;

        for (uint32_t index = 0; index < builder->set_length.v[state]; index++) {
            uint32_t member = builder->sets.v[builder->set_start.v[state] + index];
            int32_t rule = builder->nfa->states.v[member].accept;

            if (rule >= 0) {
                VPUSH(accepted, (uint16_t)rule);
            }
        }

        accepted.n = first + sort_and_dedupe(accepted.v + first, accepted.n - first);
    }

    dfa->acc_off[dfa->nstates] = (uint32_t)accepted.n;
    dfa->acc = accepted.v;
}


void dfa_build(Dfa *dfa, const Nfa *nfa, uint32_t start) {
    memset(dfa, 0, sizeof *dfa);

    size_t nfa_states = nfa->states.n;
    Builder builder = { .nfa = nfa, .dfa = dfa };

    builder.seen = xcalloc(nfa_states, sizeof *builder.seen);
    builder.stack = xrealloc(NULL, nfa_states * sizeof *builder.stack);
    builder.closure = xrealloc(NULL, nfa_states * sizeof *builder.closure);
    builder.seeds = xrealloc(NULL, nfa_states * sizeof *builder.seeds);

    bool cut[257] = { 0 };

    byte_intervals(nfa, cut);

    intern(&builder, 0); /* state 0: the empty set, dead */
    dfa->start = intern(&builder, closure(&builder, &start, 1));

    for (uint32_t state = 0; state < dfa->nstates; state++) {
        add_moves(&builder, state, cut);
    }

    accepted_rules(&builder);

    free(builder.sets.v);
    free(builder.set_start.v);
    free(builder.set_length.v);
    free(builder.slots);
    free(builder.seen);
    free(builder.stack);
    free(builder.closure);
    free(builder.seeds);

    dfa_minimize(dfa);
}


/* ============================================================
 * DFA: HOPCROFT MINIMIZATION
 * ============================================================ */

/* Column equivalence classes over dfa->next: representative[0 .. count) holds one byte per
   distinct transition column across all states. */
static uint32_t dfa_byte_classes(const Dfa *dfa, unsigned representative[256]) {
    uint64_t column_hash[256];
    uint32_t class_count = 0;

    for (unsigned byte = 0; byte < 256; byte++) {
        uint64_t hash = 14695981039346656037ull;

        for (uint32_t state = 0; state < dfa->nstates; state++) {
            hash = (hash ^ dfa->next[(size_t)state * 256 + byte]) * 1099511628211ull;
        }

        column_hash[byte] = hash;

        uint32_t found = 0;

        for (; found < class_count; found++) {
            unsigned first = representative[found];

            if (column_hash[first] != hash) {
                continue;
            }

            uint32_t state = 0;

            while (state < dfa->nstates &&
                   dfa->next[(size_t)state * 256 + first] == dfa->next[(size_t)state * 256 + byte]) {
                state++;
            }

            if (state == dfa->nstates) {
                break;
            }
        }

        if (found == class_count) {
            representative[class_count++] = byte;
        }
    }

    return class_count;
}


/* FNV-1a over a state's sorted accepted rule list. */
static uint32_t hash_accept_list(const uint16_t *rules, uint32_t count) {
    uint32_t hash = 2166136261u;

    for (uint32_t index = 0; index < count; index++) {
        hash = (hash ^ rules[index]) * 16777619u;
    }

    return hash ^ count;
}


/* Initial partition: states with the exact same sorted list of accepted rules share a block.
   State 0 (empty accept list) is placed in block 0. Returns the number of initial blocks. */
static uint32_t initial_accept_partition(const Dfa *dfa, uint32_t *block_of) {
    uint32_t nstates = dfa->nstates;
    uint32_t slot_count = 16;

    while (slot_count < nstates * 2) {
        slot_count *= 2;
    }

    uint32_t *slots = xcalloc(slot_count, sizeof *slots);
    uint32_t *block_rep = xrealloc(NULL, nstates * sizeof *block_rep);
    uint32_t mask = slot_count - 1;
    uint32_t block_count = 0;

    for (uint32_t state = 0; state < nstates; state++) {
        uint32_t start = dfa->acc_off[state];
        uint32_t count = dfa->acc_off[state + 1] - start;
        const uint16_t *rules = count ? dfa->acc + start : NULL;
        uint32_t slot = hash_accept_list(rules, count) & mask;

        for (;; slot = (slot + 1) & mask) {
            uint32_t entry = slots[slot];

            if (entry == 0) {
                uint32_t block = block_count++;

                block_rep[block] = state;
                slots[slot] = block + 1;
                block_of[state] = block;
                break;
            }

            uint32_t block = entry - 1;
            uint32_t rep = block_rep[block];
            uint32_t rep_start = dfa->acc_off[rep];
            uint32_t rep_count = dfa->acc_off[rep + 1] - rep_start;

            bool same = count == rep_count &&
                        (count == 0 || memcmp(rules, dfa->acc + rep_start, count * sizeof *rules) == 0);

            if (same) {
                block_of[state] = block;
                break;
            }
        }
    }

    free(slots);
    free(block_rep);
    return block_count;
}


/* Inverse transition CSR over byte classes: for target state `t` and byte class `c`,
   inv_src[inv_off[t * class_count + c] .. inv_off[t * class_count + c + 1]) lists all source
   states `s` with dfa->next[s * 256 + representative[c]] == t. */
static void build_inverse_transitions(const Dfa *dfa, const unsigned *representative,
                                      uint32_t class_count, uint32_t **out_off,
                                      uint32_t **out_src) {
    uint32_t nstates = dfa->nstates;
    size_t total_edges = (size_t)nstates * class_count;
    uint32_t *inv_off = xcalloc(total_edges + 1, sizeof *inv_off);
    uint32_t *inv_src = xrealloc(NULL, total_edges * sizeof *inv_src);

    for (uint32_t state = 0; state < nstates; state++) {
        const uint32_t *row = dfa->next + (size_t)state * 256;

        for (uint32_t byte_class = 0; byte_class < class_count; byte_class++) {
            uint32_t target = row[representative[byte_class]];

            inv_off[(size_t)target * class_count + byte_class + 1]++;
        }
    }

    for (size_t index = 0; index < total_edges; index++) {
        inv_off[index + 1] += inv_off[index];
    }

    uint32_t *cursor = xrealloc(NULL, total_edges * sizeof *cursor);

    memcpy(cursor, inv_off, total_edges * sizeof *cursor);

    for (uint32_t state = 0; state < nstates; state++) {
        const uint32_t *row = dfa->next + (size_t)state * 256;

        for (uint32_t byte_class = 0; byte_class < class_count; byte_class++) {
            uint32_t target = row[representative[byte_class]];
            size_t slot = (size_t)target * class_count + byte_class;

            inv_src[cursor[slot]++] = state;
        }
    }

    free(cursor);
    *out_off = inv_off;
    *out_src = inv_src;
}


/* Rebuilds `dfa` from the final equivalence classes in canonical BFS order from dfa->start,
   keeping dead state 0 at index 0 and dropping any unreachable classes. */
static void rebuild_minimized_dfa(Dfa *dfa, const uint32_t *block_of, const uint32_t *elems,
                                  const uint32_t *first, uint32_t block_count) {
    uint32_t *remap = xrealloc(NULL, block_count * sizeof *remap);
    uint32_t *rep_state = xrealloc(NULL, block_count * sizeof *rep_state);
    uint32_t *queue = xrealloc(NULL, block_count * sizeof *queue);

    for (uint32_t block = 0; block < block_count; block++) {
        remap[block] = UINT32_MAX;
    }

    uint32_t dead_block = block_of[0];
    uint32_t start_block = block_of[dfa->start];

    remap[dead_block] = 0;
    rep_state[0] = 0;

    uint32_t new_nstates = 1;
    uint32_t qhead = 0;
    uint32_t qtail = 0;

    if (start_block != dead_block) {
        remap[start_block] = new_nstates;
        rep_state[new_nstates] = dfa->start;
        queue[qtail++] = start_block;
        new_nstates++;
    }

    while (qhead < qtail) {
        uint32_t block = queue[qhead++];
        uint32_t old_state = elems[first[block]];
        const uint32_t *row = dfa->next + (size_t)old_state * 256;

        for (unsigned byte = 0; byte < 256; byte++) {
            uint32_t next_block = block_of[row[byte]];

            if (remap[next_block] == UINT32_MAX) {
                remap[next_block] = new_nstates;
                rep_state[new_nstates] = elems[first[next_block]];
                queue[qtail++] = next_block;
                new_nstates++;
            }
        }
    }

    uint32_t *new_next = xrealloc(NULL, (size_t)new_nstates * 256 * sizeof *new_next);
    uint32_t *new_acc_off = xrealloc(NULL, (new_nstates + 1) * sizeof *new_acc_off);
    VEC(uint16_t) new_acc = { 0 };

    for (uint32_t state = 0; state < new_nstates; state++) {
        uint32_t old_state = rep_state[state];
        const uint32_t *old_row = dfa->next + (size_t)old_state * 256;
        uint32_t *new_row = new_next + (size_t)state * 256;

        for (unsigned byte = 0; byte < 256; byte++) {
            new_row[byte] = remap[block_of[old_row[byte]]];
        }

        new_acc_off[state] = (uint32_t)new_acc.n;

        for (uint32_t index = dfa->acc_off[old_state]; index < dfa->acc_off[old_state + 1];
             index++) {
            VPUSH(new_acc, dfa->acc[index]);
        }
    }

    new_acc_off[new_nstates] = (uint32_t)new_acc.n;

    free(dfa->next);
    free(dfa->acc_off);
    free(dfa->acc);

    dfa->next = new_next;
    dfa->acc_off = new_acc_off;
    dfa->acc = new_acc.v;
    dfa->nstates = new_nstates;
    dfa->start = remap[start_block];

    free(remap);
    free(rep_state);
    free(queue);
}


void dfa_minimize(Dfa *dfa) {
    uint32_t nstates = dfa->nstates;

    if (nstates <= 1) {
        return;
    }

    unsigned representative[256];
    uint32_t class_count = dfa_byte_classes(dfa, representative);

    uint32_t *block_of = xrealloc(NULL, nstates * sizeof *block_of);
    uint32_t block_count = initial_accept_partition(dfa, block_of);

    uint32_t *elems = xrealloc(NULL, nstates * sizeof *elems);
    uint32_t *loc = xrealloc(NULL, nstates * sizeof *loc);
    uint32_t *first = xcalloc(nstates, sizeof *first);
    uint32_t *past = xcalloc(nstates, sizeof *past);

    for (uint32_t state = 0; state < nstates; state++) {
        past[block_of[state]]++;
    }

    uint32_t offset = 0;

    for (uint32_t block = 0; block < block_count; block++) {
        first[block] = offset;
        offset += past[block];
        past[block] = first[block];
    }

    for (uint32_t state = 0; state < nstates; state++) {
        uint32_t block = block_of[state];
        uint32_t position = past[block]++;

        elems[position] = state;
        loc[state] = position;
    }

    if (block_count > 1) {
        uint32_t *inv_off = NULL;
        uint32_t *inv_src = NULL;

        build_inverse_transitions(dfa, representative, class_count, &inv_off, &inv_src);

        uint32_t *mark = xcalloc(nstates, sizeof *mark);
        uint32_t *touched = xrealloc(NULL, nstates * sizeof *touched);
        uint32_t *worklist = xrealloc(NULL, nstates * sizeof *worklist);
        uint32_t *split_buf = xrealloc(NULL, nstates * sizeof *split_buf);
        uint32_t work_head = 0;
        uint32_t work_tail = 0;

        /* Skip the largest initial block: refining against all other blocks suffices. */
        uint32_t largest = 0;

        for (uint32_t block = 1; block < block_count; block++) {
            if (past[block] - first[block] > past[largest] - first[largest]) {
                largest = block;
            }
        }

        for (uint32_t block = 0; block < block_count; block++) {
            if (block != largest) {
                worklist[work_tail++] = block;
            }
        }

        while (work_head < work_tail) {
            uint32_t splitter = worklist[work_head++];
            uint32_t split_len = past[splitter] - first[splitter];

            memcpy(split_buf, elems + first[splitter], split_len * sizeof *split_buf);

            for (uint32_t byte_class = 0; byte_class < class_count; byte_class++) {
                uint32_t touched_count = 0;

                for (uint32_t index = 0; index < split_len; index++) {
                    uint32_t target = split_buf[index];
                    size_t slot = (size_t)target * class_count + byte_class;

                    for (uint32_t edge = inv_off[slot]; edge < inv_off[slot + 1]; edge++) {
                        uint32_t source = inv_src[edge];
                        uint32_t block = block_of[source];
                        uint32_t pos = loc[source];
                        uint32_t pivot = first[block] + mark[block];

                        if (pos >= pivot) {
                            if (mark[block] == 0) {
                                touched[touched_count++] = block;
                            }

                            uint32_t swapped = elems[pivot];

                            elems[pos] = swapped;
                            loc[swapped] = pos;
                            elems[pivot] = source;
                            loc[source] = pivot;
                            mark[block]++;
                        }
                    }
                }

                for (uint32_t index = 0; index < touched_count; index++) {
                    uint32_t block = touched[index];
                    uint32_t hit = mark[block];
                    uint32_t size = past[block] - first[block];

                    mark[block] = 0;

                    if (hit == 0 || hit == size) {
                        continue;
                    }

                    uint32_t new_block = block_count++;

                    /* Keep the larger half in `block` and put the smaller half in `new_block`
                       so pushing `new_block` satisfies Hopcroft's invariant whether or not
                       `block` is currently in the worklist. */
                    if (hit <= size - hit) {
                        first[new_block] = first[block];
                        past[new_block] = first[block] + hit;
                        first[block] = first[block] + hit;
                    } else {
                        first[new_block] = first[block] + hit;
                        past[new_block] = past[block];
                        past[block] = first[block] + hit;
                    }

                    for (uint32_t pos = first[new_block]; pos < past[new_block]; pos++) {
                        block_of[elems[pos]] = new_block;
                    }

                    worklist[work_tail++] = new_block;
                }
            }
        }

        free(inv_off);
        free(inv_src);
        free(mark);
        free(touched);
        free(worklist);
        free(split_buf);
    }

    rebuild_minimized_dfa(dfa, block_of, elems, first, block_count);

    free(block_of);
    free(elems);
    free(loc);
    free(first);
    free(past);
}


void dfa_live_states(const Dfa *dfa, const bool *accepting, bool *live) {
    uint32_t nstates = dfa->nstates;

    memset(live, 0, nstates * sizeof *live);

    if (nstates <= 1) {
        return;
    }

    /* Reverse adjacency list: predecessors[to] holds states `from > 0` with an edge to `to > 0`. */
    typedef VEC(uint32_t) StateList;

    StateList *predecessors = xcalloc(nstates, sizeof *predecessors);

    for (uint32_t state = 1; state < nstates; state++) {
        const uint32_t *row = dfa->next + (size_t)state * 256;

        for (unsigned byte = 0; byte < 256; byte++) {
            uint32_t target = row[byte];

            if (target == 0) {
                continue;
            }

            StateList *list = &predecessors[target];

            if (list->n == 0 || list->v[list->n - 1] != state) {
                VPUSH(*list, state);
            }
        }
    }

    uint32_t *queue = xrealloc(NULL, nstates * sizeof *queue);
    uint32_t head = 0;
    uint32_t tail = 0;

    for (uint32_t state = 1; state < nstates; state++) {
        if (accepting[state]) {
            live[state] = true;
            queue[tail++] = state;
        }
    }

    while (head < tail) {
        uint32_t current = queue[head++];
        const StateList *list = &predecessors[current];

        for (size_t index = 0; index < list->n; index++) {
            uint32_t previous = list->v[index];

            if (!live[previous]) {
                live[previous] = true;
                queue[tail++] = previous;
            }
        }
    }

    for (uint32_t state = 0; state < nstates; state++) {
        free(predecessors[state].v);
    }

    free(predecessors);
    free(queue);
}
