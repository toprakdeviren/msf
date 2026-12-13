/*
 * check.c
 *
 * What check.h declares: a path said, two fields compared, the differences kept and reported;
 * the poke's values.
 *
 *   PATHS      a path as text
 *   COMPARING  the comparisons compare.c calls, the report, a table set compared
 *   FILLING    the values fill.c gives
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"


/* ============================================================
 * PATHS
 * ============================================================ */

/* Memory for a text said; exits when there is none (a test program). */
static char *new_text(size_t length) {
    char *text = malloc(length + 1);

    if (!text) {
        fprintf(stderr, "check-emit: out of memory\n");
        exit(2);
    }

    return text;
}


/* The path as text, `root.field[index].field` (heap), then `.field` when it is not NULL; a NULL
   path: the field alone (the root's name). */
static char *path_text(const Path *path, const char *field) {
    if (!path) {
        return strcpy(new_text(strlen(field)), field);
    }

    char *parent = path_text(path->parent, path->name);
    size_t length = strlen(parent) + (field ? strlen(field) + 1 : 0) + 24;
    char *text = new_text(length);
    int used = snprintf(text, length + 1, "%s", parent);

    if (path->index >= 0) {
        used += snprintf(text + used, length + 1 - (size_t)used, "[%ld]", path->index);
    }

    if (field) {
        snprintf(text + used, length + 1 - (size_t)used, ".%s", field);
    }

    free(parent);
    return text;
}


/* ============================================================
 * COMPARING
 * ============================================================ */

/* A difference at the path's field: counted, and kept said when it is among the first. */
static void differ(Comparison *comparison, const Path *path, const char *field,
                   const char *format, ...) {
    if (comparison->differences < CHECK_SHOWN) {
        char *where = path_text(path, field);
        char what[256];
        va_list arguments;

        va_start(arguments, format);
        vsnprintf(what, sizeof what, format, arguments);
        va_end(arguments);

        size_t length = strlen(where) + strlen(what) + 2;
        char *shown = new_text(length);

        snprintf(shown, length + 1, "%s: %s", where, what);
        free(where);
        comparison->shown[comparison->differences] = shown;
    }

    comparison->differences++;
}


void same_signed(Comparison *comparison, const Path *path, const char *field, long long memory,
                 long long generated) {
    comparison->compared++;

    if (memory != generated) {
        differ(comparison, path, field, "%lld in memory, %lld generated", memory, generated);
    }
}


void same_unsigned(Comparison *comparison, const Path *path, const char *field,
                   unsigned long long memory, unsigned long long generated) {
    comparison->compared++;

    if (memory != generated) {
        differ(comparison, path, field, "%llu in memory, %llu generated", memory, generated);
    }
}


void same_string(Comparison *comparison, const Path *path, const char *field, const char *memory,
                 const char *generated) {
    comparison->compared++;

    if (memory == generated || (memory && generated && strcmp(memory, generated) == 0)) {
        return;
    }

    differ(comparison, path, field, "\"%s\" in memory, \"%s\" generated", memory ? memory : "(NULL)",
           generated ? generated : "(NULL)");
}


void same_items(Comparison *comparison, const Path *path, const char *field, const void *memory,
                const void *generated, size_t count, size_t size) {
    comparison->compared++;

    if (count == 0 || memcmp(memory, generated, count * size) == 0) {
        return;
    }

    size_t item = 0;

    while (memcmp((const char *)memory + item * size, (const char *)generated + item * size,
                  size) == 0) {
        item++;
    }

    Path array = { path, field, (long)item };

    differ(comparison, &array, NULL, "differs (the first of %zu items that does)", count);
}


bool same_count(Comparison *comparison, const Path *path, const char *field, size_t memory,
                size_t generated, const void *memory_items, const void *generated_items) {
    if (memory != generated) {
        comparison->compared++;
        differ(comparison, path, field, "%zu items in memory, %zu generated", memory, generated);
        return false;
    }

    if (memory > 0 && (!memory_items || !generated_items)) {
        comparison->compared++;
        differ(comparison, path, field, "%zu items, but NULL %s", memory,
               memory_items ? "generated" : "in memory");
        return false;
    }

    return true;
}


bool comparison_report(Comparison *comparison, const char *what) {
    if (comparison->differences == 0) {
        printf("ok   check-emit (%s: %lu fields)\n", what, comparison->compared);
        return true;
    }

    printf("FAIL check-emit (%s: %lu differences in %lu fields)\n", what, comparison->differences,
           comparison->compared);

    for (unsigned long shown = 0; shown < comparison->differences && shown < CHECK_SHOWN; shown++) {
        printf("  %s\n", comparison->shown[shown]);
    }

    return false;
}


bool same_lexer_tables(const char *what, const MsfLexerTables *memory,
                       const MsfLexerTables *generated) {
    Comparison comparison = { 0 };
    Path root = { NULL, what, -1 };

    compare_MsfLexerTables(&comparison, &root, memory, generated);
    return comparison_report(&comparison, what);
}


bool same_parser_tables(const char *what, const MsfParserTables *memory,
                        const MsfParserTables *generated) {
    Comparison comparison = { 0 };
    Path root = { NULL, what, -1 };

    compare_MsfParserTables(&comparison, &root, memory, generated);
    return comparison_report(&comparison, what);
}


bool same_sema_tables(const char *what, const MsfSemaTables *memory,
                      const MsfSemaTables *generated) {
    Comparison comparison = { 0 };
    Path root = { NULL, what, -1 };

    compare_MsfSemaTables(&comparison, &root, memory, generated);
    return comparison_report(&comparison, what);
}


/* ============================================================
 * FILLING
 * ============================================================ */

unsigned long long fill_number(Fill *fill, size_t size, bool is_signed) {
    unsigned long long largest = size >= sizeof(unsigned long long) ? ~0ull
                                                                    : (1ull << (8 * size)) - 1;

    if (is_signed) {
        largest >>= 1;
    }

    return 1 + fill->taken++ % largest;
}


const char *fill_string(Fill *fill) {
    char *text = new_text(24);

    snprintf(text, 25, "p%llu", fill->taken++);
    return text;
}


const char *fill_text(Fill *fill, size_t count) {
    char *text = new_text(count);

    for (size_t index = 0; index < count; index++) {
        text[index] = (char)('a' + fill->taken++ % 26);
    }

    text[count] = '\0';
    return text;
}


void *fill_items(size_t count, size_t size) {
    void *items = calloc(count ? count : 1, size);

    if (!items) {
        fprintf(stderr, "check-emit: out of memory\n");
        exit(2);
    }

    return items;
}
