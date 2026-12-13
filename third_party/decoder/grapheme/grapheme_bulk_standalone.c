/**
 * @file grapheme_bulk_standalone.c
 * @brief Bulk hooks for the grapheme module — standalone implementation.
 *
 * Linked only by `make grapheme`; the main build excludes `*_standalone.c`.
 * The ASCII prefix is a plain loop; the properties hook declines, so the
 * cluster rules run on the scalar path of the same rule engine (grapheme.c)
 * the full library uses.
 */
#include "grapheme_props.h"

size_t grapheme_bulk_ascii_prefix(const uint32_t *text, size_t len) {
    size_t i = 0;
    while (text && i < len && text[i] < 0x80)
        i++;
    return i;
}

const grapheme_break_property_t *grapheme_bulk_props(const uint32_t *text, size_t len) {
    (void)text;
    (void)len;
    return NULL;
}
