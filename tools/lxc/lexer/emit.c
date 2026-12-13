/*
 * emit.c
 *
 * The tables as C (lxc_emit, lexer.h): NAME.gen.h, the ids and the extern; NAME.gen.c, the data.
 *
 * Uses common/emit.h for records, designated initializers, arrays and strings. `make check-emit`
 * (tests/emit) checks that the compiled tables equal the ones in memory, field by field (all but
 * `name`, the generator's label).
 *
 * An empty array is not written, and its field is NULL, as in memory. Three arrays are never
 * empty: modes[] and dfas[] (`mode code` is required), and margin_rows[] when there are margins.
 *
 *   THE HEADER    NAME.gen.h: the ids of the token kinds, keywords and diagnostics; the extern
 *   VOCABULARY    kinds, trivia, `leading_newline`, keywords, lookup tables and their entries,
 *                 diagnostics, parameters, marks
 *   AUTOMATA      each DFA's arrays, then dfas[]
 *   PATTERNS      the matcher's patterns, their kids, bytes and ranges
 *   EXPRESSIONS   expressions, token matches, predicates, decisions, guards
 *   RULES         actions, rules, margins, the modes
 *   THE TABLES    the MsfLexerTables itself, and lxc_emit
 */

#include <string.h>

#include "common/emit.h"
#include "lexer.h"


/* ============================================================
 * POSITIONS
 * ============================================================ */

/* A position field, `.NAME = {…}` with its own zero fields left out; nothing when all of
   them are zero. */
static void position_field(CRecord *record, const char *name, MsfLexerPos position) {
    bool is_zero = !position.base && !position.off && !position.ref && !position.dfa;

    if (is_zero) {
        return;
    }

    CRecord inner = c_record_sparse(c_field_open(record, name));

    C_FIELD(&inner, &position, base);
    C_FIELD(&inner, &position, off);
    C_FIELD(&inner, &position, ref);
    C_FIELD(&inner, &position, dfa);
    c_record_close(&inner);
}


/* ============================================================
 * THE HEADER
 * ============================================================ */

/* NAME.gen.h: an enum of ids for the token kinds (PREFIXK_), one for the keywords
   (PREFIXKW_) and one for the diagnostics (PREFIXD_), each ending in its count (LXC_COUNT_NAME,
   a name no declared one may take: generated_name_problem); then the tables' extern. */
static void write_header(const MsfLexerTables *tables, const char *name, const char *prefix,
                         const char *source, FILE *header) {
    write_generated_comment(header, name, ".gen.h", source);
    fprintf(header, "#ifndef MSF_LEXER_GEN_%s_H\n#define MSF_LEXER_GEN_%s_H\n\n"
                    "#include \"msf/lexer_tables.h\"\n\n",
            prefix, prefix);

    fprintf(header, "/* token kinds */\nenum {\n");

    for (uint32_t index = 0; index < tables->nkinds; index++) {
        fprintf(header, "  %sK_%s,\n", prefix, tables->kinds[index].name);
    }

    fprintf(header, "  %sK_" LXC_COUNT_NAME "\n};\n\n/* keywords */\nenum {\n", prefix);

    for (uint32_t index = 0; index < tables->nkeywords; index++) {
        fprintf(header, "  %sKW_%s,\n", prefix, tables->keywords[index]);
    }

    fprintf(header, "  %sKW_" LXC_COUNT_NAME "\n};\n\n/* diagnostics */\nenum {\n", prefix);

    for (uint32_t index = 0; index < tables->ndiags; index++) {
        fprintf(header, "  %sD_%s,\n", prefix, tables->diags[index].name);
    }

    fprintf(header, "  %sD_" LXC_COUNT_NAME "\n};\n\n"
                    "extern MSF_API const MsfLexerTables msf_lexer_tables_%s;\n\n#endif\n",
            prefix, name);
}


/* ============================================================
 * VOCABULARY
 * ============================================================ */

/* A kind's forms and flags as lists of their own, kindN_forms and kindN_flags; nothing for an
   empty one. */
static void write_kind_lists(FILE *code, const MsfLexerKind *kind, uint32_t index) {
    char array_name[64];

    snprintf(array_name, sizeof array_name, "kind%u_forms", index);
    c_string_array(code, array_name, kind->forms, kind->nforms, 8);

    snprintf(array_name, sizeof array_name, "kind%u_flags", index);
    c_string_array(code, array_name, kind->flags, kind->nflags, 8);
}


/* kinds[]: each kind's name, its lists (write_kind_lists) and its value's name; nothing when
   there is no kind. */
static void write_kinds(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerKind", "kinds", tables->nkinds)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nkinds; index++) {
        const MsfLexerKind *kind = &tables->kinds[index];
        char forms_name[64];
        char flags_name[64];

        snprintf(forms_name, sizeof forms_name, "kind%u_forms", index);
        snprintf(flags_name, sizeof flags_name, "kind%u_flags", index);

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, kind, name);

        if (kind->nforms) {
            c_field_counted_array(&record, "forms", "nforms", forms_name, kind->nforms);
        }

        if (kind->nflags) {
            c_field_counted_array(&record, "flags", "nflags", flags_name, kind->nflags);
        }

        C_FIELD(&record, kind, value_name);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* leading_dfas[]: a newline test per token kind. */
static void write_leading(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "int32_t", "leading_dfas", tables->nkinds)) {
        return;
    }

    for (uint32_t kind = 0; kind < tables->nkinds; kind++) {
        fprintf(code, "  %d,\n", tables->leading_dfas[kind]);
    }

    c_array_close(code);
}



/* tables[]: each lookup table's name and its run of entries[]. */
static void write_lookup_tables(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerTable", "tables", tables->ntables)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntables; index++) {
        const MsfLexerTable *table = &tables->tables[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, table, name);
        C_FIELD(&record, table, entries);
        C_FIELD(&record, table, n);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* entries[]: the lookup tables' entries, each a key, a spelling and its length. */
static void write_entries(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerEntry", "entries", tables->nentries)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nentries; index++) {
        const MsfLexerEntry *entry = &tables->entries[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, entry, key);
        C_FIELD(&record, entry, spelling);
        C_FIELD(&record, entry, len);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* diags[]: each diagnostic's name, its message, and whether it is a warning. */
static void write_diagnostics(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerDiagDef", "diags", tables->ndiags)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ndiags; index++) {
        const MsfLexerDiagDef *diagnostic = &tables->diags[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, diagnostic, name);
        C_FIELD(&record, diagnostic, msg);
        C_FIELD(&record, diagnostic, warning);
        C_FIELD(&record, diagnostic, arg_at);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* The vocabulary's arrays, in this order: the kinds' lists, kinds[], trivia[] (by kind),
   leading[], keywords[], tables[], entries[], diags[], params[], marks[]. */
static void write_vocabulary(const MsfLexerTables *tables, FILE *code) {
    for (uint32_t index = 0; index < tables->nkinds; index++) {
        write_kind_lists(code, &tables->kinds[index], index);
    }

    write_kinds(tables, code);
    C_NUMBER_ARRAY(code, "uint8_t", "trivia", tables->trivia, tables->nkinds, 24);
    write_leading(tables, code);
    c_string_array(code, "keywords", tables->keywords, tables->nkeywords, 8);
    write_lookup_tables(tables, code);
    write_entries(tables, code);
    write_diagnostics(tables, code);
    c_string_array(code, "params", tables->params, tables->nparams, 8);
    c_string_array(code, "marks", tables->marks, tables->nmarks, 8);
}


/* ============================================================
 * AUTOMATA
 * ============================================================ */

/* DFA N's arrays: dfaN_cls (byte → class), dfaN_next (the rows), dfaN_rows (each state's
   row), dfaN_acc_off and dfaN_acc (each state's accepted rules; no dfaN_acc when no state
   accepts one). */
static void write_dfa_arrays(FILE *code, const MsfLexerDfa *dfa, uint32_t index) {
    char array_name[64];

    snprintf(array_name, sizeof array_name, "dfa%u_cls", index);
    C_NUMBER_ARRAY(code, "uint8_t", array_name, dfa->cls, 256, 24);

    snprintf(array_name, sizeof array_name, "dfa%u_next", index);
    C_NUMBER_ARRAY(code, "uint16_t", array_name, dfa->next, (size_t)dfa->nrows * dfa->ncls, 24);

    snprintf(array_name, sizeof array_name, "dfa%u_rows", index);
    C_NUMBER_ARRAY(code, "uint32_t", array_name, dfa->rows, dfa->nstates, 24);

    snprintf(array_name, sizeof array_name, "dfa%u_acc_off", index);
    C_NUMBER_ARRAY(code, "uint32_t", array_name, dfa->acc_off, dfa->nstates + 1, 24);

    snprintf(array_name, sizeof array_name, "dfa%u_acc", index);
    C_NUMBER_ARRAY(code, "uint16_t", array_name, dfa->acc, dfa->acc_off[dfa->nstates], 24);
}


/* dfas[]: each DFA's arrays (write_dfa_arrays) and sizes. */
static void write_dfas(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerDfa", "dfas", tables->ndfas)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ndfas; index++) {
        const MsfLexerDfa *dfa = &tables->dfas[index];
        char cls_name[32];
        char next_name[32];
        char rows_name[32];
        char acc_off_name[32];
        char acc_name[32];

        snprintf(cls_name, sizeof cls_name, "dfa%u_cls", index);
        snprintf(next_name, sizeof next_name, "dfa%u_next", index);
        snprintf(rows_name, sizeof rows_name, "dfa%u_rows", index);
        snprintf(acc_off_name, sizeof acc_off_name, "dfa%u_acc_off", index);
        snprintf(acc_name, sizeof acc_name, "dfa%u_acc", index);

        fputs("  ", code);

        CRecord record = c_record_open(code);

        c_field_array(&record, "cls", cls_name, 256);
        c_field_array(&record, "next", next_name, (size_t)dfa->nrows * dfa->ncls);
        c_field_array(&record, "rows", rows_name, dfa->nstates);
        C_FIELD(&record, dfa, nrows);
        c_field_array(&record, "acc_off", acc_off_name, dfa->nstates + 1);
        c_field_array(&record, "acc", acc_name, dfa->acc_off[dfa->nstates]);
        C_FIELD(&record, dfa, nstates);
        C_FIELD(&record, dfa, ncls);
        C_FIELD(&record, dfa, start);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* Every DFA's arrays, then dfas[]. */
static void write_automata(const MsfLexerTables *tables, FILE *code) {
    for (uint32_t index = 0; index < tables->ndfas; index++) {
        write_dfa_arrays(code, &tables->dfas[index], index);
    }

    write_dfas(tables, code);
}


/* ============================================================
 * PATTERNS
 * ============================================================ */

/* One pattern's initializer. */
static void write_pattern(FILE *code, const MsfLexerPat *pattern) {
    CRecord record = c_record_sparse(code);

    C_FIELD(&record, pattern, kind);
    C_FIELD(&record, pattern, count_kind);
    C_FIELD(&record, pattern, blo);
    C_FIELD(&record, pattern, bhi);
    C_FIELD(&record, pattern, unit_width);
    C_FIELD(&record, pattern, slot);
    C_FIELD(&record, pattern, min);
    C_FIELD(&record, pattern, max);
    C_FIELD(&record, pattern, kids);
    C_FIELD(&record, pattern, nkids);
    C_FIELD(&record, pattern, bytes);
    C_FIELD(&record, pattern, nbytes);
    C_FIELD(&record, pattern, ranges);
    C_FIELD(&record, pattern, nranges);
    c_record_close(&record);
}


/* pats[], one pattern to a line. */
static void write_pattern_list(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerPat", "pats", tables->npats)) {
        return;
    }

    for (uint32_t index = 0; index < tables->npats; index++) {
        fputs("  ", code);
        write_pattern(code, &tables->pats[index]);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* pats[], then the arrays its patterns point into: pat_kids[], pat_bytes[], pat_ranges[]. */
static void write_patterns(const MsfLexerTables *tables, FILE *code) {
    write_pattern_list(tables, code);
    C_NUMBER_ARRAY(code, "uint32_t", "pat_kids", tables->pat_kids, tables->npat_kids, 24);
    C_NUMBER_ARRAY(code, "uint8_t", "pat_bytes", tables->pat_bytes, tables->npat_bytes, 24);
    C_NUMBER_ARRAY(code, "uint32_t", "pat_ranges", tables->pat_ranges, tables->npat_ranges, 24);
}


/* ============================================================
 * EXPRESSIONS
 * ============================================================ */

/* One expression's initializer. */
static void write_expression(FILE *code, const MsfLexerExpr *expression) {
    CRecord record = c_record_sparse(code);

    C_FIELD(&record, expression, kind);
    C_FIELD(&record, expression, name_kind);
    C_FIELD(&record, expression, at_edge);
    C_FIELD(&record, expression, has_free);
    C_FIELD(&record, expression, has_anchored);
    C_FIELD(&record, expression, dynamic);
    C_FIELD(&record, expression, ref);
    C_FIELD(&record, expression, val);
    C_FIELD(&record, expression, a);
    C_FIELD(&record, expression, b);
    C_FIELD(&record, expression, free_dfa);
    C_FIELD(&record, expression, anchored_dfa);
    C_FIELD(&record, expression, pat);
    C_FIELD(&record, expression, prev);
    C_FIELD(&record, expression, nprev);
    c_record_close(&record);
}


/* exprs[], one expression to a line. */
static void write_expression_list(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerExpr", "exprs", tables->nexprs)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nexprs; index++) {
        fputs("  ", code);
        write_expression(code, &tables->exprs[index]);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* One token match's initializer. */
static void write_token_match(FILE *code, const MsfLexerTokMatch *match) {
    CRecord record = c_record_sparse(code);

    C_FIELD(&record, match, nothing);
    C_FIELD(&record, match, kind);
    C_FIELD(&record, match, form);
    C_FIELD(&record, match, flags);
    C_FIELD(&record, match, aux_table);
    C_FIELD(&record, match, aux);
    c_record_close(&record);
}


/* tokmatches[], one token match to a line. */
static void write_token_matches(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerTokMatch", "tokmatches", tables->ntokmatches)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntokmatches; index++) {
        fputs("  ", code);
        write_token_match(code, &tables->tokmatches[index]);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* decisions[]: each decision's run of rows in ints[]. */
static void write_decisions(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerDecision", "decisions", tables->ndecisions)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ndecisions; index++) {
        const MsfLexerDecision *decision = &tables->decisions[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, decision, rows);
        C_FIELD(&record, decision, nrows);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* guards[]: each guard's expression and whether it is negated, 6 to a line. */
static void write_guards(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open_inline(code, "MsfLexerGuardRef", "guards", tables->nguards)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nguards; index++) {
        const MsfLexerGuardRef *guard = &tables->guards[index];

        fputs(index % 6 ? " " : "\n  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, guard, expr);
        C_FIELD(&record, guard, negate);
        c_record_close(&record);
        fputc(',', code);
    }

    c_array_close_line(code);
}


/* exprs[], tokmatches[], preds[] (predicate → expression), decisions[], guards[]. */
static void write_expressions(const MsfLexerTables *tables, FILE *code) {
    write_expression_list(tables, code);
    write_token_matches(tables, code);
    C_NUMBER_ARRAY(code, "int32_t", "preds", tables->preds, tables->npreds, 24);
    write_decisions(tables, code);
    write_guards(tables, code);
}


/* ============================================================
 * RULES
 * ============================================================ */

/* One action's initializer: its number fields, then its three positions. */
static void write_action(FILE *code, const MsfLexerAct *action) {
    CRecord record = c_record_sparse(code);

    C_FIELD(&record, action, kind);
    C_FIELD(&record, action, merge);
    C_FIELD(&record, action, empty);
    C_FIELD(&record, action, region);
    C_FIELD(&record, action, has_open);
    C_FIELD(&record, action, has_as);
    C_FIELD(&record, action, unterminated);
    C_FIELD(&record, action, arg_kind);
    C_FIELD(&record, action, tok_kind);
    C_FIELD(&record, action, tok_form);
    C_FIELD(&record, action, tok_flags);
    C_FIELD(&record, action, unterminated_flag);
    C_FIELD(&record, action, aux_kind);
    C_FIELD(&record, action, aux_table);
    C_FIELD(&record, action, aux);
    C_FIELD(&record, action, value);
    C_FIELD(&record, action, cond);
    C_FIELD(&record, action, mode);
    C_FIELD(&record, action, diag);
    C_FIELD(&record, action, mark);
    C_FIELD(&record, action, form_table);
    C_FIELD(&record, action, margin);
    C_FIELD(&record, action, args);
    C_FIELD(&record, action, nargs);
    C_FIELD(&record, action, row_forms);

    position_field(&record, "open", action->open);
    position_field(&record, "at", action->at);
    position_field(&record, "arg_pos", action->arg_pos);
    c_record_close(&record);
}


/* acts[], one action to a line. */
static void write_actions(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerAct", "acts", tables->nacts)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nacts; index++) {
        fputs("  ", code);
        write_action(code, &tables->acts[index]);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* One rule's initializer. */
static void write_rule(FILE *code, const MsfLexerRule *rule) {
    CRecord record = c_record_sparse(code);

    C_FIELD(&record, rule, is_eof);
    C_FIELD(&record, rule, eager);
    C_FIELD(&record, rule, fallback);
    C_FIELD(&record, rule, rescan);
    C_FIELD(&record, rule, needs_match);
    C_FIELD(&record, rule, ncaps);
    C_FIELD(&record, rule, asks_hint);
    C_FIELD(&record, rule, capture_base);
    C_FIELD(&record, rule, pat);
    C_FIELD(&record, rule, cut_dfa);
    C_FIELD(&record, rule, guards);
    C_FIELD(&record, rule, nguards);
    C_FIELD(&record, rule, acts);
    C_FIELD(&record, rule, nacts);
    C_FIELD(&record, rule, line);
    C_FIELD(&record, rule, capture_begin);
    C_FIELD(&record, rule, capture_end);
    c_record_close(&record);
}


/* rules[], one rule to a line. */
static void write_rules(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerRule", "rules", tables->nrules)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nrules; index++) {
        fputs("  ", code);
        write_rule(code, &tables->rules[index]);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* margins[], then margin_rows[]; neither when there is no margin. */
static void write_margins(const MsfLexerTables *tables, FILE *code) {
    if (c_array_open(code, "MsfLexerMargin", "margins", tables->nmargins)) {
        for (uint32_t index = 0; index < tables->nmargins; index++) {
            const MsfLexerMargin *margin = &tables->margins[index];

            fputs("  ", code);

            CRecord record = c_record_open(code);

            C_FIELD(&record, margin, dfa);
            C_FIELD(&record, margin, rev_dfa);
            C_FIELD(&record, margin, after_dfa);
            C_FIELD(&record, margin, closer);
            C_FIELD(&record, margin, rows);
            C_FIELD(&record, margin, nrows);
            c_record_close(&record);
            fputs(",\n", code);
        }

        c_array_close(code);
    }

    if (c_array_open(code, "MsfLexerMarginRow", "margin_rows", tables->nmargin_rows)) {
        for (uint32_t index = 0; index < tables->nmargin_rows; index++) {
            const MsfLexerMarginRow *row = &tables->margin_rows[index];

            fputs("  ", code);

            CRecord record = c_record_open(code);

            C_FIELD(&record, row, dfa);
            C_FIELD(&record, row, diag);
            C_FIELD(&record, row, diag_lines);
            c_record_close(&record);
            fputs(",\n", code);
        }

        c_array_close(code);
    }
}


/* modes[]: each mode's name, numbers, stop sets and parameters. */
static void write_modes(const MsfLexerTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfLexerMode", "modes", tables->nmodes)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nmodes; index++) {
        const MsfLexerMode *mode = &tables->modes[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, mode, name);
        C_FIELD(&record, mode, fragment);
        C_FIELD(&record, mode, holds);
        C_FIELD(&record, mode, longest_only);
        C_FIELD(&record, mode, dfa);
        C_FIELD(&record, mode, eager_states);
        C_FIELD(&record, mode, accepting_states);
        C_FIELD(&record, mode, live_states);
        C_FIELD(&record, mode, rules);
        C_FIELD(&record, mode, nrules);
        C_FIELD(&record, mode, eofs);
        C_FIELD(&record, mode, neof);
        C_FIELD(&record, mode, plain);
        fprintf(c_field_open(&record, "stop_ascii"),
                "{{0x%016llxull, 0x%016llxull}, {0x%016llxull, 0x%016llxull}}",
                (unsigned long long)mode->stop_ascii[0][0],
                (unsigned long long)mode->stop_ascii[0][1],
                (unsigned long long)mode->stop_ascii[1][0],
                (unsigned long long)mode->stop_ascii[1][1]);
        C_INLINE_NUMBERS(c_field_open(&record, "stop_high"), mode->stop_high, 2);
        C_FIELD(&record, mode, params);
        C_FIELD(&record, mode, nparams);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* acts[], rules[], the margins, mode_rules[], ints[], modes[]. */
static void write_rules_and_modes(const MsfLexerTables *tables, FILE *code) {
    write_actions(tables, code);
    write_rules(tables, code);
    write_margins(tables, code);
    C_NUMBER_ARRAY(code, "uint32_t", "mode_rules", tables->mode_rules, tables->nmode_rules, 24);
    C_NUMBER_ARRAY(code, "int32_t", "ints", tables->ints, tables->nints, 24);
    write_modes(tables, code);
}


/* ============================================================
 * THE TABLES
 * ============================================================ */

/* `const MsfLexerTables msf_lexer_tables_NAME = {…};`: the arrays written above by name (NULL
   for an empty one), and the counts. */
static void write_tables_definition(const MsfLexerTables *tables, const char *name, FILE *code) {
    fprintf(code, "\nconst MsfLexerTables msf_lexer_tables_%s = ", name);

    CRecord record = c_record_open_multiline(code);

    c_field_string(&record, "name", name);
    c_field_counted_array(&record, "kinds", "nkinds", "kinds", tables->nkinds);
    c_field_array(&record, "trivia", "trivia", tables->nkinds);
    c_field_array(&record, "leading_dfas", "leading_dfas", tables->nkinds);
    c_field_counted_array(&record, "keywords", "nkeywords", "keywords", tables->nkeywords);
    c_field_counted_array(&record, "tables", "ntables", "tables", tables->ntables);
    c_field_counted_array(&record, "entries", "nentries", "entries", tables->nentries);
    c_field_counted_array(&record, "diags", "ndiags", "diags", tables->ndiags);
    c_field_counted_array(&record, "dfas", "ndfas", "dfas", tables->ndfas);
    c_field_counted_array(&record, "pats", "npats", "pats", tables->npats);
    c_field_counted_array(&record, "pat_kids", "npat_kids", "pat_kids", tables->npat_kids);
    c_field_counted_array(&record, "pat_bytes", "npat_bytes", "pat_bytes", tables->npat_bytes);
    c_field_counted_array(&record, "pat_ranges", "npat_ranges", "pat_ranges", tables->npat_ranges);
    c_field_counted_array(&record, "exprs", "nexprs", "exprs", tables->nexprs);
    c_field_counted_array(&record, "tokmatches", "ntokmatches", "tokmatches", tables->ntokmatches);
    c_field_counted_array(&record, "preds", "npreds", "preds", tables->npreds);
    c_field_counted_array(&record, "decisions", "ndecisions", "decisions", tables->ndecisions);
    c_field_counted_array(&record, "guards", "nguards", "guards", tables->nguards);
    c_field_counted_array(&record, "acts", "nacts", "acts", tables->nacts);
    c_field_counted_array(&record, "rules", "nrules", "rules", tables->nrules);
    c_field_counted_array(&record, "mode_rules", "nmode_rules", "mode_rules", tables->nmode_rules);
    c_field_counted_array(&record, "modes", "nmodes", "modes", tables->nmodes);
    C_FIELD(&record, tables, start_mode);
    c_field_counted_array(&record, "ints", "nints", "ints", tables->nints);
    C_FIELD(&record, tables, lines_dfa);
    fprintf(c_field_open(&record, "lines_first"), "{0x%016llxull, 0x%016llxull}",
            (unsigned long long)tables->lines_first[0],
            (unsigned long long)tables->lines_first[1]);
    C_FIELD(&record, tables, lines_first_high);
    c_field_counted_array(&record, "params", "nparams", "params", tables->nparams);
    c_field_counted_array(&record, "marks", "nmarks", "marks", tables->nmarks);
    c_field_counted_array(&record, "margins", "nmargins", "margins", tables->nmargins);
    c_field_counted_array(&record, "margin_rows", "nmargin_rows", "margin_rows",
                          tables->nmargin_rows);
    c_record_close(&record);
    fputs(";\n", code);
}


void lxc_emit(const MsfLexerTables *tables, const char *name, const char *prefix,
              const char *source, FILE *code, FILE *header) {
    write_header(tables, name, prefix, source, header);

    write_generated_comment(code, name, ".gen.c", source);
    fprintf(code, "#include <stddef.h>\n\n#include \"%s.gen.h\"\n\n", name);

    write_vocabulary(tables, code);
    write_automata(tables, code);
    write_patterns(tables, code);
    write_expressions(tables, code);
    write_rules_and_modes(tables, code);
    write_tables_definition(tables, name, code);
}
