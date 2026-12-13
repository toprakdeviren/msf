/**
 * @file grapheme.c
 * @brief UAX #29 grapheme cluster boundary detection.
 *
 * This file owns the actual grapheme-boundary predicate and the forward
 * scanner used by iterators, counters, and bulk boundary collection.
 *
 * The implementation is organized around one core question:
 *   "Does the pair around position `pos` stay inside the same cluster?"
 *
 * Most rules are pair-local and can be answered from adjacent
 * Grapheme_Cluster_Break properties. The context-heavy cases are isolated into
 * a few helpers:
 *
 *   matches_indic_conjunct_rule()         -- GB9c
 *   matches_extended_pictographic_rule()  -- GB11
 *   count_preceding_regional_indicators() -- GB12 / GB13
 *
 * Entry points:
 *   find_next_grapheme_boundary()         -- scalar forward scanner
 *   grapheme_props_collect()             -- every boundary, over precomputed props
 *   decoder_is_grapheme_boundary()        -- one-off stateless predicate
 *   grapheme_boundary_in_window()         -- the predicate over a window of a
 *                                            longer text (the regex provider):
 *                                            1 / 0, or -1 when the answer
 *                                            depends on text before the window
 *
 * Bulk callers use the props scanner with a property array obtained from
 * grapheme_bulk_props() (see grapheme_props.h). One-off queries stay on the
 * direct lookup path to avoid building the array.
 *
 * This file is part of the standalone grapheme module: it may include only
 * grapheme_props.h and the public grapheme.h.
 */
#include "grapheme_props.h"
#include "grapheme.h"

/* The Grapheme_Cluster_Break property at idx: from props when the caller has
 * them, else looked up in text. Each rule below is written once over it. */
static inline grapheme_break_property_t grapheme_prop_at(const uint32_t *text,
                                                         const grapheme_break_property_t *props,
                                                         size_t idx) {
    return props ? props[idx] : get_grapheme_break_property(text[idx]);
}

/*
 * The Regional_Indicator code points right before pos, counted back to stop.
 * Only the parity matters (GB12/13). stop is a known boundary: an RI run
 * crossing it has an even count before it, so counting from there keeps the
 * parity and bounds the walk to the cluster (the scanner); the one-off
 * predicate passes 0. *needs_earlier_text (may be NULL) is set when the run
 * goes back to stop: with stop 0, the parity depends on text before text[0].
 */
static size_t count_preceding_regional_indicators(const uint32_t *text,
                                                  const grapheme_break_property_t *props,
                                                  size_t pos, size_t stop, bool *needs_earlier_text) {
    size_t count = 0;
    while (pos > stop) {
        if (grapheme_prop_at(text, props, pos - 1) != GCB_REGIONAL_INDICATOR)
            return count;
        count++;
        pos--;
    }
    // The run reaches stop: what is before it is not known here.
    if (needs_earlier_text)
        *needs_earlier_text = true;
    return count;
}

/**
 * @brief Check GB9c (Unicode 18.0): \p{InCB=Linker} \p{InCB=Extend}* × \p{InCB=Consonant}.
 *
 * Back from pos over InCB=Extend; the first other code point must be a
 * Linker. (Until 17.0 the rule also wanted a Consonant before the Linker.)
 * *needs_earlier_text (may be NULL) is set when the scan back ran into the
 * start of text still undecided: with more text before, the rule might hold.
 */
static bool matches_indic_conjunct_rule(const uint32_t *text, size_t pos,
                                        bool *needs_earlier_text) {
    if (pos == 0 || get_indic_conjunct_break_property(text[pos]) != INCB_CONSONANT) {
        return false;
    }

    for (size_t i = pos; i > 0; i--) {
        indic_conjunct_break_property_t prop = get_indic_conjunct_break_property(text[i - 1]);
        if (prop != INCB_EXTEND)
            return prop == INCB_LINKER;
    }
    if (needs_earlier_text)
        *needs_earlier_text = true;
    return false;
}

/**
 * @brief Check GB11: Extended_Pictographic Extend* ZWJ x Extended_Pictographic.
 *
 * Back from the ZWJ over Extend; the first other code point must be an
 * Extended_Pictographic. *needs_earlier_text (may be NULL) is set as for
 * GB9c: the scan back ran into the start of text still undecided.
 *
 * GB9c and GB11 scan without a limit: a scan runs only at a context pair
 * (ZWJ before a pictograph, a consonant after InCB=Extend) and covers the
 * run just before it, so the runs of one text are disjoint and a bulk pass
 * stays linear.
 */
static bool matches_extended_pictographic_rule(const uint32_t *text,
                                               const grapheme_break_property_t *props, size_t pos,
                                               bool *needs_earlier_text) {
    if (pos == 0 || grapheme_prop_at(text, props, pos) != GCB_EXTENDED_PICTOGRAPHIC ||
        grapheme_prop_at(text, props, pos - 1) != GCB_ZWJ) {
        return false;
    }

    for (size_t i = pos - 1; i > 0; i--) {
        grapheme_break_property_t prop = grapheme_prop_at(text, props, i - 1);
        if (prop != GCB_EXTEND)
            return prop == GCB_EXTENDED_PICTOGRAPHIC;
    }
    if (needs_earlier_text)
        *needs_earlier_text = true;
    return false;
}

/**
 * @brief Decide whether the pair around `pos` belongs to the same cluster.
 *
 * The scanner path reduces grapheme segmentation to repeated pair decisions:
 * as long as position `i` is not a boundary, the current cluster continues.
 *
 * *needs_earlier_text (may be NULL; only with props == NULL and stop == 0) is
 * set when the answer depends on text before text[0]: an RI run reaching it
 * (the parity), or a "boundary" answer for which GB9c / GB11 ran into it.
 */
static inline bool grapheme_pair_is_cluster(const uint32_t *text,
                                            const grapheme_break_property_t *props, size_t pos,
                                            size_t stop, bool *needs_earlier_text) {
    grapheme_break_property_t prev_prop = grapheme_prop_at(text, props, pos - 1);
    grapheme_break_property_t curr_prop = grapheme_prop_at(text, props, pos);

    grapheme_pair_t pair = grapheme_pair_rule(prev_prop, curr_prop);
    if (pair != GRAPHEME_PAIR_CONTEXT) {
        return pair == GRAPHEME_PAIR_CLUSTER;
    }

    bool undecided = false; /* GB9c or GB11 ran into text[0] */
    bool *track = needs_earlier_text ? &undecided : NULL;
    if (matches_indic_conjunct_rule(text, pos, track)) {
        return true;
    }

    if (matches_extended_pictographic_rule(text, props, pos, track)) {
        return true;
    }

    if (prev_prop == GCB_REGIONAL_INDICATOR &&
        curr_prop == GCB_REGIONAL_INDICATOR) {
        size_t count = count_preceding_regional_indicators(text, props, pos, stop, needs_earlier_text);
        if (count % 2 == 1) {
            return true;
        }
    }

    if (needs_earlier_text && undecided) {
        *needs_earlier_text = true;
    }
    return false;
}

/**
 * @brief Scan forward until the next grapheme boundary.
 *
 * `props == NULL` keeps the scalar lookup path. A non-NULL property array
 * reuses the caller's precomputed Grapheme_Cluster_Break values.
 */
static size_t find_next_grapheme_boundary_impl(const uint32_t *text,
                                               const grapheme_break_property_t *props, size_t len,
                                               size_t start) {
    if (start >= len) {
        return len;
    }

    size_t i = start + 1;
    // ASCII pairs: the pair rule alone decides (no context rule applies).
    // With a property array the general loop is as cheap.
    while (!props && i < len && text[i - 1] < 0x80 && text[i] < 0x80) {
        if (grapheme_ascii_pair_breaks(text[i - 1], text[i])) {
            return i;
        }
        i++;
    }
    while (i < len && grapheme_pair_is_cluster(text, props, i, start, NULL)) {
        i++;
    }

    return i;
}

/**
 * @brief Find the next grapheme boundary after start.
 */
size_t find_next_grapheme_boundary(const uint32_t *text, size_t len, size_t start) {
    return find_next_grapheme_boundary_impl(text, NULL, len, start);
}

/* Blocks (docs/research/done/bit-parallel-ascii-segmentation.md, #0293). Where
 * no code point is complex (ZWJ: GB11; Prepend: GB9b; a Regional Indicator:
 * GB12/13), the rules reduce to the pair and a short run behind it, and a
 * block of 64 code points becomes bit masks that decide 63 positions:
 *
 *   keep together: CR × LF (GB3), the Hangul jamo and syllables (GB6-GB8),
 *   × (Extend | SpacingMark) but after a control (GB9, GB9a; GB4 first),
 *   InCB=Linker InCB=Extend* × InCB=Consonant (GB9c);
 *   anything else breaks (GB4, GB5, GB999; a pictograph is Other here: GB11
 *   needs a ZWJ).
 *
 * A code point's classes, one byte: CR and LF a bit each (a control both),
 * the Hangul class a 3-bit code (GA_HANGUL_*; 7 marks a complex code point),
 * Extend or SpacingMark a bit, the InCB value a 2-bit code. InCB=Linker and
 * InCB=Extend come only with GCB=Extend, ZWJ and GCB_OTHER_INCB (the
 * generator stops otherwise): the table marks those with the low InCB bit.
 * A run begins at a Linker, none below INCB_LINKER_FIRST, so only a block
 * with a marked code point from there on (or a run from before it) looks
 * the InCB values of its marks up, after the gather (a lookup in it, even
 * one never taken, slows every block); a Consonant is looked up only where
 * a Linker run ends (GB9c's right side). The masks of the classes come from
 * the bits by ANDs. */
#define GRAPHEME_BLOCK 64
#define GRAPHEME_SPAN 63 /* positions: one code point before each */

enum {
    GA_CR = 0,     /* bit 0; with bit 1: a control */
    GA_LF = 1,     /* bit 1 */
    GA_HANGUL = 2, /* bits 2-4: L 1, V 2, T 3, LV 4, LVT 5, complex 7 */
    GA_EXT = 5,    /* bit 5: Extend or SpacingMark */
    GA_INCB = 6,   /* bit 6: GCB=Extend or GCB_OTHER_INCB, an InCB value maybe (bit 7 unused) */
    GA_BITS = 8
};
enum { GA_HANGUL_L = 1, GA_HANGUL_V, GA_HANGUL_T, GA_HANGUL_LV, GA_HANGUL_LVT, GA_HANGUL_COMPLEX = 7 };
_Static_assert(GA_HANGUL_LVT < 6, "no Hangul class has both high bits of the code");
#define GA_COMPLEX ((uint8_t)(GA_HANGUL_COMPLEX << GA_HANGUL))
#define GA_LANES(b) (0x0101010101010101ull << (b)) /* bit b of each of 8 bytes */

typedef struct {
    uint8_t of_value[GCB_OTHER_INCB + 1];
    uint8_t of_ascii[128];
} grapheme_classes_t;

static void grapheme_classes_init(grapheme_classes_t *g) {
    for (int v = 0; v <= GCB_OTHER_INCB; v++) {
        grapheme_break_property_t p = (grapheme_break_property_t)v;
        uint8_t hangul = p == GCB_L     ? GA_HANGUL_L
                         : p == GCB_V   ? GA_HANGUL_V
                         : p == GCB_T   ? GA_HANGUL_T
                         : p == GCB_LV  ? GA_HANGUL_LV
                         : p == GCB_LVT ? GA_HANGUL_LVT
                                        : 0;
        uint8_t control = p == GCB_CR        ? 1u << GA_CR
                          : p == GCB_LF      ? 1u << GA_LF
                          : p == GCB_CONTROL ? (1u << GA_CR | 1u << GA_LF)
                                             : 0;
        /* complex: a class GB9b, GB11 or GB12/13 names */
        bool complex = p == GCB_ZWJ || p == GCB_PREPEND || p == GCB_REGIONAL_INDICATOR;
        /* InCB Linker / Extend come only with GCB=Extend, ZWJ and these: the
         * low InCB bit marks them */
        bool incb = p == GCB_EXTEND || p == GCB_OTHER_INCB;
        g->of_value[v] = complex ? GA_COMPLEX
                                 : (uint8_t)(control | hangul << GA_HANGUL |
                                             (p == GCB_EXTEND || p == GCB_SPACINGMARK) << GA_EXT |
                                             incb << GA_INCB);
    }
    for (int c = 0; c < 128; c++)
        g->of_ascii[c] = g->of_value[ascii_grapheme_table[c]];
}

static ALWAYS_INLINE uint8_t grapheme_classes_at(const grapheme_classes_t *g,
                                                 const uint32_t *text,
                                                 const grapheme_break_property_t *props,
                                                 size_t k) {
    if (props)
        return g->of_value[props[k]];
    uint32_t cp = text[k];
    return cp < 128 ? g->of_ascii[cp] : g->of_value[get_grapheme_break_property(cp)];
}

/* Whether text[at] closes GB9c's left side: InCB=Linker InCB=Extend*, the
 * run read back from at (an InCB=Extend run that starts before a block). */
static bool grapheme_linker_run_before(const uint32_t *text, size_t at) {
    for (size_t k = at + 1; k > 0; k--) {
        indic_conjunct_break_property_t v = get_indic_conjunct_break_property(text[k - 1]);
        if (v != INCB_EXTEND)
            return v == INCB_LINKER;
    }
    return false;
}

/* The block text[from .. from + 64): the breaks before from + 1 + j in bit j,
 * or false and *complex_at the last complex code point. */
static bool grapheme_block_breaks(const grapheme_classes_t *g, const uint32_t *text,
                                  const grapheme_break_property_t *props, size_t from,
                                  uint64_t *breaks, size_t *complex_at) {
    // From the end: the first complex code point met is the last one, and
    // the work spent on the block is the bytes after it.
    uint64_t x[GRAPHEME_BLOCK / 8];
    uint64_t any = 0;
    for (int b = GRAPHEME_BLOCK / 8 - 1; b >= 0; b--) {
        uint64_t v = 0;
        for (int k = 0; k < 8; k++)
            v |= (uint64_t)grapheme_classes_at(g, text, props, from + 8 * (size_t)b + (size_t)k)
                 << (8 * k);
        /* Hangul code 7: its two high bits (no Hangul class has both) */
        uint64_t complex = v & (v >> 1) & GA_LANES(GA_HANGUL + 1);
        if (complex) {
            *complex_at = from + 8 * (size_t)b + (size_t)(63 - __builtin_clzll(complex)) / 8;
            return false;
        }
        x[b] = v;
        any |= v;
    }
    const uint64_t all = (1ull << GRAPHEME_SPAN) - 1;
    any |= any >> 32;
    any |= any >> 16;
    any |= any >> 8;
    /* no Hangul, Extend, SpacingMark or InCB, and CR only as a control's
     * half: a break at every position */
    if (!(any & 0xFF & ~(1u << GA_CR | 1u << GA_LF))) {
        uint64_t cr = 0;
        if (any & (1u << GA_CR))
            for (int b = 0; b < GRAPHEME_BLOCK / 8; b++)
                cr |= x[b] & ~(x[b] >> 1) & GA_LANES(GA_CR); /* CR, not a control */
        if (!cr) {
            *breaks = all;
            return true;
        }
    }
    uint64_t m[GA_BITS] = {0};
    for (int c = 0; c < GA_BITS; c++) {
        if (!(any >> c & 1)) /* no code point of the block has the bit */
            continue;
        for (int b = 0; b < GRAPHEME_BLOCK / 8; b++)
            m[c] |= ((((x[b] >> c) & 0x0101010101010101ull) * 0x0102040810204080ull) >> 56)
                    << (8 * b);
    }
    uint64_t h0 = m[GA_HANGUL], h1 = m[GA_HANGUL + 1], h2 = m[GA_HANGUL + 2];
    uint64_t L = h0 & ~h1 & ~h2, V = ~h0 & h1 & ~h2, T = h0 & h1 & ~h2;
    uint64_t LV = ~h0 & ~h1 & h2, LVT = h0 & ~h1 & h2;
    uint64_t ctl = m[GA_CR] | m[GA_LF];
    // Bit j of B(x), C(x): the code points before and at position from + 1 + j.
#define B(x) (x)
#define C(x) ((x) >> 1)
    uint64_t keep = (B(m[GA_CR] & ~m[GA_LF]) & C(m[GA_LF] & ~m[GA_CR])) | /* GB3 */
                    (B(L) & C(L | V | LV | LVT)) |                        /* GB6 */
                    (B(LV | V) & C(V | T)) |                              /* GB7 */
                    (B(LVT | T) & C(T)) |                                 /* GB8 */
                    (C(m[GA_EXT]) & ~B(ctl));                             /* GB9, GB9a */
    // GB9c: a Linker run (a Linker, then InCB=Extend) before a Consonant.
    // It needs a code point that may be a Linker in the block, or a run from
    // before it; only then are the InCB values of the marks read (out of the
    // gather: a lookup there, even one never taken, slows every block).
    uint64_t marks = m[GA_INCB]; /* the code points InCB may name */
    bool linkers = false;        /* one from INCB_LINKER_FIRST on: it may be a Linker */
    for (uint64_t c = marks; c && !linkers; c &= c - 1)
        linkers = text[from + (size_t)__builtin_ctzll(c)] >= INCB_LINKER_FIRST;
    bool before = (marks & 1) && from > 0 && grapheme_linker_run_before(text, from);
    if (linkers || before) {
        uint64_t linker = 0, incb_extend = 0;
        for (uint64_t c = marks; c; c &= c - 1) {
            size_t j = (size_t)__builtin_ctzll(c);
            indic_conjunct_break_property_t v = get_indic_conjunct_break_property(text[from + j]);
            linker |= (uint64_t)(v == INCB_LINKER) << j;
            incb_extend |= (uint64_t)(v == INCB_EXTEND) << j;
        }
        // The code points a run has reached, one more each step.
        uint64_t reach = linker | (uint64_t)before;
        for (uint64_t t; (t = (reach << 1) & incb_extend & ~reach);)
            reach |= t;
        for (uint64_t c = B(reach) & ~keep & all; c; c &= c - 1) {
            size_t j = (size_t)__builtin_ctzll(c);
            if (get_indic_conjunct_break_property(text[from + 1 + j]) == INCB_CONSONANT)
                keep |= 1ull << j;
        }
    }
#undef B
#undef C
    *breaks = ~keep & all;
    return true;
}

/* The set bits of a byte, lowest first: row b holds the positions of b's set
 * bits, then filler (a store there is overwritten, or past the count). */
static const uint8_t grapheme_set_bits[256][8] = {
    {7,7,7,7,7,7,7,7}, {0,7,7,7,7,7,7,7}, {1,7,7,7,7,7,7,7}, {0,1,7,7,7,7,7,7},
    {2,7,7,7,7,7,7,7}, {0,2,7,7,7,7,7,7}, {1,2,7,7,7,7,7,7}, {0,1,2,7,7,7,7,7},
    {3,7,7,7,7,7,7,7}, {0,3,7,7,7,7,7,7}, {1,3,7,7,7,7,7,7}, {0,1,3,7,7,7,7,7},
    {2,3,7,7,7,7,7,7}, {0,2,3,7,7,7,7,7}, {1,2,3,7,7,7,7,7}, {0,1,2,3,7,7,7,7},
    {4,7,7,7,7,7,7,7}, {0,4,7,7,7,7,7,7}, {1,4,7,7,7,7,7,7}, {0,1,4,7,7,7,7,7},
    {2,4,7,7,7,7,7,7}, {0,2,4,7,7,7,7,7}, {1,2,4,7,7,7,7,7}, {0,1,2,4,7,7,7,7},
    {3,4,7,7,7,7,7,7}, {0,3,4,7,7,7,7,7}, {1,3,4,7,7,7,7,7}, {0,1,3,4,7,7,7,7},
    {2,3,4,7,7,7,7,7}, {0,2,3,4,7,7,7,7}, {1,2,3,4,7,7,7,7}, {0,1,2,3,4,7,7,7},
    {5,7,7,7,7,7,7,7}, {0,5,7,7,7,7,7,7}, {1,5,7,7,7,7,7,7}, {0,1,5,7,7,7,7,7},
    {2,5,7,7,7,7,7,7}, {0,2,5,7,7,7,7,7}, {1,2,5,7,7,7,7,7}, {0,1,2,5,7,7,7,7},
    {3,5,7,7,7,7,7,7}, {0,3,5,7,7,7,7,7}, {1,3,5,7,7,7,7,7}, {0,1,3,5,7,7,7,7},
    {2,3,5,7,7,7,7,7}, {0,2,3,5,7,7,7,7}, {1,2,3,5,7,7,7,7}, {0,1,2,3,5,7,7,7},
    {4,5,7,7,7,7,7,7}, {0,4,5,7,7,7,7,7}, {1,4,5,7,7,7,7,7}, {0,1,4,5,7,7,7,7},
    {2,4,5,7,7,7,7,7}, {0,2,4,5,7,7,7,7}, {1,2,4,5,7,7,7,7}, {0,1,2,4,5,7,7,7},
    {3,4,5,7,7,7,7,7}, {0,3,4,5,7,7,7,7}, {1,3,4,5,7,7,7,7}, {0,1,3,4,5,7,7,7},
    {2,3,4,5,7,7,7,7}, {0,2,3,4,5,7,7,7}, {1,2,3,4,5,7,7,7}, {0,1,2,3,4,5,7,7},
    {6,7,7,7,7,7,7,7}, {0,6,7,7,7,7,7,7}, {1,6,7,7,7,7,7,7}, {0,1,6,7,7,7,7,7},
    {2,6,7,7,7,7,7,7}, {0,2,6,7,7,7,7,7}, {1,2,6,7,7,7,7,7}, {0,1,2,6,7,7,7,7},
    {3,6,7,7,7,7,7,7}, {0,3,6,7,7,7,7,7}, {1,3,6,7,7,7,7,7}, {0,1,3,6,7,7,7,7},
    {2,3,6,7,7,7,7,7}, {0,2,3,6,7,7,7,7}, {1,2,3,6,7,7,7,7}, {0,1,2,3,6,7,7,7},
    {4,6,7,7,7,7,7,7}, {0,4,6,7,7,7,7,7}, {1,4,6,7,7,7,7,7}, {0,1,4,6,7,7,7,7},
    {2,4,6,7,7,7,7,7}, {0,2,4,6,7,7,7,7}, {1,2,4,6,7,7,7,7}, {0,1,2,4,6,7,7,7},
    {3,4,6,7,7,7,7,7}, {0,3,4,6,7,7,7,7}, {1,3,4,6,7,7,7,7}, {0,1,3,4,6,7,7,7},
    {2,3,4,6,7,7,7,7}, {0,2,3,4,6,7,7,7}, {1,2,3,4,6,7,7,7}, {0,1,2,3,4,6,7,7},
    {5,6,7,7,7,7,7,7}, {0,5,6,7,7,7,7,7}, {1,5,6,7,7,7,7,7}, {0,1,5,6,7,7,7,7},
    {2,5,6,7,7,7,7,7}, {0,2,5,6,7,7,7,7}, {1,2,5,6,7,7,7,7}, {0,1,2,5,6,7,7,7},
    {3,5,6,7,7,7,7,7}, {0,3,5,6,7,7,7,7}, {1,3,5,6,7,7,7,7}, {0,1,3,5,6,7,7,7},
    {2,3,5,6,7,7,7,7}, {0,2,3,5,6,7,7,7}, {1,2,3,5,6,7,7,7}, {0,1,2,3,5,6,7,7},
    {4,5,6,7,7,7,7,7}, {0,4,5,6,7,7,7,7}, {1,4,5,6,7,7,7,7}, {0,1,4,5,6,7,7,7},
    {2,4,5,6,7,7,7,7}, {0,2,4,5,6,7,7,7}, {1,2,4,5,6,7,7,7}, {0,1,2,4,5,6,7,7},
    {3,4,5,6,7,7,7,7}, {0,3,4,5,6,7,7,7}, {1,3,4,5,6,7,7,7}, {0,1,3,4,5,6,7,7},
    {2,3,4,5,6,7,7,7}, {0,2,3,4,5,6,7,7}, {1,2,3,4,5,6,7,7}, {0,1,2,3,4,5,6,7},
    {7,7,7,7,7,7,7,7}, {0,7,7,7,7,7,7,7}, {1,7,7,7,7,7,7,7}, {0,1,7,7,7,7,7,7},
    {2,7,7,7,7,7,7,7}, {0,2,7,7,7,7,7,7}, {1,2,7,7,7,7,7,7}, {0,1,2,7,7,7,7,7},
    {3,7,7,7,7,7,7,7}, {0,3,7,7,7,7,7,7}, {1,3,7,7,7,7,7,7}, {0,1,3,7,7,7,7,7},
    {2,3,7,7,7,7,7,7}, {0,2,3,7,7,7,7,7}, {1,2,3,7,7,7,7,7}, {0,1,2,3,7,7,7,7},
    {4,7,7,7,7,7,7,7}, {0,4,7,7,7,7,7,7}, {1,4,7,7,7,7,7,7}, {0,1,4,7,7,7,7,7},
    {2,4,7,7,7,7,7,7}, {0,2,4,7,7,7,7,7}, {1,2,4,7,7,7,7,7}, {0,1,2,4,7,7,7,7},
    {3,4,7,7,7,7,7,7}, {0,3,4,7,7,7,7,7}, {1,3,4,7,7,7,7,7}, {0,1,3,4,7,7,7,7},
    {2,3,4,7,7,7,7,7}, {0,2,3,4,7,7,7,7}, {1,2,3,4,7,7,7,7}, {0,1,2,3,4,7,7,7},
    {5,7,7,7,7,7,7,7}, {0,5,7,7,7,7,7,7}, {1,5,7,7,7,7,7,7}, {0,1,5,7,7,7,7,7},
    {2,5,7,7,7,7,7,7}, {0,2,5,7,7,7,7,7}, {1,2,5,7,7,7,7,7}, {0,1,2,5,7,7,7,7},
    {3,5,7,7,7,7,7,7}, {0,3,5,7,7,7,7,7}, {1,3,5,7,7,7,7,7}, {0,1,3,5,7,7,7,7},
    {2,3,5,7,7,7,7,7}, {0,2,3,5,7,7,7,7}, {1,2,3,5,7,7,7,7}, {0,1,2,3,5,7,7,7},
    {4,5,7,7,7,7,7,7}, {0,4,5,7,7,7,7,7}, {1,4,5,7,7,7,7,7}, {0,1,4,5,7,7,7,7},
    {2,4,5,7,7,7,7,7}, {0,2,4,5,7,7,7,7}, {1,2,4,5,7,7,7,7}, {0,1,2,4,5,7,7,7},
    {3,4,5,7,7,7,7,7}, {0,3,4,5,7,7,7,7}, {1,3,4,5,7,7,7,7}, {0,1,3,4,5,7,7,7},
    {2,3,4,5,7,7,7,7}, {0,2,3,4,5,7,7,7}, {1,2,3,4,5,7,7,7}, {0,1,2,3,4,5,7,7},
    {6,7,7,7,7,7,7,7}, {0,6,7,7,7,7,7,7}, {1,6,7,7,7,7,7,7}, {0,1,6,7,7,7,7,7},
    {2,6,7,7,7,7,7,7}, {0,2,6,7,7,7,7,7}, {1,2,6,7,7,7,7,7}, {0,1,2,6,7,7,7,7},
    {3,6,7,7,7,7,7,7}, {0,3,6,7,7,7,7,7}, {1,3,6,7,7,7,7,7}, {0,1,3,6,7,7,7,7},
    {2,3,6,7,7,7,7,7}, {0,2,3,6,7,7,7,7}, {1,2,3,6,7,7,7,7}, {0,1,2,3,6,7,7,7},
    {4,6,7,7,7,7,7,7}, {0,4,6,7,7,7,7,7}, {1,4,6,7,7,7,7,7}, {0,1,4,6,7,7,7,7},
    {2,4,6,7,7,7,7,7}, {0,2,4,6,7,7,7,7}, {1,2,4,6,7,7,7,7}, {0,1,2,4,6,7,7,7},
    {3,4,6,7,7,7,7,7}, {0,3,4,6,7,7,7,7}, {1,3,4,6,7,7,7,7}, {0,1,3,4,6,7,7,7},
    {2,3,4,6,7,7,7,7}, {0,2,3,4,6,7,7,7}, {1,2,3,4,6,7,7,7}, {0,1,2,3,4,6,7,7},
    {5,6,7,7,7,7,7,7}, {0,5,6,7,7,7,7,7}, {1,5,6,7,7,7,7,7}, {0,1,5,6,7,7,7,7},
    {2,5,6,7,7,7,7,7}, {0,2,5,6,7,7,7,7}, {1,2,5,6,7,7,7,7}, {0,1,2,5,6,7,7,7},
    {3,5,6,7,7,7,7,7}, {0,3,5,6,7,7,7,7}, {1,3,5,6,7,7,7,7}, {0,1,3,5,6,7,7,7},
    {2,3,5,6,7,7,7,7}, {0,2,3,5,6,7,7,7}, {1,2,3,5,6,7,7,7}, {0,1,2,3,5,6,7,7},
    {4,5,6,7,7,7,7,7}, {0,4,5,6,7,7,7,7}, {1,4,5,6,7,7,7,7}, {0,1,4,5,6,7,7,7},
    {2,4,5,6,7,7,7,7}, {0,2,4,5,6,7,7,7}, {1,2,4,5,6,7,7,7}, {0,1,2,4,5,6,7,7},
    {3,4,5,6,7,7,7,7}, {0,3,4,5,6,7,7,7}, {1,3,4,5,6,7,7,7}, {0,1,3,4,5,6,7,7},
    {2,3,4,5,6,7,7,7}, {0,2,3,4,5,6,7,7}, {1,2,3,4,5,6,7,7}, {0,1,2,3,4,5,6,7},
};

static void grapheme_push_breaks(uint64_t breaks, size_t first, size_t *boundaries, size_t cap,
                                 size_t *count) {
    size_t n = (size_t)__builtin_popcountll(breaks);
    if (!boundaries || *count >= cap) {
        *count += n; /* counting only, or no room left */
        return;
    }
    if (cap - *count > GRAPHEME_SPAN) { /* room for 64 stores: no check per store */
        size_t c = *count;
        if (breaks == (1ull << GRAPHEME_SPAN) - 1) {
            for (size_t j = 0; j < GRAPHEME_SPAN; j++)
                boundaries[c + j] = first + j;
            c += GRAPHEME_SPAN;
        } else {
            // Eight positions at a time, eight stores each and no branch: the
            // breaks of a byte from the table, the next byte's after them.
            for (size_t g = 0; g < GRAPHEME_BLOCK / 8; g++) {
                unsigned bits = (unsigned)(breaks >> (8 * g)) & 0xFFu;
                for (size_t k = 0; k < 8; k++)
                    boundaries[c + k] = first + 8 * g + grapheme_set_bits[bits][k];
                c += (size_t)__builtin_popcount(bits);
            }
        }
        *count = c;
        return;
    }
    for (; breaks; breaks &= breaks - 1)
        boundary_push(first + (size_t)__builtin_ctzll(breaks), boundaries, cap, count);
}

/*
 * The boundaries after `from` (a boundary, < len), len the last, stored as
 * boundary_push stores them: blocks of 63 positions where no code point is
 * complex, else one pass over the pairs, each property read once (from the
 * array when there is one), the pair rule deciding where it can and
 * grapheme_pair_is_cluster (GB9c, GB11, the RI parity counted from the last
 * boundary) only at the pairs that need the context, rather than a call per
 * cluster (#0289).
 */
void grapheme_props_collect(const uint32_t *text, const grapheme_break_property_t *props,
                            size_t from, size_t len, size_t *boundaries, size_t cap,
                            size_t *count) {
    size_t last = from;
    grapheme_classes_t classes;
    bool blocks = len - from > GRAPHEME_BLOCK;
    if (blocks)
        grapheme_classes_init(&classes);
    grapheme_break_property_t prev = grapheme_prop_at(text, props, from);
    /* After a block that could not be, the next try waits a little longer
     * (text full of marks tries rarely); a block that could resets it. */
    size_t next_try = 0, backoff = 0;
    for (size_t i = from + 1; i < len;) {
        // A block decides i .. i + 62 from text[i - 1 .. i + 62]; a complex
        // code point at q leaves the positions up to q + 1 to the pairs. The
        // last code point is looked at first: text complex all along skips
        // the block cheaply.
        size_t pairs_to = len - 1;
        if (blocks && i >= next_try && len - i >= GRAPHEME_SPAN) {
            size_t q = i - 1 + GRAPHEME_SPAN;
            uint64_t breaks;
            if (grapheme_classes_at(&classes, text, props, q) != GA_COMPLEX &&
                grapheme_block_breaks(&classes, text, props, i - 1, &breaks, &q)) {
                if (breaks)
                    last = i + 63 - (size_t)__builtin_clzll(breaks);
                grapheme_push_breaks(breaks, i, boundaries, cap, count);
                i += GRAPHEME_SPAN;
                prev = grapheme_prop_at(text, props, i - 1);
                backoff = 0;
                continue;
            }
            pairs_to = q + 1 < len - 1 ? q + 1 : len - 1;
            backoff = backoff ? (backoff < 1024 ? backoff * 2 : backoff) : GRAPHEME_BLOCK;
            next_try = q + 2 + backoff;
        } else if (blocks && len - i >= GRAPHEME_SPAN) {
            pairs_to = next_try - 1 < len - 1 ? next_try - 1 : len - 1;
        }
        for (; i <= pairs_to; i++) {
            uint32_t cp = text[i];
            if ((text[i - 1] | cp) < 0x80) { /* two ASCII: a break but CR LF (GB3-GB5, GB999) */
                prev = (grapheme_break_property_t)ascii_grapheme_table[cp];
                if (grapheme_ascii_pair_breaks(text[i - 1], cp)) {
                    boundary_push(i, boundaries, cap, count);
                    last = i;
                }
                continue;
            }
            grapheme_break_property_t curr = props ? props[i] : get_grapheme_break_property(cp);
            grapheme_pair_t pair = grapheme_pair_rule(prev, curr);
            /* The context rules end at an InCB=Consonant (GB9c), an
             * Extended_Pictographic (GB11) or an RI (GB12, GB13): a second code
             * point below the first Consonant that is neither leaves GB999. */
            if (pair == GRAPHEME_PAIR_CONTEXT && cp < INCB_CONSONANT_FIRST &&
                curr != GCB_EXTENDED_PICTOGRAPHIC && curr != GCB_REGIONAL_INDICATOR)
                pair = GRAPHEME_PAIR_BREAK;
            prev = curr;
            if (pair == GRAPHEME_PAIR_CLUSTER ||
                (pair == GRAPHEME_PAIR_CONTEXT &&
                 grapheme_pair_is_cluster(text, props, i, last, NULL)))
                continue;
            boundary_push(i, boundaries, cap, count);
            last = i;
        }
    }
    boundary_push(len, boundaries, cap, count);
}

/* Kept out of line so the ASCII path of the predicate stays small. */
static NOINLINE bool grapheme_boundary_beyond_ascii(const uint32_t *text, size_t pos) {
    return !grapheme_pair_is_cluster(text, NULL, pos, 0, NULL);
}

int grapheme_boundary_in_window(const uint32_t *text, size_t len, size_t pos, bool text_start) {
    if (!text || pos > len)
        return 0;
    if (pos == 0)
        return text_start ? 1 : -1;
    if (pos == len)
        return 1;
    if (text[pos - 1] < 0x80 && text[pos] < 0x80)
        return grapheme_ascii_pair_breaks(text[pos - 1], text[pos]) ? 1 : 0;
    bool needs_earlier_text = false; /* -1: the answer depends on text before the window */
    bool cluster =
        grapheme_pair_is_cluster(text, NULL, pos, 0, text_start ? NULL : &needs_earlier_text);
    if (needs_earlier_text)
        return -1;
    return cluster ? 0 : 1;
}

bool decoder_is_grapheme_boundary(const uint32_t *text, size_t len, size_t pos) {
    if (UNLIKELY((!text && len) || pos > len)) {
        return false;
    }

    if (pos == 0 || pos == len) {
        return true;
    }

    if (text[pos - 1] < 0x80 && text[pos] < 0x80) {
        return grapheme_ascii_pair_breaks(text[pos - 1], text[pos]);
    }
    return grapheme_boundary_beyond_ascii(text, pos);
}
