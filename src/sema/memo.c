/*
 * memo.c
 *
 * Open-addressed `(first, second) -> uint32_t` hash memoization table (`PairMemo`).
 *
 * Caches file-invariant answers over pairs of 32-bit ids while a single file is bound (such as
 * `(owner_type, member_name)` in `associated_of`, `(type_name, protocol_name)` in
 * `type_reaches_name`, and `(module_kind, decl_index)` in `add_place_from`).
 *
 * Keys are stored as `chain_key(first, second) + 1` (`0` marks an empty slot), with load factor
 * kept at most 1/2. Out-of-memory during `pair_memo_put` leaves the existing table intact and
 * simply skips caching the new entry.
 */

#include "internal.h"


static size_t find_slot(const PairMemo *memo, uint64_t key) {
    size_t slot = (size_t)((key * 0x9E3779B97F4A7C15ull) >> 20) & memo->mask;

    while (memo->keys[slot] != 0 && memo->keys[slot] != key + 1) {
        slot = (slot + 1) & memo->mask;
    }

    return slot;
}


/* Ensures room for one additional entry while keeping load factor <= 1/2. */
static bool ensure_room(PairMemo *memo) {
    if (memo->keys != NULL && 2 * (memo->n + 1) <= memo->mask + 1) {
        return true;
    }

    size_t old_capacity = memo->keys != NULL ? memo->mask + 1 : 0;
    size_t new_capacity = old_capacity != 0 ? 2 * old_capacity : 256;

    uint64_t *keys = new_zeroed_array(new_capacity, sizeof *keys);
    uint32_t *values = new_zeroed_array(new_capacity, sizeof *values);
    if (keys == NULL || values == NULL) {
        free(keys);
        free(values);
        return false;
    }

    PairMemo grown = {
        .keys = keys,
        .values = values,
        .mask = new_capacity - 1,
        .n = memo->n
    };

    for (size_t i = 0; i < old_capacity; i++) {
        if (memo->keys[i] != 0) {
            size_t slot = find_slot(&grown, memo->keys[i] - 1);
            grown.keys[slot] = memo->keys[i];
            grown.values[slot] = memo->values[i];
        }
    }

    pair_memo_free(memo);
    *memo = grown;
    return true;
}


bool pair_memo_get(const PairMemo *memo, uint32_t first, uint32_t second, uint32_t *value) {
    if (memo->keys == NULL) {
        return false;
    }

    size_t slot = find_slot(memo, chain_key(first, second));
    if (memo->keys[slot] == 0) {
        return false;
    }

    *value = memo->values[slot];
    return true;
}


void pair_memo_put(PairMemo *memo, uint32_t first, uint32_t second, uint32_t value) {
    if (!ensure_room(memo)) {
        return;
    }

    uint64_t key = chain_key(first, second);
    size_t slot = find_slot(memo, key);
    if (memo->keys[slot] == 0) {
        memo->n++;
    }

    memo->keys[slot] = key + 1;
    memo->values[slot] = value;
}


void pair_memo_free(PairMemo *memo) {
    free(memo->keys);
    free(memo->values);
    *memo = (PairMemo) { 0 };
}
