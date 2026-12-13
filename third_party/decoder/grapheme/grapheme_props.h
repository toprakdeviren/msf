#ifndef DECODER_GRAPHEME_PROPS_H
#define DECODER_GRAPHEME_PROPS_H

/**
 * @file grapheme_props.h
 * @brief Property lookup and internal interface of the grapheme module.
 *
 * This header is the dependency boundary of the standalone grapheme module
 * (`make grapheme`). The files the module may use are grapheme_FILES in the
 * Makefile: the C standard library, grapheme_break.h, the generated
 * lut_grapheme.h, and compiler.h, hangul.h, output_rule.h and range_table.h. No simd.h,
 * workspace.h, character_database.h, or word / sentence / line headers: the
 * module build copies those files to one directory and compiles them there,
 * so a stray include fails to compile (and make check-module-grapheme fails)
 * instead of quietly pulling the rest of the library in.
 *
 * Module layout:
 *
 *   grapheme_props.h             property lookup, pair rules GB3–GB9b
 *   grapheme.c                   context rules GB9c, GB11, GB12/13, GB999;
 *                                scalar + props
 *   grapheme_api.c               public count / find / iterate / next / prev
 *   grapheme_bulk.c              full build: SIMD property fill into the
 *                                workspace, ASCII prefix through bulk.h
 *   grapheme_bulk_standalone.c   standalone build: no bulk acceleration
 *
 * Exactly one of the two grapheme_bulk*.c files is linked. Both implement the
 * two hooks declared at the bottom of this file; the rule code is shared.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "grapheme_break.h"
#include "lut_grapheme.h"

#include "compiler.h"
#include "hangul.h"
#include "output_rule.h" /* boundary_push */
#include "range_table.h"

/**
 * @brief Grapheme_Cluster_Break (+ Extended_Pictographic) of a code point.
 */
static inline grapheme_break_property_t get_grapheme_break_property(uint32_t cp) {
    if (cp < 128) {
        return (grapheme_break_property_t)ascii_grapheme_table[cp];
    }

    // Precomposed Hangul: computed (§3.12, core/hangul.h); the table holds the
    // same values, but a one-off lookup is ~4x slower than the arithmetic.
    if (hangul_is_syllable(cp)) {
        return hangul_syllable_is_lv(cp) ? GCB_LV : GCB_LVT;
    }

    return (grapheme_break_property_t)CP_TRIE_GET(grapheme_break_trie, cp, GCB_OTHER);
}

/**
 * @brief Indic_Conjunct_Break of a code point (GB9c).
 */
static inline indic_conjunct_break_property_t get_indic_conjunct_break_property(uint32_t cp) {
    if (cp < 128) {
        return INCB_NONE;
    }

    return (indic_conjunct_break_property_t)CP_TRIE_GET(indic_conjunct_break_trie, cp, INCB_NONE);
}

/**
 * @brief Test whether a grapheme property is a control boundary class.
 */
static inline bool is_grapheme_control_property(grapheme_break_property_t prop) {
    return prop == GCB_CR || prop == GCB_LF || prop == GCB_CONTROL;
}

/** What the pair rules that see only two properties say (UAX #29 GB3–GB9b). */
typedef enum {
    GRAPHEME_PAIR_BREAK,   /**< GB4, GB5 */
    GRAPHEME_PAIR_CLUSTER, /**< GB3, GB6–GB9b */
    GRAPHEME_PAIR_CONTEXT  /**< undecided: GB9c, GB11, GB12/13 look further, else GB999 */
} grapheme_pair_t;

/**
 * @brief The context-free pair rules, in the order UAX #29 applies them.
 *
 * The one place GB3–GB9b are written. ASCII has only CR, LF, Control and
 * Other, and no context rule applies to an ASCII pair, so for two ASCII
 * code points CONTEXT means a break (GB999).
 */
static inline grapheme_pair_t grapheme_pair_rule(grapheme_break_property_t prev,
                                                 grapheme_break_property_t curr) {
    if (prev == GCB_CR && curr == GCB_LF)
        return GRAPHEME_PAIR_CLUSTER;  // GB3
    if (is_grapheme_control_property(prev) || is_grapheme_control_property(curr))
        return GRAPHEME_PAIR_BREAK;  // GB4, GB5
    if (prev == GCB_L &&
        (curr == GCB_L || curr == GCB_V || curr == GCB_LV ||
         curr == GCB_LVT))
        return GRAPHEME_PAIR_CLUSTER;  // GB6
    if ((prev == GCB_LV || prev == GCB_V) &&
        (curr == GCB_V || curr == GCB_T))
        return GRAPHEME_PAIR_CLUSTER;  // GB7
    if ((prev == GCB_LVT || prev == GCB_T) && curr == GCB_T)
        return GRAPHEME_PAIR_CLUSTER;  // GB8
    if (curr == GCB_EXTEND || curr == GCB_ZWJ ||
        curr == GCB_SPACINGMARK || prev == GCB_PREPEND)
        return GRAPHEME_PAIR_CLUSTER;  // GB9, GB9a, GB9b
    return GRAPHEME_PAIR_CONTEXT;
}

/* UAX #29 Table 2: Grapheme_Cluster_Break=CR is U+000D alone, LF is U+000A. */
#define GRAPHEME_CR_CODE_POINT 0x000Du
#define GRAPHEME_LF_CODE_POINT 0x000Au

/**
 * True when there is a boundary between two ASCII code points: the pair rule
 * on their properties. ASCII carries only CR, LF, Control and Other, and of
 * the rules above only GB3 joins two of those (GB6–GB9b need Hangul, Extend,
 * ZWJ, SpacingMark or Prepend), so this is GB3 on the code points (CR and LF
 * are one code point each). The grapheme test checks it equals
 * grapheme_pair_rule for all 128 × 128 ASCII pairs.
 */
static inline bool grapheme_ascii_pair_breaks(uint32_t prev, uint32_t curr) {
    return !(prev == GRAPHEME_CR_CODE_POINT && curr == GRAPHEME_LF_CODE_POINT);
}

// =============================================================================
// Rule engine (grapheme.c)
// =============================================================================

size_t find_next_grapheme_boundary(const uint32_t *text, size_t len, size_t start);

/* The boundaries after `from` (a boundary, < len) through len, with the
 * property array or (NULL) without, as boundary_push stores them (boundaries
 * NULL with cap 0: counted only). */
void grapheme_props_collect(const uint32_t *text, const grapheme_break_property_t *props,
                            size_t from, size_t len, size_t *boundaries, size_t cap,
                            size_t *count);

// =============================================================================
// Collection (grapheme_api.c)
// =============================================================================

/**
 * @brief Append the grapheme boundaries after position 0 (…, len) to `boundaries`
 *        with boundary_push.
 */
void grapheme_collect_boundaries(const uint32_t *text, size_t len, size_t *boundaries,
                                 size_t boundaries_cap, size_t *count);

// =============================================================================
// Bulk hooks — grapheme_bulk.c (full) or grapheme_bulk_standalone.c
// =============================================================================

/**
 * @brief Length of the ASCII prefix of `text`: the index of the first code
 *        point >= 0x80, or len.
 */
size_t grapheme_bulk_ascii_prefix(const uint32_t *text, size_t len);

/**
 * @brief Precomputed per-code-point properties for `text`, or NULL.
 *
 * NULL means "use the scalar lookup path", which is always correct. A non-NULL
 * array lives in the thread's workspace scratch buffer: it stays valid until
 * the next use of that buffer on the same thread (this hook, the word and
 * sentence property arrays of utils.h, normalization). A caller holding it
 * calls none of those.
 */
const grapheme_break_property_t *grapheme_bulk_props(const uint32_t *text, size_t len);

#endif  // DECODER_GRAPHEME_PROPS_H
