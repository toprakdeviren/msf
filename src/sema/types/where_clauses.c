/*
 * where_clauses.c — Generic parameter lists, `where` conditions, and same-type equations.
 *
 * Collects nominal generic parameter slices (`type_parameters`), explicit
 * `where` same-type equations (`types_collect_equates`), primary associated-type
 * equations from `Collection<Int>`-style bounds (`collect_primary_equates`),
 * nominal/extension `where` conformance conditions (`type_conditions`), and
 * declaration-level explicit + implied generic bounds (`decl_conditions`,
 * `implied_bounds_in_decl`).
 */

#include "internal.h"

/* ============================================================================
 * EXPLICIT & PRIMARY ASSOCIATED-TYPE EQUATIONS
 * ============================================================================ */

void types_collect_equates(Bind *bind, const Chains *params) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaResult *out = bind->out;

    for (uint32_t node_id = 0; rules->equates.n && node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF ||
            !node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_EQUATE) ||
            cur_node->nkids < 2) {
            continue;
        }
        bool has_equate_tok = false;
        for (uint32_t tok = cur_node->first; tok < cur_node->end && !has_equate_tok; tok++) {
            has_equate_tok = spelled_as(bind, &bind->tokens[tok], rules->equates_by);
        }
        if (!has_equate_tok) {
            continue;
        }

        uint32_t eq_scope = scope_at(bind, node_id, 0);
        MsfSemaEquate equate = {
            eq_scope,
            types_equated_side(bind, params, eq_scope, kid(bind, cur_node, 0)),
            types_equated_side(bind, params, eq_scope, kid(bind, cur_node, cur_node->nkids - 1)),
        };
        if (equate.left.kind != MSF_SEMA_TY_NONE && equate.right.kind != MSF_SEMA_TY_NONE) {
            PUSH(out, out->equates, out->nequates, out->equates_cap, equate);
        }
    }
}

static void add_primary_equates_from_node(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t param_name,
    int32_t param_decl,
    uint32_t constraint_node
) {
    MsfSemaResult *out = bind->out;
    const MsfParserNode *cur_node = node(bind, constraint_node);
    const MsfSemaTypeOf *rule =
        (cur_node->kind == MSF_PARSER_LEAF) ? NULL : type_rule(bind, constraint_node);
    if (rule && rule->how == MSF_SEMA_TYPE_EACH) {
        for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
            uint32_t kid_id = kid(bind, cur_node, idx);
            if (node(bind, kid_id)->kind != MSF_PARSER_LEAF) {
                add_primary_equates_from_node(
                    bind,
                    params,
                    scope_id,
                    param_name,
                    param_decl,
                    kid_id
                );
            }
        }
        return;
    }

    size_t saved_args = out->ntyargs;
    MsfSemaTy cty = type_node_ty(bind, NULL, constraint_node, 0);
    if (cty.kind == MSF_SEMA_TY_GENERIC_PARAM && cty.implicit_some && bind->opaque_params.n) {
        for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
            if (out->decls[decl_id].node == constraint_node &&
                out->decls[decl_id].parameter &&
                out->decls[decl_id].implicit) {
                cty = out->decls[decl_id].type;
                break;
            }
        }
    }
    if (cty.kind == MSF_SEMA_TY_OPAQUE && cty.nargs == 1) {
        cty = out->tyargs[cty.args];
    }
    if (cty.kind == MSF_SEMA_TY_EXISTENTIAL && cty.nargs == 1) {
        cty = out->tyargs[cty.args];
    }
    if (cty.kind != MSF_SEMA_TY_NOMINAL || !cty.nargs || !type_is_protocol(bind, cty.name)) {
        out->ntyargs = saved_args;
        return;
    }

    U32Buf proto_params = {0};
    uint32_t primary_count = primary_params_of(bind, cty.name, &proto_params);
    const uint32_t *proto_items = u32_buf_cdata(&proto_params);
    MsfSemaTy param_ty = ty_generic_param(param_name, cty.name);
    if (param_decl >= 0) {
        populate_param_identity(bind, (uint32_t)param_decl, &param_ty);
    }

    for (uint32_t idx = 0; idx < cty.nargs && idx < primary_count; idx++) {
        MsfSemaTy rhs = out->tyargs[cty.args + idx];
        if (params) {
            rhs = through_parameters(
                bind,
                params,
                scope_id,
                nested_in_scope(bind, scope_id, rhs),
                0
            );
        }
        if (rhs.kind == MSF_SEMA_TY_NONE) {
            continue;
        }
        MsfSemaTy lhs = ty_make_dependent(
            bind,
            param_ty,
            proto_items[idx],
            MSF_SEMA_NO_NAME,
            cty.name,
            0
        );
        if (lhs.kind == MSF_SEMA_TY_NONE) {
            continue;
        }
        bool duplicate = false;
        for (size_t eq_idx = 0; eq_idx < out->nequates && !duplicate; eq_idx++) {
            if (out->equates[eq_idx].scope == scope_id &&
                ty_same_dependent_path(out->tyargs, out->equates[eq_idx].left, out->tyargs, lhs)) {
                duplicate = true;
            }
        }
        if (!duplicate) {
            PUSH(
                out,
                out->equates,
                out->nequates,
                out->equates_cap,
                ((MsfSemaEquate){scope_id, lhs, rhs})
            );
        }
    }
    u32_buf_free(&proto_params);
}

void collect_primary_equates(Bind *bind) {
    MsfSemaResult *out = bind->out;
    Chains params = {0};
    size_t param_count = 0;
    if (!types_parameters_by_scope(bind, &params, &param_count)) {
        out->out_of_memory = true;
        return;
    }

    for (size_t decl_id = 0; decl_id < out->ndecls && !out->out_of_memory; decl_id++) {
        const MsfDecl *decl = &out->decls[decl_id];
        if (!decl->parameter || decl->typed_node == UINT32_MAX) {
            continue;
        }
        if (!decl->implicit &&
            (decl->typed_node == decl->node || decl->typed_node == bind->parent[decl->node])) {
            continue;
        }
        add_primary_equates_from_node(
            bind,
            &params,
            decl->scope,
            decl->name,
            (int32_t)decl_id,
            decl->typed_node
        );
    }

    for (uint32_t node_id = 0;
         bind->rules->bounds.n && node_id < bind->tree->nnodes && !out->out_of_memory;
         node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF ||
            !node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_BOUND) ||
            cur_node->nkids < 2) {
            continue;
        }
        bool skip = false;
        for (uint32_t tok = cur_node->first; tok < cur_node->end && !skip; tok++) {
            skip = spelled_as(bind, &bind->tokens[tok], bind->rules->bounds_unless);
        }
        if (skip) {
            continue;
        }

        uint32_t leaf = UINT32_MAX;
        bool qualified = false;
        uint32_t param_name = type_node_name(bind, kid(bind, cur_node, 0), &leaf, &qualified);
        if (param_name == MSF_SEMA_NO_NAME || qualified) {
            continue;
        }
        uint32_t req_scope = scope_at(bind, node_id, 0);
        int32_t param_decl = -1;
        for (int32_t cur = (int32_t)req_scope;
             cur >= 0 && param_decl < 0;
             cur = out->scopes[cur].parent) {
            types_parameter_in_scope(bind, &params, cur, param_name, &param_decl);
        }
        add_primary_equates_from_node(
            bind,
            &params,
            req_scope,
            param_name,
            param_decl,
            kid(bind, cur_node, cur_node->nkids - 1)
        );
    }
    chains_free(&params);
}

/* ============================================================================
 * NOMINAL & DECLARATION WHERE-CLAUSE CONDITIONS
 * ============================================================================ */

static bool requirement_of(
    Bind *bind,
    uint32_t node_id,
    MsfSemaCondition *cond_out,
    bool *of_member_out
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t tok = cur_node->first; tok < cur_node->end; tok++) {
        if (spelled_as(bind, &bind->tokens[tok], bind->rules->bounds_unless)) {
            return false;
        }
    }

    uint32_t leaf = UINT32_MAX;
    uint32_t leaves[3];
    bool qualified = false;
    cond_out->name = type_node_name(bind, kid(bind, cur_node, 0), &leaf, &qualified);
    cond_out->bound =
        type_node_name(bind, kid(bind, cur_node, cur_node->nkids - 1), &leaf, &qualified);
    if (cond_out->bound == MSF_SEMA_NO_NAME || qualified) {
        return false;
    }

    *of_member_out = false;
    if (name_leaves(bind, kid(bind, cur_node, 0), leaves, 3) == 2) {
        const MsfLexerToken *head_tok = &bind->tokens[node(bind, leaves[0])->first];
        uint32_t head_name = msf_names_find(bind->names, bind->src + head_tok->pos, head_tok->len);
        const MsfLexerToken *last_tok = &bind->tokens[node(bind, leaves[1])->first];
        if (head_name == UINT32_MAX || head_name != self_name(bind)) {
            return false;
        }
        *of_member_out = true;
        cond_out->name = msf_names_add(bind->names, bind->src + last_tok->pos, last_tok->len);
        return cond_out->name != UINT32_MAX;
    }
    return cond_out->name != MSF_SEMA_NO_NAME;
}

bool type_conditions(Bind *bind) {
    MsfSemaResult *out = bind->out;
    const MsfSemaTables *rules = bind->rules;
    if (!rules->bounds.n || !out->ntypes) {
        return true;
    }

    uint32_t *type_at = new_zeroed_array(bind->tree->nnodes, sizeof *type_at);
    uint32_t *owner_of = new_zeroed_array(bind->tree->nnodes, sizeof *owner_of);
    if (!type_at || !owner_of) {
        free(type_at);
        free(owner_of);
        out->out_of_memory = true;
        return false;
    }

    for (size_t idx = 0; idx < out->ntypes; idx++) {
        type_at[bind->type_kept.v[idx].node] = (uint32_t)idx + 1;
    }
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF ||
            !node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_BOUND) ||
            cur_node->nkids < 2) {
            continue;
        }
        uint32_t anc = bind->parent[node_id];
        while (anc != UINT32_MAX && bind->opened[anc] < 0 && !type_at[anc]) {
            anc = bind->parent[anc];
        }
        if (anc != UINT32_MAX && type_at[anc]) {
            owner_of[node_id] = type_at[anc];
        }
    }

    uint32_t *first = new_zeroed_array(out->ntypes + 1, sizeof *first);
    uint32_t *order = new_zeroed_array(bind->tree->nnodes + 1, sizeof *order);
    if (!first || !order) {
        free(type_at);
        free(owner_of);
        free(first);
        free(order);
        out->out_of_memory = true;
        return false;
    }

    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        if (owner_of[node_id]) {
            first[owner_of[node_id]]++;
        }
    }
    for (size_t idx = 1; idx <= out->ntypes; idx++) {
        first[idx] += first[idx - 1];
    }
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        if (owner_of[node_id]) {
            order[first[owner_of[node_id] - 1]++] = node_id;
        }
    }
    for (size_t idx = out->ntypes; idx > 0; idx--) {
        first[idx] = first[idx - 1];
    }
    first[0] = 0;

    for (size_t idx = 0; idx < out->ntypes; idx++) {
        for (int member_pass = 0; member_pass < 2; member_pass++) {
            uint32_t from = (uint32_t)out->nconditions;
            for (uint32_t ord = first[idx]; ord < first[idx + 1]; ord++) {
                MsfSemaCondition cond;
                bool of_member = false;
                if (requirement_of(bind, order[ord], &cond, &of_member) &&
                    of_member == (member_pass == 1)) {
                    PUSH(out, out->conditions, out->nconditions, out->conditions_cap, cond);
                }
            }
            if (member_pass) {
                out->types[idx].member_conditions = from;
                out->types[idx].nmember_conditions = (uint32_t)out->nconditions - from;
            } else {
                out->types[idx].conditions = from;
                out->types[idx].nconditions = (uint32_t)out->nconditions - from;
            }
        }
    }

    free(type_at);
    free(owner_of);
    free(first);
    free(order);
    return !out->out_of_memory;
}

static uint32_t parameter_constraints(Bind *bind, const MsfDecl *param_decl, U32Buf *names) {
    u32_buf_clear(names);
    U32Buf raw = {0};
    uint32_t count = each_type_names_buf(bind, param_decl->typed_node, &raw);
    const MsfSemaTyped *rule =
        (param_decl->typed_node != UINT32_MAX) ? typed_rule(bind, param_decl) : NULL;
    if (!count && rule != NULL && rule->bound != 0) {
        uint32_t bound_holder = kid_in(bind, node(bind, param_decl->typed_node), rule->bound);
        if (bound_holder != UINT32_MAX) {
            const MsfParserNode *holder_node = node(bind, bound_holder);
            for (uint32_t idx = 0; idx < holder_node->nkids && !bind->out->out_of_memory; idx++) {
                uint32_t cand = kid(bind, holder_node, idx);
                if (word_leaf(bind, cand) || names_no_type(bind, cand)) {
                    continue;
                }
                if (!each_type_names_buf(bind, cand, &raw)) {
                    uint32_t leaf = UINT32_MAX;
                    bool qualified = false;
                    uint32_t nm = type_node_name(bind, cand, &leaf, &qualified);
                    if (nm != MSF_SEMA_NO_NAME && nm != param_decl->name) {
                        u32_buf_push(&raw, nm, &bind->out->out_of_memory);
                    }
                }
            }
            count = raw.count;
        }
    }
    if (!count) {
        MsfSemaTy own = param_decl->type;
        if (own.kind == MSF_SEMA_TY_METATYPE && own.nargs == 1) {
            own = bind->out->tyargs[own.args];
        }
        if ((own.kind == MSF_SEMA_TY_NOMINAL || own.kind == MSF_SEMA_TY_EXISTENTIAL) &&
            own.name != MSF_SEMA_NO_NAME && own.name != param_decl->name) {
            u32_buf_push(&raw, own.name, &bind->out->out_of_memory);
        } else if (own.kind == MSF_SEMA_TY_GENERIC_PARAM && own.bound != MSF_SEMA_NO_NAME) {
            u32_buf_push(&raw, own.bound, &bind->out->out_of_memory);
        }
    }

    U32Buf found = {0};
    uint32_t found_count = where_bounds_buf(bind, param_decl->scope, param_decl->name, &found);
    const uint32_t *found_items = u32_buf_cdata(&found);
    for (uint32_t idx = 0; idx < found_count && !bind->out->out_of_memory; idx++) {
        u32_buf_push(&raw, found_items[idx], &bind->out->out_of_memory);
    }

    const uint32_t *raw_items = u32_buf_cdata(&raw);
    for (uint32_t idx = 0; idx < raw.count && !bind->out->out_of_memory; idx++) {
        bool seen = (raw_items[idx] == MSF_SEMA_NO_NAME || raw_items[idx] == param_decl->name);
        const uint32_t *kept_items = u32_buf_cdata(names);
        for (uint32_t k = 0; k < names->count && !seen; k++) {
            seen = (kept_items[k] == raw_items[idx]);
        }
        if (!seen) {
            u32_buf_push(names, raw_items[idx], &bind->out->out_of_memory);
        }
    }

    u32_buf_free(&found);
    u32_buf_free(&raw);
    return names->count;
}

static void push_unique_bound(
    Bind *bind,
    U32Buf *bounds,
    uint32_t param_name,
    uint32_t bound
) {
    if (bound == MSF_SEMA_NO_NAME || bound == UINT32_MAX || bound == param_name) {
        return;
    }
    const uint32_t *items = u32_buf_cdata(bounds);
    for (uint32_t idx = 0; idx < bounds->count; idx++) {
        if (items[idx] == bound) {
            return;
        }
    }
    u32_buf_push(bounds, bound, &bind->out->out_of_memory);
}

static void nominal_param_bounds(
    Bind *bind,
    uint32_t nom_name,
    uint32_t arg_count,
    uint32_t arg_idx,
    uint32_t caller_param,
    U32Buf *bounds
) {
    U32Buf gparams = {0};
    uint32_t param_count = context_params_of(bind, nom_name, arg_count, &gparams);
    if (arg_idx >= param_count) {
        u32_buf_free(&gparams);
        return;
    }
    uint32_t target_param = u32_buf_cdata(&gparams)[arg_idx];
    u32_buf_free(&gparams);

    const MsfSemaResult *out = bind->out;
    for (size_t idx = 0; idx < out->ntypes; idx++) {
        const MsfSemaType *type = &out->types[idx];
        if (type->extends || type->name != nom_name) {
            continue;
        }
        if (type->decl < out->ndecls) {
            const MsfDecl *type_decl = &out->decls[type->decl];
            for (uint32_t c_idx = 0; c_idx < type_decl->nconditions; c_idx++) {
                const MsfSemaCondition *cond = &out->conditions[type_decl->conditions + c_idx];
                if (cond->name == target_param) {
                    push_unique_bound(bind, bounds, caller_param, cond->bound);
                }
            }
        }
        for (uint32_t c_idx = 0; c_idx < type->nconditions; c_idx++) {
            const MsfSemaCondition *cond = &out->conditions[type->conditions + c_idx];
            if (cond->name == target_param) {
                push_unique_bound(bind, bounds, caller_param, cond->bound);
            }
        }
        if (type->own >= 0) {
            for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
                const MsfDecl *pd = &out->decls[decl_id];
                if (!pd->parameter || pd->scope != (uint32_t)type->own ||
                    pd->name != target_param) {
                    continue;
                }
                U32Buf pnames = {0};
                parameter_constraints(bind, pd, &pnames);
                for (uint32_t k = 0; k < pnames.count; k++) {
                    push_unique_bound(bind, bounds, caller_param, u32_buf_cdata(&pnames)[k]);
                }
                u32_buf_free(&pnames);
            }
        }
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_nom = in_module(bind, mod_idx, nom_name);
        uint32_t mod_param = in_module(bind, mod_idx, target_param);
        if (mod_nom == UINT32_MAX || mod_param == UINT32_MAX) {
            continue;
        }
        for (int32_t idx = chain(&module->types_by_name, mod_nom);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (mod_type->extends) {
                continue;
            }
            if (mod_type->decl_where != MSF_DECL_NONE) {
                const ModuleDecl *type_decl =
                    (mod_type->decl_where == MSF_DECL_TOP)
                        ? &module->top.v[mod_type->decl]
                        : &module->members.v[mod_type->decl];
                for (uint32_t c_idx = 0; c_idx < type_decl->nconditions; c_idx++) {
                    const MsfSemaCondition *cond =
                        &module->conditions.v[type_decl->conditions + c_idx];
                    if (cond->name == mod_param) {
                        uint32_t bound =
                            msf_names_add_from(bind->names, &module->names, cond->bound);
                        push_unique_bound(bind, bounds, caller_param, bound);
                    }
                }
            }
            for (uint32_t c_idx = 0; c_idx < mod_type->nconditions; c_idx++) {
                const MsfSemaCondition *cond =
                    &module->conditions.v[mod_type->conditions + c_idx];
                if (cond->name == mod_param) {
                    uint32_t bound = msf_names_add_from(bind->names, &module->names, cond->bound);
                    push_unique_bound(bind, bounds, caller_param, bound);
                }
            }
            for (uint32_t g_idx = 0; g_idx < mod_type->ngenerics; g_idx++) {
                const ModuleDecl *gen_decl =
                    &module->members.v[mod_type->members + mod_type->nmembers + g_idx];
                if (gen_decl->name != mod_param || !msf_sema_ty_is_metatype(gen_decl->type)) {
                    continue;
                }
                MsfSemaTy inner = msf_sema_ty_inner(module->tyargs.v, gen_decl->type);
                if (inner.bound != MSF_SEMA_NO_NAME) {
                    uint32_t bound = msf_names_add_from(bind->names, &module->names, inner.bound);
                    push_unique_bound(bind, bounds, caller_param, bound);
                }
            }
        }
    }
}

static void collect_implied_ty_bounds(
    Bind *bind,
    MsfSemaTy type,
    uint32_t param_name,
    U32Buf *bounds,
    int depth
) {
    if (depth > TYPE_DEPTH || !ty_is_resolved(type)) {
        return;
    }
    if (type.kind == MSF_SEMA_TY_NOMINAL && type.nargs > 0) {
        for (uint32_t idx = 0; idx < type.nargs; idx++) {
            MsfSemaTy arg = bind->out->tyargs[type.args + idx];
            if (!arg.nargs &&
                (arg.kind == MSF_SEMA_TY_GENERIC_PARAM || arg.kind == MSF_SEMA_TY_NOMINAL) &&
                arg.name == param_name) {
                nominal_param_bounds(bind, type.name, type.nargs, idx, param_name, bounds);
            }
        }
    }
    for (uint32_t idx = 0; idx < type.nargs; idx++) {
        collect_implied_ty_bounds(
            bind,
            bind->out->tyargs[type.args + idx],
            param_name,
            bounds,
            depth + 1
        );
    }
}

void implied_bounds_in_decl(
    Bind *bind,
    uint32_t decl_idx,
    uint32_t param_name,
    U32Buf *bounds
) {
    const MsfSemaResult *out = bind->out;
    if (decl_idx >= out->ndecls) {
        return;
    }
    const MsfDecl *decl = &out->decls[decl_idx];
    collect_implied_ty_bounds(bind, decl->type, param_name, bounds, 0);
    if (decl->sig != MSF_SEMA_NO_NAME) {
        for (uint32_t idx = 0; idx < decl->nsig; idx++) {
            collect_implied_ty_bounds(
                bind,
                out->sigs[decl->sig + idx].type,
                param_name,
                bounds,
                0
            );
        }
    }
}

bool decl_conditions(Bind *bind) {
    MsfSemaResult *out = bind->out;
    int32_t *owner = malloc((out->nscopes + 1) * sizeof *owner);
    uint32_t *head = new_zeroed_array(out->nscopes + 1, sizeof *head);
    uint32_t *next = new_zeroed_array(out->ndecls + 1, sizeof *next);
    if (!owner || !head || !next) {
        free(owner);
        free(head);
        free(next);
        out->out_of_memory = true;
        return false;
    }

    for (size_t scope = 0; scope < out->nscopes; scope++) {
        owner[scope] = -1;
    }
    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        if (out->decls[decl_id].own >= 0) {
            owner[out->decls[decl_id].own] = (int32_t)decl_id;
        }
    }
    for (size_t p_idx = out->ndecls; p_idx-- > 0;) {
        const MsfDecl *pdecl = &out->decls[p_idx];
        if (pdecl->parameter &&
            (!pdecl->implicit || pdecl->typed_node != UINT32_MAX) &&
            owner[pdecl->scope] >= 0) {
            next[p_idx] = head[pdecl->scope];
            head[pdecl->scope] = (uint32_t)p_idx + 1;
        }
    }

    U32Buf names = {0};
    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        out->decls[decl_id].conditions = (uint32_t)out->nconditions;
        uint32_t first_param =
            (out->decls[decl_id].own >= 0) ? head[out->decls[decl_id].own] : 0;
        for (uint32_t cur = first_param; cur; cur = next[cur - 1]) {
            uint32_t param_name = out->decls[cur - 1].name;
            parameter_constraints(bind, &out->decls[cur - 1], &names);
            implied_bounds_in_decl(bind, (uint32_t)decl_id, param_name, &names);
            const uint32_t *items = u32_buf_cdata(&names);
            for (uint32_t idx = 0; idx < names.count; idx++) {
                MsfSemaCondition cond = {param_name, items[idx]};
                PUSH(out, out->conditions, out->nconditions, out->conditions_cap, cond);
            }
        }
        const MsfDecl *self_decl = &out->decls[decl_id];
        if (first_param == 0 && self_decl->parameter && self_decl->own < 0 &&
            !self_decl->implicit && self_decl->typed_node != UINT32_MAX &&
            owner[self_decl->scope] < 0) {
            parameter_constraints(bind, self_decl, &names);
            const uint32_t *items = u32_buf_cdata(&names);
            for (uint32_t idx = 0; idx < names.count; idx++) {
                MsfSemaCondition cond = {self_decl->name, items[idx]};
                PUSH(out, out->conditions, out->nconditions, out->conditions_cap, cond);
            }
        }
        out->decls[decl_id].nconditions =
            (uint32_t)out->nconditions - out->decls[decl_id].conditions;
    }

    u32_buf_free(&names);
    free(owner);
    free(head);
    free(next);
    return !out->out_of_memory;
}

/* ============================================================================
 * NOMINAL GENERIC & PRIMARY ASSOCIATED-TYPE PARAMETER LISTS
 * ============================================================================ */

bool type_parameters(Bind *bind) {
    MsfSemaResult *out = bind->out;
    for (size_t idx = 0; idx < out->ntypes; idx++) {
        uint32_t around = bind->parent[bind->type_kept.v[idx].node];
        out->types[idx].nested =
            around != UINT32_MAX &&
            scope_at(bind, around, 0) != 0 &&
            bind->type_kept.v[idx].local == UINT32_MAX;
    }

    uint32_t *count = new_zeroed_array(out->ntypes, sizeof *count);
    if (!count) {
        out->out_of_memory = true;
        return false;
    }

    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        const MsfDecl *decl = &out->decls[decl_id];
        int32_t type_idx =
            (decl->scope < out->nscopes && !decl->implicit && decl->parameter)
                ? bind->scope_kept.v[decl->scope].type_around
                : -1;
        if (type_idx >= 0) {
            count[type_idx]++;
        }
    }

    int16_t primary_kind = bind->rules->requirements.primary;
    for (size_t idx = 0; primary_kind >= 0 && idx < out->ntypes; idx++) {
        if (out->types[idx].extends) {
            continue;
        }
        const MsfParserNode *type_node = node(bind, bind->type_kept.v[idx].node);
        for (uint32_t k_idx = 0; k_idx < type_node->nkids; k_idx++) {
            const MsfParserNode *pk_node = node(bind, kid(bind, type_node, k_idx));
            if (pk_node->kind != primary_kind) {
                continue;
            }
            for (uint32_t p_idx = 0; p_idx < pk_node->nkids; p_idx++) {
                uint32_t nm = MSF_SEMA_NO_NAME;
                if (name_leaf(bind, kid(bind, pk_node, p_idx), &nm)) {
                    count[idx]++;
                }
            }
        }
    }

    size_t total = out->nparams;
    for (size_t idx = 0; idx < out->ntypes; idx++) {
        out->types[idx].params = (uint32_t)total;
        out->types[idx].nparams = 0;
        total += count[idx];
    }
    free(count);

    if (total > out->params_cap) {
        size_t cap = total ? total : 1;
        uint32_t *grown = realloc(out->params, cap * sizeof *grown);
        if (!grown) {
            out->out_of_memory = true;
            return false;
        }
        out->params = grown;
        out->params_cap = cap;
    } else if (!out->params) {
        out->params = new_array(1, sizeof *out->params);
        if (!out->params) {
            out->out_of_memory = true;
            return false;
        }
        out->params_cap = 1;
    }
    out->nparams = total;

    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        const MsfDecl *decl = &out->decls[decl_id];
        int32_t type_idx =
            (decl->scope < out->nscopes && !decl->implicit && decl->parameter)
                ? bind->scope_kept.v[decl->scope].type_around
                : -1;
        if (type_idx >= 0) {
            MsfSemaType *type = &out->types[type_idx];
            out->params[type->params + type->nparams++] = decl->name;
        }
    }

    for (size_t idx = 0; primary_kind >= 0 && idx < out->ntypes; idx++) {
        if (out->types[idx].extends) {
            continue;
        }
        const MsfParserNode *type_node = node(bind, bind->type_kept.v[idx].node);
        for (uint32_t k_idx = 0; k_idx < type_node->nkids; k_idx++) {
            const MsfParserNode *pk_node = node(bind, kid(bind, type_node, k_idx));
            if (pk_node->kind != primary_kind) {
                continue;
            }
            for (uint32_t p_idx = 0; p_idx < pk_node->nkids; p_idx++) {
                uint32_t nm = MSF_SEMA_NO_NAME;
                if (name_leaf(bind, kid(bind, pk_node, p_idx), &nm)) {
                    MsfSemaType *type = &out->types[idx];
                    out->params[type->params + type->nparams++] = nm;
                }
            }
        }
    }
    return true;
}
