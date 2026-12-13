/*
 * cpset.c
 *
 * Code point sets (cpset.h): ranges appended, then sorted and merged.
 */

#include "cpset.h"

#include <stdlib.h>

#include "common/util.h"


/* ============================================================
 * THE RANGES
 * ============================================================ */

static int by_low_end(const void *left, const void *right) {
    const CpRange *x = left;
    const CpRange *y = right;

    return (x->lo > y->lo) - (x->lo < y->lo);
}


/* Sorts the ranges and merges those that overlap or touch. */
static void normalize(CpSet *set) {
    if (set->n < 2) {
        return;
    }

    qsort(set->ranges, set->n, sizeof *set->ranges, by_low_end);

    size_t last = 0;

    for (size_t index = 1; index < set->n; index++) {
        CpRange *kept = &set->ranges[last];
        const CpRange *range = &set->ranges[index];

        bool joins_kept = range->lo <= kept->hi + 1;

        if (!joins_kept) {
            set->ranges[++last] = *range;
            continue;
        }

        if (range->hi > kept->hi) {
            kept->hi = range->hi;
        }
    }

    set->n = last + 1;
}


/* Appends a range, unsorted (normalize afterwards). */
static void push(CpSet *set, uint32_t lo, uint32_t hi) {
    if (set->n == set->cap) {
        set->cap = set->cap ? set->cap * 2 : 8;
        set->ranges = xrealloc(set->ranges, set->cap * sizeof *set->ranges);
    }

    set->ranges[set->n++] = (CpRange) { lo, hi };
}


/* ============================================================
 * ADDING AND REMOVING
 * ============================================================ */

void cpset_add(CpSet *set, uint32_t lo, uint32_t hi) {
    push(set, lo, hi);
    normalize(set);
}


void cpset_add_set(CpSet *set, const CpSet *other) {
    /* A set and itself: A ∪ A is A, which a set is already (normalized). Read as two, each range
       appended would be one more to read. */
    if (set == other) {
        return;
    }

    for (size_t index = 0; index < other->n; index++) {
        push(set, other->ranges[index].lo, other->ranges[index].hi);
    }

    normalize(set);
}


/* The ranges outside lo..hi kept; a range that overlaps it, cut down to what is outside. */
void cpset_remove(CpSet *set, uint32_t lo, uint32_t hi) {
    CpSet kept = { 0 };

    for (size_t index = 0; index < set->n; index++) {
        CpRange range = set->ranges[index];

        bool outside = range.hi < lo || range.lo > hi;

        if (outside) {
            push(&kept, range.lo, range.hi);
            continue;
        }

        if (range.lo < lo) {
            push(&kept, range.lo, lo - 1);
        }

        if (range.hi > hi) {
            push(&kept, hi + 1, range.hi);
        }
    }

    free(set->ranges);
    *set = kept;
}


void cpset_remove_set(CpSet *set, const CpSet *other) {
    /* A set and itself: A ∖ A is empty. Read as two, each removal would shift the ranges still
       to be read. */
    if (set == other) {
        free(set->ranges);
        *set = (CpSet){ 0 };
        return;
    }

    for (size_t index = 0; index < other->n; index++) {
        cpset_remove(set, other->ranges[index].lo, other->ranges[index].hi);
    }
}


void cpset_add_scalars(CpSet *set) {
    push(set, 0x0000, 0xD7FF);
    push(set, 0xE000, 0x10FFFF);
    normalize(set);
}


/* ============================================================
 * QUESTIONS
 * ============================================================ */

/* A binary search over the sorted ranges. */
bool cpset_has(const CpSet *set, uint32_t code_point) {
    size_t low = 0;
    size_t high = set->n;

    while (low < high) {
        size_t middle = low + (high - low) / 2;

        if (code_point < set->ranges[middle].lo) {
            high = middle;
        } else if (code_point > set->ranges[middle].hi) {
            low = middle + 1;
        } else {
            return true;
        }
    }

    return false;
}


bool cpset_covers(const CpSet *set, uint32_t lo, uint32_t hi) {
    for (size_t index = 0; index < set->n; index++) {
        if (set->ranges[index].lo <= lo && set->ranges[index].hi >= hi) {
            return true;
        }
    }

    return false;
}


bool cpset_covers_non_ascii(const CpSet *set) {
    return cpset_covers(set, 0x80, 0xD7FF) && cpset_covers(set, 0xE000, 0x10FFFF);
}
