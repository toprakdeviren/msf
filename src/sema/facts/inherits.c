/*
 * inherits.c
 *
 * Invalid supertype inheritance checks (`check_inherits` for `.scope` `inherits` rules) and
 * duplicate same-file protocol conformance checks (`check_again` for `.scope` `again` rules).
 */

#include "internal.h"


/* ============================================================================
 * INVALID SUPERTYPE INHERITANCE (`inherits`)
 * ============================================================================ */

static bool inherits_rule_matches(
    Bind *bind,
    const MsfSemaInherits *rule,
    bool is_extension,
    uint32_t owner_kind,
    uint32_t inherited_name
) {
    if (rule->extension != is_extension ||
        (rule->who.n != 0 &&
         (owner_kind == MSF_SEMA_NO_NAME || !spelled_name(bind, owner_kind, rule->who)))) {
        return false;
    }

    if (rule->nname != 0) {
        return vocab_equals_name(
            bind, bind->rules->inherits_name_vocab[rule - bind->rules->inherits], inherited_name
        );
    }

    uint32_t target_kind = MSF_SEMA_NO_NAME;
    bool is_final = false;
    if (!kind_of_type(bind, inherited_name, &target_kind, &is_final)) {
        return false;
    }
    return rule->final ? is_final : spelled_name(bind, target_kind, rule->what);
}

static uint32_t inherits_diag_token(
    Bind *bind,
    const MsfSemaInherits *rule,
    const TypeKept *kept
) {
    if (rule->past.n == 0) {
        return kept->name_token;
    }

    const MsfParserNode *type_node = node(bind, kept->node);
    uint32_t at_tok = type_node->first;
    for (uint32_t idx = 0; idx < type_node->nkids; idx++) {
        const MsfParserNode *leading = node(bind, kid(bind, type_node, idx));
        if (!selects(bind, rule->past, leading->kind)) {
            break;
        }
        at_tok = leading->end;
    }
    return at_tok;
}

bool check_inherits(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (!bind->closed || bind->rules->ninherits == 0) {
        return true;
    }

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        uint32_t owner_kind = type->kind;
        bool owner_final = false;
        if (type->extends && !kind_of_type(bind, type->name, &owner_kind, &owner_final)) {
            owner_kind = MSF_SEMA_NO_NAME;
        }

        for (uint32_t inh_idx = 0; inh_idx < type->ninherits; inh_idx++) {
            if (bind->inherit_qualified.v[type->inherits + inh_idx]) {
                continue;
            }
            uint32_t inherited_name = out->inherits[type->inherits + inh_idx];

            for (uint32_t rule_idx = 0; rule_idx < bind->rules->ninherits; rule_idx++) {
                const MsfSemaInherits *rule = &bind->rules->inherits[rule_idx];
                if (!inherits_rule_matches(
                        bind,
                        rule,
                        type->extends,
                        owner_kind,
                        inherited_name
                    )) {
                    continue;
                }

                uint32_t at_tok = inherits_diag_token(bind, rule, &bind->type_kept.v[type_idx]);
                APPEND(
                    out,
                    out->diags,
                    out->ndiags,
                    out->diags_cap,
                    (MsfSemaDiag) {
                        rule->diag,
                        at_tok,
                        inherited_name,
                        MSF_SEMA_NO_NAME,
                        MSF_SEMA_NO_NAME,
                    }
                );
                break;
            }
        }
    }
    return true;
}


/* ============================================================================
 * DUPLICATE CONFORMANCE DECLARATIONS (`again`)
 * ============================================================================ */

static uint32_t find_inherited_clause_token(Bind *bind, size_t type_idx, uint32_t inh_idx) {
    const TypeKept *kept = &bind->type_kept.v[type_idx];
    const MsfParserNode *type_node = node(bind, kept->node);
    int32_t mem_rule = msf_sema_chain_first(&bind->rules->by_members, type_node->kind);
    uint32_t clause_id = (mem_rule >= 0 && bind->rules->members[mem_rule].inherits != 0)
        ? kid_in(bind, type_node, bind->rules->members[mem_rule].inherits)
        : UINT32_MAX;
    if (clause_id == UINT32_MAX || inh_idx >= node(bind, clause_id)->nkids) {
        return kept->name_token;
    }

    uint32_t cur_id = kid(bind, node(bind, clause_id), inh_idx);
    while (node(bind, cur_id)->kind != MSF_PARSER_LEAF && node(bind, cur_id)->nkids != 0) {
        cur_id = kid(bind, node(bind, cur_id), node(bind, cur_id)->nkids - 1);
    }
    return node(bind, cur_id)->first;
}

static bool was_inherited_earlier_in_file(
    Bind *bind,
    size_t type_idx,
    uint32_t inherited_name,
    const char *path,
    size_t path_len
) {
    const MsfSemaResult *out = bind->out;
    char earlier_path[256];

    for (size_t earlier_idx = 0; earlier_idx < type_idx; earlier_idx++) {
        if (out->types[earlier_idx].name != out->types[type_idx].name) {
            continue;
        }
        size_t earlier_len = type_path(bind, earlier_idx, earlier_path, sizeof earlier_path);
        if (earlier_len != path_len || memcmp(path, earlier_path, path_len) != 0) {
            continue;
        }
        for (uint32_t idx = 0; idx < out->types[earlier_idx].ninherits; idx++) {
            uint32_t slot = out->types[earlier_idx].inherits + idx;
            if (out->inherits[slot] == inherited_name && !bind->inherit_qualified.v[slot]) {
                return true;
            }
        }
    }
    return false;
}

bool check_again(Bind *bind) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaResult *out = bind->out;
    if (rules->again_diag < 0 && rules->again_named_diag < 0) {
        return true;
    }

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        char path[256];
        size_t path_len = 0;

        for (uint32_t inh_idx = 0; inh_idx < type->ninherits; inh_idx++) {
            uint32_t slot = type->inherits + inh_idx;
            uint32_t inherited_name = out->inherits[slot];
            if (bind->inherit_qualified.v[slot]) {
                continue;
            }
            if (path_len == 0) {
                path_len = type_path(bind, type_idx, path, sizeof path);
            }
            if (!was_inherited_earlier_in_file(bind, type_idx, inherited_name, path, path_len)) {
                continue;
            }

            int16_t diag = spelled_name(bind, inherited_name, rules->again_names)
                ? rules->again_named_diag
                : rules->again_diag;
            uint32_t qualified_name = msf_names_add(
                bind->names,
                (const uint8_t *)path,
                (uint32_t)path_len
            );
            if (diag >= 0) {
                APPEND(
                    out,
                    out->diags,
                    out->ndiags,
                    out->diags_cap,
                    (MsfSemaDiag) {
                        (uint32_t)diag,
                        find_inherited_clause_token(bind, type_idx, inh_idx),
                        qualified_name == UINT32_MAX ? type->name : qualified_name,
                        inherited_name,
                        MSF_SEMA_NO_NAME,
                    }
                );
            }
        }
    }
    return !out->out_of_memory;
}
