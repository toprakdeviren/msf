#ifndef DECODER_OUTPUT_RULE_H
#define DECODER_OUTPUT_RULE_H

/*
 * The entry checks of the output length rule (docs/API.md "Output buffers"):
 * a NULL length pointer, NULL input with a length or NULL dst with a capacity
 * is DECODER_ERROR_INVALID_INPUT; otherwise the length starts at 0, so every
 * later return has written it. dst == NULL with capacity 0 passes (a size
 * query).
 *
 * Depends only on types.h (decoder_status_t), so the standalone modules use
 * it as the full library does. boundary_push, below, is the rule's store for
 * the boundary collectors.
 */

#include <stddef.h>

#include "types.h"

#define OUTPUT_RULE_CHECK(src, src_len, dst, dst_capacity, dst_len)  \
    do {                                                            \
        if (!(dst_len))                                             \
            return DECODER_ERROR_INVALID_INPUT;                     \
        *(dst_len) = 0;                                             \
        if ((!(src) && (src_len)) || (!(dst) && (dst_capacity)))    \
            return DECODER_ERROR_INVALID_INPUT;                     \
    } while (0)

/**
 * @brief The one way a boundary collector stores a boundary (grapheme, word,
 *        sentence, line): stored when it fits, counted either way, so past
 *        the capacity *count goes on to the number needed (the output rule's
 *        BUFFER_TOO_SMALL length). It cannot fail.
 */
static inline void boundary_push(size_t boundary, size_t *boundaries, size_t boundaries_cap,
                                 size_t *count) {
    if (*count < boundaries_cap)
        boundaries[*count] = boundary;
    (*count)++;
}

#endif /* DECODER_OUTPUT_RULE_H */
