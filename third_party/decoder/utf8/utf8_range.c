/**
 * @file utf8_range.c
 * @brief Scalar range → UTF-8 byte-range sequences (the algorithm behind
 *        decoder_utf8_range_sequences(), encoding.h).
 *
 * Part of the standalone utf8 module (`make utf8`): include only the C
 * standard library and utf_encoding.h here.
 *
 * The UTF-8 forms of a block of code points are a product of byte ranges when
 * the block is "level-aligned": for some level i, its first code point has its
 * low i continuation payloads all zero, its last has them all ones, and both
 * share every byte before the varying one. A block that is not level-aligned
 * would mix lead bytes whose continuation ranges differ (E0 A0..BF and
 * E1 80..BF, for example) and is not a product.
 *
 * The walk goes left to right. From the current code point c it emits the
 * longest level-aligned block that starts at c and stays inside the current
 * segment: the run of code points with the same UTF-8 length that holds no
 * surrogate and does not pass `last`. The narrower byte ranges of Table 3-7
 * (E0 A0–BF, ED 80–9F, F0 90–BF, F4 80–8F) are not written anywhere here: they
 * fall out of the form boundaries (utf8_form_last) and the surrogate block,
 * which are where segments start and end.
 *
 * Within a segment the levels first rise (c gains alignment) and then fall
 * (the segment end cuts the blocks), so a segment of n-byte forms takes at
 * most 2n - 1 blocks. The output is in ascending code point order, which for
 * UTF-8 is also ascending byte-lexicographic order, and the blocks are
 * disjoint.
 */
#include "utf_encoding.h"

/* The code points that share all but the last `level` bytes of a form, minus
   one: the low bits a block of that level spans. */
static inline uint32_t level_span(size_t level) {
    return (1u << (UTF8_CONTINUATION_BITS * level)) - 1u;
}

/* The last code point of the segment that starts at c (c a scalar value). */
static uint32_t segment_last(uint32_t c, uint32_t last) {
    uint32_t end = utf8_form_last(utf8_encoded_length(c));
    if (c < UTF_SURROGATE_FIRST && end >= UTF_SURROGATE_FIRST)
        end = UTF_SURROGATE_FIRST - 1u;
    return end < last ? end : last;
}

/* The product of byte ranges for [c, end]: the forms of the two ends give the
   bounds of every byte (they agree before the varying byte, and after it they
   are the smallest and largest continuation bytes). */
static void put_sequence(uint32_t c, uint32_t end, decoder_utf8_range_seq_t *seq) {
    uint8_t lo[UTF8_MAX_SEQUENCE_LENGTH] = {0}, hi[UTF8_MAX_SEQUENCE_LENGTH] = {0};
    size_t n = utf8_encode(c, lo, sizeof lo);
    (void)utf8_encode(end, hi, sizeof hi);
    seq->length = (uint8_t)n;
    for (size_t k = 0; k < UTF8_MAX_SEQUENCE_LENGTH; k++) {
        seq->lo[k] = lo[k];
        seq->hi[k] = hi[k];
    }
}

size_t utf8_range_sequences(uint32_t first, uint32_t last,
                            decoder_utf8_range_seq_t out[DECODER_UTF8_RANGE_SEQUENCES_MAX]) {
    size_t count = 0;
    uint32_t c = first;
    for (;;) {
        if (utf_is_surrogate(c)) {
            if (last <= UTF_SURROGATE_LAST)
                return count;
            c = UTF_SURROGATE_LAST + 1u;
        }
        uint32_t limit = segment_last(c, last);
        size_t n = utf8_encoded_length(c);

        /* The highest level at which c is aligned and one whole block fits. */
        size_t level = n - 1;
        while (level > 0 && ((c & level_span(level)) != 0 || limit - c < level_span(level)))
            level--;

        /* As many whole blocks of that level as fit, inside the group of the
           level above (the bytes before the varying one stay fixed). */
        uint32_t blocks = (limit - c + 1u) >> (UTF8_CONTINUATION_BITS * level);
        uint32_t end = c + (blocks << (UTF8_CONTINUATION_BITS * level)) - 1u;
        if (level + 1 < n) {
            uint32_t group_last = c | level_span(level + 1);
            if (end > group_last)
                end = group_last;
        }

        put_sequence(c, end, &out[count++]);
        if (end == last)
            return count;
        c = end + 1u;
    }
}
