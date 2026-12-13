/*
 * sema/emit.c
 *
 * The tables as C, second part (the first is emit_arrays.c): the rules a .scope file has one of,
 * written as structs in the definition; the definition's other fields; scope_emit, the whole.
 * Uses common/emit.h so comma handling, designated initializers and empty-array NULLs are uniform.
 *
 *   SINGLE RULES                    the definition's structs: conditional, builder, typedthrow, …
 *   DEFINITION FIELDS               the definition's other fields: the arrays and their counts, the
 *                                   kind and spelling lists
 *   THE DEFINITION, AND scope_emit  the definition in its order
 */

#include "common/emit.h"
#include "internal.h"


/* ============================================================
 * SINGLE RULES
 * ============================================================ */

static void write_conditional(CRecord *outer, const MsfSemaConditional *conditional) {
    CRecord record = c_record_open(c_field_open(outer, "conditional"));

    C_FIELD(&record, conditional, node);
    C_FIELD(&record, conditional, test);
    C_FIELD(&record, conditional, branches);
    C_FIELD(&record, conditional, infix);
    C_FIELD(&record, conditional, prefix);
    C_FIELD(&record, conditional, group);
    C_FIELD(&record, conditional, call);
    C_FIELD(&record, conditional, arguments);
    C_FIELD(&record, conditional, and_words);
    C_FIELD(&record, conditional, or_words);
    C_FIELD(&record, conditional, not_words);
    C_FIELD(&record, conditional, true_words);
    C_FIELD(&record, conditional, false_words);
    C_FIELD(&record, conditional, at_least);
    C_FIELD(&record, conditional, below);
    C_FIELD(&record, conditional, values);
    C_FIELD(&record, conditional, versions);
    C_FIELD(&record, conditional, modules);
    C_FIELD(&record, conditional, platform);
    c_record_close(&record);
}


static void write_builder(CRecord *outer, const MsfSemaBuilder *builder) {
    CRecord record = c_record_open(c_field_open(outer, "builder"));

    C_FIELD(&record, builder, type);
    C_FIELD(&record, builder, kinds);
    C_FIELD(&record, builder, body);
    C_FIELD(&record, builder, result);
    C_FIELD(&record, builder, branch);
    C_FIELD(&record, builder, loop);
    C_FIELD(&record, builder, block);
    C_FIELD(&record, builder, attribute);
    C_FIELD(&record, builder, given);
    C_FIELD(&record, builder, expression);
    C_FIELD(&record, builder, combine);
    C_FIELD(&record, builder, optional);
    C_FIELD(&record, builder, either);
    C_FIELD(&record, builder, array);
    C_FIELD(&record, builder, final);
    C_FIELD(&record, builder, partial);
    C_FIELD(&record, builder, limited);
    C_FIELD(&record, builder, availability);
    c_record_close(&record);
}


static void write_interpolation(CRecord *outer, const MsfSemaTables *tables) {
    CRecord record = c_record_open(c_field_open(outer, "interpolation"));

    C_FIELD(&record, &tables->interpolation, literal);
    C_FIELD(&record, &tables->interpolation, part);
    C_FIELD(&record, &tables->interpolation, via);
    C_FIELD(&record, &tables->interpolation, nvia);
    C_FIELD(&record, &tables->interpolation, append);
    C_FIELD(&record, &tables->interpolation, nappend);
    C_FIELD(&record, &tables->interpolation, append_literal);
    C_FIELD(&record, &tables->interpolation, nappend_literal);
    C_FIELD(&record, &tables->interpolation, init);
    C_FIELD(&record, &tables->interpolation, ninit);
    c_record_close(&record);
}


static void write_typedthrow(CRecord *outer, const MsfSemaTables *tables) {
    CRecord record = c_record_open(c_field_open(outer, "typedthrow"));

    C_FIELD(&record, &tables->typedthrow, kinds);
    C_FIELD(&record, &tables->typedthrow, except);
    C_FIELD(&record, &tables->typedthrow, field);
    C_FIELD(&record, &tables->typedthrow, throws);
    C_FIELD(&record, &tables->typedthrow, typed);
    C_FIELD(&record, &tables->typedthrow, diag);
    C_FIELD(&record, &tables->typedthrow, any);
    C_FIELD(&record, &tables->typedthrow, nany);
    C_FIELD(&record, &tables->typedthrow, infers);
    C_FIELD(&record, &tables->typedthrow, under);
    C_FIELD(&record, &tables->typedthrow, but);
    c_record_close(&record);
}


static void write_constrains(CRecord *outer, const MsfSemaTables *tables) {
    CRecord record = c_record_open(c_field_open(outer, "constrains"));

    C_FIELD(&record, &tables->constrains, node);
    C_FIELD(&record, &tables->constrains, diag);
    C_FIELD(&record, &tables->constrains, conflicting);
    c_record_close(&record);
}


static void write_requirements(CRecord *outer, const MsfSemaRequirements *requirements) {
    CRecord record = c_record_open(c_field_open(outer, "requirements"));

    C_FIELD(&record, requirements, kind);
    C_FIELD(&record, requirements, nkind);
    C_FIELD(&record, requirements, modules);
    C_FIELD(&record, requirements, raw);
    C_FIELD(&record, requirements, optional);
    C_FIELD(&record, requirements, operator_name);
    C_FIELD(&record, requirements, unchecked);
    C_FIELD(&record, requirements, not_met);
    C_FIELD(&record, requirements, labels_differ);
    C_FIELD(&record, requirements, primary);
    C_FIELD(&record, requirements, refine);
    C_FIELD(&record, requirements, near_miss);
    C_FIELD(&record, requirements, near_miss_but);
    c_record_close(&record);
}


static void write_rawtype(CRecord *outer, const MsfSemaRawType *rawtype) {
    CRecord record = c_record_open(c_field_open(outer, "rawtype"));

    C_FIELD(&record, rawtype, element);
    C_FIELD(&record, rawtype, params_field);
    C_FIELD(&record, rawtype, value_field);
    C_FIELD(&record, rawtype, literal);
    C_FIELD(&record, rawtype, equatable);
    C_FIELD(&record, rawtype, nequatable);
    C_FIELD(&record, rawtype, not_literal);
    C_FIELD(&record, rawtype, not_raw);
    C_FIELD(&record, rawtype, not_equatable);
    C_FIELD(&record, rawtype, arguments);
    c_record_close(&record);
}


static void write_membertypes(CRecord *outer, const MsfSemaMemberTypes *membertypes) {
    CRecord record = c_record_open(c_field_open(outer, "membertypes"));

    C_FIELD(&record, membertypes, facts);
    C_FIELD(&record, membertypes, but);
    C_FIELD(&record, membertypes, in);
    C_FIELD(&record, membertypes, by);
    C_FIELD(&record, membertypes, element);
    C_FIELD(&record, membertypes, params_field);
    C_FIELD(&record, membertypes, functions_conform_to_none);
    C_FIELD(&record, membertypes, tuples_conform_to_none);
    C_FIELD(&record, membertypes, structural);
    C_FIELD(&record, membertypes, self_conforming);
    c_record_close(&record);
}


static void write_stored(CRecord *outer, const MsfSemaStored *stored) {
    CRecord record = c_record_open(c_field_open(outer, "stored"));

    C_FIELD(&record, stored, node);
    C_FIELD(&record, stored, type);
    C_FIELD(&record, stored, value);
    C_FIELD(&record, stored, unless);
    c_record_close(&record);
}


static void write_exhaustive(CRecord *outer, const MsfSemaExhaustive *exhaustive) {
    CRecord record = c_record_open(c_field_open(outer, "exhaustive"));

    C_FIELD(&record, exhaustive, node);
    C_FIELD(&record, exhaustive, case_);
    C_FIELD(&record, exhaustive, label);
    C_FIELD(&record, exhaustive, defaults);
    C_FIELD(&record, exhaustive, element);
    C_FIELD(&record, exhaustive, diag);
    C_FIELD(&record, exhaustive, unknown);
    C_FIELD(&record, exhaustive, unknown_diag);
    C_FIELD(&record, exhaustive, redundant_diag);
    C_FIELD(&record, exhaustive, values);
    C_FIELD(&record, exhaustive, optional);
    C_FIELD(&record, exhaustive, tuple);
    C_FIELD(&record, exhaustive, guard);
    c_record_close(&record);
}


static void write_keypath(CRecord *outer, const MsfSemaKeyPath *keypath) {
    CRecord record = c_record_open(c_field_open(outer, "keypath"));

    C_FIELD(&record, keypath, node);
    C_FIELD(&record, keypath, read_only_type);
    C_FIELD(&record, keypath, nread_only_type);
    C_FIELD(&record, keypath, writable_type);
    C_FIELD(&record, keypath, nwritable_type);
    C_FIELD(&record, keypath, reference_writable_type);
    C_FIELD(&record, keypath, nreference_writable_type);
    C_FIELD(&record, keypath, members);
    C_FIELD(&record, keypath, indexed);
    C_FIELD(&record, keypath, writable);
    C_FIELD(&record, keypath, but);
    C_FIELD(&record, keypath, also);
    C_FIELD(&record, keypath, reference);
    C_FIELD(&record, keypath, erased);
    C_FIELD(&record, keypath, function);
    C_FIELD(&record, keypath, function_arity);
    C_FIELD(&record, keypath, applied);
    C_FIELD(&record, keypath, plain);
    C_FIELD(&record, keypath, rootless);
    C_FIELD(&record, keypath, rootless_erased);
    C_FIELD(&record, keypath, rootless_in);
    C_FIELD(&record, keypath, methods);
    C_FIELD(&record, keypath, method);
    C_FIELD(&record, keypath, method_dynamic);
    C_FIELD(&record, keypath, unsettable_constant);
    C_FIELD(&record, keypath, unsettable_getonly);
    C_FIELD(&record, keypath, unsettable_reference);
    c_record_close(&record);
}


static void write_initializers(CRecord *outer, const MsfSemaInitializers *initializers) {
    CRecord record = c_record_open(c_field_open(outer, "initializers"));

    C_FIELD(&record, initializers, init);
    C_FIELD(&record, initializers, convenience);
    C_FIELD(&record, initializers, required);
    C_FIELD(&record, initializers, override_);
    C_FIELD(&record, initializers, kinds);
    C_FIELD(&record, initializers, call_member);
    C_FIELD(&record, initializers, ncall_member);
    C_FIELD(&record, initializers, override_needed);
    C_FIELD(&record, initializers, required_missing);
    C_FIELD(&record, initializers, required_override);
    C_FIELD(&record, initializers, missing_at);
    c_record_close(&record);
}


static void write_init_calls(CRecord *outer, const MsfSemaInitCalls *init_calls) {
    CRecord record = c_record_open(c_field_open(outer, "init_calls"));

    C_FIELD(&record, init_calls, throws);
    C_FIELD(&record, init_calls, super_base);
    C_FIELD(&record, init_calls, nsuper_base);
    C_FIELD(&record, init_calls, delegate_base);
    C_FIELD(&record, init_calls, ndelegate_base);
    C_FIELD(&record, init_calls, super_throws);
    C_FIELD(&record, init_calls, delegates);
    c_record_close(&record);
}



static void write_overrides(CRecord *outer, const MsfSemaOverrides *overrides) {
    CRecord record = c_record_open(c_field_open(outer, "overrides"));

    C_FIELD(&record, overrides, override_);
    C_FIELD(&record, overrides, overridable);
    C_FIELD(&record, overrides, but);
    C_FIELD(&record, overrides, agree);
    C_FIELD(&record, overrides, only);
    C_FIELD(&record, overrides, diag);
    C_FIELD(&record, overrides, records);
    C_FIELD(&record, overrides, untyped);
    C_FIELD(&record, overrides, covariant);
    C_FIELD(&record, overrides, kinds);
    c_record_close(&record);
}


static void write_memberwise(CRecord *outer, const MsfSemaMemberwise *memberwise) {
    CRecord record = c_record_open(c_field_open(outer, "memberwise"));

    C_FIELD(&record, memberwise, kinds);
    C_FIELD(&record, memberwise, empty);
    C_FIELD(&record, memberwise, alongside);
    C_FIELD(&record, memberwise, stored);
    C_FIELD(&record, memberwise, but);
    C_FIELD(&record, memberwise, unless);
    C_FIELD(&record, memberwise, skip);

    FILE *defaults_out = c_field_open(&record, "defaults");

    fputc('{', defaults_out);

    for (int line = 0; line < MSF_SEMA_MAX_DEFAULT_LINES; line++) {
        if (line > 0) {
            fputs(", ", defaults_out);
        }

        c_sema_facts_value(defaults_out, memberwise->defaults[line]);
    }

    fputc('}', defaults_out);

    C_FIELD(&record, memberwise, ndefaults);
    C_FIELD(&record, memberwise, diag);
    C_FIELD(&record, memberwise, redeclared);
    C_FIELD(&record, memberwise, redeclared_empty);
    c_record_close(&record);
}


static void write_holds(CRecord *outer, const MsfSemaTables *tables) {
    FILE *out = c_field_open(outer, "holds");

    fputc('{', out);

    for (int index = 0; index < MSF_SEMA_MAX_HOLDS; index++) {
        const MsfSemaHolds *holds = &tables->holds[index];

        if (index > 0) {
            fputs(", ", out);
        }

        CRecord item = c_record_open(out);

        C_FIELD(&item, holds, flag);
        C_FIELD(&item, holds, has);
        C_FIELD(&item, holds, but);
        C_FIELD(&item, holds, direct);
        c_record_close(&item);
    }

    fputc('}', out);
    C_FIELD(outer, tables, nholds);
}


static void write_effects(CRecord *outer, const MsfSemaTables *tables) {
    FILE *out = c_field_open(outer, "effects");

    fputc('{', out);

    for (int index = 0; index < MSF_SEMA_MAX_EFFECTS; index++) {
        const MsfSemaEffect *effect = &tables->effects[index];

        if (index > 0) {
            fputs(", ", out);
        }

        CRecord item = c_record_open(out);

        C_FIELD(&item, effect, kinds);
        C_FIELD(&item, effect, has);
        C_FIELD(&item, effect, but);
        C_FIELD(&item, effect, words);
        C_FIELD(&item, effect, diag);
        C_FIELD(&item, effect, placed);
        C_FIELD(&item, effect, otherwise);
        C_FIELD(&item, effect, word);
        C_FIELD(&item, effect, nword);
        C_FIELD(&item, effect, declared);
        c_record_close(&item);
    }

    fputc('}', out);
    C_FIELD(outer, tables, neffects);
}


static void write_typevalue(CRecord *outer, const MsfSemaTypeValue *typevalue) {
    CRecord record = c_record_open(c_field_open(outer, "typevalue"));

    C_FIELD(&record, typevalue, fact);
    C_FIELD(&record, typevalue, within);
    C_FIELD(&record, typevalue, unless);
    C_FIELD(&record, typevalue, diag);
    c_record_close(&record);
}


static void write_levels(CRecord *outer, const MsfSemaLevels *levels) {
    CRecord record = c_record_open(c_field_open(outer, "levels"));

    C_FIELD(&record, levels, n);
    C_INLINE_NUMBERS(c_field_open(&record, "fact"), levels->fact, MSF_SEMA_MAX_LEVELS);
    C_INLINE_NUMBERS(c_field_open(&record, "word"), levels->word, MSF_SEMA_MAX_LEVELS);
    C_INLINE_NUMBERS(c_field_open(&record, "nword"), levels->nword, MSF_SEMA_MAX_LEVELS);
    C_INLINE_NUMBERS(c_field_open(&record, "like"), levels->like, MSF_SEMA_MAX_LEVELS);
    C_INLINE_NUMBERS(c_field_open(&record, "uses"), levels->uses, MSF_SEMA_MAX_LEVELS);
    C_INLINE_NUMBERS(c_field_open(&record, "nuses"), levels->nuses, MSF_SEMA_MAX_LEVELS);
    C_FIELD(&record, levels, default_);
    C_FIELD(&record, levels, but);
    C_FIELD(&record, levels, outer_from);
    C_FIELD(&record, levels, outer_to);
    C_FIELD(&record, levels, outer_word);
    C_FIELD(&record, levels, nouter_word);
    C_FIELD(&record, levels, around);
    C_FIELD(&record, levels, around_words);
    c_record_close(&record);
}


/* ============================================================
 * DEFINITION FIELDS
 * ============================================================ */

static void write_succeeds(CRecord *outer, const MsfSemaTables *tables) {
    C_FIELD(outer, tables, nsucceeds);

    /* Omit `.succeeds` when empty: an empty `{}` is C23, not C11, and slots past nsucceeds are 0
       in memory and in C alike. */
    if (tables->nsucceeds == 0) {
        return;
    }

    FILE *out = c_field_open(outer, "succeeds");

    fputc('{', out);

    for (uint32_t index = 0; index < tables->nsucceeds; index++) {
        const MsfSemaSucceeds *succeeds = &tables->succeeds[index];

        if (index > 0) {
            fputs(", ", out);
        }

        CRecord item = c_record_open(out);

        C_FIELD(&item, succeeds, node);
        C_FIELD(&item, succeeds, words);
        C_FIELD(&item, succeeds, diag);
        C_FIELD(&item, succeeds, unwrap);
        c_record_close(&item);
    }

    fputc('}', out);
}


static void write_marks(CRecord *outer, const MsfSemaTables *tables) {
    FILE *out = c_field_open(outer, "marks");

    fputc('{', out);

    for (int mark = 0; mark < MSF_SEMA_NMARKS; mark++) {
        if (mark > 0) {
            fputs(", ", out);
        }

        c_sema_list_value(out, tables->marks[mark]);
    }

    fputc('}', out);
}


static void write_chain_index_field(CRecord *outer, const char *name,
                                    const MsfSemaChainIndex *index) {
    char first_name[64];
    char next_name[64];
    CRecord record = c_record_open(c_field_open(outer, name));

    snprintf(first_name, sizeof first_name, "%s_first", name);
    snprintf(next_name, sizeof next_name, "%s_next", name);
    c_field_counted_array(&record, "first", "nfirst", first_name, index->nfirst);
    c_field_counted_array(&record, "next", "nnext", next_name, index->nnext);
    c_record_close(&record);
}


static void write_aot_fields(CRecord *record, const MsfSemaTables *tables) {
    write_chain_index_field(record, "by_scope", &tables->by_scope);
    write_chain_index_field(record, "by_declare", &tables->by_declare);
    write_chain_index_field(record, "by_pattern", &tables->by_pattern);
    write_chain_index_field(record, "by_skip", &tables->by_skip);
    write_chain_index_field(record, "by_implicit", &tables->by_implicit);
    write_chain_index_field(record, "by_members", &tables->by_members);
    write_chain_index_field(record, "by_alias", &tables->by_alias);
    write_chain_index_field(record, "by_same", &tables->by_same);
    write_chain_index_field(record, "by_typed", &tables->by_typed);
    write_chain_index_field(record, "by_type_of", &tables->by_type_of);
    write_chain_index_field(record, "by_step", &tables->by_step);
    write_chain_index_field(record, "by_tuple", &tables->by_tuple);
    write_chain_index_field(record, "by_call", &tables->by_call);
    write_chain_index_field(record, "by_call_arg", &tables->by_call_arg);
    write_chain_index_field(record, "by_trailing", &tables->by_trailing);
    write_chain_index_field(record, "by_signature", &tables->by_signature);
    write_chain_index_field(record, "by_signature_param", &tables->by_signature_param);
    write_chain_index_field(record, "by_expects", &tables->by_expects);
    write_chain_index_field(record, "by_converts", &tables->by_converts);
    write_chain_index_field(record, "by_needs", &tables->by_needs);
    write_chain_index_field(record, "by_fixity", &tables->by_fixity);
    write_chain_index_field(record, "by_kind_rule", &tables->by_kind_rule);
    write_chain_index_field(record, "by_conforms_rule", &tables->by_conforms_rule);
    write_chain_index_field(record, "by_twins", &tables->by_twins);
    write_chain_index_field(record, "by_redeclare", &tables->by_redeclare);
    write_chain_index_field(record, "by_unused", &tables->by_unused);
    write_chain_index_field(record, "by_writes_node", &tables->by_writes_node);
    write_chain_index_field(record, "by_literal_node", &tables->by_literal_node);
    write_chain_index_field(record, "by_succeeds", &tables->by_succeeds);
    write_chain_index_field(record, "by_literal_token", &tables->by_literal_token);
    write_chain_index_field(record, "by_writes_how", &tables->by_writes_how);
    write_chain_index_field(record, "by_check_subject", &tables->by_check_subject);
    write_chain_index_field(record, "by_when_topic", &tables->by_when_topic);
    write_chain_index_field(record, "by_trailing_labeled", &tables->by_trailing_labeled);
    write_chain_index_field(record, "by_place_converts", &tables->by_place_converts);
    write_chain_index_field(record, "by_as_converts", &tables->by_as_converts);
    write_chain_index_field(record, "by_joined_converts", &tables->by_joined_converts);
    write_chain_index_field(record, "by_mixed_converts", &tables->by_mixed_converts);

    c_field_counted_array(record, "unfound_offs", "nunfound_offs", "unfound_offs",
                          tables->nunfound_offs);
    c_field_counted_array(record, "unfound_rules", "nunfound_rules", "unfound_rules",
                          tables->nunfound_rules);
    c_field_counted_array(record, "alone_converts_by_kind", "nalone_converts_by_kind",
                          "alone_converts_by_kind", tables->nalone_converts_by_kind);
    c_field_counted_array(record, "as_converts_rules", "nas_converts_rules", "as_converts_rules",
                          tables->nas_converts_rules);
    c_field_counted_array(record, "as_but_converts", "nas_but_converts", "as_but_converts",
                          tables->nas_but_converts);
    c_field_counted_array(record, "named_type_ofs", "nnamed_type_ofs", "named_type_ofs",
                          tables->nnamed_type_ofs);
    c_field_counted_array(record, "value_twins", "nvalue_twins", "value_twins",
                          tables->nvalue_twins);
    c_field_counted_array(record, "implied_synthesizes", "nimplied_synthesizes",
                          "implied_synthesizes", tables->nimplied_synthesizes);
    c_field_counted_array(record, "plain_implied_synthesizes", "nplain_implied_synthesizes",
                          "plain_implied_synthesizes", tables->nplain_implied_synthesizes);
    fputs(tables->nsynth_proto ? "synth_proto_vocab" : "NULL",
          c_field_open(record, "synth_proto_vocab"));
    c_field_counted_array(record, "synth_proto_mask", "nsynth_proto", "synth_proto_mask",
                          tables->nsynth_proto);
    C_FIELD(record, tables, synth_proto_wildcard_mask);
    C_FIELD(record, tables, synth_members_mask);
    c_field_counted_array(record, "context_offs", "ncontext_offs", "context_offs",
                          tables->ncontext_offs);
    c_field_counted_array(record, "context_rules", "ncontext_rules", "context_rules",
                          tables->ncontext_rules);
    c_field_counted_array(record, "convert_offs", "nconvert_offs", "convert_offs",
                          tables->nconvert_offs);
    c_field_counted_array(record, "convert_rules", "nconvert_rules", "convert_rules",
                          tables->nconvert_rules);
    c_field_counted_array(record, "context_flag_mask_by_kind", "ncontext_flag_mask_by_kind",
                          "context_flag_mask_by_kind", tables->ncontext_flag_mask_by_kind);
    c_field_counted_array(record, "node_kind_flags", "nnode_kind_flags", "node_kind_flags",
                          tables->nnode_kind_flags);
    c_field_counted_array(record, "reset_flags_by_kind", "nreset_flags_by_kind",
                          "reset_flags_by_kind", tables->nreset_flags_by_kind);
    c_inline_sema_flags(c_field_open(record, "reset_once_hold"), tables->reset_once_hold,
                        MSF_SEMA_MAX_FLAGS);
    C_FIELD(record, tables, reset_once_mask);
    c_inline_sema_flags(c_field_open(record, "reset_close_by_flag"), tables->reset_close_by_flag,
                        MSF_SEMA_MAX_FLAGS);
    c_field_counted_array(record, "check_needed_flags", "ncheck_needed_flags",
                          "check_needed_flags", tables->ncheck_needed_flags);
    c_field_counted_array(record, "fact_mask_by_kind", "nfact_mask_by_kind",
                          "fact_mask_by_kind", tables->nfact_mask_by_kind);
    c_field_counted_array(record, "clause_req_bits", "nclause_req_bits",
                          "clause_req_bits", tables->nclause_req_bits);
    c_field_counted_array(record, "selector_bits", "nselector_bits", "selector_bits",
                          tables->nselector_bits);
    c_field_counted_array(record, "selector_bit_row", "nselector_bit_row", "selector_bit_row",
                          tables->nselector_bit_row);
    c_field_counted_array(record, "fact_name_order", "nfact_name_order", "fact_name_order",
                          tables->nfact_name_order);
    c_field_counted_array(record, "fact_op_bits", "nfact_op_bits", "fact_op_bits",
                          tables->nfact_op_bits);
    c_field_counted_array(record, "fact_without_effects", "nfact_without_effects",
                          "fact_without_effects", tables->nfact_without_effects);
    c_field_counted_array(record, "lacks_fact_ids", "nlacks_fact_ids", "lacks_fact_ids",
                          tables->nlacks_fact_ids);
    c_field_counted_array(record, "conforms_fact_ids", "nconforms_fact_ids", "conforms_fact_ids",
                          tables->nconforms_fact_ids);
    c_field_counted_array(record, "literal_radix_offs", "nliteral_radix_offs", "literal_radix_offs",
                          tables->nliteral_radix_offs);
    c_field_counted_array(record, "literal_radix_bases", "nliteral_radix_bases",
                          "literal_radix_bases", tables->nliteral_radix_bases);
    c_field_counted_array(record, "literal_value_offs", "nliteral_value_offs", "literal_value_offs",
                          tables->nliteral_value_offs);
    c_field_counted_array(record, "literal_spelled_values", "nliteral_spelled_values",
                          "literal_spelled_values", tables->nliteral_spelled_values);
    fputs(tables->nvocab ? "vocab_text" : "NULL", c_field_open(record, "vocab_text"));
    c_field_counted_array(record, "spelling_vocab", "nspelling_vocab", "spelling_vocab",
                          tables->nspelling_vocab);
    c_field_counted_array(record, "spelling_prefix", "nspelling_prefix", "spelling_prefix",
                          tables->nspelling_prefix);
    c_field_counted_array(record, "literal_text_vocab", "nliteral_text_vocab",
                          "literal_text_vocab", tables->nliteral_text_vocab);
    c_field_counted_array(record, "literal_of_vocab", "nliteral_of_vocab",
                          "literal_of_vocab", tables->nliteral_of_vocab);
    c_field_counted_array(record, "type_of_test_vocab", "ntype_of_test_vocab",
                          "type_of_test_vocab", tables->ntype_of_test_vocab);
    c_field_counted_array(record, "implicit_text_vocab", "nimplicit_text_vocab",
                          "implicit_text_vocab", tables->nimplicit_text_vocab);
    c_field_counted_array(record, "implicit_fallback_vocab", "nimplicit_fallback_vocab",
                          "implicit_fallback_vocab", tables->nimplicit_fallback_vocab);
    c_field_counted_array(record, "converts_as_vocab", "nconverts_as_vocab", "converts_as_vocab",
                          tables->nconverts_as_vocab);
    c_field_counted_array(record, "converts_but_vocab", "nconverts_but_vocab",
                          "converts_but_vocab", tables->nconverts_but_vocab);
    c_field_counted_array(record, "converts_coerce_vocab", "nconverts_coerce_vocab",
                          "converts_coerce_vocab", tables->nconverts_coerce_vocab);
    c_field_counted_array(record, "converts_keys_vocab", "nconverts_keys_vocab",
                          "converts_keys_vocab", tables->nconverts_keys_vocab);
    c_field_counted_array(record, "expects_match_vocab", "nexpects_match_vocab",
                          "expects_match_vocab", tables->nexpects_match_vocab);
    c_field_counted_array(record, "expects_fallback_vocab", "nexpects_fallback_vocab",
                          "expects_fallback_vocab", tables->nexpects_fallback_vocab);
    c_field_counted_array(record, "typed_element_vocab", "ntyped_element_vocab",
                          "typed_element_vocab", tables->ntyped_element_vocab);
    c_field_counted_array(record, "step_name_vocab", "nstep_name_vocab",
                          "step_name_vocab", tables->nstep_name_vocab);
    c_field_counted_array(record, "step_dynamic_label_vocab", "nstep_dynamic_label_vocab",
                          "step_dynamic_label_vocab", tables->nstep_dynamic_label_vocab);
    c_field_counted_array(record, "inherits_name_vocab", "ninherits_name_vocab",
                          "inherits_name_vocab", tables->ninherits_name_vocab);
    c_field_counted_array(record, "conforms_name_vocab", "nconforms_name_vocab",
                          "conforms_name_vocab", tables->nconforms_name_vocab);

    C_FIELD(record, tables, all_facts);
    C_FIELD(record, tables, solver_late_facts);
    C_FIELD(record, tables, inherited_facts);
    C_FIELD(record, tables, operator_name_facts);
    C_FIELD(record, tables, check_nodes_facts);
    C_FIELD(record, tables, check_writes_facts);
    C_FIELD(record, tables, attributed_facts_mask);
    C_FIELD(record, tables, levels_facts_mask);
    C_FIELD(record, tables, all_holds_flags_mask);
    C_FIELD(record, tables, table_fingerprint);
    C_FIELD(record, tables, nvocab);
    C_FIELD(record, tables, rank_by_mask);
    C_FIELD(record, tables, existential_mark_trimmed_len);
    C_FIELD(record, tables, tops_existential_mask);
    C_FIELD(record, tables, vocab_optional);
    C_FIELD(record, tables, vocab_protocol_kind);
    C_FIELD(record, tables, vocab_none_protocol);
    C_FIELD(record, tables, vocab_metatyped);
    C_FIELD(record, tables, vocab_typedthrow_any);
    C_FIELD(record, tables, vocab_init_member);
    C_FIELD(record, tables, vocab_keypath_readonly);
    C_FIELD(record, tables, vocab_keypath_writable);
    C_FIELD(record, tables, vocab_keypath_ref_writable);
    C_FIELD(record, tables, vocab_empty_tuple);
    C_FIELD(record, tables, vocab_subscript_member);
    C_FIELD(record, tables, vocab_callable_member);
    C_FIELD(record, tables, vocab_spelled_text);
    C_FIELD(record, tables, vocab_unwritten_result);
    C_FIELD(record, tables, vocab_interp_via);
    C_FIELD(record, tables, vocab_interp_append);
    C_FIELD(record, tables, vocab_interp_init);
    C_FIELD(record, tables, vocab_interp_append_literal);
    C_FIELD(record, tables, vocab_levels_outer_word);
    C_INLINE_NUMBERS(c_field_open(record, "levels_word_vocab"), tables->levels_word_vocab,
                     MSF_SEMA_MAX_LEVELS);
    C_INLINE_NUMBERS(c_field_open(record, "levels_uses_vocab"), tables->levels_uses_vocab,
                     MSF_SEMA_MAX_LEVELS);
    C_FIELD(record, tables, throwing_effects_mask);
    C_INLINE_NUMBERS(c_field_open(record, "subject_lacks_modes"), tables->subject_lacks_modes,
                     MSF_SEMA_NCHECK_SUBJECTS);
    C_INLINE_NUMBERS(c_field_open(record, "subject_conforms_modes"), tables->subject_conforms_modes,
                     MSF_SEMA_NCHECK_SUBJECTS);
    C_FIELD(record, tables, ref_changes_modes);
    C_FIELD(record, tables, optional_place_unwraps);
    C_FIELD(record, tables, dynamic_self_matches_itself);
    C_FIELD(record, tables, levels_asks_inferred);
    C_FIELD(record, tables, numbered_implicit);
    C_FIELD(record, tables, closure_head_type_of);
    C_FIELD(record, tables, param_words_type_of);
    C_FIELD(record, tables, member_step_rule);
    C_FIELD(record, tables, curried_step_rule);
    C_FIELD(record, tables, onvalue_step_rule);
    C_FIELD(record, tables, values_converts_rule);
    C_FIELD(record, tables, convention_type_of);
    C_FIELD(record, tables, itself_implicit);
    C_FIELD(record, tables, isolated_type_fact);
    C_FIELD(record, tables, mutating_base_fact);
    C_FIELD(record, tables, has_itself_parameter);
    C_FIELD(record, tables, clauses_ask_uses);
}


/* ============================================================
 * THE DEFINITION, AND scope_emit
 * ============================================================ */

/* `const MsfSemaTables msf_sema_tables_NAME = {…};`: the fields in their order, the arrays
   written above by name (NULL when empty). */
static void write_tables_definition(const MsfSemaTables *tables, const char *name, FILE *code) {
    fprintf(code, "\nconst MsfSemaTables msf_sema_tables_%s = ", name);

    CRecord record = c_record_open_multiline(code);

    C_FIELD(&record, tables, name);
    C_FIELD(&record, tables, names_modules);
    C_FIELD(&record, tables, names_kind);
    C_FIELD(&record, tables, names_quoted);
    C_FIELD(&record, tables, names_declared);
    C_FIELD(&record, tables, names_refer);
    C_FIELD(&record, tables, names_except);
    C_FIELD(&record, tables, implicit_modules);

    c_field_counted_array(&record, "scopes", "nscopes", "scopes", tables->nscopes);
    c_field_counted_array(&record, "declares", "ndeclares", "declares", tables->ndeclares);
    c_field_counted_array(&record, "patterns", "npatterns", "patterns", tables->npatterns);
    c_field_counted_array(&record, "skips", "nskips", "skips", tables->nskips);
    c_field_counted_array(&record, "implicits", "nimplicits", "implicits", tables->nimplicits);
    c_field_counted_array(&record, "members", "nmembers", "members", tables->nmembers);
    c_field_counted_array(&record, "aliases", "naliases", "aliases", tables->naliases);
    c_field_counted_array(&record, "sames", "nsames", "sames", tables->nsames);
    c_field_counted_array(&record, "fixities", "nfixities", "fixities", tables->nfixities);
    c_field_counted_array(&record, "redeclares", "nredeclares", "redeclares", tables->nredeclares);

    write_conditional(&record, &tables->conditional);
    write_builder(&record, &tables->builder);
    write_interpolation(&record, tables);

    c_field_counted_array(&record, "writes", "nwrites", "writes", tables->nwrites);
    c_field_counted_array(&record, "relations", "nrelations", "relations", tables->nrelations);
    c_field_counted_array(&record, "unuseds", "nunuseds", "unuseds", tables->nunuseds);
    c_field_counted_array(&record, "needs", "nneeds", "needs", tables->nneeds);
    c_field_counted_array(&record, "typeds", "ntypeds", "typeds", tables->ntypeds);
    c_field_counted_array(&record, "type_ofs", "ntype_ofs", "type_ofs", tables->ntype_ofs);
    c_field_counted_array(&record, "literals", "nliterals", "literals", tables->nliterals);
    c_field_counted_array(&record, "steps", "nsteps", "steps", tables->nsteps);

    C_FIELD(&record, tables, metatype_words);
    C_FIELD(&record, tables, optional_text);
    C_FIELD(&record, tables, optional_ntext);
    C_FIELD(&record, tables, chains);
    C_FIELD(&record, tables, through_optional);
    C_FIELD(&record, tables, through_flat);
    C_FIELD(&record, tables, pack_shape_diag);
    C_FIELD(&record, tables, arguments);

    c_field_counted_array(&record, "signatures", "nsignatures", "signatures", tables->nsignatures);
    c_field_counted_array(&record, "calls", "ncalls", "calls", tables->ncalls);
    c_field_counted_array(&record, "whens", "nwhens", "whens", tables->nwhens);
    c_field_counted_array(&record, "trailings", "ntrailings", "trailings", tables->ntrailings);
    C_FIELD(&record, tables, contextual_reports);
    C_FIELD(&record, tables, arguments_reports);
    c_field_counted_array(&record, "expects", "nexpects", "expects", tables->nexpects);
    c_field_counted_array(&record, "tuples", "ntuples", "tuples", tables->ntuples);
    C_FIELD(&record, tables, circular);
    C_FIELD(&record, tables, opaque);

    write_typedthrow(&record, tables);
    write_constrains(&record, tables);

    c_field_counted_array(&record, "converts", "nconverts", "converts", tables->nconverts);
    c_field_counted_array(&record, "kinds", "nkinds", "kinds", tables->nkinds);
    c_field_counted_array(&record, "inherits", "ninherits", "inherits", tables->ninherits);
    c_field_counted_array(&record, "twins", "ntwins", "twins", tables->ntwins);
    c_field_counted_array(&record, "conforms", "nconforms", "conforms", tables->nconforms);
    c_field_counted_array(&record, "unfounds", "nunfounds", "unfounds", tables->nunfounds);

    write_requirements(&record, &tables->requirements);

    c_field_counted_array(&record, "synthesizes", "nsynthesizes", "synthesizes",
                          tables->nsynthesizes);
    c_field_counted_array(&record, "suppressions", "nsuppressions", "suppressions",
                          tables->nsuppressions);

    write_rawtype(&record, &tables->rawtype);
    write_membertypes(&record, &tables->membertypes);
    write_stored(&record, &tables->stored);

    C_FIELD(&record, tables, fileonly);
    C_FIELD(&record, tables, fileonly_but);
    C_FIELD(&record, tables, witnessed);
    C_FIELD(&record, tables, witnessed_but);
    C_INLINE_NUMBERS(c_field_open(&record, "rank_by"), tables->rank_by, MSF_SEMA_NBY);
    C_FIELD(&record, tables, nrank_by);
    C_INLINE_NUMBERS(c_field_open(&record, "rank_when"), tables->rank_when, MSF_SEMA_NBY);
    C_INLINE_NUMBERS(c_field_open(&record, "rank_specialized"), tables->rank_specialized,
                     MSF_SEMA_NSPEC);
    C_FIELD(&record, tables, nrank_specialized);
    C_FIELD(&record, tables, rank_shadowed);
    C_FIELD(&record, tables, rank_avoided);
    C_FIELD(&record, tables, rank_disfavored);
    C_INLINE_NUMBERS(c_field_open(&record, "force_phases"), tables->force_phases, MSF_SEMA_NFORCE);
    C_FIELD(&record, tables, nforce_phases);
    C_FIELD(&record, tables, force_ripen_before);
    C_INLINE_NUMBERS(c_field_open(&record, "witness_by"), tables->witness_by, MSF_SEMA_NWITNESS);
    C_FIELD(&record, tables, nwitness_by);
    C_FIELD(&record, tables, moduleonly);
    C_FIELD(&record, tables, moduleonly_unless);
    C_FIELD(&record, tables, rank);

    C_FIELD(&record, tables, again_names);
    C_FIELD(&record, tables, again_named_diag);
    C_FIELD(&record, tables, again_diag);
    C_FIELD(&record, tables, said_node);
    C_FIELD(&record, tables, said_word);
    C_FIELD(&record, tables, nsaid_word);
    C_FIELD(&record, tables, said_version);
    C_FIELD(&record, tables, renamed_word);
    C_FIELD(&record, tables, nrenamed_word);
    C_FIELD(&record, tables, renamed_before);
    C_FIELD(&record, tables, nrenamed_before);
    C_FIELD(&record, tables, renamed_after);
    C_FIELD(&record, tables, nrenamed_after);

    write_exhaustive(&record, &tables->exhaustive);
    write_keypath(&record, &tables->keypath);
    write_initializers(&record, &tables->initializers);
    write_init_calls(&record, &tables->init_calls);
    write_overrides(&record, &tables->overrides);
    write_memberwise(&record, &tables->memberwise);
    write_holds(&record, tables);
    write_effects(&record, tables);
    write_typevalue(&record, &tables->typevalue);
    write_levels(&record, &tables->levels);

    c_field_counted_array(&record, "facts", "nfacts", "facts", tables->nfacts);
    c_field_counted_array(&record, "contexts", "ncontexts", "contexts", tables->ncontexts);
    c_field_counted_array(&record, "checks", "nchecks", "checks", tables->nchecks);
    c_field_counted_array(&record, "clauses", "nclauses", "clauses", tables->nclauses);

    C_FIELD(&record, tables, operators_kind);
    C_FIELD(&record, tables, operator_unfound);
    C_FIELD(&record, tables, unfound_ops);
    C_INLINE_NUMBERS(c_field_open(&record, "unfound_op_diags"), tables->unfound_op_diags, 4);

    C_FIELD(&record, tables, spelled);
    C_FIELD(&record, tables, nones);
    C_FIELD(&record, tables, discards);
    C_FIELD(&record, tables, tops);
    C_FIELD(&record, tables, bottoms);
    C_FIELD(&record, tables, covariants);
    C_FIELD(&record, tables, erases);
    C_FIELD(&record, tables, bridges);
    C_FIELD(&record, tables, implicit_bridges);
    C_FIELD(&record, tables, interconverts);

    write_succeeds(&record, tables);

    C_FIELD(&record, tables, closures);
    C_FIELD(&record, tables, capture_facts);
    C_FIELD(&record, tables, capture_but);
    C_FIELD(&record, tables, all_pointers);
    C_FIELD(&record, tables, pointer_elements);
    C_FIELD(&record, tables, readonly_pointers);
    C_FIELD(&record, tables, dynamic_self_kinds);
    C_FIELD(&record, tables, all_inert_types);
    C_FIELD(&record, tables, all_pack_words);
    C_FIELD(&record, tables, all_sealed_kinds);
    C_FIELD(&record, tables, all_requires_texts);
    C_FIELD(&record, tables, all_conforms_names);
    C_FIELD(&record, tables, enclosing_implicit_names);
    C_FIELD(&record, tables, implied_synth_protocols);
    C_FIELD(&record, tables, all_step_itself);
    C_FIELD(&record, tables, bounds);
    C_FIELD(&record, tables, bounds_unless);
    C_FIELD(&record, tables, equates);
    C_FIELD(&record, tables, equates_by);
    C_FIELD(&record, tables, explicit_protocols);
    C_FIELD(&record, tables, explicit_kinds);

    write_marks(&record, tables);

    write_aot_fields(&record, tables);
    c_field_counted_array(&record, "diags", "ndiags", "diags", tables->ndiags);
    c_field_counted_array(&record, "selectors", "nselectors", "selectors", tables->nselectors);
    c_field_counted_array(&record, "spellings", "nspellings", "spellings", tables->nspellings);
    fputs("text", c_field_open(&record, "text"));
    C_FIELD(&record, tables, ntext);
    c_record_close(&record);
    fputs(";\n", code);
}


void scope_emit(const MsfSemaTables *tables, const char *name, const char *source, FILE *code,
                FILE *header) {
    write_scope_header(name, source, header);

    write_generated_comment(code, name, "_scope.gen.c", source);
    fprintf(code, "#include <stddef.h>\n\n#include \"%s_scope.gen.h\"\n\n", name);

    write_name_arrays(tables, code);
    write_call_arrays(tables, code);
    write_type_kind_arrays(tables, code);
    write_fact_and_check_arrays(tables, code);
    write_conformance_arrays(tables, code);
    write_node_type_arrays(tables, code);
    write_use_and_relation_arrays(tables, code);
    write_diagnostic_and_pattern_arrays(tables, code);
    write_aot_arrays(tables, code);
    write_text_arrays(tables, code);
    write_tables_definition(tables, name, code);
}
