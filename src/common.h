/*
 * common.h
 *
 * Small helpers the parts of the library share: the engines (lexer/, parser/, sema/) and the
 * driver (driver/).
 *
 *   growing arrays     MAKE_ROOM_FOR, MAKE_ROOM, PUSH
 *   allocation         new_array, new_zeroed_array
 *   bytes              same_bytes
 *   fixed text         append_fixed_text, finish_fixed_text, snprintf_length
 *   bitmaps            bit_is_set
 *   sorted positions   positions_from, positions_have, positions_next, positions_insert_at,
 *                      positions_merge
 *
 * Internal to the library: no product includes it. Nothing here knows a language.
 */

#ifndef MSF_COMMON_H
#define MSF_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <sys/mman.h>
#include <unistd.h>
#endif


/* ============================================================
 * GROWING ARRAYS
 *
 * An array is three variables: the items (array), how many there are (count), and how many
 * fit (cap). Its owner is a struct with a `bool out_of_memory` field.
 *
 * When memory runs out, the array is left as it was and owner->out_of_memory is set. Nothing
 * else is reported: the caller checks the flag, or sees that the count did not grow.
 * ============================================================ */

/* The capacity a growing array starts with. */
#define GROWING_ARRAY_FIRST_CAP 16

/*
 * Makes room for `more` items after array[0 .. count). When they do not fit, the array grows,
 * its capacity doubled until they do.
 *
 * When memory runs out, count + more > cap afterwards tells the caller.
 */
#define MAKE_ROOM_FOR(owner, array, count, cap, more)                                   \
    do {                                                                                \
        if ((size_t)(more) > SIZE_MAX - (size_t)(count)) {                              \
            (owner)->out_of_memory = true;                                              \
            break;                                                                      \
        }                                                                               \
                                                                                        \
        size_t needed_ = (size_t)(count) + (size_t)(more);                              \
                                                                                        \
        if (needed_ <= (size_t)(cap)) {                                                 \
            break;                                                                      \
        }                                                                               \
                                                                                        \
        size_t new_cap_ = (cap) ? (size_t)(cap) : GROWING_ARRAY_FIRST_CAP;              \
                                                                                        \
        while (new_cap_ < needed_) {                                                    \
            size_t step_ = new_cap_ < 65536 ? new_cap_ : (new_cap_ >> 1);                         \
            if (step_ > SIZE_MAX - new_cap_) {                                          \
                break;                                                                  \
            }                                                                           \
            new_cap_ += step_;                                                          \
        }                                                                               \
                                                                                        \
        bool too_large_ = new_cap_ < needed_ || new_cap_ > SIZE_MAX / sizeof *(array);  \
                                                                                        \
        if (too_large_) {                                                               \
            (owner)->out_of_memory = true;                                              \
            break;                                                                      \
        }                                                                               \
                                                                                        \
        void *grown_ = realloc((array), new_cap_ * sizeof *(array));                    \
                                                                                        \
        if (grown_ == NULL) {                                                           \
            (owner)->out_of_memory = true;                                              \
            break;                                                                      \
        }                                                                               \
                                                                                        \
        (array) = grown_;                                                               \
        (cap) = new_cap_;                                                               \
    } while (0)


/* Makes room for one more item (MAKE_ROOM_FOR). */
#define MAKE_ROOM(owner, array, count, cap) MAKE_ROOM_FOR(owner, array, count, cap, 1)


/*
 * Appends an item to array[0 .. count), growing the array when it is full.
 *
 * The item is the last argument, so that it may be a compound literal with commas in it:
 *
 *     PUSH(owner, array, count, cap, (MsfSemaRef) { a, b });
 *
 * When memory runs out, the item is not appended: count stays as it was.
 */
#define PUSH(owner, array, count, cap, ...)                                             \
    do {                                                                                \
        if ((count) == (cap)) {                                                         \
            MAKE_ROOM(owner, array, count, cap);                                        \
                                                                                        \
            bool memory_ran_out_ = (count) == (cap);                                    \
                                                                                        \
            if (memory_ran_out_) {                                                      \
                break;                                                                  \
            }                                                                           \
        }                                                                               \
                                                                                        \
        (array)[(count)++] = (__VA_ARGS__);                                             \
    } while (0)


/* ============================================================
 * ALLOCATION
 * ============================================================ */

/*
 * Room for `count` items of `size` bytes, uninitialized. NULL when memory runs out, or when
 * count * size does not fit in a size_t.
 *
 * A count of 0 gets room for one item: malloc(0) may return NULL, which would look like
 * running out of memory.
 */
static inline void *new_array(size_t count, size_t size) {
    if (count > SIZE_MAX / size) {
        return NULL;
    }

    return malloc((count ? count : 1) * size);
}


/* new_array, with every byte zero. */
static inline void *new_zeroed_array(size_t count, size_t size) {
    return calloc(count ? count : 1, size);
}


#if defined(__has_feature)
#define MSF_HAS_ASAN __has_feature(address_sanitizer)
#else
#define MSF_HAS_ASAN 0
#endif

/*
 * Releases a large heap allocation (`ptr` of `bytes` bytes). On macOS (non-ASan), marks whole
 * interior pages strictly inside `[ptr, ptr + bytes)` as reusable before `free(ptr)` so dead
 * pass buffers return their physical footprint to the OS instead of sitting in the allocator's
 * large-block cache.
 */
static inline void free_large(void *ptr, size_t bytes) {
    if (ptr == NULL) {
        return;
    }
#if defined(__APPLE__) && defined(MADV_FREE_REUSABLE) && !defined(__SANITIZE_ADDRESS__) && !MSF_HAS_ASAN
    if (bytes >= 256u * 1024u) {
        long page_len = sysconf(_SC_PAGESIZE);
        if (page_len > 0) {
            size_t page = (size_t)page_len;
            uintptr_t base = (uintptr_t)ptr;
            uintptr_t start = (base + page - 1) & ~(uintptr_t)(page - 1);
            uintptr_t end = (base + bytes) & ~(uintptr_t)(page - 1);
            if (end > start) {
                (void)madvise((void *)start, (size_t)(end - start), MADV_FREE_REUSABLE);
            }
        }
    }
#else
    (void)bytes;
#endif
    free(ptr);
}


/* ============================================================
 * BYTES
 * ============================================================ */

/* Whether a[0 .. a_length) and b[0 .. b_length) are the same bytes: as long, and equal. */
static inline bool same_bytes(const void *a, size_t a_length, const void *b, size_t b_length) {
    return a_length == b_length && memcmp(a, b, a_length) == 0;
}


/* Count the required bytes, saturating at SIZE_MAX. Leave space for the terminator. */
static inline void append_fixed_text(char *out, size_t room, size_t *length,
                                     const void *bytes, size_t count) {
    if (count != 0 && room != 0 && *length < room - 1) {
        size_t fits = room - 1 - *length;

        memcpy(out + *length, bytes, count < fits ? count : fits);
    }
    *length = count > SIZE_MAX - *length ? SIZE_MAX : *length + count;
}


static inline size_t finish_fixed_text(char *out, size_t room, size_t length) {
    if (room != 0) {
        out[length < room ? length : room - 1] = '\0';
    }
    return length;
}


/* The total length snprintf reports, including any truncated bytes. */
static inline size_t snprintf_length(int count) {
    return count < 0 ? 0 : (size_t)count;
}


/* ============================================================
 * BITMAPS
 *
 * 32-bit words; bit i is in word i / 32. This is the layout tools/lxc writes.
 * ============================================================ */

static inline bool bit_is_set(const uint32_t *words, uint32_t index) {
    return (words[index / 32] >> (index % 32)) & 1;
}


/* ============================================================
 * SORTED POSITIONS
 *
 * A list of byte positions in ascending order, without duplicates: the hints the parser
 * hands to the lexer, and the marks the lexer cuts tokens at.
 * ============================================================ */

/* The index of the first position >= `position` (a binary search); `count` when there is none. */
static inline size_t positions_from(const uint32_t *positions, size_t count, uint32_t position) {
    size_t low = 0;
    size_t high = count;

    while (low < high) {
        size_t middle = low + (high - low) / 2;

        if (positions[middle] < position) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }

    return low;
}


static inline bool positions_have(const uint32_t *positions, size_t count, uint32_t position) {
    size_t at = positions_from(positions, count, position);

    return at < count && positions[at] == position;
}


/* The first position > `position`; `none` when there is none. */
static inline uint32_t positions_next(
    const uint32_t *positions,
    size_t count,
    uint32_t position,
    uint32_t none
) {
    size_t at = positions_from(positions, count, position);

    /* A repeat is one position. */
    while (at < count && positions[at] == position) {
        at++;
    }

    return at < count ? positions[at] : none;
}


/*
 * Inserts a new position at its lower bound. The array must have room for one more.
 */
static inline void positions_insert_at(uint32_t *positions, size_t *count, size_t at, uint32_t position) {
    memmove(positions + at + 1, positions + at, (*count - at) * sizeof *positions);

    positions[at] = position;
    (*count)++;
}


/*
 * Merges two sorted lists into `out`, a position in both kept once. `out` must have room for
 * a_count + b_count. Returns how many positions it holds.
 */
static inline size_t positions_merge(
    const uint32_t *a,
    size_t a_count,
    const uint32_t *b,
    size_t b_count,
    uint32_t *out
) {
    size_t a_at = 0;
    size_t b_at = 0;
    size_t out_count = 0;

    while (a_at < a_count || b_at < b_count) {
        bool take_from_a = b_at == b_count || (a_at < a_count && a[a_at] <= b[b_at]);
        uint32_t value = take_from_a ? a[a_at++] : b[b_at++];

        bool repeat = out_count > 0 && out[out_count - 1] == value;

        if (!repeat) {
            out[out_count] = value;
            out_count++;
        }
    }

    return out_count;
}

#endif
