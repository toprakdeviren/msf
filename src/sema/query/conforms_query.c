/*
 * conforms_query.c
 *
 * Read-only structural and nominal conformance dispatcher (`msf_sema_conforms`,
 * `conforms_query_ty`, `conforms_query_name`).
 *
 * Dispatches structural types (optionals, functions, tuples, metatypes, opaques, existentials,
 * generic parameters, dependent members, and nominal types) across both bind-time checks
 * (`ctx->bind != NULL`) and post-bind public queries (`ctx->bind == NULL`), delegating clause
 * evaluation and protocol-graph reachability to `query/conforms_clauses.c`.
 */

#include "internal.h"


/* ============================================================
 * POST-BIND CLOSED-WORLD NOMINAL CONFORMANCE
 * ============================================================ */

static int nominal_conforms_closed(
    const QueryCtx *ctx,
    TextSlice name,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    SemaNameRef proto_ref,
    int depth
) {
    const MsfSemaResult *result = ctx->result;
    TextSlice proto = query_resolve_ref(ctx, proto_ref);
    if (depth > ctx->max_depth) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    for (size_t idx = 0; idx < result->nconformances; idx++) {
        const MsfSemaConformance *conf = &result->conformances[idx];
        if (conf->type >= result->ntypes) {
            continue;
        }
        const MsfSemaType *type = &result->types[conf->type];
        if (same_slice(query_slice_for_ctx(ctx, result->names, type->name), name) &&
            same_slice(query_slice_for_ctx(ctx, result->names, conf->protocol), proto) &&
            type->nconditions == 0 &&
            type->nmember_conditions == 0 &&
            !query_file_type_has_equates(result, type)) {
            return MSF_SEMA_CONFORMS_YES;
        }
    }

    SliceBuf params = { 0 };
    uint32_t nparams = nargs != 0 ? query_type_generic_params(ctx, name, &params) : 0;
    const TextSlice *param_items = slice_buf_data(&params);
    bool found = false;
    bool any_unknown = false;
    bool only_bare = true;
    int answer = MSF_SEMA_CONFORMS_NO;

    for (size_t type_idx = 0; type_idx < result->ntypes; type_idx++) {
        const MsfSemaType *type = &result->types[type_idx];
        if (!same_slice(query_slice_for_ctx(ctx, result->names, type->name), name)) {
            continue;
        }

        found = true;
        only_bare = false;

        if (!type->extends && type->kind != MSF_SEMA_NO_NAME) {
            TextSlice kind = query_slice_for_ctx(ctx, result->names, type->kind);

            for (uint32_t idx = 0; idx < ctx->rules->nimplied_synthesizes; idx++) {
                const MsfSemaSynthesizes *syn =
                    &ctx->rules->synthesizes[ctx->rules->implied_synthesizes[idx]];
                if (!slice_in_list(ctx->rules, syn->kinds, kind) ||
                    (syn->with >= 0 && !msf_sema_facts_has(type->facts, (unsigned)syn->with))) {
                    continue;
                }

                for (uint32_t p_idx = 0; p_idx < syn->protocols.n; p_idx++) {
                    TextSlice syn_proto = query_resolve_ref(
                        ctx,
                        name_ref_spelling(ctx->rules, syn->protocols, p_idx)
                    );
                    if (query_name_reaches(ctx, syn_proto, proto, depth + 1) !=
                        MSF_SEMA_CONFORMS_YES) {
                        continue;
                    }
                    if (!syn->members && syn->when == MSF_SEMA_SYNTH_ALWAYS) {
                        answer = MSF_SEMA_CONFORMS_YES;
                        goto done;
                    }
                    if (!syn->members && syn->when == MSF_SEMA_SYNTH_NOT_HAS) {
                        bool has_payload = false;
                        for (size_t d_idx = 0; d_idx < result->ndecls && !has_payload; d_idx++) {
                            const MsfDecl *decl = &result->decls[d_idx];
                            has_payload =
                                !decl->implicit &&
                                decl->scope == (uint32_t)type->scope &&
                                decl->typed >= 0 &&
                                ctx->rules->typeds[decl->typed].node == syn->has &&
                                decl->sig != MSF_SEMA_NO_NAME &&
                                decl->nsig > 0;
                        }
                        if (!has_payload) {
                            answer = MSF_SEMA_CONFORMS_YES;
                            goto done;
                        }
                        continue;
                    }
                    any_unknown = true;
                }
            }
        }

        InheritSource source = query_file_inherit_source(result, type);
        int res = query_check_inherits_conforms(
            ctx,
            &source,
            param_items,
            nparams,
            args,
            nargs,
            arg_names,
            arg_tyargs,
            proto_ref,
            NULL,
            depth
        );
        if (res == MSF_SEMA_CONFORMS_YES) {
            answer = MSF_SEMA_CONFORMS_YES;
            goto done;
        }
        any_unknown |= res == MSF_SEMA_CONFORMS_UNKNOWN;
    }

    size_t mod_count = query_module_count(ctx);
    for (size_t mod_idx = 0; mod_idx < mod_count; mod_idx++) {
        const MsfModule *module = query_module_at(ctx, mod_idx);
        uint32_t mid = module != NULL
            ? msf_names_find(&module->names, name.text, name.len)
            : UINT32_MAX;
        if (mid == UINT32_MAX) {
            continue;
        }

        bool bare = query_module_bare(ctx, mod_idx);
        for (int32_t idx = chain(&module->types_by_name, mid);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if ((mod_idx == 0 && mod_type->file == result->file) ||
                (mod_type->extends && bare)) {
                continue;
            }

            found = true;
            only_bare &= bare;

            if (!mod_type->extends &&
                mod_type->implied != 0 &&
                query_module_implied_conforms(ctx, mod_type->implied, true, proto, depth)) {
                answer = MSF_SEMA_CONFORMS_YES;
                goto done;
            }

            InheritSource source = query_module_inherit_source(module, mod_type);
            int res = query_check_inherits_conforms(
                ctx,
                &source,
                param_items,
                nparams,
                args,
                nargs,
                arg_names,
                arg_tyargs,
                proto_ref,
                NULL,
                depth
            );
            if (res == MSF_SEMA_CONFORMS_YES) {
                answer = MSF_SEMA_CONFORMS_YES;
                goto done;
            }
            any_unknown |= res == MSF_SEMA_CONFORMS_UNKNOWN;
        }
    }

    if (!found || only_bare || any_unknown || !result->members_closed) {
        answer = MSF_SEMA_CONFORMS_UNKNOWN;
    }

done:
    slice_buf_free(&params);
    return answer;
}


/* ============================================================
 * STRUCTURAL AND NOMINAL TYPE CONFORMANCE DISPATCHER
 * ============================================================ */

static bool all_wanted_structural(const QueryCtx *ctx) {
    for (uint32_t idx = 0; idx < ctx->nwanted; idx++) {
        if (!slice_in_list(
                ctx->rules,
                ctx->rules->membertypes.structural,
                query_resolve_ref(ctx, ctx->wanted[idx]))) {
            return false;
        }
    }
    return ctx->nwanted > 0;
}


static bool owner_has_param(
    const MsfSemaResult *result,
    const MsfSemaType *owner,
    const MsfNames *names,
    uint32_t param_name
) {
    if (owner == NULL || names != result->names) {
        return false;
    }
    for (uint32_t idx = 0; idx < owner->nparams; idx++) {
        if (result->params[owner->params + idx] == param_name) {
            return true;
        }
    }
    return false;
}


int query_ty_conforms(
    const QueryCtx *ctx,
    MsfSemaTy ty,
    const MsfSemaTy *tyargs,
    const MsfNames *names,
    int depth
) {
    const MsfSemaResult *result = ctx->result;
    const MsfSemaTables *rules = ctx->rules;
    if (depth > ctx->max_depth || !ty_is_resolved(ty) || ty.guess || ty.calls || ty.pack) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    bool shaped = ctx->force_structural || all_wanted_structural(ctx);
    bool can_refute = ctx->bind != NULL ? true : result->members_closed;

    if (msf_sema_ty_is_optional(ty)) {
        MsfSemaTy wrapped = msf_sema_ty_inner(tyargs, ty);
        if (ctx->force_structural) {
            return query_ty_conforms(ctx, wrapped, tyargs, names, depth + 1);
        }
        if (rules->optional_ntext == 0) {
            return MSF_SEMA_CONFORMS_UNKNOWN;
        }

        SemaNameRef opt_ref = name_ref_raw(
            (const uint8_t *)rules->text + rules->optional_text,
            rules->optional_ntext
        );
        if (ctx->bind == NULL) {
            return nominal_conforms_closed(
                ctx,
                query_resolve_ref(ctx, opt_ref),
                &wrapped,
                1,
                names,
                tyargs,
                ctx->wanted[0],
                depth + 1
            );
        }

        int base = query_conforms_name_walk(ctx, opt_ref, true, depth);
        if (base <= 0) {
            return base;
        }
        return query_bind_arguments_meet_all(ctx, opt_ref, &wrapped, 1, names, tyargs, depth);
    }

    if (msf_sema_ty_is_function(ty)) {
        if (shaped) {
            return ty.concurrent ? MSF_SEMA_CONFORMS_YES : MSF_SEMA_CONFORMS_NO;
        }
        if (rules->membertypes.functions_conform_to_none && can_refute) {
            return MSF_SEMA_CONFORMS_NO;
        }
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (msf_sema_ty_is_tuple(ty)) {
        if (!shaped) {
            if (rules->membertypes.tuples_conform_to_none && can_refute) {
                return MSF_SEMA_CONFORMS_NO;
            }
            return MSF_SEMA_CONFORMS_UNKNOWN;
        }

        int elem_res = MSF_SEMA_CONFORMS_YES;
        for (uint32_t idx = 0; idx < ty.nargs; idx++) {
            int one = query_ty_conforms(ctx, tyargs[ty.args + idx], tyargs, names, depth + 1);
            if (one == MSF_SEMA_CONFORMS_NO) {
                return MSF_SEMA_CONFORMS_NO;
            }
            if (one == MSF_SEMA_CONFORMS_UNKNOWN) {
                elem_res = MSF_SEMA_CONFORMS_UNKNOWN;
            }
        }
        return elem_res;
    }

    if (msf_sema_ty_is_metatype(ty)) {
        if (shaped) {
            return MSF_SEMA_CONFORMS_YES;
        }
        if (ctx->bind == NULL && result->members_closed) {
            return MSF_SEMA_CONFORMS_NO;
        }
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (msf_sema_ty_is_opaque(ty)) {
        MsfSemaTy constraint = msf_sema_ty_inner(tyargs, ty);
        if (ctx->bind != NULL) {
            int res = query_ty_conforms(ctx, constraint, tyargs, names, depth + 1);
            return res > 0 ? MSF_SEMA_CONFORMS_YES : MSF_SEMA_CONFORMS_UNKNOWN;
        }

        TextSlice proto = query_resolve_ref(ctx, ctx->wanted[0]);
        bool is_comp = constraint.kind == MSF_SEMA_TY_EXISTENTIAL && constraint.nargs > 0;
        const MsfSemaTy *items = is_comp ? tyargs + constraint.args : &constraint;
        uint32_t count = is_comp ? constraint.nargs : 1;

        for (uint32_t idx = 0; idx < count; idx++) {
            TextSlice cname = query_slice_for_ctx(ctx, names, items[idx].name);
            if (cname.text != NULL &&
                query_name_reaches(ctx, cname, proto, depth + 1) == MSF_SEMA_CONFORMS_YES) {
                return MSF_SEMA_CONFORMS_YES;
            }
        }
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (msf_sema_ty_is_existential(ty)) {
        if (ty.nargs == 0) {
            if (ctx->bind != NULL) {
                return query_conforms_name_walk(ctx, name_ref_id(names, ty.name), true, depth);
            }
            return result->members_closed ? MSF_SEMA_CONFORMS_NO : MSF_SEMA_CONFORMS_UNKNOWN;
        }

        bool any_unknown = false;
        for (uint32_t want_idx = 0; want_idx < ctx->nwanted; want_idx++) {
            SemaNameRef want_ref = ctx->wanted[want_idx];
            TextSlice proto = query_resolve_ref(ctx, want_ref);

            if (slice_in_list(rules, rules->membertypes.self_conforming, proto)) {
                bool has_self = false;
                bool others_structural = true;
                for (uint32_t idx = 0; idx < ty.nargs; idx++) {
                    SemaNameRef mref = name_ref_id(names, tyargs[ty.args + idx].name);
                    TextSlice mslice = query_resolve_ref(ctx, mref);
                    if (mslice.text == NULL) {
                        others_structural = false;
                        break;
                    }
                    if (query_same_ref(ctx, mref, want_ref)) {
                        has_self = true;
                    } else if (!slice_in_list(rules, rules->membertypes.structural, mslice)) {
                        others_structural = false;
                    }
                }
                if (has_self && others_structural) {
                    return MSF_SEMA_CONFORMS_YES;
                }
            }

            if (slice_in_list(rules, rules->membertypes.structural, proto)) {
                QueryCtx single = *ctx;
                single.wanted = &want_ref;
                single.nwanted = 1;
                single.skip_fact = 0;
                single.seen = NULL;

                for (uint32_t idx = 0; idx < ty.nargs; idx++) {
                    SemaNameRef mref = name_ref_id(names, tyargs[ty.args + idx].name);
                    int one = ctx->bind != NULL
                        ? query_conforms_name_walk(&single, mref, true, depth + 1)
                        : query_name_reaches(ctx, query_resolve_ref(ctx, mref), proto, depth + 1);
                    if (one == MSF_SEMA_CONFORMS_YES) {
                        return MSF_SEMA_CONFORMS_YES;
                    }
                    if (one == MSF_SEMA_CONFORMS_UNKNOWN) {
                        any_unknown = true;
                    }
                }
            }
        }

        if (ctx->bind != NULL) {
            return any_unknown ? MSF_SEMA_CONFORMS_UNKNOWN : MSF_SEMA_CONFORMS_NO;
        }
        return result->members_closed ? MSF_SEMA_CONFORMS_NO : MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (ty.kind == MSF_SEMA_TY_GENERIC_PARAM || ty.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        if (ctx->bind != NULL) {
            if (owner_has_param(result, ctx->owner, names, ty.name)) {
                return bind_owner_param_conforms(
                    ctx->bind,
                    ctx->owner,
                    ty.name,
                    ctx->wanted,
                    ctx->nwanted,
                    ctx->unknown_fact,
                    ctx->skip_fact
                );
            }
            if (ty.bound != MSF_SEMA_NO_NAME &&
                query_conforms_name_walk(ctx, name_ref_id(names, ty.bound), true, depth + 1) > 0) {
                return MSF_SEMA_CONFORMS_YES;
            }
            return MSF_SEMA_CONFORMS_UNKNOWN;
        }

        TextSlice proto = query_resolve_ref(ctx, ctx->wanted[0]);
        if (ty.bound != MSF_SEMA_NO_NAME &&
            query_name_reaches(
                ctx,
                query_slice_for_ctx(ctx, names, ty.bound),
                proto,
                depth + 1) == MSF_SEMA_CONFORMS_YES) {
            return MSF_SEMA_CONFORMS_YES;
        }

        /*
         * Scope-safe condition lookup for post-bind generic parameter queries:
         * - When `query_scope >= 0`, only conditions owned by types or declarations whose scope
         *   matches `query_scope` or an enclosing scope apply.
         * - When `query_scope < 0` (legacy `msf_sema_conforms`), only consult file-wide conditions
         *   if the parameter spelling is declared in at most one scope (otherwise two distinct
         *   parameters `func f<T: P>` and `func g<T>` would cross-contaminate).
         */
        if (ctx->query_scope >= 0) {
            for (size_t type_idx = 0; type_idx < result->ntypes; type_idx++) {
                const MsfSemaType *type = &result->types[type_idx];
                if (type->nconditions == 0 || type->scope < 0) {
                    continue;
                }
                bool in_scope = false;
                for (int32_t sc = ctx->query_scope; sc >= 0 && (size_t)sc < result->nscopes;
                     sc = result->scopes[sc].parent) {
                    if (sc == type->scope) {
                        in_scope = true;
                        break;
                    }
                }
                if (!in_scope) {
                    continue;
                }
                for (uint32_t c = 0; c < type->nconditions; c++) {
                    const MsfSemaCondition *cond = &result->conditions[type->conditions + c];
                    if (cond->name == ty.name &&
                        query_name_reaches(
                            ctx,
                            query_slice_for_ctx(ctx, result->names, cond->bound),
                            proto,
                            depth + 1) == MSF_SEMA_CONFORMS_YES) {
                        return MSF_SEMA_CONFORMS_YES;
                    }
                }
            }
            for (size_t decl_idx = 0; decl_idx < result->ndecls; decl_idx++) {
                const MsfDecl *decl = &result->decls[decl_idx];
                if (decl->nconditions == 0) {
                    continue;
                }
                bool in_scope = false;
                for (int32_t sc = ctx->query_scope; sc >= 0 && (size_t)sc < result->nscopes;
                     sc = result->scopes[sc].parent) {
                    if ((uint32_t)sc == decl->scope ||
                        (result->scopes[sc].node == decl->node)) {
                        in_scope = true;
                        break;
                    }
                }
                if (!in_scope) {
                    continue;
                }
                for (uint32_t c = 0; c < decl->nconditions; c++) {
                    const MsfSemaCondition *cond = &result->conditions[decl->conditions + c];
                    if (cond->name == ty.name &&
                        query_name_reaches(
                            ctx,
                            query_slice_for_ctx(ctx, result->names, cond->bound),
                            proto,
                            depth + 1) == MSF_SEMA_CONFORMS_YES) {
                        return MSF_SEMA_CONFORMS_YES;
                    }
                }
            }
        } else {
            bool scope_unique = true;
            uint32_t first_scope = UINT32_MAX;
            for (size_t decl_idx = 0; decl_idx < result->ndecls; decl_idx++) {
                const MsfDecl *decl = &result->decls[decl_idx];
                if (!decl->parameter || decl->name != ty.name) {
                    continue;
                }
                if (first_scope == UINT32_MAX) {
                    first_scope = decl->scope;
                } else if (decl->scope != first_scope) {
                    scope_unique = false;
                    break;
                }
            }
            if (scope_unique) {
                for (size_t idx = 0; idx < result->nconditions; idx++) {
                    if (result->conditions[idx].name == ty.name &&
                        query_name_reaches(
                            ctx,
                            query_slice_for_ctx(ctx, result->names, result->conditions[idx].bound),
                            proto,
                            depth + 1) == MSF_SEMA_CONFORMS_YES) {
                        return MSF_SEMA_CONFORMS_YES;
                    }
                }
            }
        }
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (msf_sema_ty_is_dependent_member(ty)) {
        if (ctx->bind == NULL &&
            ty.bound != MSF_SEMA_NO_NAME &&
            query_name_reaches(
                ctx,
                query_slice_for_ctx(ctx, names, ty.bound),
                query_resolve_ref(ctx, ctx->wanted[0]),
                depth + 1) == MSF_SEMA_CONFORMS_YES) {
            return MSF_SEMA_CONFORMS_YES;
        }
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (msf_sema_ty_is_pack_expansion(ty) || ty.kind != MSF_SEMA_TY_NOMINAL) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (ctx->bind != NULL) {
        if (ty.nargs == 0 && owner_has_param(result, ctx->owner, names, ty.name)) {
            return bind_owner_param_conforms(
                ctx->bind,
                ctx->owner,
                ty.name,
                ctx->wanted,
                ctx->nwanted,
                ctx->unknown_fact,
                ctx->skip_fact
            );
        }

        SemaNameRef nom_ref = name_ref_id(names, ty.name);
        int base = query_conforms_name_walk(ctx, nom_ref, true, depth);
        if (base <= 0 || ty.nargs == 0) {
            return base;
        }
        return query_bind_arguments_meet_all(
            ctx,
            nom_ref,
            tyargs + ty.args,
            ty.nargs,
            names,
            tyargs,
            depth
        );
    }

    if (names == result->names && ty.nargs == 0) {
        MsfSemaTypeDecl td = msf_sema_ty_decl(result, ty);
        if (td.status == MSF_SEMA_TYPE_ALIAS) {
            if (td.aliased.kind == MSF_SEMA_TY_NONE) {
                return MSF_SEMA_CONFORMS_UNKNOWN;
            }
            return query_ty_conforms(ctx, td.aliased, result->tyargs, result->names, depth + 1);
        }
        if (td.status == MSF_SEMA_TYPE_BUILTIN) {
            return result->members_closed ? MSF_SEMA_CONFORMS_NO : MSF_SEMA_CONFORMS_UNKNOWN;
        }
    }

    TextSlice name_slice = query_slice_for_ctx(ctx, names, ty.name);
    if (name_slice.text == NULL) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    TextSlice proto = query_resolve_ref(ctx, ctx->wanted[0]);
    if (query_slice_is_protocol(ctx, name_slice)) {
        bool self_conforms =
            slice_in_list(rules, rules->membertypes.self_conforming, proto) &&
            same_slice(name_slice, proto);
        bool structural_reaches =
            shaped &&
            query_name_reaches(ctx, name_slice, proto, depth + 1) == MSF_SEMA_CONFORMS_YES;

        if (self_conforms || structural_reaches) {
            return MSF_SEMA_CONFORMS_YES;
        }
        return result->members_closed ? MSF_SEMA_CONFORMS_NO : MSF_SEMA_CONFORMS_UNKNOWN;
    }

    return nominal_conforms_closed(
        ctx,
        name_slice,
        ty.nargs != 0 ? tyargs + ty.args : NULL,
        ty.nargs,
        names,
        tyargs,
        ctx->wanted[0],
        depth
    );
}


/* ============================================================
 * PUBLIC AND ENGINE ENTRY POINTS
 * ============================================================ */

static QueryCtx make_bind_query_ctx(const ConformsQueryOpts *opts) {
    return (QueryCtx) {
        .rules = opts->bind->rules,
        .result = opts->bind->out,
        .bind = opts->bind,
        .owner = opts->owner,
        .wanted = opts->wanted,
        .nwanted = opts->nwanted,
        .unknown_fact = opts->unknown_fact,
        .skip_fact = opts->skip_fact,
        .force_structural = opts->force_structural,
        .max_depth = BIND_MAX_DEPTH,
        .seen = opts->seen
    };
}


int conforms_query_name(
    const ConformsQueryOpts *opts,
    SemaNameRef name,
    bool check_builtin_top,
    int depth
) {
    QueryCtx ctx = make_bind_query_ctx(opts);
    return query_conforms_name_walk(&ctx, name, check_builtin_top, depth);
}


int conforms_query_ty(const ConformsQueryOpts *opts, MsfSemaTy ty, int depth) {
    QueryCtx ctx = make_bind_query_ctx(opts);
    return query_ty_conforms(&ctx, ty, opts->bind->out->tyargs, opts->bind->out->names, depth);
}


int msf_sema_conforms_in_scope(
    const MsfSemaTables *rules,
    const MsfSemaResult *result,
    int32_t scope,
    MsfSemaTy type,
    MsfDeclId protocol
) {
    if (rules == NULL || result == NULL || result->names == NULL) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    ReachMemo reach[REACH_MEMO_SIZE] = { 0 };
    QueryCtx ctx = {
        .rules = rules,
        .result = result,
        .max_depth = POST_BIND_MAX_DEPTH,
        .reach = reach,
        .query_scope = scope
    };

    TextSlice proto = { 0 };
    int resolved = query_resolve_protocol(&ctx, protocol, &proto);
    if (resolved != MSF_SEMA_CONFORMS_YES) {
        return resolved;
    }

    SemaNameRef proto_ref = name_ref_raw(proto.text, proto.len);
    ctx.wanted = &proto_ref;
    ctx.nwanted = 1;
    return query_ty_conforms(&ctx, type, result->tyargs, result->names, 0);
}


int msf_sema_conforms(
    const MsfSemaTables *rules,
    const MsfSemaResult *result,
    MsfSemaTy type,
    MsfDeclId protocol
) {
    return msf_sema_conforms_in_scope(rules, result, -1, type, protocol);
}
