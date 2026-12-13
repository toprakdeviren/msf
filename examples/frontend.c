/* frontend.c — Swift files checked through the single public header <msf.h>:
 * files grouped into modules, SDK imports resolved, diagnostics printed to stdout,
 * summary printed to stderr.
 *
 *   frontend [--sdk DIR] [--index DIR] [--jobs N] [--module NAME] FILE.swift ... */
#include <msf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *severity_str(MsfSeverity s) {
    return s == MSF_SEVERITY_WARNING ? "warning" : "error";
}

int main(int argc, char **argv) {
    MsfOptions options = {0};
    int first = 1;
    for (; first + 1 < argc && strncmp(argv[first], "--", 2) == 0 &&
           strcmp(argv[first], "--module") != 0;
         first += 2) {
        if (strcmp(argv[first], "--sdk") == 0)
            options.sdk = argv[first + 1];
        else if (strcmp(argv[first], "--index") == 0)
            options.module_index = argv[first + 1];
        else if (strcmp(argv[first], "--jobs") == 0)
            options.jobs = (unsigned)atoi(argv[first + 1]);
        else
            break;
    }

    MsfInput *items = calloc((size_t)argc, sizeof *items);
    if (!items) {
        fprintf(stderr, "frontend: out of memory\n");
        return 1;
    }
    size_t count = 0;
    const char *current_module = NULL;
    for (int i = first; i < argc; i++) {
        if (strcmp(argv[i], "--module") == 0 && i + 1 < argc) {
            current_module = strcmp(argv[++i], "-") == 0 ? NULL : argv[i];
            continue;
        }
        MsfInput f = msf_file(argv[i]);
        if (current_module != NULL)
            f = msf_module(current_module, f);
        items[count++] = f;
    }
    if (count == 0) {
        free(items);
        fprintf(stderr,
                "usage: frontend [--sdk DIR] [--index DIR] [--jobs N] [--module NAME] FILE...\n");
        return 2;
    }

    const MsfResult *result = NULL;
    MsfError error;
    MsfStatus st = msf_analyze(msf_inputs(items, count), &options, &result, &error);
    free(items);
    if (st != MSF_OK) {
        fprintf(stderr, "frontend: %s\n", error.message);
        return 1;
    }

    for (size_t i = 0; i < result->diagnostic_count; i++) {
        const MsfDiagnostic *d = &result->diagnostics[i];
        if (d->parse_failure) {
            printf("%s: does not parse: %s\n", d->path, d->message);
            continue;
        }
        printf("%s:%u:%u: %s: %s\n", d->path, d->line, d->column,
               severity_str(d->severity), d->message);
    }

    size_t tokens = 0, nodes = 0, refs = 0;
    for (size_t i = 0; i < result->file_count; i++) {
        const MsfFile *f = &result->files[i];
        tokens += f->tokens.count;
        nodes += f->syntax.node_count;
        refs += f->semantic ? f->semantic->reference_count : 0;
    }
    fprintf(stderr, "%zu files: %zu tokens, %zu nodes, %zu references; %zu errors\n",
            result->file_count, tokens, nodes, refs, result->error_count);

    int rc = result->error_count > 0 ? 1 : 0;
    msf_result_free(result);
    return rc;
}
