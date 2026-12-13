/**
 * @file schemes.c
 * @brief The Unicode encoding schemes (UTR #17 §4; Unicode §3.10 D94–D99):
 *        text as bytes, in UTF-8, UTF-16BE / LE, UTF-16, UTF-32BE / LE and
 *        UTF-32, and the byte order mark (§23.8).
 *
 * The BE / LE schemes take no byte order mark: an initial U+FEFF is a
 * ZERO WIDTH NO-BREAK SPACE of the text (D96, D97). The UTF-16 and UTF-32
 * schemes read one when it is there (and drop it) and are big-endian
 * without it (D98, D99); written, they start with one, then big-endian.
 * UTF-8 keeps an initial U+FEFF as text too: decoder_detect_bom() says it is
 * there, and the caller skips it.
 *
 * Every function measures the whole input first, so the length needed is
 * known on DECODER_ERROR_BUFFER_TOO_SMALL (docs/API.md "Output buffers").
 */

#include "encoding.h"
#include "utf_encoding.h"

#define BOM 0xFEFFu

decoder_status_t decoder_detect_bom(const uint8_t *bytes, size_t len,
                                    decoder_encoding_scheme_t *scheme, size_t *bom_len) {
    if (!scheme || !bom_len || (!bytes && len))
        return DECODER_ERROR_INVALID_INPUT;
    /* FF FE 00 00 is a UTF-32LE BOM before it is a UTF-16LE one. */
    static const struct {
        uint8_t b[4];
        size_t n;
        decoder_encoding_scheme_t scheme;
    } boms[] = {{{0x00, 0x00, 0xFE, 0xFF}, 4, DECODER_SCHEME_UTF32BE},
                {{0xFF, 0xFE, 0x00, 0x00}, 4, DECODER_SCHEME_UTF32LE},
                {{0xEF, 0xBB, 0xBF, 0x00}, 3, DECODER_SCHEME_UTF8},
                {{0xFE, 0xFF, 0x00, 0x00}, 2, DECODER_SCHEME_UTF16BE},
                {{0xFF, 0xFE, 0x00, 0x00}, 2, DECODER_SCHEME_UTF16LE}};
    for (size_t i = 0; i < sizeof boms / sizeof *boms; i++) {
        size_t n = boms[i].n, k = 0;
        while (k < n && k < len && bytes[k] == boms[i].b[k])
            k++;
        if (k == n) {
            *scheme = boms[i].scheme;
            *bom_len = n;
            return DECODER_SUCCESS;
        }
    }
    *bom_len = 0;
    return DECODER_ERROR_NOT_FOUND;
}

static bool known_scheme(decoder_encoding_scheme_t s) {
    return s >= DECODER_SCHEME_UTF8 && s <= DECODER_SCHEME_UTF32;
}

/* A UTF-16 / UTF-32 scheme with its BOM (or big-endian without one): the
 * byte order and where the text starts. */
static decoder_encoding_scheme_t resolve_bom(decoder_encoding_scheme_t scheme, const uint8_t *b,
                                             size_t len, size_t *skip) {
    *skip = 0;
    decoder_encoding_scheme_t found;
    size_t n;
    bool has = decoder_detect_bom(b, len, &found, &n) == DECODER_SUCCESS;
    if (scheme == DECODER_SCHEME_UTF16) {
        if (has && (found == DECODER_SCHEME_UTF16BE || found == DECODER_SCHEME_UTF16LE ||
                    found == DECODER_SCHEME_UTF32LE)) /* FF FE 00 00: UTF-16LE BOM, then U+0000 */
            return *skip = 2, found == DECODER_SCHEME_UTF16BE ? found : DECODER_SCHEME_UTF16LE;
        return DECODER_SCHEME_UTF16BE;
    }
    if (scheme == DECODER_SCHEME_UTF32) {
        if (has && (found == DECODER_SCHEME_UTF32BE || found == DECODER_SCHEME_UTF32LE))
            return *skip = 4, found;
        return DECODER_SCHEME_UTF32BE;
    }
    return scheme;
}

static uint32_t unit16(const uint8_t *p, bool le) {
    return le ? (uint32_t)p[0] | (uint32_t)p[1] << 8 : (uint32_t)p[0] << 8 | p[1];
}

static uint32_t unit32(const uint8_t *p, bool le) {
    return le ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
              : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

decoder_status_t decoder_decode_bytes(const uint8_t *bytes, size_t len,
                                      decoder_encoding_scheme_t scheme, uint32_t *dst,
                                      size_t dst_capacity, size_t *dst_len) {
    if (!dst_len)
        return DECODER_ERROR_INVALID_INPUT;
    *dst_len = 0;
    if ((!bytes && len) || (!dst && dst_capacity))
        return DECODER_ERROR_INVALID_INPUT;
    if (!known_scheme(scheme))
        return DECODER_ERROR_INVALID_ARGUMENT;
    if (scheme == DECODER_SCHEME_UTF8)
        return decoder_utf8_to_utf32(bytes, len, dst, dst_capacity, dst_len);
    size_t i;
    scheme = resolve_bom(scheme, bytes, len, &i);
    bool le = scheme == DECODER_SCHEME_UTF16LE || scheme == DECODER_SCHEME_UTF32LE;
    bool wide = scheme == DECODER_SCHEME_UTF32BE || scheme == DECODER_SCHEME_UTF32LE;
    size_t n = 0;
    while (i < len) {
        uint32_t cp;
        if (wide) {
            if (len - i < 4)
                return DECODER_ERROR_INVALID_INPUT; /* a partial unit */
            cp = unit32(bytes + i, le);
            i += 4;
            if (!utf_is_scalar_value(cp))
                return DECODER_ERROR_INVALID_CODEPOINT;
        } else {
            if (len - i < 2)
                return DECODER_ERROR_INVALID_UTF16; /* an odd byte */
            cp = unit16(bytes + i, le);
            i += 2;
            if (cp >= 0xDC00 && cp <= 0xDFFF)
                return DECODER_ERROR_INVALID_UTF16; /* a trail alone */
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                uint32_t trail = len - i >= 2 ? unit16(bytes + i, le) : 0;
                if (trail < 0xDC00 || trail > 0xDFFF)
                    return DECODER_ERROR_INVALID_UTF16; /* a lead alone */
                cp = 0x10000 + ((cp - 0xD800) << 10) + (trail - 0xDC00);
                i += 2;
            }
        }
        if (n < dst_capacity)
            dst[n] = cp;
        n++;
    }
    *dst_len = n;
    return n > dst_capacity ? DECODER_ERROR_BUFFER_TOO_SMALL : DECODER_SUCCESS;
}

static void put16(uint8_t *out, uint32_t u, bool le) {
    out[le ? 1 : 0] = (uint8_t)(u >> 8);
    out[le ? 0 : 1] = (uint8_t)u;
}

static void put32(uint8_t *out, uint32_t u, bool le) {
    for (int k = 0; k < 4; k++)
        out[le ? k : 3 - k] = (uint8_t)(u >> (8 * k));
}

/* The bytes written so far (all of them counted, those that fit stored). */
typedef struct {
    uint8_t *dst;
    size_t cap, n;
    bool le, wide;
} sink_t;

static void emit(sink_t *s, uint32_t cp) {
    uint8_t unit[4];
    size_t k;
    if (s->wide) {
        put32(unit, cp, s->le);
        k = 4;
    } else if (cp < 0x10000) {
        put16(unit, cp, s->le);
        k = 2;
    } else {
        put16(unit, 0xD800 + ((cp - 0x10000) >> 10), s->le);
        put16(unit + 2, 0xDC00 + ((cp - 0x10000) & 0x3FF), s->le);
        k = 4;
    }
    for (size_t j = 0; j < k; j++, s->n++)
        if (s->n < s->cap)
            s->dst[s->n] = unit[j];
}

decoder_status_t decoder_encode_bytes(const uint32_t *src, size_t len,
                                      decoder_encoding_scheme_t scheme, uint8_t *dst,
                                      size_t dst_capacity, size_t *dst_len) {
    if (!dst_len)
        return DECODER_ERROR_INVALID_INPUT;
    *dst_len = 0;
    if ((!src && len) || (!dst && dst_capacity))
        return DECODER_ERROR_INVALID_INPUT;
    if (!known_scheme(scheme))
        return DECODER_ERROR_INVALID_ARGUMENT;
    if (scheme == DECODER_SCHEME_UTF8)
        return decoder_utf32_to_utf8(src, len, dst, dst_capacity, dst_len);
    bool bom = scheme == DECODER_SCHEME_UTF16 || scheme == DECODER_SCHEME_UTF32;
    sink_t s = {dst, dst_capacity, 0, scheme == DECODER_SCHEME_UTF16LE || scheme == DECODER_SCHEME_UTF32LE,
                scheme == DECODER_SCHEME_UTF32BE || scheme == DECODER_SCHEME_UTF32LE ||
                    scheme == DECODER_SCHEME_UTF32};
    if (bom) /* the UTF-16 / UTF-32 schemes: a BOM, then big-endian */
        emit(&s, BOM);
    for (size_t i = 0; i < len; i++) {
        if (!utf_is_scalar_value(src[i]))
            return DECODER_ERROR_INVALID_CODEPOINT;
        emit(&s, src[i]);
    }
    *dst_len = s.n;
    return s.n > dst_capacity ? DECODER_ERROR_BUFFER_TOO_SMALL : DECODER_SUCCESS;
}
