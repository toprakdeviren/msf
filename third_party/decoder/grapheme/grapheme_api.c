/**
 * @file grapheme_api.c
 * @brief Public grapheme API: count, find, iterate, next / prev.
 *
 * Part of the standalone grapheme module. Everything here is built on the
 * rule engine in grapheme.c plus two bulk hooks (grapheme_props.h):
 *
 *   grapheme_bulk_ascii_prefix() -- ASCII prefix length (decided by grapheme_ascii_pair_breaks)
 *   grapheme_bulk_props()     -- precomputed property array, or NULL
 *
 * The full library links grapheme_bulk.c (SIMD + thread workspace); the
 * standalone build links grapheme_bulk_standalone.c (no acceleration). The
 * decisions made here are identical in both builds.
 */
#include "output_rule.h"
#include "grapheme_props.h"
#include "grapheme.h"

// =============================================================================
// Collection
// =============================================================================

/*
 * The ASCII prefix (bulk hook) is decided pair by pair by the pair rule: a
 * boundary wherever two ASCII code points break. Its last cluster may run on
 * past the prefix (a + U+0301), so the general scan resumes at that cluster's
 * start, the last break in the prefix (0 when there is none).
 */
static size_t ascii_prefix_last_break(const uint32_t *text, size_t ascii) {
    size_t last = ascii > 0 ? ascii - 1 : 0;
    while (last > 0 && !grapheme_ascii_pair_breaks(text[last - 1], text[last]))
        last--;
    return last;
}

void grapheme_collect_boundaries(const uint32_t *text, size_t len, size_t *boundaries,
                                 size_t boundaries_cap, size_t *count) {
    size_t pos = ascii_prefix_last_break(text, grapheme_bulk_ascii_prefix(text, len));
    for (size_t i = 1; i <= pos; i++) {
        if (grapheme_ascii_pair_breaks(text[i - 1], text[i]))
            boundary_push(i, boundaries, boundaries_cap, count);
    }

    if (pos < len)
        grapheme_props_collect(text, grapheme_bulk_props(text, len), pos, len, boundaries,
                               boundaries_cap, count);
}

decoder_status_t decoder_find_grapheme_boundaries(const uint32_t *text, size_t len,
                                                  size_t *boundaries, size_t boundaries_cap,
                                                  size_t *boundaries_len) {
    /* The count on every return, the number needed on BUFFER_TOO_SMALL. */
    OUTPUT_RULE_CHECK(text, len, boundaries, boundaries_cap, boundaries_len);

    size_t count = 0;
    boundary_push(0, boundaries, boundaries_cap, &count);
    if (len > 0)
        grapheme_collect_boundaries(text, len, boundaries, boundaries_cap, &count);

    *boundaries_len = count;
    return count > boundaries_cap ? DECODER_ERROR_BUFFER_TOO_SMALL : DECODER_SUCCESS;
}

// =============================================================================
// Counting
// =============================================================================

size_t decoder_count_graphemes(const uint32_t *text, size_t len) {
    if (UNLIKELY(!text || len == 0)) {
        return 0;
    }

    size_t pos = ascii_prefix_last_break(text, grapheme_bulk_ascii_prefix(text, len));
    size_t count = 0;
    for (size_t i = 1; i <= pos; i++)
        count += grapheme_ascii_pair_breaks(text[i - 1], text[i]);
    if (pos < len)
        grapheme_props_collect(text, grapheme_bulk_props(text, len), pos, len, NULL, 0, &count);
    return count;
}

// =============================================================================
// Navigation
// =============================================================================

size_t decoder_next_grapheme(const uint32_t *str, size_t len, size_t pos) {
    if (!str || pos >= len)
        return len;

    // The cluster holding pos starts at the last boundary at or before it;
    // the scanner's first boundary after that start is the cluster's end.
    // Work is the cluster's length, not pos (#0001), except inside a run of
    // regional indicators: each one-off question there counts the run back
    // to its start (GB12/13 parity).
    size_t start = pos;
    while (start > 0 && !decoder_is_grapheme_boundary(str, len, start))
        start--;
    return find_next_grapheme_boundary(str, len, start);
}

size_t decoder_prev_grapheme(const uint32_t *str, size_t len, size_t pos) {
    if (!str || pos == 0 || pos > len)
        return 0;

    for (size_t i = pos - 1; i > 0; i--) {
        if (decoder_is_grapheme_boundary(str, len, i)) {
            return i;
        }
    }
    return 0;
}

// =============================================================================
// Iterator
// =============================================================================

void decoder_grapheme_iter_init(decoder_grapheme_iter_t *it, const uint32_t *text, size_t len) {
    if (!it)
        return;

    it->text = text;
    it->len = len;
    it->pos = 0;
}

void decoder_grapheme_iter_reset(decoder_grapheme_iter_t *it) {
    if (!it)
        return;

    const uint32_t *text = it->text;
    size_t len = it->len;
    decoder_grapheme_iter_init(it, text, len);
}

bool decoder_grapheme_iter_next(decoder_grapheme_iter_t *it, decoder_segment_t *seg) {
    if (!it || !seg || !it->text || it->pos >= it->len)
        return false;

    size_t start = it->pos;
    size_t end = find_next_grapheme_boundary(it->text, it->len, start);

    seg->start = start;
    seg->end = end;
    it->pos = end;
    return true;
}
