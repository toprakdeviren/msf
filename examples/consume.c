/* consume.c — demonstrates reading semantic decisions, substitutions, conversions,
 * and literal values through the single public header <msf.h>.
 *
 *   consume [--sdk DIR] [--index DIR] FILE.swift */
#include <msf.h>
#include <stdio.h>
#include <string.h>

static void print_type(MsfType t) {
    char buf[512];
    if (msf_type_kind(t) == MSF_TYPE_NONE || !msf_type_spell(t, buf, sizeof buf))
        fputs("?", stdout);
    else
        fputs(buf, stdout);
}

int main(int argc, char **argv) {
    MsfOptions options = {0};
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--sdk") == 0 && i + 1 < argc)
            options.sdk = argv[++i];
        else if (strcmp(argv[i], "--index") == 0 && i + 1 < argc)
            options.module_index = argv[++i];
        else
            path = argv[i];
    }
    if (!path) {
        fprintf(stderr, "usage: consume [--sdk DIR] [--index DIR] FILE.swift\n");
        return 2;
    }

    const MsfResult *result = NULL;
    MsfError error;
    if (msf_analyze(msf_file(path), &options, &result, &error) != MSF_OK) {
        fprintf(stderr, "consume: %s: %s\n", error.path, error.message);
        return 1;
    }

    for (size_t i = 0; i < result->diagnostic_count; i++) {
        const MsfDiagnostic *d = &result->diagnostics[i];
        fprintf(stderr, "%s:%u:%u: %s: %s\n", d->path, d->line, d->column,
                d->severity == MSF_SEVERITY_WARNING ? "warning" : "error", d->message);
    }

    if (result->file_count > 0 && result->files[0].semantic != NULL) {
        const MsfFile *f = &result->files[0];
        for (size_t i = 0; i < f->semantic->decision_count; i++) {
            MsfDecision dec;
            if (!msf_decision_get(f, i, &dec))
                continue;
            char name[512] = "-";
            if (!msf_decl_is_none(dec.chosen))
                msf_decl_spell(result, dec.chosen, true, name, sizeof name);
            printf("decision node=%u chosen=%s type=", dec.node, name);
            print_type(dec.type);
            putchar('\n');
        }
        for (size_t i = 0; i < f->semantic->conversion_count; i++) {
            MsfConversion conv;
            if (!msf_conversion_get(f, i, &conv))
                continue;
            printf("conversion node=%u kind=%d ", conv.node, (int)conv.kind);
            print_type(conv.have);
            fputs(" -> ", stdout);
            print_type(conv.want);
            putchar('\n');
        }
        for (size_t i = 0; i < f->semantic->literal_count; i++) {
            MsfLiteral lit;
            if (!msf_literal_get(f, i, &lit))
                continue;
            printf("literal node=%u kind=%d", lit.node, (int)lit.kind);
            if (lit.kind == MSF_LITERAL_NUMBER && lit.is_integer)
                printf(" value=%s%llu", lit.is_negative ? "-" : "",
                       (unsigned long long)lit.magnitude);
            putchar('\n');
        }
    }

    int rc = result->error_count > 0 ? 1 : 0;
    msf_result_free(result);
    return rc;
}
