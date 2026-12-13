/*
 * sema/emit_arrays.c
 *
 * The tables as C (scope_emit, sema.h): NAME_scope.gen.h, the extern; NAME_scope.gen.c, the data,
 * written from the MsfSemaTables scope_load made. Uses common/emit.h: empty arrays are omitted
 * (their pointer fields are NULL), every struct uses designated initializers, and the text pool
 * switches to a byte array at 4095 bytes or more.
 *
 * This file: the header, each array of rows; emit.c: the definition of MsfSemaTables.
 * `make check-emit` (tests/emit) checks that the compiled tables equal the ones in memory, field
 * by field.
 *
 *   THE HEADER                NAME_scope.gen.h
 *   NAMES                     scopes, declares, members, aliases
 *   CALLS AND EXPECTED TYPES  signatures, calls, whens, trailings, tuples, expects, converts
 *   TYPE KINDS AND NAMES      kinds, inherits, twins, unfounds
 *   FACTS AND CHECKS          facts, contexts, resets, checks, clauses
 *   CONFORMANCES              synthesizes, suppressions, conforms
 *   TYPES OF NODES            typeds, type_ofs, literals, steps
 *   USES AND RELATIONS        sames, redeclares, writes, needs, unuseds, relations, fixities
 *   DIAGNOSTICS AND PATTERNS  diags, patterns, skips, implicits
 *   TEXT                      selectors, spellings, text
 */

#include "common/emit.h"
#include "internal.h"


/* ============================================================
 * THE HEADER
 * ============================================================ */

/* NAME_scope.gen.h: the tables' extern, msf_sema_tables_NAME. */
void write_scope_header(const char *name, const char *source, FILE *header) {
    write_generated_comment(header, name, "_scope.gen.h", source);
    fprintf(header, "#ifndef MSF_SEMA_GEN_%s_H\n#define MSF_SEMA_GEN_%s_H\n\n"
                    "#include \"msf/sema_tables.h\"\n\n",
            name, name);
    fprintf(header, "extern MSF_API const MsfSemaTables msf_sema_tables_%s;\n\n#endif\n", name);
}


/* ============================================================
 * NAMES
 * ============================================================ */

static void write_scopes(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaScope", "scopes", tables->nscopes)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nscopes; index++) {
        const MsfSemaScope *scope = &tables->scopes[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, scope, node);
        C_FIELD(&record, scope, ordered);
        C_FIELD(&record, scope, over);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_declares(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfDeclare", "declares", tables->ndeclares)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ndeclares; index++) {
        const MsfDeclare *declare = &tables->declares[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, declare, node);
        C_FIELD(&record, declare, fields);
        C_FIELD(&record, declare, pattern);
        C_FIELD(&record, declare, after);
        C_FIELD(&record, declare, after_past);
        C_FIELD(&record, declare, except_node);
        C_FIELD(&record, declare, except_field);
        C_FIELD(&record, declare, everywhere);
        C_FIELD(&record, declare, overloads);
        C_FIELD(&record, declare, hides);
        C_FIELD(&record, declare, refers);
        C_FIELD(&record, declare, refers_without);
        C_FIELD(&record, declare, through);
        C_FIELD(&record, declare, unless);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_members(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaMembers", "members", tables->nmembers)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nmembers; index++) {
        const MsfSemaMembers *type_members = &tables->members[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, type_members, node);
        C_FIELD(&record, type_members, name);
        C_FIELD(&record, type_members, members);
        C_FIELD(&record, type_members, inherits);
        C_FIELD(&record, type_members, extends);
        C_FIELD(&record, type_members, around);
        C_FIELD(&record, type_members, requires);
        C_FIELD(&record, type_members, requires_kind);
        C_FIELD(&record, type_members, requires_text);
        C_FIELD(&record, type_members, requires_ntext);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_aliases(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaAlias", "aliases", tables->naliases)) {
        return;
    }

    for (uint32_t index = 0; index < tables->naliases; index++) {
        const MsfSemaAlias *alias = &tables->aliases[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, alias, node);
        C_FIELD(&record, alias, name);
        C_FIELD(&record, alias, type);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* scopes[], declares[], members[], aliases[]. */
void write_name_arrays(const MsfSemaTables *tables, FILE *code) {
    write_scopes(tables, code);
    write_declares(tables, code);
    write_members(tables, code);
    write_aliases(tables, code);
}


/* ============================================================
 * CALLS AND EXPECTED TYPES
 * ============================================================ */

static void write_signatures(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaSignature", "signatures", tables->nsignatures)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nsignatures; index++) {
        const MsfSemaSignature *signature = &tables->signatures[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, signature, node);
        C_FIELD(&record, signature, param);
        C_FIELD(&record, signature, params);
        C_FIELD(&record, signature, label);
        C_FIELD(&record, signature, twice);
        C_FIELD(&record, signature, any);
        C_FIELD(&record, signature, opaque);
        C_INLINE_NUMBERS(c_field_open(&record, "facts"), signature->facts, MSF_SEMA_NSIG_FACTS);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_calls(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaCall", "calls", tables->ncalls)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ncalls; index++) {
        const MsfSemaCall *call = &tables->calls[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, call, node);
        C_FIELD(&record, call, arg);
        C_FIELD(&record, call, label);
        C_FIELD(&record, call, unlabeled);
        C_FIELD(&record, call, within);
        C_FIELD(&record, call, hidden);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_whens(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaWhen", "whens", tables->nwhens)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nwhens; index++) {
        const MsfSemaWhen *when = &tables->whens[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, when, topic);
        C_FIELD(&record, when, words);
        C_FIELD(&record, when, result);
        C_FIELD(&record, when, at);
        C_FIELD(&record, when, warning);
        C_FIELD(&record, when, cheapest);
        C_FIELD(&record, when, where);
        C_FIELD(&record, when, nwhere);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_trailings(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaTrailing", "trailings", tables->ntrailings)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntrailings; index++) {
        const MsfSemaTrailing *trailing = &tables->trailings[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, trailing, node);
        C_FIELD(&record, trailing, labeled);
        C_FIELD(&record, trailing, label);
        C_FIELD(&record, trailing, forward);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_tuples(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaTupleOf", "tuples", tables->ntuples)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntuples; index++) {
        const MsfSemaTupleOf *tuple = &tables->tuples[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, tuple, node);
        C_FIELD(&record, tuple, element);
        C_FIELD(&record, tuple, label);
        C_FIELD(&record, tuple, value);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_expects(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaExpects", "expects", tables->nexpects)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nexpects; index++) {
        const MsfSemaExpects *expectation = &tables->expects[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, expectation, node);
        C_FIELD(&record, expectation, kids);
        C_FIELD(&record, expectation, operands);
        C_FIELD(&record, expectation, expr);
        C_FIELD(&record, expectation, outer);
        C_FIELD(&record, expectation, elementwise);
        C_FIELD(&record, expectation, where);
        C_FIELD(&record, expectation, from);
        C_FIELD(&record, expectation, with);
        C_FIELD(&record, expectation, without);
        C_FIELD(&record, expectation, around);
        C_FIELD(&record, expectation, alone);
        C_FIELD(&record, expectation, in);
        C_FIELD(&record, expectation, in_words);
        C_FIELD(&record, expectation, match);
        C_FIELD(&record, expectation, nmatch);
        C_FIELD(&record, expectation, cast);
        C_FIELD(&record, expectation, test);
        C_FIELD(&record, expectation, fallback);
        C_FIELD(&record, expectation, nfallback);
        C_FIELD(&record, expectation, differs);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_convert(FILE *code, const MsfSemaConverts *convert) {
    fputs("  ", code);

    CRecord record = c_record_open(code);

    C_FIELD(&record, convert, node);
    C_FIELD(&record, convert, field);
    C_FIELD(&record, convert, diag);
    C_FIELD(&record, convert, unwrap);
    C_FIELD(&record, convert, kids);
    C_FIELD(&record, convert, last);
    C_FIELD(&record, convert, alone);
    C_FIELD(&record, convert, operands);
    C_FIELD(&record, convert, forced);
    C_FIELD(&record, convert, ambiguous);
    C_FIELD(&record, convert, mixed);
    C_FIELD(&record, convert, with);
    C_FIELD(&record, convert, in);
    C_FIELD(&record, convert, values);
    C_FIELD(&record, convert, except);
    C_FIELD(&record, convert, voids);
    C_FIELD(&record, convert, as);
    C_FIELD(&record, convert, nas);
    C_FIELD(&record, convert, but);
    C_FIELD(&record, convert, nbut);
    C_FIELD(&record, convert, but_diag);
    C_FIELD(&record, convert, throwing);
    C_FIELD(&record, convert, pointer);
    C_FIELD(&record, convert, pointers);
    C_FIELD(&record, convert, elements);
    C_FIELD(&record, convert, readonly);
    C_FIELD(&record, convert, text);
    C_FIELD(&record, convert, dynamic);
    C_FIELD(&record, convert, coerce);
    C_FIELD(&record, convert, ncoerce);
    C_FIELD(&record, convert, coerce_diag);
    C_FIELD(&record, convert, unfit);
    C_FIELD(&record, convert, where);
    C_FIELD(&record, convert, nwhere);
    C_FIELD(&record, convert, first);
    C_FIELD(&record, convert, keys);
    C_FIELD(&record, convert, nkeys);
    C_FIELD(&record, convert, uninferred);
    C_FIELD(&record, convert, unmet);
    C_FIELD(&record, convert, joined);
    C_FIELD(&record, convert, anchored);
    C_FIELD(&record, convert, contested);
    C_FIELD(&record, convert, arguments);
    C_FIELD(&record, convert, unless);
    C_FIELD(&record, convert, parameters);
    C_FIELD(&record, convert, of_node);
    C_FIELD(&record, convert, of_diag);
    C_FIELD(&record, convert, pairs);
    c_record_close(&record);
    fputs(",\n", code);
}


static void write_converts(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaConverts", "converts", tables->nconverts)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nconverts; index++) {
        write_convert(code, &tables->converts[index]);
    }

    c_array_close(code);
}


/* signatures[], calls[], whens[], trailings[], tuples[], expects[], converts[]. */
void write_call_arrays(const MsfSemaTables *tables, FILE *code) {
    write_signatures(tables, code);
    write_calls(tables, code);
    write_whens(tables, code);
    write_trailings(tables, code);
    write_tuples(tables, code);
    write_expects(tables, code);
    write_converts(tables, code);
}


/* ============================================================
 * TYPE KINDS AND NAMES
 * ============================================================ */

static void write_kinds(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaKind", "kinds", tables->nkinds)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nkinds; index++) {
        const MsfSemaKind *kind = &tables->kinds[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, kind, node);
        C_FIELD(&record, kind, words);
        C_FIELD(&record, kind, final);
        C_FIELD(&record, kind, sealed);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_inherits(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaInherits", "inherits", tables->ninherits)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ninherits; index++) {
        const MsfSemaInherits *inherits_rule = &tables->inherits[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, inherits_rule, extension);
        C_FIELD(&record, inherits_rule, final);
        C_FIELD(&record, inherits_rule, name);
        C_FIELD(&record, inherits_rule, nname);
        C_FIELD(&record, inherits_rule, diag);
        C_FIELD(&record, inherits_rule, who);
        C_FIELD(&record, inherits_rule, what);
        C_FIELD(&record, inherits_rule, past);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_twins(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaTwins", "twins", tables->ntwins)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntwins; index++) {
        const MsfSemaTwins *twins_rule = &tables->twins[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, twins_rule, node);
        C_FIELD(&record, twins_rule, when);
        C_FIELD(&record, twins_rule, prefixes);
        C_FIELD(&record, twins_rule, value);
        C_FIELD(&record, twins_rule, member);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_unfounds(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaUnfound", "unfounds", tables->nunfounds)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nunfounds; index++) {
        const MsfSemaUnfound *unfound = &tables->unfounds[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, unfound, node);
        C_FIELD(&record, unfound, diag);
        C_FIELD(&record, unfound, unless);
        C_FIELD(&record, unfound, except);
        C_FIELD(&record, unfound, modules);
        C_FIELD(&record, unfound, own);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* kinds[], inherits[], twins[], unfounds[]. */
void write_type_kind_arrays(const MsfSemaTables *tables, FILE *code) {
    write_kinds(tables, code);
    write_inherits(tables, code);
    write_twins(tables, code);
    write_unfounds(tables, code);
}


/* ============================================================
 * FACTS AND CHECKS
 * ============================================================ */

static void write_fact(FILE *code, const MsfSemaFact *fact) {
    fputs("  ", code);

    CRecord record = c_record_open(code);

    C_FIELD(&record, fact, spellings);
    C_FIELD(&record, fact, fields);
    C_FIELD(&record, fact, kinds);
    C_FIELD(&record, fact, before);
    C_FIELD(&record, fact, words);
    C_FIELD(&record, fact, attributed_kind);
    C_FIELD(&record, fact, attributed_facts);
    C_FIELD(&record, fact, in);
    C_FIELD(&record, fact, in_ends);
    C_FIELD(&record, fact, in_tail);
    C_FIELD(&record, fact, in_own);
    C_FIELD(&record, fact, in_typed);
    C_FIELD(&record, fact, in_optional);
    C_FIELD(&record, fact, ends);
    C_FIELD(&record, fact, has);
    C_FIELD(&record, fact, has_all);
    C_FIELD(&record, fact, has_none);
    C_FIELD(&record, fact, has_in);
    C_FIELD(&record, fact, last);
    C_FIELD(&record, fact, last_all);
    C_FIELD(&record, fact, last_in);
    C_FIELD(&record, fact, operator_name);
    C_FIELD(&record, fact, concurrent);
    C_FIELD(&record, fact, names_target);
    C_FIELD(&record, fact, newer);
    C_FIELD(&record, fact, reached);
    C_FIELD(&record, fact, against);
    C_INLINE_NUMBERS(c_field_open(&record, "against_version"), fact->against_version, 3);
    C_FIELD(&record, fact, conforms);
    C_FIELD(&record, fact, lacks);
    C_FIELD(&record, fact, lacks_unless);
    C_FIELD(&record, fact, placed);
    C_FIELD(&record, fact, without);
    C_FIELD(&record, fact, conforms_unless);
    C_FIELD(&record, fact, conforms_structural);
    C_FIELD(&record, fact, concurrent_given);
    C_FIELD(&record, fact, concurrent_unless);
    C_FIELD(&record, fact, of);
    C_FIELD(&record, fact, around);
    C_FIELD(&record, fact, inherits);
    C_FIELD(&record, fact, inherits_known);
    C_FIELD(&record, fact, inherits_own);
    C_FIELD(&record, fact, inherits_super);
    C_FIELD(&record, fact, inherits_native);
    C_FIELD(&record, fact, inherits_kinds);
    C_FIELD(&record, fact, but);
    C_FIELD(&record, fact, alone);
    C_FIELD(&record, fact, alone_but);
    C_FIELD(&record, fact, name);
    C_FIELD(&record, fact, nname);
    c_record_close(&record);
    fputs(",\n", code);
}


static void write_facts(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaFact", "facts", tables->nfacts)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nfacts; index++) {
        write_fact(code, &tables->facts[index]);
    }

    c_array_close(code);
}


static void write_contexts(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaContext", "contexts", tables->ncontexts)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ncontexts; index++) {
        const MsfSemaContext *context = &tables->contexts[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, context, flag);
        C_FIELD(&record, context, kinds);
        C_FIELD(&record, context, field);
        C_FIELD(&record, context, after);
        C_FIELD(&record, context, except);
        C_FIELD(&record, context, when);
        C_FIELD(&record, context, spellings);
        C_FIELD(&record, context, when_kinds);
        C_FIELD(&record, context, of);
        C_FIELD(&record, context, of_generic);
        C_FIELD(&record, context, when_facts);
        C_FIELD(&record, context, kept);
        C_FIELD(&record, context, kept_unknown);
        C_FIELD(&record, context, preceded);
        C_FIELD(&record, context, version_fact);
        C_FIELD(&record, context, version_field);
        C_FIELD(&record, context, version_via);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_checks(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaCheck", "checks", tables->nchecks)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nchecks; index++) {
        const MsfSemaCheck *check = &tables->checks[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, check, subject);
        C_FIELD(&record, check, relation);
        C_FIELD(&record, check, facts);
        C_FIELD(&record, check, but);
        C_FIELD(&record, check, owner_of);
        C_FIELD(&record, check, named);
        C_FIELD(&record, check, kinds);
        C_FIELD(&record, check, level_each);
        C_FIELD(&record, check, level_kind);
        C_INLINE_NUMBERS(c_field_open(&record, "level_fields"), check->level_fields, 4);
        C_FIELD(&record, check, nlevel_fields);
        C_FIELD(&record, check, clauses);
        C_FIELD(&record, check, nclauses);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_clause(FILE *code, const MsfSemaClause *clause) {
    fputs("  ", code);

    CRecord record = c_record_open(code);

    C_FIELD(&record, clause, but);
    C_FIELD(&record, clause, flags);
    C_FIELD(&record, clause, facts);
    C_FIELD(&record, clause, inside);
    C_FIELD(&record, clause, outside);
    C_FIELD(&record, clause, first);
    C_FIELD(&record, clause, diag);
    C_FIELD(&record, clause, at);
    C_FIELD(&record, clause, other);
    C_FIELD(&record, clause, other_kind);
    C_FIELD(&record, clause, other_text);
    C_FIELD(&record, clause, elsewhere);
    C_FIELD(&record, clause, member);
    C_FIELD(&record, clause, top);
    C_FIELD(&record, clause, other_base);
    C_FIELD(&record, clause, at_end);
    C_FIELD(&record, clause, labels);
    C_FIELD(&record, clause, at_word);
    C_FIELD(&record, clause, use);
    C_FIELD(&record, clause, final);
    C_FIELD(&record, clause, unit);
    C_FIELD(&record, clause, nonunit);
    C_FIELD(&record, clause, unconsumed);
    C_FIELD(&record, clause, field);
    C_FIELD(&record, clause, written);
    C_FIELD(&record, clause, inferred);
    C_FIELD(&record, clause, together);
    C_FIELD(&record, clause, alone);
    C_FIELD(&record, clause, name_needed);
    C_FIELD(&record, clause, name_used);
    C_FIELD(&record, clause, third_level);
    C_FIELD(&record, clause, script);
    C_FIELD(&record, clause, strict);
    C_FIELD(&record, clause, enforced);
    C_FIELD(&record, clause, changed);
    C_FIELD(&record, clause, unchanged);
    C_FIELD(&record, clause, at_target);
    C_FIELD(&record, clause, third_path);
    C_FIELD(&record, clause, enclosing);
    C_FIELD(&record, clause, through);
    C_FIELD(&record, clause, subscripted);
    C_FIELD(&record, clause, implicit);
    C_FIELD(&record, clause, third_said);
    C_FIELD(&record, clause, on);
    C_FIELD(&record, clause, whole);
    C_FIELD(&record, clause, reaching);
    C_FIELD(&record, clause, closed);
    C_FIELD(&record, clause, relates);
    C_FIELD(&record, clause, types);
    C_FIELD(&record, clause, where);
    C_FIELD(&record, clause, nwhere);
    c_record_close(&record);
    fputs(",\n", code);
}


static void write_clauses(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaClause", "clauses", tables->nclauses)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nclauses; index++) {
        write_clause(code, &tables->clauses[index]);
    }

    c_array_close(code);
}


/* facts[], contexts[], checks[], clauses[]. */
void write_fact_and_check_arrays(const MsfSemaTables *tables, FILE *code) {
    write_facts(tables, code);
    write_contexts(tables, code);
    write_checks(tables, code);
    write_clauses(tables, code);
}


/* ============================================================
 * CONFORMANCES
 * ============================================================ */

static void write_synthesizes(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaSynthesizes", "synthesizes", tables->nsynthesizes)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nsynthesizes; index++) {
        const MsfSemaSynthesizes *synthesis = &tables->synthesizes[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, synthesis, protocols);
        C_FIELD(&record, synthesis, kinds);
        C_FIELD(&record, synthesis, only);
        C_FIELD(&record, synthesis, when);
        C_FIELD(&record, synthesis, has);
        C_FIELD(&record, synthesis, has_kid);
        C_FIELD(&record, synthesis, members);
        C_FIELD(&record, synthesis, implied);
        C_FIELD(&record, synthesis, with);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_suppressions(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaSuppression", "suppressions", tables->nsuppressions)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nsuppressions; index++) {
        const MsfSemaSuppression *suppression = &tables->suppressions[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, suppression, node);
        C_FIELD(&record, suppression, word);
        C_FIELD(&record, suppression, holder_field);
        C_FIELD(&record, suppression, kinds);
        C_FIELD(&record, suppression, diag);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_conforms(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaConforms", "conforms", tables->nconforms)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nconforms; index++) {
        const MsfSemaConforms *conformance = &tables->conforms[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, conformance, node);
        C_FIELD(&record, conformance, word);
        C_FIELD(&record, conformance, nword);
        C_FIELD(&record, conformance, name);
        C_FIELD(&record, conformance, nname);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* synthesizes[], suppressions[], conforms[]. */
void write_conformance_arrays(const MsfSemaTables *tables, FILE *code) {
    write_synthesizes(tables, code);
    write_suppressions(tables, code);
    write_conforms(tables, code);
}


/* ============================================================
 * TYPES OF NODES
 * ============================================================ */

static void write_typeds(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaTyped", "typeds", tables->ntypeds)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntypeds; index++) {
        const MsfSemaTyped *typed = &tables->typeds[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, typed, node);
        C_FIELD(&record, typed, how);
        C_FIELD(&record, typed, field);
        C_FIELD(&record, typed, calls);
        C_FIELD(&record, typed, unwraps);
        C_FIELD(&record, typed, parameter);
        C_FIELD(&record, typed, bound);
        C_FIELD(&record, typed, element);
        C_FIELD(&record, typed, nelement);
        C_FIELD(&record, typed, optional);
        C_FIELD(&record, typed, referred);
        C_FIELD(&record, typed, default_field);
        C_FIELD(&record, typed, share);
        C_FIELD(&record, typed, share_without);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_type_ofs(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaTypeOf", "type_ofs", tables->ntype_ofs)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ntype_ofs; index++) {
        const MsfSemaTypeOf *type_of = &tables->type_ofs[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, type_of, node);
        C_FIELD(&record, type_of, how);
        C_FIELD(&record, type_of, names);
        C_FIELD(&record, type_of, unwritten_arrow);
        C_FIELD(&record, type_of, nunwritten_arrow);
        C_FIELD(&record, type_of, unwritten_result);
        C_FIELD(&record, type_of, nunwritten_result);
        C_FIELD(&record, type_of, marks);
        C_FIELD(&record, type_of, words);
        C_FIELD(&record, type_of, optional);
        C_FIELD(&record, type_of, coerces);
        C_FIELD(&record, type_of, pack);
        C_FIELD(&record, type_of, opaque);
        C_FIELD(&record, type_of, inert);
        C_FIELD(&record, type_of, test);
        C_FIELD(&record, type_of, test_type);
        C_FIELD(&record, type_of, ntest_type);
        C_FIELD(&record, type_of, concurrent);
        C_FIELD(&record, type_of, isolated_fact);
        C_FIELD(&record, type_of, concurrent_words);
        C_FIELD(&record, type_of, convention_words);
        C_FIELD(&record, type_of, params);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_literal(FILE *code, const MsfSemaLiteral *literal) {
    fputs("  ", code);

    CRecord record = c_record_open(code);

    C_FIELD(&record, literal, node);
    C_FIELD(&record, literal, token_kind);
    C_FIELD(&record, literal, text);
    C_FIELD(&record, literal, ntext);
    C_FIELD(&record, literal, fallbacks);
    C_FIELD(&record, literal, with);
    C_FIELD(&record, literal, contextual);
    C_FIELD(&record, literal, coerced);
    C_FIELD(&record, literal, elements);
    C_FIELD(&record, literal, element_names);
    C_FIELD(&record, literal, as);
    C_FIELD(&record, literal, inits);
    C_INLINE_NUMBERS(c_field_open(&record, "single"), literal->single, 4);
    C_FIELD(&record, literal, of);
    C_FIELD(&record, literal, nof);
    C_FIELD(&record, literal, capture);
    C_FIELD(&record, literal, capture_label);
    C_FIELD(&record, literal, capture_maybe);
    C_FIELD(&record, literal, capture_closed);
    C_FIELD(&record, literal, with_token);
    C_FIELD(&record, literal, text_kind);
    C_FIELD(&record, literal, text_escape);
    C_FIELD(&record, literal, spelled);
    C_FIELD(&record, literal, values);
    C_FIELD(&record, literal, negates);
    C_FIELD(&record, literal, digits);
    C_FIELD(&record, literal, radix);
    C_FIELD(&record, literal, margin_kind);
    C_FIELD(&record, literal, margin_flags);
    C_FIELD(&record, literal, continuation);
    c_record_close(&record);
    fputs(",\n", code);
}


static void write_literals(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaLiteral", "literals", tables->nliterals)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nliterals; index++) {
        write_literal(code, &tables->literals[index]);
    }

    c_array_close(code);
}


static void write_steps(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaStep", "steps", tables->nsteps)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nsteps; index++) {
        const MsfSemaStep *step = &tables->steps[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, step, node);
        C_FIELD(&record, step, how);
        C_FIELD(&record, step, field);
        C_FIELD(&record, step, no_member);
        C_FIELD(&record, step, type_no_member);
        C_FIELD(&record, step, unless);
        C_FIELD(&record, step, unwrap);
        C_FIELD(&record, step, curried);
        C_FIELD(&record, step, curried_unfit);
        C_FIELD(&record, step, name);
        C_FIELD(&record, step, nname);
        C_FIELD(&record, step, dynamic_literal);
        C_FIELD(&record, step, dynamic_label);
        C_FIELD(&record, step, ndynamic_label);
        C_FIELD(&record, step, dynamic_diag);
        C_FIELD(&record, step, onvalue);
        C_FIELD(&record, step, onvalue_diag);
        C_FIELD(&record, step, dynamic_paths);
        C_FIELD(&record, step, except);
        C_FIELD(&record, step, itself);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* typeds[], type_ofs[], literals[], steps[]. */
void write_node_type_arrays(const MsfSemaTables *tables, FILE *code) {
    write_typeds(tables, code);
    write_type_ofs(tables, code);
    write_literals(tables, code);
    write_steps(tables, code);
}


/* ============================================================
 * USES AND RELATIONS
 * ============================================================ */

static void write_sames(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaSame", "sames", tables->nsames)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nsames; index++) {
        const MsfSemaSame *same = &tables->sames[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, same, node);
        C_FIELD(&record, same, diag);
        C_FIELD(&record, same, field);
        C_FIELD(&record, same, typed);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_redeclares(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaRedeclare", "redeclares", tables->nredeclares)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nredeclares; index++) {
        const MsfSemaRedeclare *redeclare = &tables->redeclares[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, redeclare, node);
        C_FIELD(&record, redeclare, apart);
        C_FIELD(&record, redeclare, diag);
        C_FIELD(&record, redeclare, param_type);
        C_FIELD(&record, redeclare, labels);
        C_FIELD(&record, redeclare, branches);
        C_FIELD(&record, redeclare, words);
        C_FIELD(&record, redeclare, fields);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_writes(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaWrites", "writes", tables->nwrites)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nwrites; index++) {
        const MsfSemaWrites *write_rule = &tables->writes[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, write_rule, how);
        C_FIELD(&record, write_rule, flag);
        C_FIELD(&record, write_rule, node);
        C_FIELD(&record, write_rule, with);
        C_FIELD(&record, write_rule, fact);
        C_FIELD(&record, write_rule, but);
        C_FIELD(&record, write_rule, kinds);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_needs(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaNeeds", "needs", tables->nneeds)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nneeds; index++) {
        const MsfSemaNeeds *need = &tables->needs[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, need, node);
        C_FIELD(&record, need, field);
        C_FIELD(&record, need, protocol);
        C_FIELD(&record, need, diag);
        C_FIELD(&record, need, words);
        C_FIELD(&record, need, when_words);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_unuseds(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaUnused", "unuseds", tables->nunuseds)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nunuseds; index++) {
        const MsfSemaUnused *unused = &tables->unuseds[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, unused, node);
        C_FIELD(&record, unused, diag);
        C_FIELD(&record, unused, in);
        C_FIELD(&record, unused, except);
        C_FIELD(&record, unused, determined);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_relations(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaRelation", "relations", tables->nrelations)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nrelations; index++) {
        const MsfSemaRelation *relation = &tables->relations[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, relation, facts);
        C_FIELD(&record, relation, but);
        C_FIELD(&record, relation, through);
        C_FIELD(&record, relation, through_but);
        C_FIELD(&record, relation, in);
        C_FIELD(&record, relation, by);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_fixities(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaFixity", "fixities", tables->nfixities)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nfixities; index++) {
        const MsfSemaFixity *fixity = &tables->fixities[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, fixity, node);
        C_FIELD(&record, fixity, fact);
        C_FIELD(&record, fixity, diag);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* sames[], redeclares[], writes[], needs[], unuseds[], relations[], fixities[]. */
void write_use_and_relation_arrays(const MsfSemaTables *tables, FILE *code) {
    write_sames(tables, code);
    write_redeclares(tables, code);
    write_writes(tables, code);
    write_needs(tables, code);
    write_unuseds(tables, code);
    write_relations(tables, code);
    write_fixities(tables, code);
}


/* ============================================================
 * DIAGNOSTICS AND PATTERNS
 * ============================================================ */

static void write_diags(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaDiagDef", "diags", tables->ndiags)) {
        return;
    }

    for (uint32_t index = 0; index < tables->ndiags; index++) {
        const MsfSemaDiagDef *diagnostic = &tables->diags[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, diagnostic, name);
        C_FIELD(&record, diagnostic, message);
        C_FIELD(&record, diagnostic, warning);
        C_FIELD(&record, diagnostic, sil);
        C_FIELD(&record, diagnostic, body);
        C_FIELD(&record, diagnostic, inner);
        C_FIELD(&record, diagnostic, outer);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_patterns(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaPattern", "patterns", tables->npatterns)) {
        return;
    }

    for (uint32_t index = 0; index < tables->npatterns; index++) {
        const MsfSemaPattern *pattern = &tables->patterns[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, pattern, node);
        C_FIELD(&record, pattern, select);
        C_FIELD(&record, pattern, unless);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_skips(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaSkip", "skips", tables->nskips)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nskips; index++) {
        const MsfSemaSkip *skip = &tables->skips[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, skip, node);
        C_FIELD(&record, skip, fields);
        C_FIELD(&record, skip, deep);
        C_FIELD(&record, skip, except);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


static void write_implicits(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open(code, "MsfSemaImplicit", "implicits", tables->nimplicits)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nimplicits; index++) {
        const MsfSemaImplicit *implicit = &tables->implicits[index];

        fputs("  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, implicit, node);
        C_FIELD(&record, implicit, text);
        C_FIELD(&record, implicit, ntext);
        C_FIELD(&record, implicit, numbered);
        C_FIELD(&record, implicit, at);
        C_FIELD(&record, implicit, within);
        C_FIELD(&record, implicit, enclosing);
        C_FIELD(&record, implicit, dynamic);
        C_FIELD(&record, implicit, metatype);
        C_FIELD(&record, implicit, superclass);
        C_FIELD(&record, implicit, itself);
        C_FIELD(&record, implicit, itself_parameter);
        C_FIELD(&record, implicit, declared);
        C_FIELD(&record, implicit, from_around);
        C_FIELD(&record, implicit, from_field);
        C_FIELD(&record, implicit, fallback);
        C_FIELD(&record, implicit, nfallback);
        C_FIELD(&record, implicit, past);
        C_FIELD(&record, implicit, when);
        C_FIELD(&record, implicit, unless);
        c_record_close(&record);
        fputs(",\n", code);
    }

    c_array_close(code);
}


/* diags[], patterns[], skips[], implicits[]. */
void write_diagnostic_and_pattern_arrays(const MsfSemaTables *tables, FILE *code) {
    write_diags(tables, code);
    write_patterns(tables, code);
    write_skips(tables, code);
    write_implicits(tables, code);
}


/* ============================================================
 * TEXT
 * ============================================================ */

/* selectors[]: what every list points into, a selector's `what` and `id`, eight to a line. */
static void write_selectors(const MsfSemaTables *tables, FILE *code) {
    if (!c_array_open_inline(code, "MsfSemaSelector", "selectors", tables->nselectors)) {
        return;
    }

    for (uint32_t index = 0; index < tables->nselectors; index++) {
        const MsfSemaSelector *item = &tables->selectors[index];

        fputs(index % 8 ? " " : "\n  ", code);

        CRecord record = c_record_open(code);

        C_FIELD(&record, item, what);
        C_FIELD(&record, item, id);
        c_record_close(&record);
        fputc(',', code);
    }

    c_array_close_line(code);
}


/* selectors[], spellings[], text[]. */
void write_text_arrays(const MsfSemaTables *tables, FILE *code) {
    write_selectors(tables, code);
    C_NUMBER_ARRAY(code, "uint32_t", "spellings", tables->spellings, 2 * tables->nspellings, 20);
    c_text_pool(code, "text", tables->text, tables->ntext);
}


/* ============================================================
 * PRECOMPILED AOT INDICES AND MASKS
 * ============================================================ */

static void write_chain_index_arrays(FILE *code, const char *name,
                                     const MsfSemaChainIndex *index) {
    char first_name[64];
    char next_name[64];

    snprintf(first_name, sizeof first_name, "%s_first", name);
    snprintf(next_name, sizeof next_name, "%s_next", name);
    C_NUMBER_ARRAY(code, "int32_t", first_name, index->first, index->nfirst, 20);
    C_NUMBER_ARRAY(code, "int32_t", next_name, index->next, index->nnext, 20);
}


void write_aot_arrays(const MsfSemaTables *tables, FILE *code) {
    write_chain_index_arrays(code, "by_scope", &tables->by_scope);
    write_chain_index_arrays(code, "by_declare", &tables->by_declare);
    write_chain_index_arrays(code, "by_pattern", &tables->by_pattern);
    write_chain_index_arrays(code, "by_skip", &tables->by_skip);
    write_chain_index_arrays(code, "by_implicit", &tables->by_implicit);
    write_chain_index_arrays(code, "by_members", &tables->by_members);
    write_chain_index_arrays(code, "by_alias", &tables->by_alias);
    write_chain_index_arrays(code, "by_same", &tables->by_same);
    write_chain_index_arrays(code, "by_typed", &tables->by_typed);
    write_chain_index_arrays(code, "by_type_of", &tables->by_type_of);
    write_chain_index_arrays(code, "by_step", &tables->by_step);
    write_chain_index_arrays(code, "by_tuple", &tables->by_tuple);
    write_chain_index_arrays(code, "by_call", &tables->by_call);
    write_chain_index_arrays(code, "by_call_arg", &tables->by_call_arg);
    write_chain_index_arrays(code, "by_trailing", &tables->by_trailing);
    write_chain_index_arrays(code, "by_signature", &tables->by_signature);
    write_chain_index_arrays(code, "by_signature_param", &tables->by_signature_param);
    write_chain_index_arrays(code, "by_expects", &tables->by_expects);
    write_chain_index_arrays(code, "by_converts", &tables->by_converts);
    write_chain_index_arrays(code, "by_needs", &tables->by_needs);
    write_chain_index_arrays(code, "by_fixity", &tables->by_fixity);
    write_chain_index_arrays(code, "by_kind_rule", &tables->by_kind_rule);
    write_chain_index_arrays(code, "by_conforms_rule", &tables->by_conforms_rule);
    write_chain_index_arrays(code, "by_twins", &tables->by_twins);
    write_chain_index_arrays(code, "by_redeclare", &tables->by_redeclare);
    write_chain_index_arrays(code, "by_unused", &tables->by_unused);
    write_chain_index_arrays(code, "by_writes_node", &tables->by_writes_node);
    write_chain_index_arrays(code, "by_literal_node", &tables->by_literal_node);
    write_chain_index_arrays(code, "by_succeeds", &tables->by_succeeds);
    write_chain_index_arrays(code, "by_literal_token", &tables->by_literal_token);
    write_chain_index_arrays(code, "by_writes_how", &tables->by_writes_how);
    write_chain_index_arrays(code, "by_check_subject", &tables->by_check_subject);
    write_chain_index_arrays(code, "by_when_topic", &tables->by_when_topic);
    write_chain_index_arrays(code, "by_trailing_labeled", &tables->by_trailing_labeled);
    write_chain_index_arrays(code, "by_place_converts", &tables->by_place_converts);
    write_chain_index_arrays(code, "by_as_converts", &tables->by_as_converts);
    write_chain_index_arrays(code, "by_joined_converts", &tables->by_joined_converts);
    write_chain_index_arrays(code, "by_mixed_converts", &tables->by_mixed_converts);

    C_NUMBER_ARRAY(code, "uint32_t", "unfound_offs", tables->unfound_offs,
                   tables->nunfound_offs, 20);
    C_NUMBER_ARRAY(code, "int32_t", "unfound_rules", tables->unfound_rules,
                   tables->nunfound_rules, 20);
    C_NUMBER_ARRAY(code, "int32_t", "alone_converts_by_kind", tables->alone_converts_by_kind,
                   tables->nalone_converts_by_kind, 20);
    C_NUMBER_ARRAY(code, "int32_t", "as_converts_rules", tables->as_converts_rules,
                   tables->nas_converts_rules, 20);
    C_NUMBER_ARRAY(code, "int32_t", "as_but_converts", tables->as_but_converts,
                   tables->nas_but_converts, 20);
    C_NUMBER_ARRAY(code, "int32_t", "named_type_ofs", tables->named_type_ofs,
                   tables->nnamed_type_ofs, 20);
    C_NUMBER_ARRAY(code, "int32_t", "value_twins", tables->value_twins, tables->nvalue_twins, 20);
    C_NUMBER_ARRAY(code, "int32_t", "implied_synthesizes", tables->implied_synthesizes,
                   tables->nimplied_synthesizes, 20);
    C_NUMBER_ARRAY(code, "int32_t", "plain_implied_synthesizes", tables->plain_implied_synthesizes,
                   tables->nplain_implied_synthesizes, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "synth_proto_vocab", tables->synth_proto_vocab,
                   tables->nsynth_proto, 20);
    c_hex32_array(code, "synth_proto_mask", tables->synth_proto_mask, tables->nsynth_proto, 10);
    C_NUMBER_ARRAY(code, "uint32_t", "context_offs", tables->context_offs, tables->ncontext_offs,
                   20);
    C_NUMBER_ARRAY(code, "int32_t", "context_rules", tables->context_rules, tables->ncontext_rules,
                   20);
    C_NUMBER_ARRAY(code, "uint32_t", "convert_offs", tables->convert_offs, tables->nconvert_offs,
                   20);
    C_NUMBER_ARRAY(code, "int32_t", "convert_rules", tables->convert_rules, tables->nconvert_rules,
                   20);
    c_sema_flags_array(code, "context_flag_mask_by_kind", tables->context_flag_mask_by_kind,
                       tables->ncontext_flag_mask_by_kind);
    c_hex32_array(code, "node_kind_flags", tables->node_kind_flags, tables->nnode_kind_flags, 10);
    c_sema_flags_array(code, "reset_flags_by_kind", tables->reset_flags_by_kind,
                       tables->nreset_flags_by_kind);
    c_sema_flags_array(code, "check_needed_flags", tables->check_needed_flags,
                       tables->ncheck_needed_flags);
    if (tables->nfact_mask_by_kind) {
        fprintf(code, "static const MsfSemaFacts fact_mask_by_kind[%u] = {\n",
                tables->nfact_mask_by_kind);
        for (uint32_t i = 0; i < tables->nfact_mask_by_kind; i++) {
            fprintf(code, "  ");
            c_sema_facts_value(code, tables->fact_mask_by_kind[i]);
            fprintf(code, ",\n");
        }
        fprintf(code, "};\n");
    }
    c_hex32_array(code, "clause_req_bits", tables->clause_req_bits, tables->nclause_req_bits, 10);
    c_number_array_u64(code, "uint64_t", "selector_bits", tables->selector_bits,
                       tables->nselector_bits, 8);
    C_NUMBER_ARRAY(code, "uint16_t", "selector_bit_row", tables->selector_bit_row,
                   tables->nselector_bit_row, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "fact_name_order", tables->fact_name_order,
                   tables->nfact_name_order, 20);
    c_hex32_array(code, "fact_op_bits", tables->fact_op_bits, tables->nfact_op_bits, 10);
    C_NUMBER_ARRAY(code, "uint8_t", "fact_without_effects", tables->fact_without_effects,
                   tables->nfact_without_effects, 32);
    C_NUMBER_ARRAY(code, "uint16_t", "lacks_fact_ids", tables->lacks_fact_ids,
                   tables->nlacks_fact_ids, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "conforms_fact_ids", tables->conforms_fact_ids,
                   tables->nconforms_fact_ids, 20);
    C_NUMBER_ARRAY(code, "uint32_t", "literal_radix_offs", tables->literal_radix_offs,
                   tables->nliteral_radix_offs, 20);
    C_NUMBER_ARRAY(code, "uint8_t", "literal_radix_bases", tables->literal_radix_bases,
                   tables->nliteral_radix_bases, 32);
    C_NUMBER_ARRAY(code, "uint32_t", "literal_value_offs", tables->literal_value_offs,
                   tables->nliteral_value_offs, 20);
    c_number_array_u64(code, "uint64_t", "literal_spelled_values", tables->literal_spelled_values,
                       tables->nliteral_spelled_values, 8);
    C_NUMBER_ARRAY(code, "uint32_t", "vocab_text", tables->vocab_text, 2 * tables->nvocab, 16);
    C_NUMBER_ARRAY(code, "uint16_t", "spelling_vocab", tables->spelling_vocab,
                   tables->nspelling_vocab, 20);
    C_NUMBER_ARRAY(code, "uint8_t", "spelling_prefix", tables->spelling_prefix,
                   tables->nspelling_prefix, 32);
    C_NUMBER_ARRAY(code, "uint16_t", "literal_text_vocab", tables->literal_text_vocab,
                   tables->nliteral_text_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "literal_of_vocab", tables->literal_of_vocab,
                   tables->nliteral_of_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "type_of_test_vocab", tables->type_of_test_vocab,
                   tables->ntype_of_test_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "implicit_text_vocab", tables->implicit_text_vocab,
                   tables->nimplicit_text_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "implicit_fallback_vocab", tables->implicit_fallback_vocab,
                   tables->nimplicit_fallback_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "converts_as_vocab", tables->converts_as_vocab,
                   tables->nconverts_as_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "converts_but_vocab", tables->converts_but_vocab,
                   tables->nconverts_but_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "converts_coerce_vocab", tables->converts_coerce_vocab,
                   tables->nconverts_coerce_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "converts_keys_vocab", tables->converts_keys_vocab,
                   tables->nconverts_keys_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "expects_match_vocab", tables->expects_match_vocab,
                   tables->nexpects_match_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "expects_fallback_vocab", tables->expects_fallback_vocab,
                   tables->nexpects_fallback_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "typed_element_vocab", tables->typed_element_vocab,
                   tables->ntyped_element_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "step_name_vocab", tables->step_name_vocab,
                   tables->nstep_name_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "step_dynamic_label_vocab", tables->step_dynamic_label_vocab,
                   tables->nstep_dynamic_label_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "inherits_name_vocab", tables->inherits_name_vocab,
                   tables->ninherits_name_vocab, 20);
    C_NUMBER_ARRAY(code, "uint16_t", "conforms_name_vocab", tables->conforms_name_vocab,
                   tables->nconforms_name_vocab, 20);
}
