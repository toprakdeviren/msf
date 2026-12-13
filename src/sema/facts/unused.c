/*
 * unused.c
 *
 * Unused generic type parameter and scoped declaration checks (`check_unused` for `.scope`
 * `unused` rules): reports declarations whose enclosing `in` node contains neither a non-excepted
 * reference nor a `where` same-type (`equates`) clause that determines the parameter from another
 * generic parameter or `Self`.
 */

#include "internal.h"


static bool token_is_in_field(
    const Bind *bind,
    const MsfParserNode *owner_node,
    uint16_t field,
    uint32_t token
) {
    uint32_t child_id = field != 0 ? kid_in(bind, owner_node, field) : UINT32_MAX;
    return child_id != UINT32_MAX &&
           token >= node(bind, child_id)->first &&
           token < node(bind, child_id)->end;
}

static bool decl_used_in_owner(
    Bind *bind,
    const MsfSemaUnused *rule,
    const MsfParserNode *owner_node,
    uint32_t decl_idx
) {
    const MsfSemaResult *out = bind->out;
    for (size_t ref_idx = 0; ref_idx < out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &out->refs[ref_idx];
        if (ref->token < owner_node->first ||
            ref->token >= owner_node->end ||
            ref->name != out->decls[decl_idx].name ||
            token_is_in_field(bind, owner_node, rule->determined, ref->token)) {
            continue;
        }

        bool is_excepted = false;
        for (uint32_t idx = 0; idx < rule->except.n && !is_excepted; idx++) {
            uint16_t except_field = bind->rules->selectors[rule->except.at + idx].id;
            is_excepted = token_is_in_field(bind, owner_node, except_field, ref->token);
        }
        for (uint32_t idx = 0; idx < ref->count && !is_excepted; idx++) {
            if (out->targets[ref->first + idx] == decl_idx) {
                return true;
            }
        }
    }
    return false;
}

static uint32_t index_in_qualified_type_path(const Bind *bind, uint32_t leaf_id) {
    uint32_t parent_id = bind->parent[leaf_id];
    const MsfSemaTypeOf *rule = parent_id == UINT32_MAX ? NULL : type_rule(bind, parent_id);
    if (rule == NULL || rule->how != MSF_SEMA_TYPE_LAST) {
        return UINT32_MAX;
    }

    uint32_t place = 0;
    uint32_t name_count = 0;
    const MsfParserNode *path_node = node(bind, parent_id);
    for (uint32_t idx = 0; idx < path_node->nkids; idx++) {
        uint32_t child_id = kid(bind, path_node, idx);
        if (child_id == leaf_id) {
            place = name_count;
        }
        if (node(bind, child_id)->kind == MSF_PARSER_LEAF && is_name(bind, child_id)) {
            name_count++;
        }
    }
    return name_count > 1 ? place : UINT32_MAX;
}

static bool is_same_type_requirement(const Bind *bind, const MsfParserNode *req_node) {
    if (!node_has_kind_flag(bind, req_node->kind, MSF_SEMA_NK_EQUATE)) {
        return false;
    }
    for (uint32_t tok_idx = req_node->first; tok_idx < req_node->end; tok_idx++) {
        if (spelled_as(bind, &bind->tokens[tok_idx], bind->rules->equates_by)) {
            return true;
        }
    }
    return false;
}

static bool decl_determined_in_where(
    Bind *bind,
    const MsfSemaUnused *rule,
    const MsfParserNode *owner_node,
    uint32_t decl_idx,
    const uint32_t *leaf_at,
    uint32_t token_count
) {
    const MsfSemaResult *out = bind->out;
    uint32_t field_id = rule->determined != 0
        ? kid_in(bind, owner_node, rule->determined)
        : UINT32_MAX;
    if (field_id == UINT32_MAX) {
        return false;
    }

    const MsfParserNode *where_node = node(bind, field_id);
    for (uint32_t idx = 0; idx < where_node->nkids; idx++) {
        const MsfParserNode *req_node = node(bind, kid(bind, where_node, idx));
        if (!is_same_type_requirement(bind, req_node)) {
            continue;
        }

        bool names_decl = false;
        bool names_determiner = false;
        for (size_t ref_idx = 0; ref_idx < out->nrefs; ref_idx++) {
            const MsfSemaRef *ref = &out->refs[ref_idx];
            uint32_t leaf_id = ref->token < token_count ? leaf_at[ref->token] : UINT32_MAX;
            if (ref->token < req_node->first ||
                ref->token >= req_node->end ||
                leaf_id == UINT32_MAX) {
                continue;
            }

            uint32_t target = ref->count != 0 ? out->targets[ref->first] : MSF_SEMA_OUTSIDE;
            if (target != MSF_SEMA_OUTSIDE && msf_sema_is_place(target)) {
                uint32_t file_decl = local_decl(bind, target);
                if (file_decl != UINT32_MAX) {
                    target = file_decl;
                }
            }

            uint32_t path_pos = index_in_qualified_type_path(bind, leaf_id);
            if (target == decl_idx && path_pos == UINT32_MAX) {
                names_decl = true;
            } else if (target != decl_idx &&
                       (path_pos == UINT32_MAX || path_pos == 0) &&
                       (target == MSF_SEMA_OUTSIDE ||
                        (!msf_sema_is_place(target) && out->decls[target].implicit) ||
                        (!msf_sema_is_place(target) &&
                         bind->parent[out->decls[target].node] != UINT32_MAX &&
                         node(bind, bind->parent[out->decls[target].node])->kind == rule->node))) {
                names_determiner = true;
            }
        }
        if (names_decl && names_determiner) {
            return true;
        }
    }
    return false;
}

static const MsfSemaUnused *find_unused_rule_for_decl(
    const Bind *bind,
    const MsfDecl *decl,
    uint32_t *owner_node_out
) {
    uint32_t maker_id = decl->implicit ? UINT32_MAX : bind->parent[decl->node];
    int32_t rule_idx = maker_id == UINT32_MAX
        ? -1
        : msf_sema_chain_first(&bind->rules->by_unused, node(bind, maker_id)->kind);

    for (; rule_idx >= 0; rule_idx = bind->rules->by_unused.next[rule_idx]) {
        const MsfSemaUnused *rule = &bind->rules->unuseds[rule_idx];
        uint32_t owner_id = bind->parent[maker_id];
        while (owner_id != UINT32_MAX && !selects(bind, rule->in, node(bind, owner_id)->kind)) {
            owner_id = bind->parent[owner_id];
        }
        *owner_node_out = owner_id;
        if (owner_id != UINT32_MAX) {
            return rule;
        }
    }
    *owner_node_out = UINT32_MAX;
    return NULL;
}

bool check_unused(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (bind->rules->nunuseds == 0) {
        return true;
    }

    uint32_t token_count = 0;
    const uint32_t *leaf_at = leaves_by_token(bind, &token_count);
    if (leaf_at == NULL) {
        return false;
    }

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        uint32_t owner_id = UINT32_MAX;
        const MsfSemaUnused *rule = find_unused_rule_for_decl(
            bind,
            &out->decls[decl_idx],
            &owner_id
        );
        if (rule == NULL ||
            decl_used_in_owner(bind, rule, node(bind, owner_id), (uint32_t)decl_idx) ||
            decl_determined_in_where(
                bind,
                rule,
                node(bind, owner_id),
                (uint32_t)decl_idx,
                leaf_at,
                token_count
            )) {
            continue;
        }

        PUSH(
            out,
            out->diags,
            out->ndiags,
            out->diags_cap,
            ((MsfSemaDiag) {
                rule->diag,
                out->decls[decl_idx].token,
                out->decls[decl_idx].name,
                MSF_SEMA_NO_NAME,
                MSF_SEMA_NO_NAME,
            })
        );
    }

    return !out->out_of_memory;
}
