/*
 * unfound.c
 *
 * Unresolved reference and self-import diagnostics (`check_unfound` for `.scope` `unfound`
 * rules): reports unresolved names when the import universe is closed, or records
 * `MSF_SEMA_UNKNOWN_UNFOUND` / `MSF_SEMA_UNKNOWN_OPEN` when imports or Clang overlays are open.
 */

#include "internal.h"


static bool is_extended_without_primary_decl(Bind *bind, const uint8_t *text, uint32_t length) {
    uint8_t copy[256];
    if (length > sizeof copy) {
        return false;
    }
    memcpy(copy, text, length);

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t in_table = msf_names_find(&module->names, copy, length);
        for (int32_t idx = in_table == UINT32_MAX ? -1 : chain(&module->types_by_name, in_table);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            if (module->types.v[idx].extends && !module->types.v[idx].nested) {
                return true;
            }
        }
    }
    return false;
}

static bool is_excepted_spelling(const Bind *bind, const MsfSemaUnfound *rule, uint32_t name) {
    return spelled_in(bind, rule->except, name);
}

static void unfound_rule_range(const Bind *bind, uint32_t leaf_id, uint32_t *start, uint32_t *end) {
    int32_t parent_kind = node(bind, bind->parent[leaf_id])->kind;
    if (parent_kind >= 0 && (uint32_t)parent_kind + 1 < bind->rules->nunfound_offs) {
        *start = bind->rules->unfound_offs[parent_kind];
        *end = bind->rules->unfound_offs[parent_kind + 1];
    } else {
        *start = 0;
        *end = 0;
    }
}

static bool imports_own_module(
    Bind *bind,
    const MsfSemaUnfound *rule,
    const MsfSemaRef *ref
) {
    if (rule->own < 0 ||
        !rule->modules ||
        bind->module == NULL ||
        bind->module->name == NULL ||
        kid(bind, node(bind, bind->parent[ref->leaf]), 0) != ref->leaf) {
        return false;
    }

    uint32_t length = 0;
    uint32_t at_nodes[MSF_SEMA_MAX_FLAGS];
    const uint8_t *text = msf_names_text(bind->names, ref->name, &length);
    return text != NULL &&
           same_bytes(
               (const char *)text,
               length,
               bind->module->name,
               strlen(bind->module->name)
           ) &&
           !(msf_sema_flags_any(rule->unless) &&
             msf_sema_flags_some(flags_at(bind, ref->leaf, rule->unless, at_nodes), rule->unless));
}

bool check_unfound(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (!bind->closed && bind->module != NULL) {
        note_unknown(out, MSF_SEMA_UNKNOWN_OPEN, 0, MSF_SEMA_NO_NAME);
    }
    if (bind->module == NULL || bind->rules->nunfounds == 0) {
        return true;
    }

    for (size_t ref_idx = 0; ref_idx < out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &out->refs[ref_idx];
        if (ref->leaf == UINT32_MAX || bind->parent[ref->leaf] == UINT32_MAX) {
            continue;
        }

        uint32_t start = 0;
        uint32_t end = 0;
        unfound_rule_range(bind, ref->leaf, &start, &end);

        bool reported_own = false;
        for (uint32_t idx = start; idx < end; idx++) {
            const MsfSemaUnfound *rule = &bind->rules->unfounds[bind->rules->unfound_rules[idx]];
            if (!imports_own_module(bind, rule, ref)) {
                continue;
            }
            uint32_t mod_name = msf_names_add(
                bind->names,
                (const uint8_t *)bind->module->name,
                (uint32_t)strlen(bind->module->name)
            );
            if (mod_name == UINT32_MAX) {
                out->out_of_memory = true;
                return false;
            }
            APPEND(
                out,
                out->diags,
                out->ndiags,
                out->diags_cap,
                (MsfSemaDiag) {
                    (uint32_t)rule->own,
                    ref->token,
                    ref->name,
                    mod_name,
                    MSF_SEMA_NO_NAME,
                }
            );
            reported_own = true;
            break;
        }
        if (reported_own || ref->count != 0) {
            continue;
        }

        uint32_t length = 0;
        const uint8_t *text = msf_names_text(bind->names, ref->name, &length);
        bool saw_unknown = false;
        bool diagnosed = false;

        for (uint32_t idx = start; idx < end; idx++) {
            const MsfSemaUnfound *rule = &bind->rules->unfounds[bind->rules->unfound_rules[idx]];
            if (rule->modules && kid(bind, node(bind, bind->parent[ref->leaf]), 0) != ref->leaf) {
                break;
            }
            if (rule->diag < 0 || is_excepted_spelling(bind, rule, ref->name)) {
                continue;
            }

            uint32_t at_nodes[MSF_SEMA_MAX_FLAGS];
            if (msf_sema_flags_any(rule->unless) &&
                msf_sema_flags_some(flags_at(bind, ref->leaf, rule->unless, at_nodes),
                                    rule->unless)) {
                saw_unknown = true;
                continue;
            }

            bool world_known = rule->modules ? bind->modules_known : bind->closed;
            if (!world_known ||
                ref->open ||
                is_extended_without_primary_decl(bind, text, length)) {
                saw_unknown = true;
                break;
            }

            APPEND(
                out,
                out->diags,
                out->ndiags,
                out->diags_cap,
                (MsfSemaDiag) {
                    (uint32_t)rule->diag,
                    ref->token,
                    ref->name,
                    MSF_SEMA_NO_NAME,
                    MSF_SEMA_NO_NAME,
                }
            );
            diagnosed = true;
            break;
        }

        if (!diagnosed && saw_unknown) {
            note_unknown(out, MSF_SEMA_UNKNOWN_UNFOUND, ref->token, ref->name);
        }
    }
    return true;
}
