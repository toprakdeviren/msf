/*
 * encoding.h's entry points over the converters of utf_encoding.c, and
 * three things of its own:
 *
 *   - CONVERT: the output rule (docs/API.md "Output buffers") for the six
 *     decoder_*_to_* converters, the one implementation of it here: entry
 *     checks, a measure on BUFFER_TOO_SMALL, 0 on any other error;
 *   - the code unit readers: decoder_utf8_read (one unit at pos, an
 *     ill-formed sequence as its maximal subpart), its generalized form
 *     (surrogates read as code points) and the backward reader
 *     utf8_read_before (utf_encoding.h);
 *   - decoder_utf8_range_sequences and the scalar predicates.
 *
 * Part of the standalone utf8 module (`make utf8`): include only encoding.h
 * and utf_encoding.h, never internal_api.h.
 */
#include "encoding.h"
#include "utf_encoding.h"

// =============================================================================
// UTF Encoding/Decoding
// =============================================================================

bool decoder_is_valid_utf8(const uint8_t *s, size_t len) {
    if (!s)
        return len == 0; // NULL with length 0: the empty text
    return is_valid_utf8(s, len);
}

bool decoder_is_scalar_value(uint32_t cp) {
    return utf_is_scalar_value(cp);
}

size_t decoder_utf8_encode_scalar(uint32_t cp, uint8_t out[4]) {
    if (!out)
        return 0;
    return utf8_encode(cp, out, 4);
}

decoder_status_t decoder_utf8_range_sequences(uint32_t first, uint32_t last,
                                              decoder_utf8_range_seq_t *out, size_t capacity,
                                              size_t *count) {
    if (!count)
        return DECODER_ERROR_INVALID_INPUT;
    *count = 0;
    if (!out && capacity > 0)
        return DECODER_ERROR_INVALID_INPUT;
    if (first > last || last > UTF_MAX_CODE_POINT)
        return DECODER_ERROR_INVALID_ARGUMENT;

    /* Decomposed into a local array first, so that a short `out` is left as it was. */
    decoder_utf8_range_seq_t seqs[DECODER_UTF8_RANGE_SEQUENCES_MAX];
    size_t n = utf8_range_sequences(first, last, seqs);
    *count = n;
    if (n > capacity)
        return DECODER_ERROR_BUFFER_TOO_SMALL;
    for (size_t i = 0; i < n; i++)
        out[i] = seqs[i];
    return DECODER_SUCCESS;
}

decoder_utf8_unit_t decoder_utf8_read(const uint8_t *data, size_t len, size_t pos) {
    decoder_utf8_unit_t unit;
    unit.scalar = 0;
    unit.length = 0;
    unit.error = DECODER_UTF8_ERROR_NONE;

    if (pos > len || (!data && len > 0)) {
        unit.status = DECODER_UTF8_INVALID_ARGUMENT;
        return unit;
    }
    if (pos == len) {
        unit.status = DECODER_UTF8_EOF;
        return unit;
    }

    uint32_t cp;
    size_t consumed = utf8_decode_scalar(data + pos, len - pos, &cp);
    if (consumed != 0) {
        unit.scalar = cp;
        unit.length = (uint8_t)consumed;
        unit.status = DECODER_UTF8_OK;
        return unit;
    }

    // Error path only: classify with the same strict core.
    bool truncated;
    size_t k = utf8_failed_prefix(data + pos, len - pos, &truncated);
    unit.length = (uint8_t)k;
    if (truncated) {
        unit.status = DECODER_UTF8_TRUNCATED;
    } else {
        unit.status = DECODER_UTF8_INVALID;
        unit.error = (uint8_t)utf8_failed_class(data + pos, len - pos, k);
    }
    return unit;
}

decoder_utf8_unit_t decoder_generalized_utf8_read(const uint8_t *data, size_t len, size_t pos) {
    decoder_utf8_unit_t unit = decoder_utf8_read(data, len, pos);
    if (unit.status != DECODER_UTF8_INVALID || unit.error != DECODER_UTF8_ERROR_SURROGATE)
        return unit;

    // The one difference from strict UTF-8: ED A0–BF starts a surrogate.
    uint32_t cp;
    bool truncated;
    size_t consumed = utf8_decode_surrogate(data + pos, len - pos, &cp, &truncated);
    unit.error = DECODER_UTF8_ERROR_NONE;
    if (consumed != 0) {
        unit.scalar = cp;
        unit.length = (uint8_t)consumed;
        unit.status = DECODER_UTF8_OK;
    } else if (truncated) {
        unit.length = 2;
        unit.status = DECODER_UTF8_TRUNCATED;
    } else {
        unit.length = 2;
        unit.error = DECODER_UTF8_ERROR_BAD_CONTINUATION;
    }
    return unit;
}

decoder_utf8_unit_t utf8_read_before(const uint8_t *data, size_t len, size_t end,
                                     bool generalized) {
    decoder_utf8_unit_t unit = {0};
    if (end > len || (!data && len > 0)) {
        unit.status = DECODER_UTF8_INVALID_ARGUMENT;
        return unit;
    }
    if (end == 0) {
        unit.status = DECODER_UTF8_EOF;
        return unit;
    }

    // A sequence is at most four bytes: back over up to three continuation
    // bytes to its lead, then read forward the way every forward reader does.
    size_t lead = end - 1;
    while (lead > 0 && end - lead < 4 && (data[lead] & 0xC0) == 0x80)
        lead--;
    unit = generalized ? decoder_generalized_utf8_read(data, len, lead)
                       : decoder_utf8_read(data, len, lead);
    if (lead + unit.length == end)
        return unit;

    // end lies inside the unit read from the lead (a caller landed inside a
    // sequence): no unit ends there; the one returned is the part before end,
    // read as if the text ended there (a truncated sequence), never one that
    // reaches past end.
    if (lead + unit.length > end)
        return generalized ? decoder_generalized_utf8_read(data, end, lead)
                           : decoder_utf8_read(data, end, lead);

    // The unit read from the lead ends before end: data[end - 1] is a
    // continuation byte no sequence claims, a unit of its own going forward.
    return generalized ? decoder_generalized_utf8_read(data, len, end - 1)
                       : decoder_utf8_read(data, len, end - 1);
}

size_t decoder_generalized_utf8_encode(uint32_t cp, uint8_t out[4]) {
    if (!out)
        return 0;
    return utf8_encode_code_point(cp, out, 4);
}

/*
 * The output length rule (docs/API.md): the length is written on every
 * return (required on BUFFER_TOO_SMALL, 0 on other errors), empty input
 * succeeds, and dst == NULL with capacity 0 is a size query. `convert` runs
 * when there is a buffer; `measure` gives the length when it is too small:
 * it writes two lengths (a_, b_), the other two encoding forms in the order
 * utf8 -> (16, 32), utf16 -> (8, 32), utf32 -> (8, 16), and `which` names
 * the one of the target form.
 */
#define CONVERT(src, src_len, dst, dst_capacity, dst_len, convert, measure, which) \
    do {                                                                       \
        if (!(dst_len))                                                        \
            return DECODER_ERROR_INVALID_INPUT;                                \
        *(dst_len) = 0;                                                        \
        if ((!(src) && (src_len)) || (!(dst) && (dst_capacity)))               \
            return DECODER_ERROR_INVALID_INPUT;                                \
        if ((src_len) == 0)                                                    \
            return DECODER_SUCCESS;                                            \
        if (dst_capacity) {                                                    \
            decoder_status_t r_ = (convert);                                   \
            if (r_ != DECODER_ERROR_BUFFER_TOO_SMALL) {                        \
                if (r_ != DECODER_SUCCESS)                                     \
                    *(dst_len) = 0;                                            \
                return r_;                                                     \
            }                                                                  \
        }                                                                      \
        size_t a_ = 0, b_ = 0;                                                 \
        decoder_status_t m_ = measure(src, src_len, &a_, &b_);                 \
        if (m_ != DECODER_SUCCESS) {                                           \
            *(dst_len) = 0;                                                    \
            return m_;                                                         \
        }                                                                      \
        *(dst_len) = (which);                                                  \
        return DECODER_ERROR_BUFFER_TOO_SMALL;                                 \
    } while (0)

decoder_status_t decoder_utf8_to_utf32(const uint8_t *src, size_t src_len, uint32_t *dst,
                                       size_t dst_capacity, size_t *dst_len) {
    CONVERT(src, src_len, dst, dst_capacity, dst_len,
            utf8_to_utf32(src, src_len, dst, dst_capacity, dst_len),
            utf8_measure, b_);
}

decoder_status_t decoder_utf32_to_utf8(const uint32_t *src, size_t src_len, uint8_t *dst,
                                       size_t dst_capacity, size_t *dst_len) {
    CONVERT(src, src_len, dst, dst_capacity, dst_len,
            utf32_to_utf8(src, src_len, dst, dst_capacity, dst_len), utf32_measure, a_);
}

bool decoder_is_valid_utf16(const uint16_t *s, size_t len) {
    if (!s)
        return len == 0;
    return is_valid_utf16(s, len);
}

bool decoder_is_valid_utf32(const uint32_t *s, size_t len) {
    if (!s)
        return len == 0;
    return is_valid_utf32(s, len);
}

decoder_status_t decoder_utf16_to_utf32(const uint16_t *src, size_t src_len, uint32_t *dst,
                                        size_t dst_capacity, size_t *dst_len) {
    CONVERT(src, src_len, dst, dst_capacity, dst_len,
            utf16_to_utf32(src, src_len, dst, dst_capacity, dst_len), utf16_measure, b_);
}

decoder_status_t decoder_utf32_to_utf16(const uint32_t *src, size_t src_len, uint16_t *dst,
                                        size_t dst_capacity, size_t *dst_len) {
    CONVERT(src, src_len, dst, dst_capacity, dst_len,
            utf32_to_utf16(src, src_len, dst, dst_capacity, dst_len), utf32_measure, b_);
}

decoder_status_t decoder_utf8_to_utf16(const uint8_t *src, size_t src_len, uint16_t *dst,
                                       size_t dst_capacity, size_t *dst_len) {
    CONVERT(src, src_len, dst, dst_capacity, dst_len,
            utf8_to_utf16(src, src_len, dst, dst_capacity, dst_len),
            utf8_measure, a_);
}

decoder_status_t decoder_utf16_to_utf8(const uint16_t *src, size_t src_len, uint8_t *dst,
                                       size_t dst_capacity, size_t *dst_len) {
    CONVERT(src, src_len, dst, dst_capacity, dst_len,
            utf16_to_utf8(src, src_len, dst, dst_capacity, dst_len), utf16_measure, a_);
}

