/*
 * dfa.c
 *
 * The automata the compiler made, run over the source.
 *
 * A mode's DFA chooses rules (select.c). The other DFAs answer smaller questions: where a line
 * break is (cursor.c), what comes before or after a match (guard.c), where a pattern first
 * matches inside a match, whether a span is one match (margin.c).
 *
 * State 0 is the dead state: no match goes on from it.
 */

#include "internal.h"


/* ============================================================
 * DFA MEMOIZATION
 * ============================================================ */

static size_t dfa_memo_hash(uint32_t tag, uint32_t state, uint32_t position) {
    uint64_t hash = ((uint64_t)position * 0x9E3779B97F4A7C15ULL)
                  ^ ((uint64_t)state * 0xBF58476D1CE4E5B9ULL)
                  ^ ((uint64_t)tag * 0x94D049BB133111EBULL);
    hash ^= hash >> 30;
    return (size_t)hash;
}


uint8_t dfa_memo_lookup(const DfaMemo *memo, uint32_t tag, uint32_t state, uint32_t position) {
    if (memo->entries == NULL) {
        return DFA_MEMO_EMPTY;
    }

    size_t mask = memo->cap - 1;
    size_t slot = dfa_memo_hash(tag, state, position) & mask;

    for (;;) {
        const DfaMemoEntry *entry = &memo->entries[slot];

        if (entry->verdict == DFA_MEMO_EMPTY) {
            return DFA_MEMO_EMPTY;
        }

        if (entry->position == position && entry->state == state && entry->tag == tag) {
            return entry->verdict;
        }

        slot = (slot + 1) & mask;
    }
}


static bool dfa_memo_grow(DfaMemo *memo) {
    size_t new_cap = memo->cap == 0 ? 4096 : memo->cap * 2;

    if (new_cap < memo->cap || new_cap > SIZE_MAX / sizeof(DfaMemoEntry)) {
        return false;
    }

    DfaMemoEntry *new_entries = calloc(new_cap, sizeof *new_entries);

    if (new_entries == NULL) {
        return false;
    }

    size_t mask = new_cap - 1;

    for (size_t index = 0; index < memo->cap; index++) {
        DfaMemoEntry entry = memo->entries[index];

        if (entry.verdict == DFA_MEMO_EMPTY) {
            continue;
        }

        size_t slot = dfa_memo_hash(entry.tag, entry.state, entry.position) & mask;

        while (new_entries[slot].verdict != DFA_MEMO_EMPTY) {
            slot = (slot + 1) & mask;
        }

        new_entries[slot] = entry;
    }

    free(memo->entries);
    memo->entries = new_entries;
    memo->cap = new_cap;
    return true;
}


void dfa_memo_insert(DfaMemo *memo, uint32_t tag, uint32_t state, uint32_t position, uint8_t verdict) {
    if (memo->insert_disabled) {
        return;
    }
    if (memo->count >= memo->cap / 2 && !dfa_memo_grow(memo)) {
        memo->insert_disabled = true;
        return;
    }

    size_t mask = memo->cap - 1;
    size_t slot = dfa_memo_hash(tag, state, position) & mask;

    for (;;) {
        DfaMemoEntry *entry = &memo->entries[slot];

        if (entry->verdict == DFA_MEMO_EMPTY) {
            *entry = (DfaMemoEntry) {
                .position = position,
                .state = state,
                .tag = tag,
                .verdict = verdict
            };
            memo->count++;
            return;
        }

        if (entry->position == position && entry->state == state && entry->tag == tag) {
            entry->verdict = verdict;
            return;
        }

        slot = (slot + 1) & mask;
    }
}


static bool dfa_matches_at_cached(
    Run *run,
    const MsfLexerDfa *dfa,
    uint32_t tag,
    uint32_t start
) {
    uint32_t state = dfa->start;
    uint32_t limit = run->source_length;
    bool has_memo = run->dfa_memo.entries != NULL;
    uint8_t verdict = DFA_MEMO_DEAD;
    uint32_t end_position = start;

    for (uint32_t position = start; position < limit; position++) {
        state = msf_lexer_dfa_step(dfa, state, run->source[position]);

        if (state == 0) {
            end_position = position;
            break;
        }

        if (dfa_accepts(dfa, state)) {
            verdict = DFA_MEMO_ALIVE;
            end_position = position + 1;
            break;
        }

        if (has_memo) {
            uint8_t cached = dfa_memo_lookup(&run->dfa_memo, tag, state, position + 1);

            if (cached != DFA_MEMO_EMPTY) {
                verdict = cached;
                end_position = position + 1;
                break;
            }
        }

        end_position = position + 1;
    }

    if (end_position - start >= DFA_MEMO_THRESHOLD) {
        uint32_t trace_state = dfa->start;

        for (uint32_t position = start; position < end_position && !run->dfa_memo.insert_disabled;
             position++) {
            trace_state = msf_lexer_dfa_step(dfa, trace_state, run->source[position]);

            if (trace_state == 0 || dfa_accepts(dfa, trace_state)) {
                break;
            }

            dfa_memo_insert(&run->dfa_memo, tag, trace_state, position + 1, verdict);
        }
    }

    return verdict == DFA_MEMO_ALIVE;
}


uint32_t dfa_first_match_start_cached(
    Run *run,
    int32_t dfa_index,
    uint32_t from,
    uint32_t to
) {
    const MsfLexerDfa *dfa = &run->tables->dfas[dfa_index];
    uint32_t tag = ((uint32_t)dfa_index << 1) | 1u;

    for (uint32_t position = from; position < to; position++) {
        if (dfa_matches_at_cached(run, dfa, tag, position)) {
            return position;
        }
    }

    return to;
}


uint32_t dfa_longest_match(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t start, uint32_t limit) {
    uint32_t state = dfa->start;
    uint32_t longest = 0;

    for (uint32_t position = start; position < limit; position++) {
        state = msf_lexer_dfa_step(dfa, state, source[position]);

        if (state == 0) {
            break;
        }

        if (dfa_accepts(dfa, state)) {
            longest = position + 1 - start;
        }
    }

    return longest;
}


/* Like dfa_longest_match, ignores an empty match. */
bool dfa_matches_at(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t start, uint32_t limit) {
    uint32_t state = dfa->start;

    for (uint32_t position = start; position < limit; position++) {
        state = msf_lexer_dfa_step(dfa, state, source[position]);
        if (state == 0) {
            break;
        }
        if (dfa_accepts(dfa, state)) {
            return true;
        }
    }

    return false;
}

uint32_t dfa_first_match_start(
    const MsfLexerDfa *dfa,
    const uint8_t *source,
    uint32_t from,
    uint32_t to,
    uint32_t limit
) {
    for (uint32_t position = from; position < to; position++) {
        if (dfa_matches_at(dfa, source, position, limit)) {
            return position;
        }
    }

    return to;
}


bool dfa_matches_whole(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t from, uint32_t to) {
    uint32_t state = dfa->start;

    for (uint32_t position = from; position < to; position++) {
        state = msf_lexer_dfa_step(dfa, state, source[position]);

        if (state == 0) {
            return false;
        }
    }

    return dfa_accepts(dfa, state);
}


bool dfa_matches_before(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t start, bool anchored) {
    uint32_t state = dfa->start;

    for (uint32_t position = start; position > 0; position--) {
        state = msf_lexer_dfa_step(dfa, state, source[position - 1]);

        if (state == 0) {
            return false;
        }

        if (!anchored && dfa_accepts(dfa, state)) {
            return true;
        }
    }

    return anchored && dfa_accepts(dfa, state);
}
