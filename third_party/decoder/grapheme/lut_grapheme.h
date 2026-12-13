// AUTO-GENERATED FILE — DO NOT EDIT MANUALLY
// Generator: scripts/generate_boundary_tables.py

#ifndef LUT_GRAPHEME_H
#define LUT_GRAPHEME_H

#include <stddef.h>
#include <stdint.h>
#include "grapheme_break.h"
#include "range_table.h"

#ifdef __cplusplus
extern "C" {
#endif

// Grapheme_Cluster_Break (+ Extended_Pictographic) for U+0000..U+007F
extern const uint8_t ascii_grapheme_table[128];

// Grapheme_Cluster_Break (+ Extended_Pictographic): code point trie (CP_TRIE_GET)
extern const uint16_t grapheme_break_trie_l1[];
extern const uint16_t grapheme_break_trie_l2[];
extern const uint8_t grapheme_break_trie_data[];

// Indic_Conjunct_Break (GB9c): code point trie
extern const uint16_t indic_conjunct_break_trie_l1[];
extern const uint16_t indic_conjunct_break_trie_l2[];
extern const uint8_t indic_conjunct_break_trie_data[];

// The first InCB=Consonant code point: GB9c ends at one, so below it never applies.
#define INCB_CONSONANT_FIRST 0x0915u
// The first InCB=Linker code point: GB9c's run begins at one.
#define INCB_LINKER_FIRST 0x094Du

#ifdef __cplusplus
}
#endif

#endif /* LUT_GRAPHEME_H */
