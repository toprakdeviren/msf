/*
 * check.h
 *
 * `make check-emit` (tests/emit/run.sh): two table sets compared field by field, and table sets
 * whose every field holds a value of its own (the poke). compare.c and fill.c are generated from
 * the table headers themselves (tables.py, clang's AST): every field of every record is compared
 * and filled, so a field added to a header is too; this file is what they call.
 *
 *   PATHS        where a field is, said as `swift lexer.rules[12].line`
 *   COMPARING    numbers, strings, byte arrays, counts; the differences kept, then said
 *   FILLING      the values of the poke's fields
 *   GENERATED    compare.c's and fill.c's entry points, one per table set
 */

#ifndef EMIT_CHECK_H
#define EMIT_CHECK_H

#include <stdbool.h>
#include <stddef.h>

#include "msf/lexer_tables.h"
#include "msf/parser_tables.h"
#include "msf/sema_tables.h"


/* ============================================================
 * PATHS
 * ============================================================ */

/* A field's place: its record's place, its name and its index in an array (-1: none). The
   root's name is the table set's label (`swift lexer`). Built on the stack as the comparison
   goes down; said only when a field differs. */
typedef struct Path {
    const struct Path *parent;
    const char *name;
    long index;
} Path;


/* ============================================================
 * COMPARING
 * ============================================================ */

/* How many differences are said (the rest only counted). */
#define CHECK_SHOWN 20

/* A comparison of two table sets: memory's (lxc's loaders) against the generated (the C lxc
   wrote, compiled). */
typedef struct {
    unsigned long compared;     /* fields, strings and arrays compared */
    unsigned long differences;
    char *shown[CHECK_SHOWN];   /* the first differences, said */
} Comparison;

/* The field `field` of the record at `path` (field NULL: the path itself) as two integers. */
void same_signed(Comparison *comparison, const Path *path, const char *field, long long memory,
                 long long generated);
void same_unsigned(Comparison *comparison, const Path *path, const char *field,
                   unsigned long long memory, unsigned long long generated);

/* Two strings, either NULL. */
void same_string(Comparison *comparison, const Path *path, const char *field, const char *memory,
                 const char *generated);

/* COUNT items of SIZE bytes each (numbers, no padding): the first item that differs is said. */
void same_items(Comparison *comparison, const Path *path, const char *field, const void *memory,
                const void *generated, size_t count, size_t size);

/* Whether an array of the field can be compared item by item: the same count on both sides,
   and neither NULL when there is an item. Says the difference when not. */
bool same_count(Comparison *comparison, const Path *path, const char *field, size_t memory,
                size_t generated, const void *memory_items, const void *generated_items);

/* `ok   check-emit (WHAT: N fields)`, or `FAIL check-emit (WHAT: D differences in N fields)` and
   the differences kept; whether there were none. */
bool comparison_report(Comparison *comparison, const char *what);

/* A table set in memory against the generated one, compared (compare.c) and reported under
   WHAT, the root of its paths; whether they are the same. */
bool same_lexer_tables(const char *what, const MsfLexerTables *memory,
                       const MsfLexerTables *generated);
bool same_parser_tables(const char *what, const MsfParserTables *memory,
                        const MsfParserTables *generated);
bool same_sema_tables(const char *what, const MsfSemaTables *memory,
                      const MsfSemaTables *generated);


/* ============================================================
 * FILLING
 * ============================================================ */

/* The poke's values: each one taken is a different one (fill.c fills the tables in the same
   order every time, so the writer's tables and the reader's are the same). */
typedef struct {
    unsigned long long taken;
} Fill;

/* The next number for a field of SIZE bytes: never 0, and in its range (1 .. 127 for a signed
   byte, 1 .. 255 for an unsigned one …), so it differs from its neighbours. */
unsigned long long fill_number(Fill *fill, size_t size, bool is_signed);

/* The next string, `p<k>` (heap): a C name, since a writer makes enumerators of some (token
   kinds, keywords, node kinds, fields). */
const char *fill_string(Fill *fill);

/* COUNT letters (heap; NUL after them): a pool of text. */
const char *fill_text(Fill *fill, size_t count);

/* COUNT zeroed items of SIZE bytes (heap; one item when COUNT is 0). Exits when memory runs out. */
void *fill_items(size_t count, size_t size);


/* ============================================================
 * GENERATED (compare.c, fill.c)
 * ============================================================ */

/* Each field of the table set and of every record it reaches, memory's against the generated;
   `path` is the set's label. */
void compare_MsfLexerTables(Comparison *comparison, const Path *path, const MsfLexerTables *memory,
                            const MsfLexerTables *generated);
void compare_MsfParserTables(Comparison *comparison, const Path *path,
                             const MsfParserTables *memory, const MsfParserTables *generated);
void compare_MsfSemaTables(Comparison *comparison, const Path *path, const MsfSemaTables *memory,
                           const MsfSemaTables *generated);

/* Each field of the table set (zeroed before) and of every record it reaches its own value
   (tables.py: numbers, then counts, then the hook, then pointers). */
void fill_MsfLexerTables(Fill *fill, MsfLexerTables *record);
void fill_MsfParserTables(Fill *fill, MsfParserTables *record);
void fill_MsfSemaTables(Fill *fill, MsfSemaTables *record);

#endif
