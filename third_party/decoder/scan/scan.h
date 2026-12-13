/**
 * @file scan.h
 * @brief Byte-set scanning: "advance to the next byte from this set".
 *
 * A generic text-scanning primitive for tokenizers (string/comment bodies,
 * JSON, Markdown, ...): find the first byte at or after `pos` that is in a set
 * of ASCII bytes (any subset of the 128), or optionally any byte >= 0x80.
 * Carries no language rules: no line terminators, CRLF, escapes or error
 * recovery. When the scan stops on a byte >= 0x80, decode it with
 * decoder_utf8_read() (encoding.h).
 *
 * Two ways to prepare a set, same scan semantics: decoder_byteset_init() from
 * a list of up to DECODER_BYTESET_MAX bytes, decoder_byteset_init_mask() from
 * a 128-bit mask (any size, e.g. quote + backslash + every control byte).
 *
 * Everything declared here is also built as a standalone module (see
 * `make test-scan-standalone`): the same scan.c with the generic (SWAR +
 * scalar) path only, no SIMD dispatch. Results are identical in both builds.
 */
#ifndef DECODER_SCAN_H
#define DECODER_SCAN_H
#include "types.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Most bytes decoder_byteset_init() takes as a list, and the size of
 *        the `bytes` field. Not a limit on the set: decoder_byteset_init_mask()
 *        takes any ASCII subset.
 */
#define DECODER_BYTESET_MAX 8

/**
 * @brief A prepared byte set.
 *
 * Prepare only with decoder_byteset_init() or decoder_byteset_init_mask();
 * never modify the fields by hand. A prepared set is read-only during a scan
 * and can be reused for any number of scans (also from several threads).
 *
 * `ascii_mask` always holds the whole ASCII part of the set. Sets of at most
 * DECODER_BYTESET_MAX ASCII bytes are also listed in `bytes` / `count` (the
 * form the vector backends compare against); larger sets have `mask_only` = 1
 * and an empty list. The init functions keep these consistent; a set edited by
 * hand can give different results on different backends.
 */
typedef struct {
    uint64_t ascii_mask[2];              /**< Bit (b & 63) of word b >> 6: byte b is a member. */
    uint8_t bytes[DECODER_BYTESET_MAX];  /**< The ASCII members when listed, count of them. */
    uint8_t count;                       /**< Number of listed bytes (0..DECODER_BYTESET_MAX). */
    uint8_t stop_non_ascii;              /**< 1: also stop on any byte >= 0x80. */
    uint8_t mask_only;                   /**< 1: more than DECODER_BYTESET_MAX ASCII members,
                                              in ascii_mask only (count 0). 0: all listed. */
    uint8_t ascii_by_low_nibble[16];     /**< Mask-only sets: bit h of entry l is set when
                                              byte (h << 4) | l is a member (h < 8). Zero
                                              otherwise. Read by the vector backends. */
} decoder_byteset_t;

/**
 * @brief Prepares a byte set.
 *
 * Duplicate bytes are counted once. On error `*set` (if non-NULL) is reset to
 * the empty set, which stops on nothing.
 *
 * @param set             Set to fill.
 * @param bytes           ASCII bytes (each < 0x80); may be NULL when count is 0.
 * @param count           Number of entries in `bytes` (0..DECODER_BYTESET_MAX).
 * @param stop_non_ascii  Also stop on any byte >= 0x80.
 * @return DECODER_SUCCESS; DECODER_ERROR_INVALID_INPUT if `set` is NULL or
 *         `bytes` is NULL with count > 0; DECODER_ERROR_INVALID_ARGUMENT if
 *         count > DECODER_BYTESET_MAX or a byte is >= 0x80.
 */
decoder_status_t decoder_byteset_init(decoder_byteset_t *set, const uint8_t *bytes, size_t count,
                                      bool stop_non_ascii);

/**
 * @brief Prepares a byte set from a 128-bit ASCII mask.
 *
 * ASCII byte b (0..127) is in the set when bit (b & 63) of ascii_mask[b >> 6]
 * is set, the layout of decoder_byteset_t.ascii_mask. Every one of the 2^128
 * masks is valid: the empty set, every ASCII byte, anything in between.
 * Bytes >= 0x80 are in the set exactly when stop_non_ascii is true, as with
 * decoder_byteset_init(). A set with at most DECODER_BYTESET_MAX members is
 * prepared as decoder_byteset_init() would prepare the same members (up to the
 * order of `bytes`), so the two give the same scans.
 *
 * On error `*set` (if non-NULL) is reset to the empty set.
 *
 * @param set             Set to fill.
 * @param ascii_mask      The ASCII members, two 64-bit words.
 * @param stop_non_ascii  Also stop on any byte >= 0x80.
 * @return DECODER_SUCCESS; DECODER_ERROR_INVALID_INPUT if `set` or `ascii_mask`
 *         is NULL.
 */
decoder_status_t decoder_byteset_init_mask(decoder_byteset_t *set, const uint64_t ascii_mask[2],
                                           bool stop_non_ascii);

/**
 * @brief Returns the offset of the first byte in `set` at or after `pos`.
 *
 * The buffer need not be NUL-terminated; no byte at or beyond `data + len` is
 * read. NUL is an ordinary byte (it stops the scan only if it is in the set).
 *
 * Argument rules: there is no error channel, so `pos >= len`, `data == NULL`
 * or `set == NULL` return `len` (the same convention as decoder_next_word()).
 * Unlike decoder_utf8_read(), which reports `pos > len` as INVALID_ARGUMENT,
 * a caller that needs to detect `pos > len` must check it before calling.
 *
 * @param data  Buffer start.
 * @param len   Buffer length in bytes.
 * @param pos   Offset to start scanning from.
 * @param set   Prepared set (decoder_byteset_init()).
 * @return Offset in [pos, len) of the first matching byte, or `len` if none.
 */
size_t decoder_scan_until(const uint8_t *data, size_t len, size_t pos,
                          const decoder_byteset_t *set);

#ifdef __cplusplus
}
#endif
#endif /* DECODER_SCAN_H */
