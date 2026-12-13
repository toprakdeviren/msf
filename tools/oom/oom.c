/* oom.c — allocations that fail on request, for checking what memory running out does
   (make check-oom, sweep.py). OOM_LEXER=n, OOM_PARSER=n, OOM_SCOPE=n, OOM_DRIVER=n: that tag's n-th
   allocation (from 1) returns NULL. OOM_COUNT=1 prints each tag's count at exit; OOM_TRACE=1
   the stack of the allocation that fails. */
#include <execinfo.h>
#include <stdio.h>
#include <stdlib.h>
static long counts[4], fail_at[4] = {-2, -2, -2, -2};
static int ready;
static void report(void) {
  if (getenv("OOM_COUNT")) fprintf(stderr, "oom counts lexer=%ld parser=%ld scope=%ld driver=%ld\n", counts[0], counts[1], counts[2], counts[3]);
}
static int hit(int tag) {
  if (!ready) {
    const char *names[4] = {"OOM_LEXER", "OOM_PARSER", "OOM_SCOPE", "OOM_DRIVER"};
    for (int i = 0; i < 4; i++) { const char *v = getenv(names[i]); if (v) fail_at[i] = atol(v); }
    atexit(report);
    ready = 1;
  }
  if (++counts[tag] != fail_at[tag])
    return 0;
  if (getenv("OOM_TRACE")) {
    void *frames[32];
    backtrace_symbols_fd(frames, backtrace(frames, 32), 2);
  }
  return 1;
}
void *oom_malloc(size_t n, int tag) { return hit(tag) ? NULL : malloc(n); }
void *oom_calloc(size_t a, size_t b, int tag) { return hit(tag) ? NULL : calloc(a, b); }
void *oom_realloc(void *p, size_t n, int tag) { return hit(tag) ? NULL : realloc(p, n); }
