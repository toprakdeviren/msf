/**
 * @file scan.c
 * @brief Byte-set scanning (scan.h): public API and the generic core.
 *
 * Shared verbatim by the full library and the standalone scan module. Vector
 * backends are reached only through the bulk hook (scan_internal.h); this file
 * never sees the SIMD dispatch.
 *
 * A backend returns the exact first match inside the whole blocks it covers;
 * decoder_scan_until() returns it as is. The generic path here scans
 * everything else (the tail, or the whole range when the hook declines) using
 * `ascii_mask`, which always holds the whole ASCII part of the set:
 *
 *   listed set (count <= DECODER_BYTESET_MAX, mask_only 0): SWAR words, one
 *     zero-byte test per listed byte, then a byte-by-byte confirmation; the
 *     vector hook is scan_bulk_blocks (compare against `bytes`);
 *   mask-only set (more members): a byte-by-byte mask test; the vector hook
 *     is scan_bulk_nibble_blocks (two nibble-table lookups per byte, from
 *     `ascii_by_low_nibble`).
 *
 * The mask-only generic loop is the plain one on purpose. Measured (2026-11-19,
 * #0106): a branchless eight-bytes-per-step loop was 25 % faster on long
 * arm64 scans but slower on short ones, and 1.8x slower on x86-64 (gcc,
 * Haswell) at every distance.
 *
 * The init functions fill the representations consistently.
 *
 * Compiler: GNU C or Clang (__builtin_popcountll / __builtin_ctzll in the
 * SWAR path); NOINLINE is compiler.h's.
 */
#include <string.h>

#include "scan_internal.h"
#include "compiler.h"

#define SCAN_ONES 0x0101010101010101ULL
#define SCAN_HIGHS 0x8080808080808080ULL

static inline bool byteset_has(const decoder_byteset_t *set, uint8_t b) {
    if (b >= 0x80) {
        return set->stop_non_ascii != 0;
    }
    return ((set->ascii_mask[b >> 6] >> (b & 63)) & 1u) != 0;
}

/*
 * Nonzero iff some byte of w is zero. Exact as a predicate; the bit positions
 * may include false positives above a real zero byte, so the position is
 * always confirmed byte by byte (this also keeps the code endian-neutral).
 */
static inline uint64_t has_zero_byte(uint64_t w) {
    return (w - SCAN_ONES) & ~w & SCAN_HIGHS;
}

/* Mask-only sets, generic path: every byte tested against the mask. Scans
   data[i..len). Kept out of line: inlined into decoder_scan_until() it made
   the listed path of the standalone module 40 % slower on 4-byte scans
   (measured, #0106). */
NOINLINE static size_t scan_mask_generic(const uint8_t *data, size_t len, size_t i,
                                const decoder_byteset_t *set) {
    for (; i < len; i++) {
        if (byteset_has(set, data[i])) {
            return i;
        }
    }
    return len;
}

/* Generic path: 8-byte SWAR words, then a scalar tail. Scans data[i..len). */
static size_t scan_generic(const uint8_t *data, size_t len, size_t i, const decoder_byteset_t *set) {
    size_t count = set->count <= DECODER_BYTESET_MAX ? set->count : DECODER_BYTESET_MAX;
    uint64_t pattern[DECODER_BYTESET_MAX];
    for (size_t k = 0; k < count; k++) {
        pattern[k] = (uint64_t)set->bytes[k] * SCAN_ONES;
    }
    const uint64_t high = set->stop_non_ascii ? SCAN_HIGHS : 0;

    for (; i + 8 <= len; i += 8) {
        uint64_t w;
        memcpy(&w, data + i, sizeof w);
        uint64_t hit = w & high;
        for (size_t k = 0; k < count; k++) {
            hit |= has_zero_byte(w ^ pattern[k]);
        }
        if (hit) {
            for (size_t j = 0; j < 8; j++) {
                if (byteset_has(set, data[i + j])) {
                    return i + j;
                }
            }
        }
    }
    for (; i < len; i++) {
        if (byteset_has(set, data[i])) {
            return i;
        }
    }
    return len;
}

decoder_status_t decoder_byteset_init(decoder_byteset_t *set, const uint8_t *bytes, size_t count,
                                      bool stop_non_ascii) {
    if (!set) {
        return DECODER_ERROR_INVALID_INPUT;
    }
    memset(set, 0, sizeof *set);

    if (count > 0 && !bytes) {
        return DECODER_ERROR_INVALID_INPUT;
    }
    if (count > DECODER_BYTESET_MAX) {
        return DECODER_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; i++) {
        if (bytes[i] >= 0x80) {
            return DECODER_ERROR_INVALID_ARGUMENT;
        }
    }

    for (size_t i = 0; i < count; i++) {
        uint8_t b = bytes[i];
        uint64_t bit = 1ULL << (b & 63);
        if (set->ascii_mask[b >> 6] & bit) {
            continue;
        }
        set->ascii_mask[b >> 6] |= bit;
        set->bytes[set->count++] = b;
    }
    set->stop_non_ascii = stop_non_ascii ? 1 : 0;
    return DECODER_SUCCESS;
}

decoder_status_t decoder_byteset_init_mask(decoder_byteset_t *set, const uint64_t ascii_mask[2],
                                           bool stop_non_ascii) {
    if (!set) {
        return DECODER_ERROR_INVALID_INPUT;
    }
    memset(set, 0, sizeof *set);
    if (!ascii_mask) {
        return DECODER_ERROR_INVALID_INPUT;
    }

    set->ascii_mask[0] = ascii_mask[0];
    set->ascii_mask[1] = ascii_mask[1];
    set->stop_non_ascii = stop_non_ascii ? 1 : 0;

    /* At most DECODER_BYTESET_MAX members: listed in ascending order (the form
       decoder_byteset_init gives the same set). More: the mask, plus the
       vector backends' table; an ASCII byte's high nibble is 0..7, so one bit
       per high nibble in a table indexed by the low nibble is exact. */
    unsigned members = (unsigned)__builtin_popcountll(ascii_mask[0]) +
                       (unsigned)__builtin_popcountll(ascii_mask[1]);
    set->mask_only = members > DECODER_BYTESET_MAX;
    for (unsigned w = 0; w < 2; w++) {
        for (uint64_t rest = ascii_mask[w]; rest != 0; rest &= rest - 1) {
            unsigned b = 64 * w + (unsigned)__builtin_ctzll(rest);
            if (set->mask_only) {
                set->ascii_by_low_nibble[b & 0x0F] |= (uint8_t)(1u << (b >> 4));
            } else {
                set->bytes[set->count++] = (uint8_t)b;
            }
        }
    }
    return DECODER_SUCCESS;
}

size_t decoder_scan_until(const uint8_t *data, size_t len, size_t pos,
                          const decoder_byteset_t *set) {
    if (!data || !set || pos >= len) {
        return len;
    }
    /* count == 0: the empty listed set, a set of only bytes >= 0x80, or a
       mask-only set (more than DECODER_BYTESET_MAX members, nothing listed).
       A listed non-empty set takes one test here. Branch hints and moving this
       block out of line were measured and made the listed path slower (#0106). */
    if (set->count == 0) {
        if (set->mask_only) {
            size_t off = 0;
            if (scan_bulk_nibble_blocks(data + pos, len - pos, set, &off)) {
                return pos + off;
            }
            return scan_mask_generic(data, len, pos + off, set);
        }
        if (!set->stop_non_ascii) {
            return len;
        }
    }

    size_t off = 0;
    if (scan_bulk_blocks(data + pos, len - pos, set, &off)) {
        return pos + off;
    }
    return scan_generic(data, len, pos + off, set);
}
