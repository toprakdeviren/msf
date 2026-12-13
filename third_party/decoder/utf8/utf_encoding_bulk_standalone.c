/**
 * @file utf_encoding_bulk_standalone.c
 * @brief Bulk hooks for the UTF encoding module — standalone implementation.
 *
 * Linked only by the standalone utf8 module; the main build excludes
 * `*_standalone.c`. Plain scalar loops with the same results as the SIMD
 * dispatch. No hook decides validity: one gates the ASCII fast path, one
 * is a size upper bound for the strict core, and there is no bulk validator
 * (the strict core validates).
 */
#include "utf_encoding.h"

size_t utf8_bulk_ascii_prefix(const uint8_t *s, size_t len) {
    size_t i = 0;
    while (i < len && !(s[i] & 0x80))
        i++;
    return i;
}

size_t utf8_bulk_count(const uint8_t *s, size_t len) {
    size_t count = 0;
    for (size_t i = 0; i < len; i++) {
        count += (s[i] & 0xC0) != 0x80;
    }
    return count;
}

bool utf8_bulk_validate(const uint8_t *s, size_t len, bool *valid) {
    (void)s;
    (void)len;
    (void)valid;
    return false;
}
