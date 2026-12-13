/*
 * parser/emit.c
 *
 * syntax_emit: the tables as C, NAME_syntax.gen.h (the node kinds, the fields, the extern) and
 * NAME_syntax.gen.c (each array, then the MsfParserTables).
 *
 * Uses common/emit.h for records, designated initializers, arrays and text pools: empty arrays
 * are omitted and their pointer fields are NULL; every struct uses designated initializers.
 * `make check-emit` (tests/emit) checks that the compiled tables equal the ones in memory, field
 * by field (all but `name`, the generator's label).
 *
 *   AS C  syntax_emit: the header, each array, the MsfParserTables itself
 */

#include "common/emit.h"
#include "internal.h"


/* ============================================================
 * AS C
 * ============================================================ */

/* NAME_syntax.gen.h: an enum of the node kinds (PREFIXN_), one of the fields (PREFIXF_, from
   PREFIXF__NONE), each ending in its count; then the tables' extern. The enumerators of their
   own, LXC_NONE_NAME and LXC_COUNT_NAME, are names no node kind or field may take
   (generated_name_problem). */
static void write_header(const MsfParserTables *tables, const char *name, const char *prefix,
                         const char *source, FILE *header) {
    write_generated_comment(header, name, "_syntax.gen.h", source);
    fprintf(header, "#ifndef MSF_PARSER_GEN_%s_H\n#define MSF_PARSER_GEN_%s_H\n\n"
                    "#include \"msf/parser_tables.h\"\n\n",
            prefix, prefix);

    fprintf(header, "/* node kinds */\nenum {\n");

    for (uint32_t index = 0; index < tables->nnodes; index++) {
        fprintf(header, "  %sN_%s,\n", prefix, tables->nodes[index]);
    }

    fprintf(header, "  %sN_" LXC_COUNT_NAME "\n};\n\n", prefix);
    fprintf(header, "/* fields: MsfParserNode.field, msf_parser_field's (0: none) */\n"
                    "enum {\n  %sF_" LXC_NONE_NAME ",\n",
            prefix);

    for (uint32_t index = 0; index < tables->nfields; index++) {
        fprintf(header, "  %sF_%s,\n", prefix, tables->fields[index]);
    }

    fprintf(header, "  %sF_" LXC_COUNT_NAME "\n};\n\n"
                    "extern MSF_API const MsfParserTables msf_parser_tables_%s;\n\n#endif\n",
            prefix, name);
}


/* rules[]: each rule's name, expression, node kind, fold and lift. */
static void write_rules(const MsfParserTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfParserRule", "rules", tables->nrules)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nrules; index++) {
        const MsfParserRule *rule = &tables->rules[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, rule, name);
        C_FIELD(&record, rule, expr);
        C_FIELD(&record, rule, node);
        C_FIELD(&record, rule, fold);
        C_FIELD(&record, rule, lift);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* exprs[]: each expression's kind, argument, slice of kids and first set. */
static void write_exprs(const MsfParserTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfParserExpr", "exprs", tables->nexprs)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nexprs; index++) {
        const MsfParserExpr *expr = &tables->exprs[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, expr, kind);
        if (expr->advances) {
            C_FIELD(&record, expr, advances);
        }
        if (expr->leaf_policy) {
            C_FIELD(&record, expr, leaf_policy);
        }
        if (expr->no_checkpoint) {
            C_FIELD(&record, expr, no_checkpoint);
        }
        C_FIELD(&record, expr, arg);
        C_FIELD(&record, expr, kids);
        C_FIELD(&record, expr, nkids);
        C_FIELD(&record, expr, first);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* firsts[], first_bits[] and first_tests[]. */
static void write_first_sets(const MsfParserTables *tables, FILE *code) {
    if (c_array_open(code, "MsfParserFirst", "firsts", tables->nfirsts)) {
        for (uint32_t index = 0; index < tables->nfirsts; index++) {
            const MsfParserFirst *first = &tables->firsts[index];

            fputs("  ", code);

            CRecord record = c_record_open(code);

            C_FIELD(&record, first, bits);
            C_FIELD(&record, first, tests);
            C_FIELD(&record, first, ntests);
            c_record_close(&record);
            fputs(",\n", code);
        }

        c_array_close(code);
    }

    c_hex32_array(code, "first_bits", tables->first_bits, tables->nfirst_bits, 8);
    C_NUMBER_ARRAY(code, "int32_t", "first_tests", tables->first_tests, tables->nfirst_tests, 20);
}


static void write_choices(const MsfParserTables *tables, FILE *code) {
    if (c_array_open(code, "MsfParserChoice", "choices", tables->nchoices)) {
        for (uint32_t index = 0; index < tables->nchoices; index++) {
            const MsfParserChoice *choice = &tables->choices[index];

            fputs("  ", code);
            CRecord record = c_record_open(code);
            C_FIELD(&record, choice, entries);
            C_FIELD(&record, choice, nentries);
            C_FIELD(&record, choice, by_kind);
            c_record_close(&record);
            fputs(",\n", code);
        }
        c_array_close(code);
    }
    if (c_array_open(code, "MsfParserChoiceEntry", "choice_entries", tables->nchoice_entries)) {
        for (uint32_t index = 0; index < tables->nchoice_entries; index++) {
            const MsfParserChoiceEntry *entry = &tables->choice_entries[index];

            fputs("  ", code);
            CRecord record = c_record_open(code);
            C_FIELD(&record, entry, key);
            C_FIELD(&record, entry, alternative);
            c_record_close(&record);
            fputs(",\n", code);
        }
        c_array_close(code);
    }
}


/* tests[]: each token test, one to a line. */
static void write_tests(const MsfParserTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfParserTest", "tests", tables->ntests)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntests; index++) {
        const MsfParserTest *test = &tables->tests[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, test, kind);
        C_FIELD(&record, test, form);
        C_FIELD(&record, test, aux_table);
        C_FIELD(&record, test, aux);
        C_FIELD(&record, test, text);
        C_FIELD(&record, test, ntext);
        C_FIELD(&record, test, flags);
        C_FIELD(&record, test, leaf);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* diags[]: each diagnostic's name, message, place and whether it is a warning. */
static void write_diags(const MsfParserTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfParserDiagDef", "diags", tables->ndiags)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ndiags; index++) {
        const MsfParserDiagDef *diag = &tables->diags[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, diag, name);
        C_FIELD(&record, diag, message);
        if (diag->nparts != 0) {
            C_FIELD(&record, diag, parts);
            C_FIELD(&record, diag, nparts);
        }
        C_FIELD(&record, diag, place);
        C_FIELD(&record, diag, warning);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_message_parts(const MsfParserTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfParserMessagePart", "message_parts", tables->nmessage_parts)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nmessage_parts; index++) {
        const MsfParserMessagePart *part = &tables->message_parts[index];

        fputs("  ", code);
        CRecord record = c_record_open(code);
        C_FIELD(&record, part, offset);
        C_FIELD(&record, part, length);
        C_FIELD(&record, part, kind);
        c_record_close(&record);
        fputs(",\n", code);
    }
    c_array_close(code);
}


/* groups[]: each precedence group's name and associativity. */
static void write_groups(const MsfParserTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfParserGroup", "groups", tables->ngroups)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ngroups; index++) {
        const MsfParserGroup *group = &tables->groups[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, group, name);
        C_FIELD(&record, group, assoc);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* operators[]: each operator's spelling or node kind, its group and whether it is closed. */
static void write_operators(const MsfParserTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfParserOperator", "operators", tables->noperators)) {
        return;
    }

    for (uint32_t index = 0; index < tables->noperators; index++) {
        const MsfParserOperator *written = &tables->operators[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, written, text);
        C_FIELD(&record, written, ntext);
        C_FIELD(&record, written, node);
        C_FIELD(&record, written, group);
        C_FIELD(&record, written, closed);
        C_FIELD(&record, written, assoc);
        C_FIELD(&record, written, level);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* `const MsfParserTables msf_parser_tables_NAME = {…};`: the arrays written above by name (NULL
   for an empty one), and the counts. */
static void write_tables_definition(const MsfParserTables *tables, const char *name,
                                    bool with_fast, FILE *code) {
    if (with_fast) {
        fprintf(code, "\nextern bool msf_parser_fast_%s(void *state);\n", name);
    }
    fprintf(code, "\nconst MsfParserTables msf_parser_tables_%s = ", name);

    CRecord record = c_record_open_multiline(code);

    c_field_string(&record, "name", name);
    c_field_counted_array(&record, "nodes", "nnodes", "nodes", tables->nnodes);
    c_field_counted_array(&record, "rules", "nrules", "rules", tables->nrules);
    C_FIELD(&record, tables, start);
    c_field_counted_array(&record, "exprs", "nexprs", "exprs", tables->nexprs);
    c_field_counted_array(&record, "kids", "nkids", "kids", tables->nkids);
    c_field_counted_array(&record, "tests", "ntests", "tests", tables->ntests);
    if (tables->test_descriptions != NULL) {
        fputs("test_descriptions", c_field_open(&record, "test_descriptions"));
    }
    fputs("text", c_field_open(&record, "text"));
    C_FIELD(&record, tables, ntext);
    c_field_counted_array(&record, "flags", "nflags", "flags", tables->nflags);
    c_field_counted_array(&record, "fields", "nfields", "fields", tables->nfields);
    c_field_counted_array(&record, "pairs", "npairs", "pairs", tables->npairs);
    if (tables->pair_table_key) {
        C_FIELD(&record, tables, pair_table_key);
    }
    if (tables->npair_codes) {
        c_field_counted_array(&record, "pair_codes", "npair_codes", "pair_codes", tables->npair_codes);
    }
    c_field_counted_array(&record, "diags", "ndiags", "diags", tables->ndiags);
    if (tables->nmessage_parts) {
        c_field_counted_array(&record, "message_parts", "nmessage_parts", "message_parts", tables->nmessage_parts);
    }
    c_field_counted_array(&record, "groups", "ngroups", "groups", tables->ngroups);
    C_FIELD(&record, tables, default_group);
    c_field_counted_array(&record, "operators", "noperators", "operators", tables->noperators);
    if (tables->operators_sorted) {
        C_FIELD(&record, tables, operators_sorted);
    }
    c_field_counted_array(&record, "firsts", "nfirsts", "firsts", tables->nfirsts);
    c_field_counted_array(&record, "first_bits", "nfirst_bits", "first_bits",
                          tables->nfirst_bits);
    C_FIELD(&record, tables, first_words);
    c_field_counted_array(&record, "first_tests", "nfirst_tests", "first_tests",
                          tables->nfirst_tests);
    if (tables->nchoices) {
        c_field_counted_array(&record, "choices", "nchoices", "choices", tables->nchoices);
    }
    if (tables->nchoice_entries) {
        c_field_counted_array(&record, "choice_entries", "nchoice_entries", "choice_entries", tables->nchoice_entries);
    }
    C_FIELD(&record, tables, keyword_key);
    C_FIELD(&record, tables, entry_key);
    if (with_fast) {
        fprintf(c_field_open(&record, "fast_run"), "msf_parser_fast_%s", name);
    }
    c_record_close(&record);
    fputs(";\n", code);
}


void syntax_emit_with_fast(const MsfParserTables *tables, const char *name, const char *prefix,
                           const char *source, FILE *code, FILE *header, bool with_fast) {
    write_header(tables, name, prefix, source, header);

    write_generated_comment(code, name, "_syntax.gen.c", source);
    fprintf(code, "#include <stddef.h>\n\n#include \"%s_syntax.gen.h\"\n\n", name);

    c_string_array(code, "nodes", tables->nodes, tables->nnodes, 8);
    write_rules(tables, code);
    write_exprs(tables, code);
    write_first_sets(tables, code);
    write_choices(tables, code);
    C_NUMBER_ARRAY(code, "uint32_t", "kids", tables->kids, tables->nkids, 20);
    write_tests(tables, code);
    if (tables->test_descriptions != NULL) {
        C_NUMBER_ARRAY(code, "uint32_t", "test_descriptions", tables->test_descriptions, tables->ntests, 20);
    }
    c_text_pool(code, "text", tables->text, tables->ntext);
    c_string_array(code, "flags", tables->flags, tables->nflags, 8);
    c_string_array(code, "fields", tables->fields, tables->nfields, 8);
    C_NUMBER_ARRAY(code, "int32_t", "pairs", tables->pairs, 2 * tables->npairs, 20);
    C_NUMBER_ARRAY(code, "int32_t", "pair_codes", tables->pair_codes, tables->npair_codes, 20);
    write_diags(tables, code);
    write_message_parts(tables, code);
    write_groups(tables, code);
    write_operators(tables, code);
    write_tables_definition(tables, name, with_fast, code);
}


void syntax_emit(const MsfParserTables *tables, const char *name, const char *prefix,
                 const char *source, FILE *code, FILE *header) {
    syntax_emit_with_fast(tables, name, prefix, source, code, header, false);
}
