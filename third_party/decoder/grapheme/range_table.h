/**
 * Range tables: the shape of the generated lookup tables, and their lookup.
 *
 * A property read per code point on a hot path (General_Category, the break
 * properties, ccc and the Quick_Checks, Bidi_Class, Script, ...) is a code
 * point trie, read by cp_trie_get (below). Otherwise a table is a sorted
 * array of non-overlapping [start, end] code point ranges:
 * membership only (range_t) or each with a value (range_value_t); a pair
 * table is a sorted array of (first, second) records. The generators write
 * them; this header owns the types and the one lookup (binary search) each
 * kind goes through: RANGE_INDEX / range_value_lookup, PAIR_TABLE_CONTAINS,
 * and KEYED_INDEX for a table sorted by a leading uint32_t key. The generated
 * hash tables (open addressing, linear probing) share their hash, lut_hash.
 * It depends on nothing: no SIMD, no Unicode data.
 */

#ifndef DECODER_RANGE_TABLE_H
#define DECODER_RANGE_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* A range of a set (membership only). */
typedef struct {
    uint32_t start;
    uint32_t end;
} range_t;

typedef struct {
    uint32_t start;
    uint32_t end;
    uint32_t value;
} range_value_t;

/**
 * Index of the record holding cp in a sorted array of non-overlapping range
 * records of `stride` bytes, or count when none does. Every generated range
 * record begins with `uint32_t start, end` (range_t, range_value_t, the IDNA
 * and numeric tables), so this one search serves them
 * all; the fields are read with memcpy, not through a foreign struct type.
 * Use RANGE_INDEX(array, count, cp).
 */
static inline size_t range_index(const void *records, size_t count, size_t stride, uint32_t cp) {
    const unsigned char *base = (const unsigned char *)records;
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const unsigned char *rec = base + mid * stride;
        uint32_t start, end;
        memcpy(&start, rec, sizeof(start));
        if (cp < start) {
            hi = mid;
            continue;
        }
        memcpy(&end, rec + sizeof(start), sizeof(end));
        if (cp > end)
            lo = mid + 1;
        else
            return mid;
    }
    return count;
}

#define RANGE_INDEX(array, count, cp) range_index((array), (count), sizeof *(array), (cp))

/**
 * Whether a sorted array of pair records of `stride` bytes, each beginning
 * with `uint32_t first, second` (the variation sequence tables), holds
 * (first, second). Binary search, fields read with memcpy as above.
 */
static inline bool pair_table_contains(const void *records, size_t count, size_t stride,
                                       uint32_t first, uint32_t second) {
    const unsigned char *base = (const unsigned char *)records;
    uint64_t key = ((uint64_t)first << 32) | second;
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t a, b;
        memcpy(&a, base + mid * stride, sizeof(a));
        memcpy(&b, base + mid * stride + sizeof(a), sizeof(b));
        uint64_t at = ((uint64_t)a << 32) | b;
        if (at == key)
            return true;
        if (at < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return false;
}

#define PAIR_TABLE_CONTAINS(array, count, first, second) \
    pair_table_contains((array), (count), sizeof *(array), (first), (second))

/** The value of the range holding cp, or default_value when none does. */
static inline uint32_t range_value_lookup(const range_value_t *ranges, size_t count, uint32_t cp,
                                          uint32_t default_value) {
    size_t i = RANGE_INDEX(ranges, count, cp);
    return i < count ? ranges[i].value : default_value;
}

/**
 * Index of the record whose leading uint32_t (a code point, or a packed key)
 * is key, in an array of `stride`-byte records sorted by it; count when none
 * is. Use KEYED_INDEX(array, count, key).
 */
static inline size_t keyed_index(const void *records, size_t count, size_t stride, uint32_t key) {
    const unsigned char *base = (const unsigned char *)records;
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t at;
        memcpy(&at, base + mid * stride, sizeof at);
        if (at == key)
            return mid;
        if (at < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return count;
}

#define KEYED_INDEX(array, count, key) keyed_index((array), (count), sizeof *(array), (key))

/**
 * The hash of the generated hash tables: FNV-1a over the key, 16 bits at a
 * time, from the table's seed. It must be scripts/ucd_common.py's fnv_hash.
 * A lookup starts at hash % size and probes at most the table's max_probe
 * slots further. (The composition table has its own: normalization/compose.c.)
 */
#define LUT_FNV_PRIME 0x01000193u
static inline uint32_t lut_hash_step(uint32_t h, uint32_t key) {
    h = (h ^ (key & 0xFFFFu)) * LUT_FNV_PRIME;
    return (h ^ (key >> 16)) * LUT_FNV_PRIME;
}
static inline uint32_t lut_hash(uint32_t seed, uint32_t key) {
    return lut_hash_step(seed, key);
}

/**
 * The value of cp in a code point trie (Unicode §5.1.2 "Multistage tables";
 * built by scripts/ucd_common.py trie_build, which holds the same shifts):
 * l1[cp >> 10] is the offset of an index block in l2, its entry
 * (cp >> 4) & 63 the offset of a data block in data, and cp & 15 the value
 * in it. Three loads, no branch on the data; out_of_range for cp past
 * U+10FFFF. Use CP_TRIE_GET(name, cp, out_of_range) for the generated
 * name_l1, name_l2 and name_data.
 */
#define CP_TRIE_SHIFT_L1 10
#define CP_TRIE_SHIFT_L2 4
static inline uint32_t cp_trie_get(const uint16_t *l1, const uint16_t *l2, const uint8_t *data,
                                   uint32_t cp, uint32_t out_of_range) {
    if (cp > 0x10FFFF)
        return out_of_range;
    uint32_t block = l2[l1[cp >> CP_TRIE_SHIFT_L1] +
                        ((cp >> CP_TRIE_SHIFT_L2) & ((1u << (CP_TRIE_SHIFT_L1 - CP_TRIE_SHIFT_L2)) - 1))];
    return data[block + (cp & ((1u << CP_TRIE_SHIFT_L2) - 1))];
}

#define CP_TRIE_GET(name, cp, out_of_range) \
    cp_trie_get(name##_l1, name##_l2, name##_data, (cp), (out_of_range))

/** cp_trie_get for a trie of 16-bit values (CP_TRIE_GET16). */
static inline uint32_t cp_trie_get16(const uint16_t *l1, const uint16_t *l2, const uint16_t *data,
                                     uint32_t cp, uint32_t out_of_range) {
    if (cp > 0x10FFFF)
        return out_of_range;
    uint32_t block = l2[l1[cp >> CP_TRIE_SHIFT_L1] +
                        ((cp >> CP_TRIE_SHIFT_L2) & ((1u << (CP_TRIE_SHIFT_L1 - CP_TRIE_SHIFT_L2)) - 1))];
    return data[block + (cp & ((1u << CP_TRIE_SHIFT_L2) - 1))];
}

#define CP_TRIE_GET16(name, cp, out_of_range) \
    cp_trie_get16(name##_l1, name##_l2, name##_data, (cp), (out_of_range))

#endif /* DECODER_RANGE_TABLE_H */
