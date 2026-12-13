/**
 * Internal UTF conversion and validation helpers shared by the public wrappers.
 *
 * Part of the standalone utf8 module (`make utf8`): include only the C
 * standard library, encoding.h (which brings types.h) and the files of
 * utf8_FILES in the Makefile (compiler.h) here. The module is compiled from a staged
 * directory with that directory as the only include path, so a stray include
 * fails to build there.
 */

#ifndef UTF_ENCODING_H
#define UTF_ENCODING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "encoding.h"

#ifdef __cplusplus
extern "C" {
#endif


decoder_status_t utf8_to_utf32(const uint8_t *utf8, size_t utf8_len, uint32_t *utf32, size_t utf32_cap,
                           size_t *utf32_len);

decoder_status_t utf8_to_utf32_bulk(const uint8_t *utf8, size_t utf8_len, uint32_t *buf, size_t cap,
                                size_t *utf32_len);

decoder_status_t utf32_to_utf8(const uint32_t *utf32, size_t utf32_len, uint8_t *utf8, size_t utf8_cap,
                           size_t *utf8_len);
decoder_status_t utf8_to_utf16(const uint8_t *utf8, size_t utf8_len, uint16_t *utf16, size_t utf16_cap,
                           size_t *utf16_len);

decoder_status_t utf16_to_utf8(const uint16_t *utf16, size_t utf16_len, uint8_t *utf8, size_t utf8_cap,
                           size_t *utf8_len);

decoder_status_t utf16_to_utf32(const uint16_t *utf16, size_t utf16_len, uint32_t *utf32,
                            size_t utf32_cap, size_t *utf32_len);

decoder_status_t utf32_to_utf16(const uint32_t *utf32, size_t utf32_len, uint16_t *utf16,
                            size_t utf16_cap, size_t *utf16_len);
/*
 * The lengths a whole input takes in the other two encodings, validated as
 * the converters above validate it (the same error on the same input). For a
 * size query and for the length a too-small buffer needs.
 */
decoder_status_t utf8_measure(const uint8_t *utf8, size_t utf8_len, size_t *utf16_len, size_t *utf32_len);
decoder_status_t utf16_measure(const uint16_t *utf16, size_t utf16_len, size_t *utf8_len,
                           size_t *utf32_len);
decoder_status_t utf32_measure(const uint32_t *utf32, size_t utf32_len, size_t *utf8_len,
                           size_t *utf16_len);

bool is_valid_utf8(const uint8_t *utf8, size_t len);
bool is_valid_utf16(const uint16_t *utf16, size_t len);
bool is_valid_utf32(const uint32_t *utf32, size_t len);

/**
 * Decodes one scalar with the strict core shared by the bulk conversions.
 * Returns bytes consumed (1–4), or 0 on invalid/truncated input or len == 0.
 */
size_t utf8_decode_scalar(const uint8_t *s, size_t len, uint32_t *cp);

/**
 * Error path for utf8_decode_scalar() == 0 (len > 0): returns the Unicode §3.9
 * maximal subpart length (1–3) and sets *truncated when the whole remainder is
 * a valid but incomplete prefix. Validity is decided by the same strict core.
 */
size_t utf8_failed_prefix(const uint8_t *s, size_t len, bool *truncated);

/**
 * Error path for an INVALID result: classifies the failure, given the maximal
 * subpart length k that utf8_failed_prefix() returned. Never NONE.
 */
decoder_utf8_error_t utf8_failed_class(const uint8_t *s, size_t len, size_t k);

/**
 * Generalized UTF-8 error path: where utf8_failed_class() said SURROGATE
 * (s starts with ED A0–BF), decodes the 3-byte surrogate sequence. Returns 3,
 * or 0 with *truncated telling a missing third byte from a bad one.
 */
size_t utf8_decode_surrogate(const uint8_t *s, size_t len, uint32_t *cp, bool *truncated);

/** Scalar values only: refuses surrogates (RFC 3629). */
size_t utf8_encode(uint32_t cp, uint8_t *output, size_t output_cap);

/** Any code point up to U+10FFFF, surrogates in the 3-byte form. */
size_t utf8_encode_code_point(uint32_t cp, uint8_t *output, size_t output_cap);

/**
 * The unit that ends at byte offset end, as the forward reader segments the
 * text: decoder_utf8_read (or decoder_generalized_utf8_read when generalized)
 * at end - unit.length gives the same unit. When end falls inside a sequence
 * no unit ends there: the result is the part before end, read as if the slice
 * ended at end (E2 82 AC with end 2: TRUNCATED, length 2). For OK the scalar, for INVALID /
 * TRUNCATED the maximal subpart; a continuation byte no sequence claims is an
 * INVALID unit of length 1. EOF at end == 0; INVALID_ARGUMENT when end > len or
 * data is NULL with len > 0.
 */
decoder_utf8_unit_t utf8_read_before(const uint8_t *data, size_t len, size_t end,
                                     bool generalized);

/* The code space and its surrogates (Unicode §3.4 D9–D10, §3.8 D71–D74, §3.9 D76). */
#define UTF_MAX_CODE_POINT 0x10FFFFu

/* U+FFFD REPLACEMENT CHARACTER: what ill-formed input reads as where it is
 * replaced (Unicode §3.9.6, §5.22). */
#define UTF_REPLACEMENT_CHARACTER 0xFFFDu
#define UTF_SURROGATE_FIRST 0xD800u
#define UTF_SURROGATE_LAST 0xDFFFu

/* Surrogates and UTF-16 pairs (Unicode §3.8 D71–D75; UTF-16 §3.9 D91). The one place the
 * encoding-form arithmetic is written. */
static inline bool utf_is_surrogate(uint32_t cp) {
    return cp >= UTF_SURROGATE_FIRST && cp <= UTF_SURROGATE_LAST;
}
/* A Unicode scalar value (D76): <= U+10FFFF and not a surrogate. */
static inline bool utf_is_scalar_value(uint32_t cp) {
    return cp <= UTF_MAX_CODE_POINT && !utf_is_surrogate(cp);
}
static inline bool utf16_is_high_surrogate(uint32_t unit) { return unit >= 0xD800 && unit <= 0xDBFF; }
static inline bool utf16_is_low_surrogate(uint32_t unit) { return unit >= 0xDC00 && unit <= 0xDFFF; }

/* The supplementary code point of a high + low surrogate pair. */
static inline uint32_t utf16_pair_decode(uint32_t high, uint32_t low) {
    return 0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00);
}

/* The surrogate pair of a supplementary code point (U+10000..U+10FFFF). */
static inline void utf16_pair_encode(uint32_t cp, uint16_t out[2]) {
    uint32_t v = cp - 0x10000;
    out[0] = (uint16_t)(0xD800 + (v >> 10));
    out[1] = (uint16_t)(0xDC00 + (v & 0x3FF));
}

/* UTF-8 form lengths (Unicode §3.9, Table 3-6). The n-byte form (n = 1–4)
 * encodes the code points from utf8_form_last(n - 1) + 1 through
 * utf8_form_last(n); each continuation byte carries UTF8_CONTINUATION_BITS
 * bits of the code point. utf8_encoded_length() and the range decomposition
 * (utf8_range.c) read the form boundaries from here. */
#define UTF8_MAX_SEQUENCE_LENGTH 4
#define UTF8_CONTINUATION_BITS 6
static inline uint32_t utf8_form_last(size_t n) {
    return n == 1 ? 0x7Fu : n == 2 ? 0x7FFu : n == 3 ? 0xFFFFu : UTF_MAX_CODE_POINT;
}

/**
 * Scalar range → UTF-8 byte-range sequences (utf8_range.c). Precondition:
 * first <= last <= UTF_MAX_CODE_POINT. Writes the sequences in ascending order
 * and returns their number (0 for a range of surrogates only); the public
 * contract is decoder_utf8_range_sequences() in encoding.h.
 */
size_t utf8_range_sequences(uint32_t first, uint32_t last,
                            decoder_utf8_range_seq_t out[DECODER_UTF8_RANGE_SEQUENCES_MAX]);

/* Bytes in the UTF-8 form of cp (a surrogate takes the generalized 3-byte
 * form), 0 above U+10FFFF. From a code point only: the length of a sequence in
 * text comes from its lead byte through decoder_utf8_read, the strict reader. */
static inline size_t utf8_encoded_length(uint32_t cp) {
    return cp <= utf8_form_last(1)   ? 1
           : cp <= utf8_form_last(2) ? 2
           : cp <= utf8_form_last(3) ? 3
           : cp <= utf8_form_last(4) ? 4
                                     : 0;
}

/*
 * Bulk hooks, picked at link time: utf_encoding_bulk.c (global SIMD dispatch)
 * in the full library, utf_encoding_bulk_standalone.c (scalar loops) in the
 * standalone module. Only utf8_bulk_validate decides validity, and only where
 * a bulk validator exists; the strict scalar core is the reference it is
 * checked against.
 */

/**
 * Length of the ASCII prefix of s: the index of the first byte >= 0x80, or len.
 * The one "is this ASCII?" question for byte text: a caller handles the prefix
 * on its fast path and continues from there, instead of checking the whole
 * buffer first and then reading it again.
 */
size_t utf8_bulk_ascii_prefix(const uint8_t *s, size_t len);

/** Number of non-continuation bytes; a size upper bound, not a decode. */
size_t utf8_bulk_count(const uint8_t *s, size_t len);

/* The scalar value at s[pos] (pos < len) when a well-formed sequence starts
 * there (Unicode Table 3-7, the strict reading): its length, else 0. Inline,
 * for the one-pass UTF-8 engines (case mapping, normalization). */
static inline size_t utf8_scalar_at(const uint8_t *s, size_t len, size_t pos, uint32_t *cp) {
    uint8_t b0 = s[pos];
    size_t left = len - pos;
    if (b0 < 0x80) {
        *cp = b0;
        return 1;
    }
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        if (left < 2 || (s[pos + 1] & 0xC0) != 0x80)
            return 0;
        *cp = ((uint32_t)(b0 & 0x1F) << 6) | (s[pos + 1] & 0x3F);
        return 2;
    }
    if (b0 >= 0xE0 && b0 <= 0xEF) {
        if (left < 3)
            return 0;
        uint8_t b1 = s[pos + 1], b2 = s[pos + 2];
        uint8_t lo = b0 == 0xE0 ? 0xA0 : 0x80, hi = b0 == 0xED ? 0x9F : 0xBF;
        if (b1 < lo || b1 > hi || (b2 & 0xC0) != 0x80)
            return 0;
        *cp = ((uint32_t)(b0 & 0x0F) << 12) | ((uint32_t)(b1 & 0x3F) << 6) | (b2 & 0x3F);
        return 3;
    }
    if (b0 >= 0xF0 && b0 <= 0xF4) {
        if (left < 4)
            return 0;
        uint8_t b1 = s[pos + 1], b2 = s[pos + 2], b3 = s[pos + 3];
        uint8_t lo = b0 == 0xF0 ? 0x90 : 0x80, hi = b0 == 0xF4 ? 0x8F : 0xBF;
        if (b1 < lo || b1 > hi || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80)
            return 0;
        *cp = ((uint32_t)(b0 & 0x07) << 18) | ((uint32_t)(b1 & 0x3F) << 12) |
              ((uint32_t)(b2 & 0x3F) << 6) | (b3 & 0x3F);
        return 4;
    }
    return 0;
}


/**
 * Whole-buffer UTF-8 validation in bulk: stores the answer in *valid and
 * returns true when the build has a bulk validator (the SIMD dispatch of the
 * full library); returns false when it has none (the standalone module), and
 * the caller runs the strict scalar core instead.
 */
bool utf8_bulk_validate(const uint8_t *s, size_t len, bool *valid);


#ifdef __cplusplus
}
#endif

#endif /* UTF_ENCODING_H */
