/*
 * parser/names.c
 *
 * The grammar's names and token tests, each added once: names in a list, rules and diagnostics and
 * node kinds by name, the tests and the pool of spellings they need.
 *
 *   NAMES           lists of names, each name once; rules and diagnostics by name
 *   TESTS AND TEXT  the token tests and the pool of spellings, each added once
 */

#include "internal.h"


/* ============================================================
 * NAMES
 * ============================================================ */

/* The index of the name in the list; -1: none. */
int find_name(const StringList *names, const char *name) {
    for (size_t index = 0; index < names->n; index++) {
        if (strcmp(names->v[index], name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* The index of the name in the list; a copy of it added when new. */
int add_name(StringList *names, const char *name) {
    int index = find_name(names, name);

    if (index >= 0) {
        return index;
    }

    VPUSH(*names, xstrndup(name, strlen(name)));
    return (int)names->n - 1;
}


/* The index of the rule of that name (the first, when it is written twice); -1: none. */
int find_rule(const Grammar *grammar, const char *name) {
    for (size_t index = 0; index < grammar->rules.n; index++) {
        if (strcmp(grammar->rules.v[index].name, name) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* The index of the diagnostic of that name; -1: none. */
int32_t find_diag(const Grammar *grammar, const char *name) {
    for (size_t index = 0; index < grammar->diags.n; index++) {
        if (strcmp(grammar->diags.v[index].name, name) == 0) {
            return (int32_t)index;
        }
    }

    return -1;
}


/* The index of the node kind of that name; -1: none. */
int find_node_kind(const Grammar *grammar, const char *name) {
    return find_name(&grammar->nodes, name);
}


/* ============================================================
 * TESTS AND TEXT
 * ============================================================ */

/* The spelling's offset in the text pool: where it already is (as any part of the pool),
   else appended. */
uint32_t text_offset(Grammar *grammar, const char *spelling, size_t length) {
    if (length <= grammar->text.n) {
        for (size_t offset = 0; offset <= grammar->text.n - length; offset++) {
            if (memcmp(grammar->text.v + offset, spelling, length) == 0) {
                return (uint32_t)offset;
            }
        }
    }

    if (length > UINT32_MAX - grammar->text.n) {
        die("%s: parser spelling pool exceeds its index range", grammar->file);
    }
    uint32_t appended_at = (uint32_t)grammar->text.n;

    for (size_t index = 0; index < length; index++) {
        VPUSH(grammar->text, spelling[index]);
    }

    return appended_at;
}


/* Field-by-field comparison avoids reading unspecified padding bytes in MsfParserTest. */
static bool same_test(const MsfParserTest *left, const MsfParserTest *right) {
    return left->kind == right->kind && left->form == right->form &&
           left->aux_table == right->aux_table && left->aux == right->aux &&
           left->text == right->text && left->ntext == right->ntext &&
           left->flags == right->flags;
}


/* The test's index; added when new. */
int32_t add_test(Grammar *grammar, MsfParserTest test) {
    for (size_t index = 0; index < grammar->tests.n; index++) {
        if (same_test(&grammar->tests.v[index], &test)) {
            return (int32_t)index;
        }
    }

    if (grammar->tests.n >= INT32_MAX) {
        die("%s: too many parser token tests", grammar->file);
    }
    VPUSH(grammar->tests, test);
    return (int32_t)grammar->tests.n - 1;
}


/* The test every token passes: no kind, form, table or entry (-1), no spelling, no flags. */
MsfParserTest any_token(void) {
    MsfParserTest test = { .kind = -1, .form = -1, .aux_table = -1, .aux = -1 };

    return test;
}
