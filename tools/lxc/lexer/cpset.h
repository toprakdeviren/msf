/*
 * cpset.h
 *
 * A set of Unicode code points, as sorted ranges that neither overlap nor touch (merged after
 * every addition). A class of a .lx file is one (compile.c); the automata turn its ranges into
 * UTF-8 byte sequences (automaton.c, through the Decoder).
 */

#ifndef LX_CPSET_H
#define LX_CPSET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>


/* The code points lo..hi, both included. */
typedef struct {
    uint32_t lo, hi;
} CpRange;


/* A growable array of ranges, sorted by lo; {0} is the empty set. */
typedef struct {
    CpRange *ranges;
    size_t n, cap;
} CpSet;


void cpset_add(CpSet *set, uint32_t lo, uint32_t hi);
void cpset_remove(CpSet *set, uint32_t lo, uint32_t hi);

/* The union and the difference into `set`. `set` and `other` may be the same set: A ∪ A is A,
   A ∖ A is empty. */
void cpset_add_set(CpSet *set, const CpSet *other);
void cpset_remove_set(CpSet *set, const CpSet *other);
bool cpset_has(const CpSet *set, uint32_t code_point);

/* Whether every code point of lo..hi is in the set (in one of its ranges). */
bool cpset_covers(const CpSet *set, uint32_t lo, uint32_t hi);

/* Adds every Unicode scalar value: U+0000..U+D7FF, U+E000..U+10FFFF. */
void cpset_add_scalars(CpSet *set);

/* Whether the set holds every non-ASCII scalar value. */
bool cpset_covers_non_ascii(const CpSet *set);

#endif
