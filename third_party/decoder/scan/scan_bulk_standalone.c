/**
 * @file scan_bulk_standalone.c
 * @brief Bulk hook for the scan module — standalone implementation.
 *
 * Linked only by the standalone scan module; the main build excludes
 * `*_standalone.c`. The hook declines, so decoder_scan_until() takes the
 * generic (SWAR + scalar) path in scan.c for the whole range.
 */
#include "scan_internal.h"

bool scan_bulk_blocks(const uint8_t *p, size_t n, const decoder_byteset_t *set, size_t *out) {
    (void)p;
    (void)n;
    (void)set;
    *out = 0;
    return false;
}

bool scan_bulk_nibble_blocks(const uint8_t *p, size_t n, const decoder_byteset_t *set,
                             size_t *out) {
    (void)p;
    (void)n;
    (void)set;
    *out = 0;
    return false;
}
