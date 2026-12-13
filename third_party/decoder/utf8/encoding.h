/**
 * @file encoding.h
 * @brief UTF-8 / UTF-16 / UTF-32 validation and conversion.
 *
 * The conversion functions follow the output-buffer rule of docs/API.md
 * ("Output buffers"):
 *  - Return DECODER_SUCCESS (0) on success, or a negative decoder_status_t on failure.
 *  - The final pointer parameter gets the units written on success, the units
 *    needed on DECODER_ERROR_BUFFER_TOO_SMALL (dst may be NULL with capacity 0
 *    to ask for the size), and 0 on any other error.
 *  - Never write beyond dst_capacity.
 */
#ifndef DECODER_ENCODING_H
#define DECODER_ENCODING_H
#include "types.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 *  UTF-8
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Validates a UTF-8 byte sequence.
 *
 * Same strict rules as decoder_utf8_read(). In the full library the ASCII
 * prefix is found with a SIMD scan and the rest is validated by the SIMD
 * validator of the platform (NEON, SSE2, AVX2, WASM SIMD128); the standalone
 * utf8 module validates multibyte input with the scalar core.
 *
 * @param str   Pointer to the UTF-8 byte sequence.
 * @param len   Number of bytes to validate.
 * @return true if the entire sequence is well-formed UTF-8 (NULL with len 0:
 *         the empty text, true), false otherwise (NULL with len > 0: false).
 */
bool decoder_is_valid_utf8(const uint8_t *str, size_t len);

/**
 * @brief Returns the number of Unicode code points in a UTF-8 string.
 *
 * Counts the bytes that are not continuation bytes (0x80–0xBF), without
 * validating: for well-formed input that is the number of code points, for
 * ill-formed input an upper bound on what decoder_utf8_to_utf32() and
 * decoder_utf8_read() decode. 0 for NULL.
 *
 * @param str       Pointer to the UTF-8 byte sequence.
 * @param byte_len  Number of bytes in the string.
 * @return The number of non-continuation bytes.
 */
size_t decoder_utf8_length(const uint8_t *str, size_t byte_len);

/**
 * @brief Status of decoder_utf8_read().
 *
 * Deliberately a separate small enum rather than decoder_status_t: it is stored
 * in a uint8_t field of a by-value result struct.
 */
typedef enum {
    DECODER_UTF8_OK = 0,          /**< A well-formed scalar starts at pos. */
    DECODER_UTF8_INVALID,         /**< The bytes at pos cannot start a well-formed sequence. */
    DECODER_UTF8_TRUNCATED,       /**< Valid but incomplete prefix running to the end of the slice. */
    DECODER_UTF8_EOF,             /**< pos == len. */
    DECODER_UTF8_INVALID_ARGUMENT /**< pos > len, or data == NULL with len > 0. */
} decoder_utf8_status_t;

/**
 * @brief Why decoder_utf8_read() returned INVALID (decoder_utf8_unit_t.error).
 *
 * Extra information next to the maximal subpart length; it does not change
 * status or length. Every INVALID result has exactly one class other than
 * NONE; every other status has NONE. "Offending byte" below is where the
 * maximal subpart ends: data[pos + length] for BAD_CONTINUATION and for the
 * range classes after a valid lead, data[pos] for a lead that can never start
 * a well-formed sequence.
 */
typedef enum {
    DECODER_UTF8_ERROR_NONE = 0,                /**< Status is not INVALID. */
    DECODER_UTF8_ERROR_UNEXPECTED_CONTINUATION, /**< Lead position holds 80–BF. */
    DECODER_UTF8_ERROR_INVALID_BYTE,            /**< F8–FF: never part of UTF-8. */
    DECODER_UTF8_ERROR_BAD_CONTINUATION,        /**< A byte after a valid prefix is not 80–BF. */
    DECODER_UTF8_ERROR_OVERLONG,                /**< C0, C1; E0 80–9F; F0 80–8F. */
    DECODER_UTF8_ERROR_SURROGATE,               /**< ED A0–BF (U+D800..U+DFFF). */
    DECODER_UTF8_ERROR_TOO_LARGE,               /**< F4 90–BF; F5–F7 (above U+10FFFF). */
    DECODER_UTF8_ERROR_TRUNCATED /**< Input ends inside a sequence. Never set by
                                      decoder_utf8_read() (its status says so);
                                      used by whole-input validators. */
} decoder_utf8_error_t;

/**
 * @brief Result of decoder_utf8_read(). 8 bytes; returned by value.
 *
 * The meaning of `length` depends on `status`; it is not always "bytes consumed":
 *  - OK:               byte length of the scalar (1–4).
 *  - INVALID:          Unicode §3.9 maximal subpart length (1–3). This is encoding
 *                      information (the U+FFFD substitution unit), not a recovery
 *                      instruction; how many bytes to skip is the caller's decision.
 *  - TRUNCATED:        length of the valid prefix present (1–3), i.e. all bytes
 *                      from pos to len. A streaming caller may keep these bytes and
 *                      re-read them once more input arrives.
 *  - EOF, INVALID_ARGUMENT: 0.
 *
 * `scalar` is 0 for every status other than OK. `error` classifies INVALID
 * (see decoder_utf8_error_t) and is NONE otherwise.
 */
typedef struct {
    uint32_t scalar;
    uint8_t length;
    uint8_t status; /**< decoder_utf8_status_t */
    uint8_t error;  /**< decoder_utf8_error_t */
} decoder_utf8_unit_t;

/**
 * @brief Reads one UTF-8 scalar at byte offset pos of a length-delimited slice.
 *
 * Applies the same strict rules as decoder_is_valid_utf8() and the conversion
 * functions: rejects stray continuation bytes, overlong forms, surrogates
 * (U+D800..U+DFFF) and values above U+10FFFF. The slice need not be
 * NUL-terminated; no byte at or beyond `data + len` is read. U+0000 is an
 * ordinary scalar. Nothing is allocated.
 *
 * A prefix is TRUNCATED only when every byte present is valid so far
 * (e.g. `E2 82` at the end of the slice). If the bytes present are already
 * ill-formed the result is INVALID even at the end of the slice
 * (e.g. `E0 80`, `ED A0`, `F0 8F`, `F4 90` → INVALID, length 1).
 *
 * Argument rules: `pos > len` is INVALID_ARGUMENT, not EOF. `data == NULL` with
 * `len == 0` is an empty slice (EOF at pos 0); with `len > 0` it is
 * INVALID_ARGUMENT.
 *
 * @param data  Slice start.
 * @param len   Slice length in bytes.
 * @param pos   Byte offset to read at (0..len).
 * @return The status, scalar, status-dependent length and, for INVALID, the
 *         error class (see decoder_utf8_unit_t).
 */
decoder_utf8_unit_t decoder_utf8_read(const uint8_t *data, size_t len, size_t pos);

/**
 * @brief Reports whether cp is a Unicode scalar value.
 *
 * A scalar value is U+0000..U+10FFFF excluding the surrogates U+D800..U+DFFF;
 * exactly the values UTF-8, UTF-16 and UTF-32 can encode. This is the rule the
 * readers, validators and encoders in this header apply. Says nothing about
 * whether cp is assigned.
 *
 * @param cp  Value to test.
 * @return true if cp is a Unicode scalar value.
 */
bool decoder_is_scalar_value(uint32_t cp);

/**
 * @brief Encodes one Unicode scalar value as UTF-8.
 *
 * Writes 1–4 bytes to out. Writes nothing and returns 0 when cp is not a
 * scalar value (see decoder_is_scalar_value()) or out is NULL. No NUL
 * terminator is written.
 *
 * @param cp   Scalar value to encode.
 * @param out  Destination with room for at least 4 bytes.
 * @return Number of bytes written (1–4), or 0.
 */
size_t decoder_utf8_encode_scalar(uint32_t cp, uint8_t out[4]);

/**
 * @brief One UTF-8 byte-range sequence (decoder_utf8_range_sequences()).
 *
 * A byte string matches it when the string is `length` bytes long and
 * lo[k] <= byte k <= hi[k] for every k < length. Entries at k >= length are 0.
 * Plain data: 9 bytes, no padding, no pointers.
 */
typedef struct {
    uint8_t length; /**< Bytes in each matching string (1–4). */
    uint8_t lo[4];  /**< Lowest allowed value of each byte. */
    uint8_t hi[4];  /**< Highest allowed value of each byte. */
} decoder_utf8_range_seq_t;

/**
 * @brief The most sequences decoder_utf8_range_sequences() writes for one range.
 *
 * A caller that passes an array of this many entries never gets
 * DECODER_ERROR_BUFFER_TOO_SMALL.
 */
#define DECODER_UTF8_RANGE_SEQUENCES_MAX 21

/**
 * @brief Describes the UTF-8 forms of a range of scalar values as byte-range sequences.
 *
 * The input is the inclusive code point range [first, last]. Surrogate code
 * points (U+D800..U+DFFF) in it are not scalar values, have no UTF-8 form and
 * are left out; a range of surrogates only gives no sequence.
 *
 * Guarantee: the byte strings matched by the written sequences are exactly the
 * well-formed UTF-8 encodings of the scalar values in [first, last]: every
 * such encoding matches, and no other byte string does (no ill-formed,
 * overlong or surrogate sequence, nothing outside the range). No byte string
 * matches two sequences. The sequences come in ascending order: every string
 * matched by sequence j precedes, as a scalar value and byte-lexicographically,
 * every string matched by sequence j + 1. The result is a pure function of
 * (first, last).
 *
 * Not guaranteed: the smallest possible number of sequences, or any particular
 * split beyond the order above (only the bound DECODER_UTF8_RANGE_SEQUENCES_MAX).
 *
 * Output rules: `*count` is written on every return except when `count` is
 * NULL. On success it is the number of sequences written. When that number is
 * larger than `capacity`, nothing is written to `out`, the call returns
 * DECODER_ERROR_BUFFER_TOO_SMALL and `*count` is the number needed; so
 * `out == NULL, capacity == 0` is a size query. Nothing is allocated.
 *
 * @param first     First code point of the range (inclusive).
 * @param last      Last code point of the range (inclusive).
 * @param out       Destination array of `capacity` entries (may be NULL when capacity is 0).
 * @param capacity  Number of entries in `out`.
 * @param count     Output: number of sequences (see above).
 * @return DECODER_SUCCESS;
 *         DECODER_ERROR_BUFFER_TOO_SMALL (see above);
 *         DECODER_ERROR_INVALID_ARGUMENT if first > last or last > 0x10FFFF
 *         (`*count` = 0, nothing written);
 *         DECODER_ERROR_INVALID_INPUT if `count` is NULL, or `out` is NULL with
 *         capacity > 0 (`*count` = 0 when it can be written, nothing written).
 */
decoder_status_t decoder_utf8_range_sequences(uint32_t first, uint32_t last,
                                              decoder_utf8_range_seq_t *out, size_t capacity,
                                              size_t *count);

/**
 * @brief Reads one generalized UTF-8 code point at byte offset pos.
 *
 * Generalized UTF-8 is UTF-8 that also encodes the surrogate code points
 * U+D800..U+DFFF, in the 3-byte form ED A0–BF 80–BF. It is the decoding
 * superset of WTF-8 and CESU-8 (JavaScript and Java strings carried as bytes):
 * every surrogate is read on its own, a lead and trail pair is not combined.
 *
 * The contract is decoder_utf8_read()'s with one change: a surrogate sequence
 * is OK (length 3, `scalar` holds the surrogate code point), so
 * DECODER_UTF8_ERROR_SURROGATE never appears. `ED A0` at the end of the slice
 * is TRUNCATED (length 2); `ED A0` followed by a non-continuation byte is
 * INVALID, BAD_CONTINUATION, length 2.
 *
 * @param data  Slice start.
 * @param len   Slice length in bytes.
 * @param pos   Byte offset to read at (0..len).
 * @return As decoder_utf8_read(), with surrogates accepted.
 */
decoder_utf8_unit_t decoder_generalized_utf8_read(const uint8_t *data, size_t len, size_t pos);

/**
 * @brief Encodes one code point as generalized UTF-8.
 *
 * Like decoder_utf8_encode_scalar(), but a surrogate code point U+D800..U+DFFF
 * is written in the 3-byte form instead of being refused. Writes nothing and
 * returns 0 above U+10FFFF or when out is NULL.
 *
 * @param cp   Code point U+0000..U+10FFFF.
 * @param out  Destination with room for at least 4 bytes.
 * @return Number of bytes written (1–4), or 0.
 */
size_t decoder_generalized_utf8_encode(uint32_t cp, uint8_t out[4]);

/**
 * @brief Converts a UTF-8 byte sequence to UTF-32 code points.
 *
 * @param src            Source UTF-8 bytes.
 * @param src_len        Number of source bytes.
 * @param dst            Destination buffer for UTF-32 code points.
 * @param dst_capacity   Maximum number of uint32_t values to write.
 * @param code_points_written  Output: number of code points written to dst (the number needed on
 *                       DECODER_ERROR_BUFFER_TOO_SMALL; docs/API.md "Output buffers").
 * @return DECODER_SUCCESS on success, or a negative decoder_status_t on error.
 */
decoder_status_t decoder_utf8_to_utf32(const uint8_t *src, size_t src_len, uint32_t *dst,
                                       size_t dst_capacity, size_t *code_points_written);

/**
 * @brief Converts UTF-32 code points to a UTF-8 byte sequence.
 *
 * @param src            Source UTF-32 code points.
 * @param src_len        Number of source code points.
 * @param dst            Destination buffer for UTF-8 bytes.
 * @param dst_capacity   Maximum number of bytes to write.
 * @param bytes_written  Output: number of bytes written to dst (the number needed on
 *                       DECODER_ERROR_BUFFER_TOO_SMALL; docs/API.md "Output buffers").
 * @return DECODER_SUCCESS on success, or a negative decoder_status_t on error.
 */
decoder_status_t decoder_utf32_to_utf8(const uint32_t *src, size_t src_len, uint8_t *dst,
                                       size_t dst_capacity, size_t *bytes_written);

/**
 * @brief Converts a UTF-8 byte sequence to UTF-16 code units.
 *
 * Supplementary characters (U+10000..U+10FFFF) are encoded as surrogate pairs.
 *
 * @param src            Source UTF-8 bytes.
 * @param src_len        Number of source bytes.
 * @param dst            Destination buffer for UTF-16 code units.
 * @param dst_capacity   Maximum number of uint16_t values to write.
 * @param units_written  Output: number of UTF-16 code units written to dst (the number needed on
 *                       DECODER_ERROR_BUFFER_TOO_SMALL; docs/API.md "Output buffers").
 * @return DECODER_SUCCESS on success, or a negative decoder_status_t on error.
 */
decoder_status_t decoder_utf8_to_utf16(const uint8_t *src, size_t src_len, uint16_t *dst,
                                       size_t dst_capacity, size_t *units_written);

/**
 * @brief Converts UTF-16 code units to a UTF-8 byte sequence.
 *
 * Properly handles surrogate pairs for supplementary characters.
 *
 * @param src            Source UTF-16 code units.
 * @param src_len        Number of source code units.
 * @param dst            Destination buffer for UTF-8 bytes.
 * @param dst_capacity   Maximum number of bytes to write.
 * @param bytes_written  Output: number of bytes written to dst (the number needed on
 *                       DECODER_ERROR_BUFFER_TOO_SMALL; docs/API.md "Output buffers").
 * @return DECODER_SUCCESS on success, or a negative decoder_status_t on error.
 */
decoder_status_t decoder_utf16_to_utf8(const uint16_t *src, size_t src_len, uint8_t *dst,
                                       size_t dst_capacity, size_t *bytes_written);

/* ═══════════════════════════════════════════════════════════════════════════
 *  UTF-16
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Validates a UTF-16 code unit sequence.
 *
 * Checks for properly paired surrogates and rejects lone surrogates.
 *
 * @param str  Pointer to the UTF-16 code unit sequence.
 * @param len  Number of code units.
 * @return true if the sequence is well-formed UTF-16, false otherwise.
 */
bool decoder_is_valid_utf16(const uint16_t *str, size_t len);

/**
 * @brief Converts UTF-16 code units to UTF-32 code points.
 *
 * @param src            Source UTF-16 code units.
 * @param src_len        Number of source code units.
 * @param dst            Destination buffer for UTF-32 code points.
 * @param dst_capacity   Maximum number of uint32_t values to write.
 * @param code_points_written  Output: number of code points written to dst (the number needed on
 *                       DECODER_ERROR_BUFFER_TOO_SMALL; docs/API.md "Output buffers").
 * @return DECODER_SUCCESS on success, or a negative decoder_status_t on error.
 */
decoder_status_t decoder_utf16_to_utf32(const uint16_t *src, size_t src_len, uint32_t *dst,
                                        size_t dst_capacity, size_t *code_points_written);

/**
 * @brief Converts UTF-32 code points to UTF-16 code units.
 *
 * @param src            Source UTF-32 code points.
 * @param src_len        Number of source code points.
 * @param dst            Destination buffer for UTF-16 code units.
 * @param dst_capacity   Maximum number of uint16_t values to write.
 * @param units_written  Output: number of code units written to dst (the number needed on
 *                       DECODER_ERROR_BUFFER_TOO_SMALL; docs/API.md "Output buffers").
 * @return DECODER_SUCCESS on success, or a negative decoder_status_t on error.
 */
decoder_status_t decoder_utf32_to_utf16(const uint32_t *src, size_t src_len, uint16_t *dst,
                                        size_t dst_capacity, size_t *units_written);

/* ═══════════════════════════════════════════════════════════════════════════
 *  UTF-32
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Validates a UTF-32 code point sequence.
 *
 * Rejects surrogates (U+D800..U+DFFF) and values above U+10FFFF.
 *
 * @param str  Pointer to the UTF-32 code point sequence.
 * @param len  Number of code points.
 * @return true if every code point is a valid Unicode scalar value, false otherwise.
 */
bool decoder_is_valid_utf32(const uint32_t *str, size_t len);

/* ═══════════════════════════════════════════════════════════════════════════
 *  Encoding schemes: text as bytes (UTR #17 §4; Unicode §3.10 D94–D99)
 * ═══════════════════════════════════════════════════════════════════════════ */

/** @brief The seven Unicode encoding schemes. */
typedef enum {
    DECODER_SCHEME_UTF8 = 1,
    DECODER_SCHEME_UTF16BE = 2, /**< no BOM: an initial U+FEFF is text (D96) */
    DECODER_SCHEME_UTF16LE = 3, /**< no BOM (D97) */
    DECODER_SCHEME_UTF16 = 4,   /**< a BOM gives the order, big-endian without one (D98) */
    DECODER_SCHEME_UTF32BE = 5,
    DECODER_SCHEME_UTF32LE = 6,
    DECODER_SCHEME_UTF32 = 7    /**< a BOM gives the order, big-endian without one (D99) */
} decoder_encoding_scheme_t;

/**
 * @brief The byte order mark at the start of bytes (§23.8): the scheme it
 *        stands for (UTF8, UTF16BE, UTF16LE, UTF32BE, UTF32LE) and its
 *        length in bytes. FF FE 00 00 is read as the UTF-32LE mark.
 * @return DECODER_SUCCESS; DECODER_ERROR_NOT_FOUND (*bom_len 0) when there is
 *         none; DECODER_ERROR_INVALID_INPUT for a NULL pointer.
 */
decoder_status_t decoder_detect_bom(const uint8_t *bytes, size_t len,
                                    decoder_encoding_scheme_t *scheme, size_t *bom_len);

/**
 * @brief bytes in an encoding scheme to code points. The UTF16 and UTF32
 *        schemes drop their BOM; the others keep an initial U+FEFF as text.
 *        Output rules as in docs/API.md "Output buffers".
 * @return DECODER_SUCCESS, DECODER_ERROR_BUFFER_TOO_SMALL;
 *         DECODER_ERROR_INVALID_UTF8 (UTF-8), DECODER_ERROR_INVALID_UTF16 (an
 *         odd byte, a surrogate alone), DECODER_ERROR_INVALID_INPUT (UTF-32: a
 *         partial unit; a NULL pointer), DECODER_ERROR_INVALID_CODEPOINT
 *         (UTF-32: a surrogate or a value above U+10FFFF),
 *         DECODER_ERROR_INVALID_ARGUMENT (an unknown scheme).
 */
decoder_status_t decoder_decode_bytes(const uint8_t *bytes, size_t len,
                                      decoder_encoding_scheme_t scheme, uint32_t *dst,
                                      size_t dst_capacity, size_t *dst_len);

/**
 * @brief Code points to bytes in an encoding scheme: the UTF16 and UTF32
 *        schemes write a BOM, then big-endian; the others no BOM. Output
 *        rules as in docs/API.md "Output buffers" (in bytes).
 * @return DECODER_SUCCESS, DECODER_ERROR_BUFFER_TOO_SMALL,
 *         DECODER_ERROR_INVALID_CODEPOINT (a surrogate or a value above
 *         U+10FFFF), DECODER_ERROR_INVALID_INPUT, DECODER_ERROR_INVALID_ARGUMENT.
 */
decoder_status_t decoder_encode_bytes(const uint32_t *src, size_t len,
                                      decoder_encoding_scheme_t scheme, uint8_t *dst,
                                      size_t dst_capacity, size_t *dst_len);

#ifdef __cplusplus
}
#endif
#endif /* DECODER_ENCODING_H */
