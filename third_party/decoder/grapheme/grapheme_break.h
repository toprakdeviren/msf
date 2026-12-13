/**
 * @file grapheme_break.h
 * @brief Property value enums for UAX #29 grapheme cluster segmentation.
 *
 * Kept apart from boundaries.h so the standalone grapheme module
 * (`make grapheme`) and its generated table (lut_grapheme.c) need nothing
 * from the word / sentence / line machinery. boundaries.h includes it.
 */
#ifndef DECODER_GRAPHEME_BREAK_H
#define DECODER_GRAPHEME_BREAK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Grapheme_Cluster_Break values (UAX #29), plus Extended_Pictographic, which
// is a separate emoji property but never co-occurs with a non-Other GCB value
// (the table generator enforces this).
typedef enum {
    GCB_OTHER = 0,
    GCB_CR = 1,
    GCB_LF = 2,
    GCB_CONTROL = 3,
    GCB_EXTEND = 4,
    GCB_ZWJ = 5,
    GCB_REGIONAL_INDICATOR = 6,
    GCB_PREPEND = 7,
    GCB_SPACINGMARK = 8,
    GCB_L = 9,
    GCB_V = 10,
    GCB_T = 11,
    GCB_LV = 12,
    GCB_LVT = 13,
    GCB_EXTENDED_PICTOGRAPHIC = 14,
    // Not a Grapheme_Cluster_Break value: GCB=Other code points that are
    // InCB=Linker or InCB=Extend (U+1CF5, U+1CF6, U+11A3A in 18.0; the
    // generator finds them). No pair rule names Other, so the rules read it
    // as Other; GB9c's run goes through them (grapheme.c).
    GCB_OTHER_INCB = 15
} grapheme_break_property_t;

// Indic_Conjunct_Break (DerivedCoreProperties.txt), used by GB9c.
typedef enum {
    INCB_NONE = 0,
    INCB_LINKER = 1,
    INCB_CONSONANT = 2,
    INCB_EXTEND = 3
} indic_conjunct_break_property_t;

// What other modules ask the grapheme module (grapheme.c): the regex
// provider's \X / \b{g} over its window.
/*
 * decoder_is_grapheme_boundary for a window text[0, len) of a longer text:
 * 1 boundary, 0 not, -1 when the answer needs earlier text: it depends on
 * text before text[0] (text_start false: the window does not begin the text;
 * an RI run, GB9c or GB11 reached it). pos == len counts as a boundary: pass a window that goes
 * past pos unless it ends the text.
 */
int grapheme_boundary_in_window(const uint32_t *text, size_t len, size_t pos, bool text_start);

#endif  // DECODER_GRAPHEME_BREAK_H
