#ifndef DECODER_SCAN_INTERNAL_H
#define DECODER_SCAN_INTERNAL_H

/**
 * @file scan_internal.h
 * @brief Internal interface of the byte-set scan module.
 *
 * This header is the dependency boundary of the standalone scan module. It may
 * include only the C standard library and scan.h. No simd.h, workspace.h or
 * other library headers: the standalone build compiles the staged module files
 * with that directory as the only include path, so a stray include fails to
 * compile there.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scan.h"

/**
 * @brief Bulk hook: scans whole blocks of `p[0..n)` with a vector backend.
 *
 * Full build (scan_bulk.c): the global SIMD dispatch. Standalone build
 * (scan_bulk_standalone.c): declines. A match reported here is exact (from
 * set->bytes / set->stop_non_ascii) and returned as is. Whatever the hook does
 * not cover is scanned by the generic path in scan.c (from set->ascii_mask).
 *
 * @param p    Bytes to scan.
 * @param n    Number of bytes.
 * @param set  Prepared set.
 * @param out  If a match is found: its offset. Otherwise: the number of bytes
 *             covered (a whole number of blocks; 0 when the hook declines).
 * @return true if a match was found in the covered blocks.
 */
bool scan_bulk_blocks(const uint8_t *p, size_t n, const decoder_byteset_t *set, size_t *out);

/**
 * @brief Bulk hook for mask-only sets: as scan_bulk_blocks(), from
 *        set->ascii_by_low_nibble and set->stop_non_ascii. Same `out` and
 *        return contract; the standalone build declines.
 */
bool scan_bulk_nibble_blocks(const uint8_t *p, size_t n, const decoder_byteset_t *set,
                             size_t *out);

#endif /* DECODER_SCAN_INTERNAL_H */
