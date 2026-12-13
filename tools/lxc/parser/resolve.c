/*
 * parser/resolve.c
 *
 * Names and spellings made indices: a name a rule or a token test of the lexer, a spelling a test
 * (a keyword, a table's entry, or the spelling itself), a flag, a diagnostic, a field their number.
 *
 *   RESOLVING  a name made a rule or a token test, a spelling a test; flags, diagnostics and fields
 *              made indices
 */

#include "internal.h"


/* ============================================================
 * RESOLVING
 * ============================================================ */

/* Exits with `FILE:LINE: MESSAGE` (the message cut at 511 bytes). */
__attribute__((noreturn, format(printf, 3, 4)))
void fail_at_line(const Grammar *grammar, int line, const char *format, ...) {
    char message[512];
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);
    die("%s:%d: %s", grammar->file, line, message);
}


/* The index of the lexer's token kind named name[0 .. length); -1: none. */
int find_lexer_kind(const MsfLexerTables *lexer, const char *name, size_t length) {
    for (uint32_t index = 0; index < lexer->nkinds; index++) {
        const char *kind = lexer->kinds[index].name;

        if (strlen(kind) == length && memcmp(kind, name, length) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* The index of the lexer's table named name[0 .. length); -1: none. */
static int find_lexer_table(const MsfLexerTables *lexer, const char *name, size_t length) {
    for (uint32_t index = 0; index < lexer->ntables; index++) {
        const char *table = lexer->tables[index].name;

        if (strlen(table) == length && memcmp(table, name, length) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* The index of the lexer's keyword with that spelling; -1: none. */
static int find_keyword(const MsfLexerTables *lexer, const char *spelling) {
    for (uint32_t index = 0; index < lexer->nkeywords; index++) {
        if (strcmp(lexer->keywords[index], spelling) == 0) {
            return (int)index;
        }
    }

    return -1;
}


/* Where a spelling is among the entries of the lexer's tables: in how many tables, in how
   many entries in all, and the last entry found (its table, its index in that table). */
typedef struct {
    int tables_found;
    int entries_found;
    int table;
    int entry;
} EntryMatches;


/* The entries of the lexer's tables spelled spelling[0 .. length). */
static EntryMatches find_entries(const MsfLexerTables *lexer, const char *spelling,
                                 size_t length) {
    EntryMatches matches = { .tables_found = 0, .entries_found = 0, .table = -1, .entry = -1 };

    for (uint32_t table = 0; table < lexer->ntables; table++) {
        bool in_this_table = false;

        for (uint32_t entry = 0; entry < lexer->tables[table].n; entry++) {
            const MsfLexerEntry *candidate = &lexer->entries[lexer->tables[table].entries + entry];

            if (candidate->len != length || memcmp(candidate->spelling, spelling, length) != 0) {
                continue;
            }

            if (!in_this_table) {
                matches.tables_found++;
                in_this_table = true;
            }

            matches.table = (int)table;
            matches.entry = (int)entry;
            matches.entries_found++;
        }
    }

    return matches;
}


/* The test asks for the token's spelling, spelling[0 .. length), kept in the text pool. */
static void set_test_text(Grammar *grammar, MsfParserTest *test, const char *spelling,
                          size_t length) {
    test->text = text_offset(grammar, spelling, length);
    test->ntext = (uint32_t)length;
}


/* A token by its spelling: a keyword, then the entries of the lexer's tables (one table:
   that table; several: the spelling alone), else the spelling alone (a contextual word).
   `split`: the first characters of a token, the spelling alone. Exits on an empty spelling. */
int32_t spelling_test(Grammar *grammar, const char *spelling, int line, bool split) {
    MsfParserTest test = any_token();
    size_t length = strlen(spelling);

    if (length == 0) {
        fail_at_line(grammar, line, "an empty spelling");
    }

    if (split) {
        set_test_text(grammar, &test, spelling, length);
        return add_test(grammar, test);
    }

    int keyword = find_keyword(grammar->lexer, spelling);

    if (keyword >= 0) {
        test.aux_table = MSF_LEXER_TABLE_KEYWORDS;
        test.aux = (int32_t)keyword;
        return add_test(grammar, test);
    }

    EntryMatches matches = find_entries(grammar->lexer, spelling, length);

    if (matches.tables_found == 1) {
        test.aux_table = (int16_t)matches.table;

        if (matches.entries_found == 1) {
            test.aux = matches.entry;
        }
    }

    if (matches.tables_found == 0) {
        /* A contextual spelling not in any lexer table: verify the lexer produces it as one
           token (catches multi-token typos such as `'let x'` that could never match). */
        MsfLexerResult lexed = { 0 };
        msf_lexer_run(grammar->lexer, (const uint8_t *)spelling, (uint32_t)length, &lexed);
        msf_lexer_significant(grammar->lexer, (const uint8_t *)spelling, &lexed);
        bool single_token = lexed.ntoks > 0 && lexed.toks[0].pos == 0 &&
                            lexed.toks[0].len == length &&
                            (lexed.ntoks == 1 || lexed.toks[1].len == 0);
        msf_lexer_free(&lexed);

        if (!single_token) {
            fail_at_line(grammar, line, "spelling '%s' is not a single token of the lexer",
                         spelling);
        }
    }

    if (matches.tables_found != 1 || matches.entries_found != 1) {
        set_test_text(grammar, &test, spelling, length);
    }

    return add_test(grammar, test);
}


/* `kind.member`, into the test: a form of the kind, a flag of it, or an entry of the lexer's
   table with the kind's name (`punct.question_postfix`). The three are one namespace (the .lx
   reader refuses a name declared in two), so the order looked in decides nothing. Exits when it
   is none. */
static void kind_member_test(Grammar *grammar, MsfParserTest *test, int kind, const char *name,
                             size_t kind_length, const char *member, int line) {
    const MsfLexerTables *lexer = grammar->lexer;
    const MsfLexerKind *lexer_kind = &lexer->kinds[kind];

    for (uint16_t form = 0; form < lexer_kind->nforms; form++) {
        if (strcmp(lexer_kind->forms[form], member) == 0) {
            test->form = (int16_t)form;
            return;
        }
    }

    for (uint16_t flag = 0; flag < lexer_kind->nflags; flag++) {
        if (strcmp(lexer_kind->flags[flag], member) == 0) {
            test->flags = 1u << flag;
            return;
        }
    }

    int table = find_lexer_table(lexer, name, kind_length);

    for (uint32_t entry = 0; table >= 0 && entry < lexer->tables[table].n; entry++) {
        if (strcmp(lexer->entries[lexer->tables[table].entries + entry].key, member) == 0) {
            test->aux_table = (int16_t)table;
            test->aux = (int32_t)entry;
            return;
        }
    }

    fail_at_line(grammar, line, "'%s' is no form or flag of %s nor an entry of its table", member,
                 lexer_kind->name);
}


/* A token by its kind: `kind`, `kind.form`, `kind.flag` or `kind.entry` (kind_member_test).
   A kind named in `leaves` is a leaf. -1: no such kind. */
static int32_t kind_test(Grammar *grammar, Expression *expression) {
    const char *name = expression->name;
    const MsfLexerTables *lexer = grammar->lexer;
    const char *dot = strchr(name, '.');
    size_t kind_length = dot ? (size_t)(dot - name) : strlen(name);
    int kind = find_lexer_kind(lexer, name, kind_length);

    if (kind < 0) {
        return -1;
    }

    MsfParserTest test = any_token();

    test.kind = (int16_t)kind;
    bool keep = expression->keep || find_name(&grammar->leaves, lexer->kinds[kind].name) >= 0;

    if (dot) {
        kind_member_test(grammar, &test, kind, name, kind_length, dot + 1, expression->line);
    }

    expression->leaf_policy = !keep ? MSF_PARSER_LEAF_NONE : test.aux_table == -1
                              ? MSF_PARSER_LEAF_KIND : MSF_PARSER_LEAF_WORD;
    return add_test(grammar, test);
}


/* A name: a rule (which `^` cannot keep), else a token kind, the expression then a TOKEN. */
static void resolve_name(Grammar *grammar, Expression *expression) {
    int rule = find_rule(grammar, expression->name);

    if (rule >= 0 && expression->keep) {
        fail_at_line(grammar, expression->line, "^ keeps a token, and %s is a rule",
                     expression->name);
    }

    if (rule >= 0) {
        expression->arg = rule;
        return;
    }

    int32_t test = kind_test(grammar, expression);

    if (test < 0) {
        fail_at_line(grammar, expression->line, "'%s' is no rule and no token kind of the lexer",
                     expression->name);
    }

    expression->kind = X_TOKEN;
    expression->arg = test;
}


/* `matched 'x'`: x's test, which must open a pair (`pairs`). */
static void resolve_matched(Grammar *grammar, Expression *expression) {
    expression->arg = spelling_test(grammar, expression->spelling, expression->line, false);

    for (size_t index = 0; index < grammar->pairs.n; index += 2) {
        if (grammar->pairs.v[index] == expression->arg) {
            return;
        }
    }

    fail_at_line(grammar, expression->line, "matched '%s': no pair opens with it (pairs)",
                 expression->spelling);
}


/* A token by its spelling (SPLIT, HEAD: the first characters of a token); `^any`: the test of
   any token, kept as a leaf. */
static void resolve_token(Grammar *grammar, Expression *expression) {
    if (expression->spelling) {
        expression->arg = spelling_test(grammar, expression->spelling, expression->line,
                                         expression->kind != X_TOKEN);
    }
    expression->leaf_policy = !expression->keep ? MSF_PARSER_LEAF_NONE : expression->kind == X_HEAD
                              ? MSF_PARSER_LEAF_KIND : MSF_PARSER_LEAF_WORD;
}


/* `with`, `without`, `when`, `unless`: the flag's index; at most 32 flags. */
static void resolve_flag(Grammar *grammar, Expression *expression) {
    expression->arg = add_name(&grammar->flags, expression->name);

    if (grammar->flags.n > 32) {
        fail_at_line(grammar, expression->line, "at most 32 flags");
    }
}


/* `prev x`: x, resolved, must be one token. */
static void check_prev(const Grammar *grammar, const Expression *expression) {
    if (expression->kids.v[0]->kind != X_TOKEN) {
        fail_at_line(grammar, expression->line,
                     "prev takes one token: prev ')', prev string_end.unterminated");
    }
}


/* `report name`: the diagnostic's index. */
static void resolve_report(Grammar *grammar, Expression *expression) {
    int32_t diag = find_diag(grammar, expression->name);

    if (diag < 0) {
        fail_at_line(grammar, expression->line, "report %s: no diag %s", expression->name,
                     expression->name);
    }

    expression->arg = diag;
}


/* `name:x`: the field's number (1, 2, …; 0 is no field). The name becomes part of a C name,
   PREFIXF_NAME: the file's error unless it can be (generated_name_problem). */
static void resolve_field(Grammar *grammar, Expression *expression) {
    const char *problem = generated_name_problem(expression->name);

    if (problem != NULL) {
        fail_at_line(grammar, expression->line, "field '%s' %s", expression->name, problem);
    }

    expression->arg = add_name(&grammar->fields, expression->name) + 1;

    if (grammar->fields.n > 65535) {
        fail_at_line(grammar, expression->line, "too many fields");
    }
}


/* Names to indices, the kids first: a RULE name is a rule, else a token kind (then it is a
   TOKEN); a spelling is a test; a flag, a diagnostic, a field their index. */
void resolve(Grammar *grammar, Expression *expression) {
    for (size_t index = 0; index < expression->kids.n; index++) {
        resolve(grammar, expression->kids.v[index]);
    }

    switch (expression->kind) {

        case X_RULE:
            resolve_name(grammar, expression);
            return;

        case X_MATCHED:
            resolve_matched(grammar, expression);
            return;

        case X_TOKEN:
        case X_SPLIT:
        case X_HEAD:
            resolve_token(grammar, expression);
            return;

        case X_WITH:
        case X_WITHOUT:
        case X_WHEN:
        case X_UNLESS:
            resolve_flag(grammar, expression);
            return;

        case X_PREV:
            check_prev(grammar, expression);
            return;

        case X_REPORT:
            resolve_report(grammar, expression);
            return;

        case X_FIELD:
            resolve_field(grammar, expression);
            return;

        default:
            return;
    }
}
