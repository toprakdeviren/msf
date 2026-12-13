/**
 * @file utf_encoding.c
 * @brief UTF-8 / UTF-16 / UTF-32 conversion and validation helpers.
 *
 * The one authority on well-formed UTF-8 (#0025): utf8_decode_scalar reads a
 * sequence by Unicode §3.9 Table 3-7 (D92; scalar values D76, no surrogates,
 * nothing above U+10FFFF), and every converter, validator and measure here
 * is built on it. Also here:
 *   - the classification of an ill-formed sequence: utf8_failed_prefix (its
 *     maximal subpart, D93b), utf8_failed_class, utf8_decode_surrogate (the
 *     generalized UTF-8 step: a surrogate's three bytes);
 *   - the six converters, with one contract (their caller is encoding.c's
 *     CONVERT): non-NULL pointers, input length > 0, capacity > 0; the result
 *     DECODER_SUCCESS, DECODER_ERROR_BUFFER_TOO_SMALL or the input's error,
 *     and the length written only meaningful on success;
 *   - the measures, the validators, the encoders and decoder_utf8_length.
 * The vector paths are the bulk hooks' (utf_encoding_bulk.c); the output
 * rule and the code unit readers are encoding.c's. Part of the standalone
 * utf8 module (`make utf8`).
 */

#include "utf_encoding.h"

#include <string.h>

#include "compiler.h"

static const uint8_t utf8_lead_length[256] = {
    // 0x00-0x7F: ASCII (1 byte)
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x00-0x0F
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x10-0x1F
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x20-0x2F
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x30-0x3F
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x40-0x4F
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x50-0x5F
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x60-0x6F
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  // 0x70-0x7F

    // 0x80-0xBF: Continuation bytes (invalid as start byte)
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x80-0x8F
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x90-0x9F
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0xA0-0xAF
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0xB0-0xBF

    // 0xC0-0xDF: 2-byte sequence start
    // Note: 0xC0-0xC1 are invalid (overlong: encode U+0000-U+007F as 2 bytes)
    0, 0, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,  // 0xC0-0xCF
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,  // 0xD0-0xDF

    // 0xE0-0xEF: 3-byte sequence start
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,  // 0xE0-0xEF

    // 0xF0-0xF7: 4-byte lead bit pattern. F5..F7 are never well-formed (above
    // U+10FFFF, no lead in Table 3-7); they are rejected by the range check
    // after decoding (utf8_failed_class relies on that: C0/C1 fail here, F5..F7
    // there).
    4, 4, 4, 4, 4, 4, 4, 4,  // 0xF0-0xF7

    // 0xF8-0xFF: Invalid (5+ byte sequences not allowed in UTF-8)
    0, 0, 0, 0, 0, 0, 0, 0  // 0xF8-0xFF
};

/* The UTF-8 bytes of cp in its n-byte form (n = utf8_encoded_length(cp), 1–4).
 * The one encoder: the conversions and utf8_encode_code_point write through it. */
static ALWAYS_INLINE void utf8_put(uint32_t cp, size_t n, uint8_t *out) {
    if (n == 1) {
        out[0] = (uint8_t)cp;
    } else if (n == 2) {
        out[0] = (uint8_t)(0xC0 | (cp >> 6));
        out[1] = (uint8_t)(0x80 | (cp & 0x3F));
    } else if (n == 3) {
        out[0] = (uint8_t)(0xE0 | (cp >> 12));
        out[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (uint8_t)(0x80 | (cp & 0x3F));
    } else {
        out[0] = (uint8_t)(0xF0 | (cp >> 18));
        out[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (uint8_t)(0x80 | (cp & 0x3F));
    }
}

/* The ASCII runs of UTF-8 to UTF-32 (#0104). The loop decodes one code
 * point as before; when it was ASCII and the next byte is too, the run from
 * there is measured to its end and widened in one call. A lone ASCII byte
 * between non-ASCII ones (the space of Cyrillic or Greek text) costs one
 * compare; the run code stays out of the loop, which keeps text with no
 * ASCII (CJK) as fast as the plain loop. UTF-32 to UTF-8 has no run path:
 * measured, it cost Latin text with short ASCII runs more than it gave. */

/* Widens the ASCII bytes at the front of s (at most len) into out, eight
 * at a time; returns how many. */
static NOINLINE size_t widen_ascii(const uint8_t *s, size_t len, uint32_t *out) {
    size_t i = 0;
    for (; i + 8 <= len; i += 8) {
        uint64_t w;
        memcpy(&w, s + i, 8);
        uint64_t high = w & 0x8080808080808080ull;
        if (high) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            len = i + (size_t)__builtin_ctzll(high) / 8;
#else
            len = i + (size_t)__builtin_clzll(high) / 8;
#endif
            break;
        }
        for (size_t k = 0; k < 8; k++)
            out[i + k] = s[i + k];
    }
    for (; i < len && s[i] < 0x80; i++)
        out[i] = s[i];
    return i;
}

/**
 * @brief Decodes one UTF-8 sequence from the front of a byte span.
 *
 * The well-formedness rule is Unicode §3.9 D92, Table 3-7. The code decodes
 * first and checks ranges after: cp >= 0x80 / 0x800 / 0x10000 is the same as
 * the narrow second byte ranges of the table (no C0 C1, E0 A0..BF, F0
 * 90..BF), "not a surrogate" is ED 80..9F, and <= U+10FFFF is F4 80..8F (and
 * no F5..F7).
 *
 * @param utf8 Pointer to the first input byte.
 * @param len Number of bytes available from `utf8`.
 * @param out_cp Output scalar value on success.
 * @return Number of bytes consumed, or `0` on invalid input.
 */
static ALWAYS_INLINE size_t decode_one(const uint8_t *utf8, size_t len, uint32_t *out_cp) {
    if (UNLIKELY(len == 0))
        return 0;

    unsigned char b0 = (unsigned char)utf8[0];

    // ASCII fast path
    if (b0 < 0x80) {
        *out_cp = b0;
        return 1;
    }

    size_t seq_len = utf8_lead_length[b0];
    if (UNLIKELY(seq_len == 0 || seq_len > len))
        return 0;

    // Validate all continuation bytes (10xxxxxx)
    for (size_t i = 1; i < seq_len; i++) {
        if (UNLIKELY(((unsigned char)utf8[i] & 0xC0) != 0x80))
            return 0;
    }

    uint32_t cp;
    if (seq_len == 2) {
        cp = ((b0 & 0x1F) << 6) | (utf8[1] & 0x3F);
        // Overlong: must encode >= U+0080 (0xC0-0xC1 already blocked by LUT)
        if (UNLIKELY(cp < 0x80))
            return 0;
    } else if (seq_len == 3) {
        cp = ((b0 & 0x0F) << 12) | ((utf8[1] & 0x3F) << 6) | (utf8[2] & 0x3F);
        // Overlong or surrogate
        if (UNLIKELY(cp < 0x800 || utf_is_surrogate(cp)))
            return 0;
    } else { /* seq_len == 4 */
        cp = ((b0 & 0x07) << 18) | ((utf8[1] & 0x3F) << 12) | ((utf8[2] & 0x3F) << 6) |
             (utf8[3] & 0x3F);
        // Overlong or out of range
        if (UNLIKELY(cp < 0x10000 || cp > 0x10FFFF))
            return 0;
    }

    *out_cp = cp;
    return seq_len;
}

size_t utf8_decode_scalar(const uint8_t *utf8, size_t len, uint32_t *out_cp) {
    return decode_one(utf8, len, out_cp);
}

/**
 * @brief Converts a UTF-8 byte span to UTF-32 code points.
 *
 * @param utf8 Source UTF-8 bytes.
 * @param utf8_len Number of bytes in `utf8`.
 * @param utf32 Destination UTF-32 buffer.
 * @param utf32_cap Capacity of `utf32` in code points.
 * @param utf32_len Output count of written code points.
 * @return Conversion status code.
 */
decoder_status_t utf8_to_utf32(const uint8_t *utf8, size_t utf8_len, uint32_t *utf32, size_t utf32_cap,
                           size_t *utf32_len) {


    size_t input_pos = 0;
    size_t output_pos = 0;

    while (input_pos < utf8_len && output_pos < utf32_cap) {
        uint32_t cp;
        size_t consumed = decode_one(&utf8[input_pos], utf8_len - input_pos, &cp);
        if (UNLIKELY(consumed == 0)) {
            *utf32_len = output_pos;
            return DECODER_ERROR_INVALID_UTF8;
        }

        utf32[output_pos] = cp;
        input_pos += consumed;
        output_pos++;
        if (cp < 0x80 && input_pos < utf8_len && utf8[input_pos] < 0x80) {
            size_t left = utf8_len - input_pos, room = utf32_cap - output_pos;
            size_t run = widen_ascii(utf8 + input_pos, left < room ? left : room, utf32 + output_pos);
            input_pos += run;
            output_pos += run;
        }
    }

    *utf32_len = output_pos;

    // Check if we consumed all input
    if (input_pos < utf8_len) {
        return DECODER_ERROR_BUFFER_TOO_SMALL;
    }

    return DECODER_SUCCESS;
}

/**
 * @brief Converts UTF-8 to UTF-32 into a buffer sized by the caller, the ASCII
 *        prefix and the ASCII runs widened in bulk.
 *
 * Never allocates: when buf cannot hold the decoded text (the caller sizes it
 * with utf8_bulk_count(), an upper bound) the result is DECODER_ERROR_BUFFER_TOO_SMALL.
 *
 * @param utf8 Source UTF-8 bytes.
 * @param utf8_len Number of bytes in `utf8`.
 * @param buf Destination.
 * @param cap Capacity of `buf` in code points.
 * @param utf32_len Output count of written code points.
 * @return DECODER_SUCCESS, DECODER_ERROR_INVALID_UTF8, DECODER_ERROR_BUFFER_TOO_SMALL or DECODER_ERROR_INVALID_INPUT.
 */
decoder_status_t utf8_to_utf32_bulk(const uint8_t *utf8, size_t utf8_len, uint32_t *buf, size_t cap,
                                size_t *utf32_len) {
    if (UNLIKELY(!utf8 || !buf || !utf32_len)) {
        return DECODER_ERROR_INVALID_INPUT;
    }
    *utf32_len = 0;
    if (UNLIKELY(utf8_len == 0)) {
        return DECODER_SUCCESS;
    }

    // The ASCII prefix is widened byte for byte; decoding starts after it.
    size_t ascii = utf8_bulk_ascii_prefix(utf8, utf8_len);
    if (UNLIKELY(ascii > cap)) {
        return DECODER_ERROR_BUFFER_TOO_SMALL;
    }
    for (size_t i = 0; i < ascii; i++) {
        buf[i] = (uint8_t)utf8[i];
    }
    size_t input_pos = ascii;
    size_t output_pos = ascii;

    while (input_pos < utf8_len) {
        uint32_t cp;
        size_t consumed = decode_one(&utf8[input_pos], utf8_len - input_pos, &cp);
        if (UNLIKELY(consumed == 0)) {
            *utf32_len = output_pos;
            return DECODER_ERROR_INVALID_UTF8;
        }
        if (UNLIKELY(output_pos >= cap)) {
            *utf32_len = output_pos;
            return DECODER_ERROR_BUFFER_TOO_SMALL;
        }
        buf[output_pos++] = cp;
        input_pos += consumed;
        if (cp < 0x80 && input_pos < utf8_len && utf8[input_pos] < 0x80) {
            size_t left = utf8_len - input_pos, room = cap - output_pos;
            size_t run = widen_ascii(utf8 + input_pos, left < room ? left : room, buf + output_pos);
            input_pos += run;
            output_pos += run;
        }
    }

    *utf32_len = output_pos;
    return DECODER_SUCCESS;
}

/**
 * @brief Converts UTF-32 code points to UTF-8 bytes.
 *
 * The encoder stops on the first invalid scalar or when the destination buffer
 * runs out of space. In both cases, `*utf8_len` reports the valid prefix that
 * was already written.
 *
 * @param utf32 Source UTF-32 code points.
 * @param utf32_len Number of code points in `utf32`.
 * @param utf8 Destination UTF-8 buffer.
 * @param utf8_cap Capacity of `utf8` in bytes.
 * @param utf8_len Output count of written bytes.
 * @return Conversion status code.
 */
decoder_status_t utf32_to_utf8(const uint32_t *utf32, size_t utf32_len, uint8_t *utf8, size_t utf8_cap,
                           size_t *utf8_len) {


    size_t output_pos = 0;

    for (size_t i = 0; i < utf32_len; i++) {
        uint32_t cp = utf32[i];

        if (cp < 0x80) {
            if (UNLIKELY(output_pos >= utf8_cap)) {
                *utf8_len = output_pos;
                return DECODER_ERROR_BUFFER_TOO_SMALL;
            }
            utf8[output_pos++] = (uint8_t)cp;
            continue;
        }
        if (cp < 0x800) { /* two bytes; every such code point is a scalar value */
            if (UNLIKELY(output_pos + 2 > utf8_cap)) {
                *utf8_len = output_pos;
                return DECODER_ERROR_BUFFER_TOO_SMALL;
            }
            utf8_put(cp, 2, utf8 + output_pos);
            output_pos += 2;
            continue;
        }

        if (UNLIKELY(!utf_is_scalar_value(cp))) {
            *utf8_len = output_pos;
            return DECODER_ERROR_INVALID_CODEPOINT;
        }
        size_t n = utf8_encoded_length(cp);
        if (UNLIKELY(output_pos + n > utf8_cap)) {
            *utf8_len = output_pos;
            return DECODER_ERROR_BUFFER_TOO_SMALL;
        }
        utf8_put(cp, n, utf8 + output_pos);
        output_pos += n;
    }

    *utf8_len = output_pos;
    return DECODER_SUCCESS;
}

/**
 * @brief Converts UTF-8 directly to UTF-16 without an intermediate UTF-32 buffer.
 *
 * @param utf8 Source UTF-8 bytes.
 * @param utf8_len Number of bytes in `utf8`.
 * @param utf16 Destination UTF-16 buffer.
 * @param utf16_cap Capacity of `utf16` in code units.
 * @param utf16_len Output count of written UTF-16 code units.
 * @return Conversion status code.
 */
decoder_status_t utf8_to_utf16(const uint8_t *utf8, size_t utf8_len, uint16_t *utf16, size_t utf16_cap,
                           size_t *utf16_len) {


    // Direct single-pass conversion (no intermediate UTF-32 buffer)
    size_t in_pos = 0;
    size_t out_pos = 0;

    while (in_pos < utf8_len && out_pos < utf16_cap) {
        uint32_t cp;
        size_t consumed = decode_one(&utf8[in_pos], utf8_len - in_pos, &cp);
        if (UNLIKELY(consumed == 0)) {
            *utf16_len = out_pos;
            return DECODER_ERROR_INVALID_UTF8;
        }

        // Encode to UTF-16
        if (cp < 0x10000) {
            utf16[out_pos++] = (uint16_t)cp;
        } else {
            if (UNLIKELY(out_pos + 2 > utf16_cap)) {
                *utf16_len = out_pos;
                return DECODER_ERROR_BUFFER_TOO_SMALL;
            }
            utf16_pair_encode(cp, &utf16[out_pos]);
            out_pos += 2;
        }
        in_pos += consumed;
    }

    *utf16_len = out_pos;
    return (in_pos < utf8_len) ? DECODER_ERROR_BUFFER_TOO_SMALL : DECODER_SUCCESS;
}

/**
 * @brief Converts UTF-16 directly to UTF-8 while validating surrogate pairs.
 *
 * @param utf16 Source UTF-16 code units.
 * @param utf16_len Number of code units in `utf16`.
 * @param utf8 Destination UTF-8 buffer.
 * @param utf8_cap Capacity of `utf8` in bytes.
 * @param utf8_len Output count of written bytes.
 * @return Conversion status code.
 */
decoder_status_t utf16_to_utf8(const uint16_t *utf16, size_t utf16_len, uint8_t *utf8, size_t utf8_cap,
                           size_t *utf8_len) {


    // Direct single-pass conversion (no intermediate UTF-32 buffer)
    size_t in_pos = 0;
    size_t out_pos = 0;

    while (in_pos < utf16_len) {
        uint32_t cp;
        uint16_t unit = utf16[in_pos];

        if (LIKELY(!utf_is_surrogate(unit))) {
            // BMP character
            cp = unit;
            in_pos++;
        } else if (utf16_is_high_surrogate(unit)) {
            if (UNLIKELY(in_pos + 1 >= utf16_len || !utf16_is_low_surrogate(utf16[in_pos + 1]))) {
                *utf8_len = out_pos;
                return DECODER_ERROR_INVALID_UTF16;
            }
            cp = utf16_pair_decode(unit, utf16[in_pos + 1]);
            in_pos += 2;
        } else {
            *utf8_len = out_pos;
            return DECODER_ERROR_INVALID_UTF16;
        }

        size_t n = utf8_encoded_length(cp);
        if (UNLIKELY(out_pos + n > utf8_cap)) {
            *utf8_len = out_pos;
            return DECODER_ERROR_BUFFER_TOO_SMALL;
        }
        utf8_put(cp, n, utf8 + out_pos);
        out_pos += n;
    }

    *utf8_len = out_pos;
    return DECODER_SUCCESS;
}

/**
 * @brief Converts UTF-16 code units to UTF-32 code points.
 *
 * @param utf16 Source UTF-16 code units.
 * @param utf16_len Number of code units in `utf16`.
 * @param utf32 Destination UTF-32 buffer.
 * @param utf32_cap Capacity of `utf32` in code points.
 * @param utf32_len Output count of written code points.
 * @return Conversion status code.
 */
decoder_status_t utf16_to_utf32(const uint16_t *utf16, size_t utf16_len, uint32_t *utf32,
                            size_t utf32_cap, size_t *utf32_len) {


    size_t input_pos = 0;
    size_t output_pos = 0;

    while (input_pos < utf16_len && output_pos < utf32_cap) {
        uint16_t unit = utf16[input_pos];

        if (utf16_is_high_surrogate(unit)) {
            if (UNLIKELY(input_pos + 1 >= utf16_len ||
                         !utf16_is_low_surrogate(utf16[input_pos + 1]))) {
                *utf32_len = output_pos;
                return DECODER_ERROR_INVALID_UTF16;
            }
            utf32[output_pos] = utf16_pair_decode(unit, utf16[input_pos + 1]);
            input_pos += 2;
        } else if (utf16_is_low_surrogate(unit)) {
            *utf32_len = output_pos;
            return DECODER_ERROR_INVALID_UTF16;
        } else {
            utf32[output_pos] = unit;
            input_pos++;
        }
        output_pos++;
    }

    *utf32_len = output_pos;

    // Check if we consumed all input
    if (input_pos < utf16_len) {
        return DECODER_ERROR_BUFFER_TOO_SMALL;
    }

    return DECODER_SUCCESS;
}

/**
 * @brief Converts UTF-32 code points to UTF-16 code units.
 *
 * @param utf32 Source UTF-32 code points.
 * @param utf32_len Number of code points in `utf32`.
 * @param utf16 Destination UTF-16 buffer.
 * @param utf16_cap Capacity of `utf16` in code units.
 * @param utf16_len Output count of written UTF-16 code units.
 * @return Conversion status code.
 */
decoder_status_t utf32_to_utf16(const uint32_t *utf32, size_t utf32_len, uint16_t *utf16,
                            size_t utf16_cap, size_t *utf16_len) {


    size_t output_pos = 0;

    for (size_t i = 0; i < utf32_len; i++) {
        uint32_t cp = utf32[i];

        if (UNLIKELY(!utf_is_scalar_value(cp))) {
            *utf16_len = output_pos;
            return DECODER_ERROR_INVALID_CODEPOINT;
        }

        if (cp < 0x10000) {
            if (UNLIKELY(output_pos >= utf16_cap)) {
                *utf16_len = output_pos;
                return DECODER_ERROR_BUFFER_TOO_SMALL;
            }
            utf16[output_pos] = (uint16_t)cp;
            output_pos++;
        } else {
            if (UNLIKELY(output_pos + 2 > utf16_cap)) {
                *utf16_len = output_pos;
                return DECODER_ERROR_BUFFER_TOO_SMALL;
            }

            utf16_pair_encode(cp, &utf16[output_pos]);
            output_pos += 2;
        }
    }

    *utf16_len = output_pos;
    return DECODER_SUCCESS;
}

decoder_status_t utf8_measure(const uint8_t *utf8, size_t utf8_len, size_t *utf16_len, size_t *utf32_len) {
    size_t n16 = 0, n32 = 0;
    for (size_t i = 0; i < utf8_len;) {
        uint32_t cp;
        size_t consumed = decode_one(utf8 + i, utf8_len - i, &cp);
        if (UNLIKELY(consumed == 0))
            return DECODER_ERROR_INVALID_UTF8;
        i += consumed;
        n16 += cp > 0xFFFF ? 2 : 1;
        n32++;
    }
    *utf16_len = n16;
    *utf32_len = n32;
    return DECODER_SUCCESS;
}

decoder_status_t utf16_measure(const uint16_t *utf16, size_t utf16_len, size_t *utf8_len,
                           size_t *utf32_len) {
    size_t n8 = 0, n32 = 0;
    for (size_t i = 0; i < utf16_len;) {
        uint32_t cp = utf16[i];
        if (utf16_is_high_surrogate(utf16[i])) {
            if (UNLIKELY(i + 1 >= utf16_len || !utf16_is_low_surrogate(utf16[i + 1])))
                return DECODER_ERROR_INVALID_UTF16;
            cp = utf16_pair_decode(utf16[i], utf16[i + 1]);
            i += 2;
        } else if (UNLIKELY(utf16_is_low_surrogate(utf16[i]))) {
            return DECODER_ERROR_INVALID_UTF16;
        } else {
            i++;
        }
        n8 += utf8_encoded_length(cp);
        n32++;
    }
    *utf8_len = n8;
    *utf32_len = n32;
    return DECODER_SUCCESS;
}

decoder_status_t utf32_measure(const uint32_t *utf32, size_t utf32_len, size_t *utf8_len,
                           size_t *utf16_len) {
    size_t n8 = 0, n16 = 0;
    for (size_t i = 0; i < utf32_len; i++) {
        if (UNLIKELY(!utf_is_scalar_value(utf32[i])))
            return DECODER_ERROR_INVALID_CODEPOINT;
        n8 += utf8_encoded_length(utf32[i]);
        n16 += utf32[i] > 0xFFFF ? 2 : 1;
    }
    *utf8_len = n8;
    *utf16_len = n16;
    return DECODER_SUCCESS;
}

/**
 * @brief Validates an entire UTF-8 buffer.
 *
 * The ASCII prefix is skipped in bulk; the rest goes to the bulk validator
 * where the build has one (the full library's SIMD validator), else to the
 * strict decoder.
 *
 * @param utf8 Source UTF-8 bytes.
 * @param len Number of bytes in `utf8`.
 * @return `true` when the full buffer is valid UTF-8.
 */
bool is_valid_utf8(const uint8_t *utf8, size_t len) {
    if (UNLIKELY(!utf8)) {
        return false;
    }

    if (UNLIKELY(len == 0)) {
        return true;
    }

    // The ASCII prefix needs no more than the scan that finds its end; the
    // rest starts on a character boundary and goes to the bulk validator
    // when the build has one.
    size_t pos = utf8_bulk_ascii_prefix(utf8, len);
    bool valid;
    if (pos < len && utf8_bulk_validate(utf8 + pos, len - pos, &valid)) {
        return valid;
    }

    while (pos < len) {
        uint32_t cp;
        size_t consumed = decode_one(&utf8[pos], len - pos, &cp);
        if (UNLIKELY(consumed == 0))
            return false;
        pos += consumed;
    }

    return true;
}

/**
 * @brief Validates a UTF-16 buffer.
 *
 * @param utf16 Source UTF-16 code units.
 * @param len Number of code units in `utf16`.
 * @return `true` when the buffer contains only well-formed UTF-16.
 */
bool is_valid_utf16(const uint16_t *utf16, size_t len) {
    if (UNLIKELY(!utf16)) {
        return false;
    }

    if (UNLIKELY(len == 0)) {
        return true;
    }

    // Single-pass validation: check surrogate pairing as we go
    for (size_t i = 0; i < len; i++) {
        uint16_t unit = utf16[i];

        if (LIKELY(!utf_is_surrogate(unit))) {
            continue;  // Valid BMP character
        }

        if (utf16_is_high_surrogate(unit)) {
            // High surrogate — must be followed by low surrogate
            if (UNLIKELY(i + 1 >= len || !utf16_is_low_surrogate(utf16[i + 1])))
                return false;
            i++;  // Skip the low surrogate
        } else {
            // Lone low surrogate (0xDC00-0xDFFF)
            return false;
        }
    }

    return true;
}

/**
 * @brief Validates a UTF-32 buffer.
 *
 * @param utf32 Source UTF-32 code points.
 * @param len Number of code points in `utf32`.
 * @return `true` when every element is a Unicode scalar value.
 */
bool is_valid_utf32(const uint32_t *utf32, size_t len) {
    if (UNLIKELY(!utf32)) {
        return false;
    }

    if (UNLIKELY(len == 0)) {
        return true;
    }

    for (size_t i = 0; i < len; i++) {
        if (UNLIKELY(!utf_is_scalar_value(utf32[i])))
            return false;
    }

    return true;
}

/**
 * @brief Asks the strict core whether `s[0..k)` can start a well-formed sequence.
 *
 * The prefix is completed to `seq_len` bytes and handed to the core, so no
 * validation rule is restated here. For `k >= 2` the bytes after the prefix are
 * unconstrained within 80–BF (overlong, surrogate and U+10FFFF limits are all
 * decided by the first two bytes), so padding with 0x80 is enough. For `k == 1`
 * the second byte decides; every permitted second-byte range contains 0x80 or
 * 0xBF, so trying both is enough.
 */
static bool utf8_prefix_can_complete(const uint8_t *s, size_t k, size_t seq_len) {
    uint8_t buf[4];
    uint32_t cp;

    for (size_t i = 0; i < seq_len; i++) {
        buf[i] = i < k ? s[i] : 0x80;
    }
    if (decode_one(buf, seq_len, &cp) != 0) {
        return true;
    }
    if (k == 1) {
        buf[1] = 0xBF;
        return decode_one(buf, seq_len, &cp) != 0;
    }
    return false;
}

/**
 * @brief Classifies a sequence the strict core rejected (error path only).
 *
 * Computes the Unicode §3.9 maximal subpart: the longest prefix of `s` that is
 * also a prefix of some well-formed sequence, or 1 when the lead byte cannot
 * start one.
 *
 * @param s Source bytes where `utf8_decode_scalar` returned 0; `len > 0`.
 * @param len Number of bytes available from `s`.
 * @param truncated Set to true when the whole remainder of `s` is a valid but
 *                  incomplete prefix; false when the prefix is broken.
 * @return Maximal subpart length (1–3), or 0 when `len == 0`.
 */
size_t utf8_failed_prefix(const uint8_t *s, size_t len, bool *truncated) {
    *truncated = false;
    if (len == 0) {
        return 0;
    }

    size_t seq_len = utf8_lead_length[s[0]];
    if (seq_len < 2) {
        return 1;
    }

    size_t k = 0;
    while (k < seq_len && k < len && utf8_prefix_can_complete(s, k + 1, seq_len)) {
        k++;
    }
    if (k == 0) {
        return 1;
    }
    if (k == len && k < seq_len) {
        *truncated = true;
    }
    return k;
}

/**
 * @brief Classifies an INVALID result (error path only).
 *
 * Validity stays with the strict core: whether the lead byte can start a
 * sequence is asked through utf8_prefix_can_complete(). Only the reason is
 * derived here. A continuation-shaped byte after a valid lead can fail only on
 * range (Table 3-7 constrains the second byte alone), so the range classes are
 * read off the value the lead and second byte fix: below the length's minimum
 * is overlong, U+D800..U+DFFF is a surrogate, above U+10FFFF is too large.
 *
 * @param s Source bytes where utf8_decode_scalar() returned 0 and
 *          utf8_failed_prefix() did not report truncation.
 * @param len Number of bytes available from `s` (> 0).
 * @param k Maximal subpart length from utf8_failed_prefix().
 * @return The error class; never DECODER_UTF8_ERROR_NONE.
 */
decoder_utf8_error_t utf8_failed_class(const uint8_t *s, size_t len, size_t k) {
    uint8_t b0 = s[0];
    if ((b0 & 0xC0) == 0x80) {
        return DECODER_UTF8_ERROR_UNEXPECTED_CONTINUATION;
    }
    if (b0 >= 0xF8) {
        return DECODER_UTF8_ERROR_INVALID_BYTE;
    }

    // Length from the bit pattern (C0–DF: 2, E0–EF: 3, F0–F7: 4), not from
    // the core's table, which already refuses C0/C1.
    size_t n = b0 < 0xE0 ? 2 : b0 < 0xF0 ? 3 : 4;
    bool lead_ok = utf8_lead_length[b0] == n && utf8_prefix_can_complete(s, 1, n);

    uint8_t b1 = 0x80;  // lead alone: the smallest value it can reach
    if (lead_ok) {
        if (k >= len || (s[k] & 0xC0) != 0x80) {
            return DECODER_UTF8_ERROR_BAD_CONTINUATION;
        }
        b1 = s[1];
    }

    static const uint8_t lead_mask[5] = {0, 0, 0x1F, 0x0F, 0x07};
    uint32_t cp = ((uint32_t)(b0 & lead_mask[n]) << (6 * (n - 1))) |
                  ((uint32_t)(b1 & 0x3F) << (6 * (n - 2)));
    if (cp > 0x10FFFF) {
        return DECODER_UTF8_ERROR_TOO_LARGE;
    }
    if (utf_is_surrogate(cp)) {
        return DECODER_UTF8_ERROR_SURROGATE;
    }
    return DECODER_UTF8_ERROR_OVERLONG;
}

/**
 * @brief Decodes a 3-byte surrogate sequence (generalized UTF-8).
 *
 * Called only where the strict core reported DECODER_UTF8_ERROR_SURROGATE,
 * i.e. `s` starts with ED A0–BF: the strict rules already hold for the first
 * two bytes, so only the third byte is left to check.
 *
 * @param s Source bytes starting with ED A0–BF; `len >= 2`.
 * @param len Number of bytes available from `s`.
 * @param cp Output surrogate code point (U+D800..U+DFFF) on success.
 * @param truncated Set to true when `s` ends after the second byte.
 * @return 3 on success, or 0 when the third byte is missing or is not 80–BF.
 */
size_t utf8_decode_surrogate(const uint8_t *s, size_t len, uint32_t *cp, bool *truncated) {
    *truncated = len < 3;
    if (*truncated || (s[2] & 0xC0) != 0x80) {
        return 0;
    }
    *cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
    return 3;
}

/**
 * @brief Encodes one Unicode scalar value as UTF-8.
 *
 * @param cp Code point to encode.
 * @param output Destination buffer.
 * @param output_cap Capacity of `output` in bytes.
 * @return Number of bytes written, or `0` on invalid input / small buffer.
 */
size_t utf8_encode(uint32_t cp, uint8_t *output, size_t output_cap) {
    // Reject surrogates (U+D800..U+DFFF) per RFC 3629
    if (UNLIKELY(utf_is_surrogate(cp)))
        return 0;
    return utf8_encode_code_point(cp, output, output_cap);
}

/**
 * @brief Encodes one code point U+0000..U+10FFFF, surrogates included.
 *
 * The encoding rule shared by utf8_encode() (which first refuses surrogates)
 * and generalized UTF-8, where a surrogate takes the 3-byte form.
 *
 * @param cp Code point to encode.
 * @param output Destination buffer.
 * @param output_cap Capacity of `output` in bytes.
 * @return Number of bytes written, or `0` above U+10FFFF / on a small buffer.
 */
size_t utf8_encode_code_point(uint32_t cp, uint8_t *output, size_t output_cap) {
    size_t n = utf8_encoded_length(cp);
    if (UNLIKELY(!output || n == 0 || n > output_cap)) {
        return 0;
    }
    utf8_put(cp, n, output);
    return n;
}

/**
 * @brief Counts UTF-8 code points in a byte buffer (encoding.h).
 *
 * Counts non-continuation bytes through the bulk hook (SIMD in the full
 * library, a scalar loop in the standalone module). Does not validate.
 */
size_t decoder_utf8_length(const uint8_t *str, size_t byte_len) {
    if (UNLIKELY(!str || byte_len == 0)) {
        return 0;
    }
    return utf8_bulk_count(str, byte_len);
}
