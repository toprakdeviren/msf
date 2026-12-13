/*
 * tests/lxc/cpset.c (built and run by cpset.sh)
 *
 * A code point set with itself (tools/lxc/lexer/cpset.h): A ∪ A is A, A ∖ A is empty; an
 * ordinary union and difference beside them. (The union with itself never ended: each range it
 * appended was one more to read. The difference skipped every other range: A ∖ A left [7..9].)
 * A timer of a fifth of a second turns a union that does not end into a failure (SIGALRM) before
 * it grows for long (it took 2.4 GB in a second).
 */

#define _XOPEN_SOURCE 700  /* setitimer */

#include <stdio.h>
#include <sys/time.h>

#include "lexer/cpset.h"


/* The set's ranges on one line, after `what`. */
static void print_set(const char *what, const CpSet *set) {
    printf("%s:", what);

    for (size_t index = 0; index < set->n; index++) {
        printf(" [%u..%u]", (unsigned)set->ranges[index].lo, (unsigned)set->ranges[index].hi);
    }

    printf("\n");
    fflush(stdout);
}


/* [1..3] [7..9] [20..30] */
static CpSet three_ranges(void) {
    CpSet set = { 0 };

    cpset_add(&set, 1, 3);
    cpset_add(&set, 7, 9);
    cpset_add(&set, 20, 30);
    return set;
}


int main(void) {
    CpSet ordinary = { 0 };
    CpSet middle = { 0 };

    cpset_add(&ordinary, 1, 3);
    cpset_add(&middle, 4, 6);
    cpset_add_set(&ordinary, &middle);
    print_set("[1..3] plus [4..6]", &ordinary);
    cpset_remove_set(&ordinary, &middle);
    print_set("[1..6] minus [4..6]", &ordinary);

    CpSet minus = three_ranges();

    cpset_remove_set(&minus, &minus);
    print_set("A minus A", &minus);

    CpSet plus = three_ranges();
    struct itimerval fifth_of_a_second = { .it_value = { .tv_usec = 200000 } };

    setitimer(ITIMER_REAL, &fifth_of_a_second, NULL);
    cpset_add_set(&plus, &plus);
    print_set("A plus A", &plus);
    return 0;
}
