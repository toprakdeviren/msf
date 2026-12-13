/* oom.h — included first (-include) into a runtime file built for tools/oom: its allocations
   go through oom.c, which can fail one of them (OOM_TAG: 0 lexer, 1 parser, 2 scope and names, 3 the driver). */
#include <stdlib.h>
#include <string.h>
void *oom_malloc(size_t n, int tag);
void *oom_calloc(size_t a, size_t b, int tag);
void *oom_realloc(void *p, size_t n, int tag);
#define malloc(n) oom_malloc((n), OOM_TAG)
#define calloc(a, b) oom_calloc((a), (b), OOM_TAG)
#define realloc(p, n) oom_realloc((p), (n), OOM_TAG)
