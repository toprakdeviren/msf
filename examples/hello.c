/* hello.c — the shortest use of the library: one Swift source in memory, analyzed through
 * the single public header <msf.h>, printing diagnostics as a compiler writes them.
 *
 *   hello
 *
 * Built as a product would build it (make build/examples/hello):
 *   cc -Ibuild/include hello.c build/libmsf.a -lm -lpthread */
#include <msf.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  const char *text = "let answer = 42\n"
                     "answer = 43\n"
                     "let greeting = \"hi\\q\"\n";
  const MsfResult *result = NULL;
  MsfError error;
  if (msf_analyze(msf_named_text("main.swift", text, strlen(text)),
                  NULL, &result, &error) != MSF_OK) {
    fprintf(stderr, "hello: %s\n", error.message);
    return 1;
  }
  for (size_t i = 0; i < result->diagnostic_count; i++) {
    const MsfDiagnostic *d = &result->diagnostics[i];
    printf("%s:%u:%u: %s: %s\n", d->path, d->line, d->column,
           d->severity == MSF_SEVERITY_WARNING ? "warning" : "error", d->message);
  }
  msf_result_free(result);
  return 0;
}
