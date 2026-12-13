/**
 * @file grapheme.h
 * @brief Grapheme clusters (UAX #29 §3) — the standalone grapheme module's API.
 *
 * Everything declared here is provided both by the full library and by the
 * standalone module built with `make grapheme` (build/grapheme/libdecoder_grapheme.a),
 * which links only the grapheme rules and their tables: no SIMD, no
 * thread workspace, no other Unicode data. segment.h includes this header.
 *
 * All functions operate on UTF-32 code point arrays.
 */
#ifndef DECODER_GRAPHEME_H
#define DECODER_GRAPHEME_H
#include "types.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 *  Grapheme Clusters (UAX #29, §3)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief The first grapheme cluster boundary after pos: the end of the cluster
 *        that holds pos.
 *
 * @param str  Code point array.
 * @param len  Length of the array.
 * @param pos  Any position, 0 to len; it need not be a boundary.
 * @return The boundary; len when pos >= len (or str is NULL).
 */
size_t decoder_next_grapheme(const uint32_t *str, size_t len, size_t pos);

/**
 * @brief The last grapheme cluster boundary before pos.
 *
 * @param str  Code point array.
 * @param len  Length of the array.
 * @param pos  Any position, 0 to len; it need not be a boundary.
 * @return The boundary; 0 when there is none before pos (or pos > len, or str is NULL).
 */
size_t decoder_prev_grapheme(const uint32_t *str, size_t len, size_t pos);

/**
 * @brief Counts the total number of grapheme clusters in a string.
 *
 * A grapheme cluster represents what a user perceives as a single "character"
 * (e.g. a base letter + combining accents, an emoji with skin tone, a flag).
 *
 * @param str  Code point array.
 * @param len  Length of the array.
 * @return Number of grapheme clusters.
 */
size_t decoder_count_graphemes(const uint32_t *str, size_t len);

/**
 * @brief Checks if a position is a grapheme cluster boundary.
 *
 * @param str  Code point array.
 * @param len  Length of the array.
 * @param pos  Position to test.
 * @return true if pos is at a grapheme cluster boundary.
 */
bool decoder_is_grapheme_boundary(const uint32_t *str, size_t len, size_t pos);

/**
 * @brief Finds all grapheme cluster boundary positions in a string.
 *
 * The output always starts with `0` and ends with `len` when the buffer is
 * large enough.
 *
 * @param text            Code point array.
 * @param len             Length of the array.
 * @param boundaries      Output buffer for boundary positions.
 * @param boundaries_cap  Capacity of the output buffer.
 * @param boundaries_len  Output: number of boundaries written (the number needed on
 *                        DECODER_ERROR_BUFFER_TOO_SMALL; docs/API.md "Output buffers").
 * @return DECODER_SUCCESS on success, DECODER_ERROR_INVALID_INPUT for invalid
 *         arguments, or DECODER_ERROR_BUFFER_TOO_SMALL when they do not fit.
 */
decoder_status_t decoder_find_grapheme_boundaries(const uint32_t *text, size_t len,
                                                  size_t *boundaries, size_t boundaries_cap,
                                                  size_t *boundaries_len);

/* ── Iterator ─────────────────────────────────────────────────────────────── */

/**
 * @brief Initializes a grapheme cluster iterator.
 *
 * @param it    Iterator state to initialize.
 * @param text  Code point array (must remain valid for the iterator's lifetime).
 * @param len   Length of the array.
 */
void decoder_grapheme_iter_init(decoder_grapheme_iter_t *it, const uint32_t *text, size_t len);

/**
 * @brief Advances the grapheme iterator and returns the next segment.
 *
 * @param it   Iterator state.
 * @param seg  Output: filled with the start and end positions of the next grapheme cluster.
 * @return true if a segment was returned, false if the iterator is exhausted.
 */
bool decoder_grapheme_iter_next(decoder_grapheme_iter_t *it, decoder_segment_t *seg);

/**
 * @brief Resets the grapheme iterator to the beginning of the text.
 */
void decoder_grapheme_iter_reset(decoder_grapheme_iter_t *it);

#ifdef __cplusplus
}
#endif
#endif /* DECODER_GRAPHEME_H */
