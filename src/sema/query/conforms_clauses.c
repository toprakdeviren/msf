/*
 * conforms_clauses.c
 *
 * Protocol reachability, `where` condition/equation matching, and bind-time unapplied name
 * conformance walks for the read-only conformance query engine (`query/conforms_query.c`).
 *
 * Invariants:
 *   - Never interns new strings into `result->names` (`bind->names`) during graph traversal so
 *     borrowed `TextSlice` views remain stable across recursive module walks.
 *   - Evaluates both bind-time (`ctx->bind != NULL`) and post-bind (`ctx->bind == NULL`)
 *     inheritance clauses, conditional conformances, and synthesized conformances through one
 *     table-driven rule engine.
 */

#include "internal.h"


/* ============================================================
 * TEXT SLICES, MODULE SOURCES, AND PROTOCOL KINDS
 * ============================================================ */

static TextSlice slice_shown(const MsfNames *names, uint32_t id) {
    uint32_t len = 0;
    const uint8_t *text = id == MSF_SEMA_NO_NAME ? NULL : msf_sema_name_shown(names, id, &len);
    return (TextSlice) { text, text != NULL ? len : 0 };
}


TextSlice query_slice_for_ctx(const QueryCtx *ctx, const MsfNames *names, uint32_t id) {
    if (id == MSF_SEMA_NO_NAME) {
        return (TextSlice) { NULL, 0 };
    }

    uint32_t len = 0;
    const uint8_t *text = ctx->bind != NULL
        ? msf_names_text(names, id, &len)
        : msf_sema_name_shown(names, id, &len);
    return (TextSlice) { text, text != NULL ? len : 0 };
}


TextSlice query_resolve_ref(const QueryCtx *ctx, SemaNameRef ref) {
    if (ref.names == NULL) {
        return (TextSlice) { ref.u.raw, ref.len };
    }
    return query_slice_for_ctx(ctx, ref.names, ref.u.id);
}


bool query_same_ref(const QueryCtx *ctx, SemaNameRef left, SemaNameRef right) {
    if (left.names != NULL && left.names == right.names) {
        return left.u.id != MSF_SEMA_NO_NAME && left.u.id == right.u.id;
    }
    return same_slice(query_resolve_ref(ctx, left), query_resolve_ref(ctx, right));
}


static bool ref_in_wanted(const QueryCtx *ctx, SemaNameRef ref) {
    for (uint32_t idx = 0; idx < ctx->nwanted; idx++) {
        if (query_same_ref(ctx, ctx->wanted[idx], ref)) {
            return true;
        }
    }
    return false;
}


static bool slice_has_dot(TextSlice slice) {
    return slice.text != NULL && memchr(slice.text, '.', slice.len) != NULL;
}


static bool pin_slice(TextSlice src, uint8_t buf[MAX_QUERY_NAME], TextSlice *out) {
    if (src.text == NULL || src.len > MAX_QUERY_NAME) {
        return false;
    }
    memcpy(buf, src.text, src.len);
    *out = (TextSlice) { buf, src.len };
    return true;
}


static bool is_protocol_word(const MsfSemaTables *rules, TextSlice kind) {
    const MsfSemaRequirements *reqs = &rules->requirements;
    return kind.text != NULL &&
           reqs->nkind != 0 &&
           same_bytes(kind.text, kind.len, rules->text + reqs->kind, reqs->nkind);
}


size_t query_module_count(const QueryCtx *ctx) {
    return ctx->bind != NULL ? ctx->bind->nuniverse : 1 + ctx->result->nimported;
}


const MsfModule *query_module_at(const QueryCtx *ctx, size_t mod_idx) {
    if (ctx->bind != NULL) {
        return ctx->bind->universe[mod_idx];
    }
    return mod_idx == 0 ? ctx->result->module : ctx->result->imported[mod_idx - 1];
}


bool query_module_bare(const QueryCtx *ctx, size_t mod_idx) {
    const uint8_t *flags = ctx->bind != NULL
        ? ctx->bind->outside_flags
        : ctx->result->imported_flags;
    return mod_idx > 0 && flags != NULL && (flags[mod_idx - 1] & MSF_SEMA_OUTSIDE_BARE) != 0;
}


static int finish_protocol_decl(
    const QueryCtx *ctx,
    const MsfNames *names,
    uint32_t kind_id,
    uint32_t name_id,
    TextSlice *out_name
) {
    if (!is_protocol_word(ctx->rules, slice_shown(names, kind_id))) {
        return MSF_SEMA_CONFORMS_NO;
    }
    *out_name = slice_shown(names, name_id);
    return out_name->text != NULL ? MSF_SEMA_CONFORMS_YES : MSF_SEMA_CONFORMS_UNKNOWN;
}


int query_resolve_protocol(const QueryCtx *ctx, MsfDeclId decl_id, TextSlice *out_name) {
    const MsfSemaResult *result = ctx->result;

    if (decl_id.where == MSF_DECL_FILE) {
        if (decl_id.file != result->file || decl_id.index >= result->ndecls) {
            return MSF_SEMA_CONFORMS_UNKNOWN;
        }
        for (size_t idx = 0; idx < result->ntypes; idx++) {
            if (!result->types[idx].extends && result->types[idx].decl == decl_id.index) {
                return finish_protocol_decl(
                    ctx,
                    result->names,
                    result->types[idx].kind,
                    result->types[idx].name,
                    out_name
                );
            }
        }
        return MSF_SEMA_CONFORMS_NO;
    }

    if ((decl_id.where == MSF_DECL_TOP || decl_id.where == MSF_DECL_MEMBER) &&
        decl_id.module != NULL) {
        const MsfModule *module = decl_id.module;
        for (size_t idx = 0; idx < module->types.n; idx++) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (!mod_type->extends &&
                mod_type->decl_where == decl_id.where &&
                mod_type->decl == decl_id.index) {
                return finish_protocol_decl(
                    ctx,
                    &module->names,
                    mod_type->kind,
                    mod_type->name,
                    out_name
                );
            }
        }
        return MSF_SEMA_CONFORMS_NO;
    }

    return MSF_SEMA_CONFORMS_UNKNOWN;
}


bool query_slice_is_protocol(const QueryCtx *ctx, TextSlice name) {
    const MsfSemaResult *result = ctx->result;

    if (name.text == NULL) {
        return false;
    }

    if (ctx->bind != NULL) {
        return type_slice_is_protocol(ctx->bind, name.text, name.len);
    }

    for (size_t idx = 0; idx < result->ntypes; idx++) {
        const MsfSemaType *type = &result->types[idx];
        if (!type->extends &&
            same_slice(query_slice_for_ctx(ctx, result->names, type->name), name)) {
            return is_protocol_word(ctx->rules, query_slice_for_ctx(ctx, result->names, type->kind));
        }
    }

    size_t mod_count = query_module_count(ctx);
    for (size_t mod_idx = 0; mod_idx < mod_count; mod_idx++) {
        const MsfModule *module = query_module_at(ctx, mod_idx);
        uint32_t mid = module != NULL
            ? msf_names_find(&module->names, name.text, name.len)
            : UINT32_MAX;

        for (int32_t idx = mid == UINT32_MAX ? -1 : chain(&module->types_by_name, mid);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (!mod_type->extends && mod_type->kind != MSF_SEMA_NO_NAME) {
                return is_protocol_word(
                    ctx->rules,
                    query_slice_for_ctx(ctx, &module->names, mod_type->kind)
                );
            }
        }
    }

    return false;
}


static uint32_t fill_param_slices(
    const QueryCtx *ctx,
    SliceBuf *out,
    const MsfNames *names,
    const uint32_t *param_ids,
    uint32_t count
) {
    bool *oom = ctx->bind != NULL ? &ctx->bind->out->out_of_memory : NULL;
    if (!slice_buf_reserve(out, count, oom)) {
        return 0;
    }

    TextSlice *items = slice_buf_data(out);
    for (uint32_t idx = 0; idx < count; idx++) {
        items[idx] = query_slice_for_ctx(ctx, names, param_ids[idx]);
    }
    out->count = count;
    return count;
}


uint32_t query_type_generic_params(const QueryCtx *ctx, TextSlice name, SliceBuf *out) {
    out->count = 0;
    if (name.text == NULL || query_slice_is_protocol(ctx, name)) {
        return 0;
    }

    const MsfSemaResult *result = ctx->result;
    for (size_t idx = 0; idx < result->ntypes; idx++) {
        const MsfSemaType *type = &result->types[idx];
        if (!type->extends &&
            type->nparams != 0 &&
            same_slice(query_slice_for_ctx(ctx, result->names, type->name), name)) {
            return fill_param_slices(
                ctx,
                out,
                result->names,
                result->params + type->params,
                type->nparams
            );
        }
    }

    if (ctx->bind != NULL) {
        uint8_t copy[MAX_QUERY_NAME];
        TextSlice pinned;
        QueuedType hits[64];
        uint32_t nhits = pin_slice(name, copy, &pinned)
            ? types_seen(ctx->bind, pinned.text, pinned.len, hits, 64)
            : 0;

        for (uint32_t idx = 0; idx < nhits; idx++) {
            const MsfModule *module = ctx->bind->universe[hits[idx].module];
            const ModuleType *mod_type = &module->types.v[hits[idx].type];
            uint32_t own_len = 0;
            const uint8_t *own_text = msf_names_text(&module->names, mod_type->name, &own_len);
            if (mod_type->nparams != 0 &&
                own_text != NULL &&
                type_text_is(own_text, own_len, pinned.text, pinned.len)) {
                return fill_param_slices(
                    ctx,
                    out,
                    &module->names,
                    module->params.v + mod_type->params,
                    mod_type->nparams
                );
            }
        }
        return 0;
    }

    size_t mod_count = query_module_count(ctx);
    for (size_t mod_idx = 0; mod_idx < mod_count; mod_idx++) {
        const MsfModule *module = query_module_at(ctx, mod_idx);
        uint32_t mid = module != NULL
            ? msf_names_find(&module->names, name.text, name.len)
            : UINT32_MAX;

        for (int32_t idx = mid == UINT32_MAX ? -1 : chain(&module->types_by_name, mid);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (!mod_type->extends && mod_type->nparams != 0) {
                return fill_param_slices(
                    ctx,
                    out,
                    &module->names,
                    module->params.v + mod_type->params,
                    mod_type->nparams
                );
            }
        }
    }

    return 0;
}


/* ============================================================
 * EQUATION, CONDITION, AND INHERITANCE CLAUSE EVALUATION
 * ============================================================ */

static bool file_equate_in_type_scope(
    const MsfSemaResult *result,
    const MsfSemaType *type,
    uint32_t eq_scope
) {
    if (type->scope < 0) {
        return false;
    }
    if (eq_scope == (uint32_t)type->scope) {
        return true;
    }

    int32_t parent = (size_t)type->scope < result->nscopes
        ? result->scopes[type->scope].parent
        : -1;
    return parent >= 0 && eq_scope == (uint32_t)parent;
}


bool query_file_type_has_equates(const MsfSemaResult *result, const MsfSemaType *type) {
    for (size_t idx = 0; idx < result->nequates; idx++) {
        if (file_equate_in_type_scope(result, type, result->equates[idx].scope)) {
            return true;
        }
    }
    return false;
}


static bool slice_is_typealias(const QueryCtx *ctx, TextSlice name) {
    const MsfSemaResult *result = ctx->result;
    if (name.text == NULL) {
        return false;
    }

    for (size_t idx = 0; idx < result->naliases; idx++) {
        if (!result->aliases[idx].nested &&
            same_slice(query_slice_for_ctx(ctx, result->names, result->aliases[idx].name), name)) {
            return true;
        }
    }

    size_t mod_count = query_module_count(ctx);
    for (size_t mod_idx = 0; mod_idx < mod_count; mod_idx++) {
        const MsfModule *module = query_module_at(ctx, mod_idx);
        uint32_t mid = module != NULL
            ? msf_names_find(&module->names, name.text, name.len)
            : UINT32_MAX;

        for (int32_t idx = mid == UINT32_MAX ? -1 : chain(&module->aliases_by_name, mid);
             idx >= 0;
             idx = module->aliases_by_name.next[idx]) {
            if (!module->aliases.v[idx].nested) {
                return true;
            }
        }
    }

    return false;
}


static bool resolve_equated_operand(
    const QueryCtx *ctx,
    const TextSlice *params,
    uint32_t nparams,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    const MsfNames *eq_names,
    MsfSemaTy *ty,
    const MsfNames **names,
    const MsfSemaTy **tyargs
) {
    const MsfSemaResult *result = ctx->result;

    bool maybe_param =
        *names == eq_names &&
        (ty->kind == MSF_SEMA_TY_GENERIC_PARAM ||
         (ty->kind == MSF_SEMA_TY_NOMINAL && ty->nargs == 0 && !ty->top));

    if (maybe_param) {
        TextSlice param_slice = query_slice_for_ctx(ctx, *names, ty->name);
        for (uint32_t idx = 0; idx < nparams; idx++) {
            if (same_slice(params[idx], param_slice)) {
                if (idx >= nargs) {
                    return false;
                }
                *ty = args[idx];
                *names = arg_names;
                *tyargs = arg_tyargs;
                break;
            }
        }
    }

    if (*names == result->names && ty->kind == MSF_SEMA_TY_NOMINAL && ty->nargs == 0) {
        MsfSemaTypeDecl td = msf_sema_ty_decl(result, *ty);
        if (td.status == MSF_SEMA_TYPE_ALIAS && td.aliased.kind != MSF_SEMA_TY_NONE) {
            *ty = td.aliased;
            *tyargs = result->tyargs;
        }
    }

    return true;
}


static int match_equated_ty(
    const QueryCtx *ctx,
    const TextSlice *params,
    uint32_t nparams,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    const MsfNames *eq_names,
    MsfSemaTy left,
    const MsfNames *left_names,
    const MsfSemaTy *left_tyargs,
    MsfSemaTy right,
    const MsfNames *right_names,
    const MsfSemaTy *right_tyargs,
    int depth
) {
    if (depth > ctx->max_depth ||
        !resolve_equated_operand(
            ctx,
            params,
            nparams,
            args,
            nargs,
            arg_names,
            arg_tyargs,
            eq_names,
            &left,
            &left_names,
            &left_tyargs) ||
        !resolve_equated_operand(
            ctx,
            params,
            nparams,
            args,
            nargs,
            arg_names,
            arg_tyargs,
            eq_names,
            &right,
            &right_names,
            &right_tyargs) ||
        !ty_is_resolved(left) ||
        !ty_is_resolved(right) ||
        left.guess ||
        right.guess ||
        left.pack ||
        right.pack ||
        left.calls ||
        right.calls) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if (ty_is_parameter_like(left) ||
        left.kind == MSF_SEMA_TY_OPAQUE ||
        left.kind == MSF_SEMA_TY_PACK_EXPANSION ||
        ty_is_parameter_like(right) ||
        right.kind == MSF_SEMA_TY_OPAQUE ||
        right.kind == MSF_SEMA_TY_PACK_EXPANSION) {
        bool exact_param_match =
            left.kind == right.kind &&
            left.nargs == 0 &&
            right.nargs == 0 &&
            same_slice(
                query_slice_for_ctx(ctx, left_names, left.name),
                query_slice_for_ctx(ctx, right_names, right.name)
            );
        return exact_param_match ? MSF_SEMA_CONFORMS_YES : MSF_SEMA_CONFORMS_UNKNOWN;
    }

    bool alias_involved =
        (left.kind == MSF_SEMA_TY_NOMINAL &&
         slice_is_typealias(ctx, query_slice_for_ctx(ctx, left_names, left.name))) ||
        (right.kind == MSF_SEMA_TY_NOMINAL &&
         slice_is_typealias(ctx, query_slice_for_ctx(ctx, right_names, right.name)));

    if (left.kind != right.kind) {
        return alias_involved ? MSF_SEMA_CONFORMS_UNKNOWN : MSF_SEMA_CONFORMS_NO;
    }

    if (left.kind == MSF_SEMA_TY_OPTIONAL ||
        (left.kind == MSF_SEMA_TY_METATYPE && left.metatype_kind == right.metatype_kind)) {
        return match_equated_ty(
            ctx,
            params,
            nparams,
            args,
            nargs,
            arg_names,
            arg_tyargs,
            eq_names,
            msf_sema_ty_inner(left_tyargs, left),
            left_names,
            left_tyargs,
            msf_sema_ty_inner(right_tyargs, right),
            right_names,
            right_tyargs,
            depth + 1
        );
    }
    if (left.kind == MSF_SEMA_TY_METATYPE) {
        return MSF_SEMA_CONFORMS_NO;
    }

    bool head_mismatch =
        (left.name == MSF_SEMA_NO_NAME) != (right.name == MSF_SEMA_NO_NAME) ||
        (left.name != MSF_SEMA_NO_NAME &&
         !same_slice(
             query_slice_for_ctx(ctx, left_names, left.name),
             query_slice_for_ctx(ctx, right_names, right.name))) ||
        left.nargs != right.nargs;

    if (head_mismatch) {
        return alias_involved ? MSF_SEMA_CONFORMS_UNKNOWN : MSF_SEMA_CONFORMS_NO;
    }

    int eq_res = MSF_SEMA_CONFORMS_YES;
    for (uint32_t idx = 0; idx < left.nargs; idx++) {
        int one = match_equated_ty(
            ctx,
            params,
            nparams,
            args,
            nargs,
            arg_names,
            arg_tyargs,
            eq_names,
            left_tyargs[left.args + idx],
            left_names,
            left_tyargs,
            right_tyargs[right.args + idx],
            right_names,
            right_tyargs,
            depth + 1
        );
        if (one == MSF_SEMA_CONFORMS_NO) {
            return MSF_SEMA_CONFORMS_NO;
        }
        if (one == MSF_SEMA_CONFORMS_UNKNOWN) {
            eq_res = MSF_SEMA_CONFORMS_UNKNOWN;
        }
    }

    return eq_res;
}


static int walk_name_reaches_proto(
    const QueryCtx *ctx,
    TextSlice name,
    TextSlice proto,
    int depth
);


int query_name_reaches(const QueryCtx *ctx, TextSlice name, TextSlice proto, int depth) {
    if (name.text == NULL || proto.text == NULL || depth > POST_BIND_MAX_DEPTH) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }
    if (same_slice(name, proto)) {
        return MSF_SEMA_CONFORMS_YES;
    }
    if (ctx->reach == NULL) {
        return walk_name_reaches_proto(ctx, name, proto, depth);
    }

    uintptr_t key = (uintptr_t)name.text ^ ((uintptr_t)proto.text >> 3) ^ ((uintptr_t)depth * 131);
    ReachMemo *memo = &ctx->reach[(key ^ (key >> 8)) & (REACH_MEMO_SIZE - 1)];
    if (memo->depth == depth &&
        memo->name.text == name.text &&
        memo->name.len == name.len &&
        memo->proto.text == proto.text &&
        memo->proto.len == proto.len) {
        return memo->answer;
    }

    int answer = walk_name_reaches_proto(ctx, name, proto, depth);
    *memo = (ReachMemo) { name, proto, depth, answer };
    return answer;
}


static int reach_inherits(
    const QueryCtx *ctx,
    const MsfNames *names,
    const uint32_t *inherits,
    uint32_t ninherits,
    TextSlice proto,
    int depth,
    int acc
) {
    for (uint32_t idx = 0; idx < ninherits; idx++) {
        int one = query_name_reaches(
            ctx,
            query_slice_for_ctx(ctx, names, inherits[idx]),
            proto,
            depth + 1
        );
        if (one == MSF_SEMA_CONFORMS_YES) {
            return MSF_SEMA_CONFORMS_YES;
        }
        if (one == MSF_SEMA_CONFORMS_UNKNOWN) {
            acc = MSF_SEMA_CONFORMS_UNKNOWN;
        }
    }
    return acc;
}


static int walk_name_reaches_proto(
    const QueryCtx *ctx,
    TextSlice name,
    TextSlice proto,
    int depth
) {
    const MsfSemaResult *result = ctx->result;
    bool found = false;
    int acc = MSF_SEMA_CONFORMS_NO;

    for (size_t idx = 0; idx < result->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &result->aliases[idx];
        if (!alias->nested &&
            alias->type != MSF_SEMA_NO_NAME &&
            same_slice(query_slice_for_ctx(ctx, result->names, alias->name), name)) {
            found = true;
            acc = reach_inherits(ctx, result->names, &alias->type, 1, proto, depth, acc);
            if (acc == MSF_SEMA_CONFORMS_YES) {
                return MSF_SEMA_CONFORMS_YES;
            }
        }
    }

    for (size_t idx = 0; idx < result->ntypes; idx++) {
        const MsfSemaType *type = &result->types[idx];
        bool is_proto_ext =
            type->extends &&
            is_protocol_word(ctx->rules, query_slice_for_ctx(ctx, result->names, type->kind));
        bool conditional_ext =
            ctx->bind == NULL &&
            type->extends &&
            (type->nconditions != 0 ||
             type->nmember_conditions != 0 ||
             query_file_type_has_equates(result, type));

        if (!same_slice(query_slice_for_ctx(ctx, result->names, type->name), name) ||
            is_proto_ext ||
            conditional_ext) {
            continue;
        }

        found = true;
        acc = reach_inherits(
            ctx,
            result->names,
            result->inherits + type->inherits,
            type->ninherits,
            proto,
            depth,
            acc
        );
        if (acc == MSF_SEMA_CONFORMS_YES) {
            return MSF_SEMA_CONFORMS_YES;
        }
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
        for (int32_t idx = chain(&module->aliases_by_name, mid);
             idx >= 0;
             idx = module->aliases_by_name.next[idx]) {
            const MsfSemaTypeAlias *alias = &module->aliases.v[idx];
            if (!alias->nested && alias->type != MSF_SEMA_NO_NAME) {
                found = true;
                acc = reach_inherits(ctx, &module->names, &alias->type, 1, proto, depth, acc);
                if (acc == MSF_SEMA_CONFORMS_YES) {
                    return MSF_SEMA_CONFORMS_YES;
                }
            }
        }

        for (int32_t idx = chain(&module->types_by_name, mid);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            bool conditional_ext =
                ctx->bind == NULL &&
                mod_type->extends &&
                (mod_type->nconditions != 0 ||
                 mod_type->nmember_conditions != 0 ||
                 mod_type->nequates != 0);

            if ((mod_idx == 0 && mod_type->file == result->file) ||
                (mod_type->extends && (bare || query_slice_is_protocol(ctx, name))) ||
                conditional_ext) {
                continue;
            }

            found = true;
            acc = reach_inherits(
                ctx,
                &module->names,
                module->inherits.v + mod_type->inherits,
                mod_type->ninherits,
                proto,
                depth,
                acc
            );
            if (acc == MSF_SEMA_CONFORMS_YES) {
                return MSF_SEMA_CONFORMS_YES;
            }
        }
    }

    return found ? acc : MSF_SEMA_CONFORMS_UNKNOWN;
}


bool query_module_implied_conforms(
    const QueryCtx *ctx,
    uint32_t implied_mask,
    bool transitive,
    TextSlice proto,
    int depth
) {
    for (uint32_t mask = implied_mask; mask != 0; mask &= mask - 1) {
        uint32_t syn_idx = (uint32_t)__builtin_ctz(mask);
        if (syn_idx >= ctx->rules->nsynthesizes) {
            break;
        }
        const MsfSemaSynthesizes *syn = &ctx->rules->synthesizes[syn_idx];

        if (transitive) {
            for (uint32_t idx = 0; idx < syn->protocols.n; idx++) {
                TextSlice syn_proto = query_resolve_ref(
                    ctx,
                    name_ref_spelling(ctx->rules, syn->protocols, idx)
                );
                if (query_name_reaches(ctx, syn_proto, proto, depth + 1) == MSF_SEMA_CONFORMS_YES) {
                    return true;
                }
            }
        } else {
            for (uint32_t idx = 0; idx < ctx->nwanted; idx++) {
                if (slice_in_list(
                        ctx->rules,
                        syn->protocols,
                        query_resolve_ref(ctx, ctx->wanted[idx]))) {
                    return true;
                }
            }
        }
    }

    return false;
}


static int check_conditions(
    const QueryCtx *ctx,
    const TextSlice *params,
    uint32_t nparams,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    const MsfSemaCondition *conds,
    uint32_t nconds,
    const MsfNames *cond_names,
    bool has_extra_reqs,
    int depth
) {
    int cond_res = has_extra_reqs ? MSF_SEMA_CONFORMS_UNKNOWN : MSF_SEMA_CONFORMS_YES;

    for (uint32_t cond_idx = 0; cond_idx < nconds; cond_idx++) {
        TextSlice param_name = query_slice_for_ctx(ctx, cond_names, conds[cond_idx].name);
        SemaNameRef bound_ref = name_ref_id(cond_names, conds[cond_idx].bound);

        uint32_t idx = 0;
        while (idx < nparams && !same_slice(params[idx], param_name)) {
            idx++;
        }

        if (idx == nparams || idx >= nargs) {
            if (ctx->bind != NULL) {
                return MSF_SEMA_CONFORMS_UNKNOWN;
            }
            cond_res = MSF_SEMA_CONFORMS_UNKNOWN;
            continue;
        }

        QueryCtx sub = *ctx;
        sub.wanted = &bound_ref;
        sub.nwanted = 1;
        sub.seen = NULL;

        int one = query_ty_conforms(&sub, args[idx], arg_tyargs, arg_names, depth + 1);
        if (one == MSF_SEMA_CONFORMS_NO) {
            return MSF_SEMA_CONFORMS_NO;
        }
        if (one == MSF_SEMA_CONFORMS_UNKNOWN) {
            cond_res = MSF_SEMA_CONFORMS_UNKNOWN;
        }
    }

    return cond_res;
}


static bool bind_inherits_reach(const QueryCtx *ctx, SemaNameRef inh_ref, SemaNameRef proto_ref) {
    if (query_same_ref(ctx, inh_ref, proto_ref)) {
        return true;
    }

    const MsfNames *file_names = ctx->result->names;
    TextSlice inh_slice = query_resolve_ref(ctx, inh_ref);
    TextSlice proto_slice = query_resolve_ref(ctx, proto_ref);

    uint32_t inh_id = inh_ref.names == file_names
        ? inh_ref.u.id
        : (inh_slice.text != NULL
            ? msf_names_find(file_names, inh_slice.text, inh_slice.len)
            : UINT32_MAX);
    uint32_t proto_id = proto_ref.names == file_names
        ? proto_ref.u.id
        : (proto_slice.text != NULL
            ? msf_names_find(file_names, proto_slice.text, proto_slice.len)
            : UINT32_MAX);

    if (inh_id != UINT32_MAX &&
        inh_id != MSF_SEMA_NO_NAME &&
        proto_id != UINT32_MAX &&
        proto_id != MSF_SEMA_NO_NAME) {
        bool open = false;
        return type_reaches_name(ctx->bind, inh_id, proto_id, &open);
    }

    ReachMemo local_reach[REACH_MEMO_SIZE];
    QueryCtx with_memo;
    if (ctx->reach == NULL) {
        memset(local_reach, 0, sizeof local_reach);
        with_memo = *ctx;
        with_memo.reach = local_reach;
        ctx = &with_memo;
    }

    return query_name_reaches(ctx, inh_slice, proto_slice, 0) == MSF_SEMA_CONFORMS_YES;
}


InheritSource query_file_inherit_source(const MsfSemaResult *result, const MsfSemaType *type) {
    return (InheritSource) {
        .names = result->names,
        .tyargs = result->tyargs,
        .inherits = result->inherits + type->inherits,
        .ninherits = type->ninherits,
        .extends = type->extends,
        .conditions = result->conditions + type->conditions,
        .nconditions = type->nconditions,
        .has_member_conditions = type->nmember_conditions > 0,
        .equates = result->equates,
        .nequates = result->nequates,
        .file_ty = type
    };
}


InheritSource query_module_inherit_source(const MsfModule *module, const ModuleType *mod_type) {
    return (InheritSource) {
        .names = &module->names,
        .tyargs = module->tyargs.v,
        .inherits = module->inherits.v + mod_type->inherits,
        .ninherits = mod_type->ninherits,
        .extends = mod_type->extends,
        .conditions = module->conditions.v + mod_type->conditions,
        .nconditions = mod_type->nconditions,
        .has_member_conditions = mod_type->nmember_conditions > 0,
        .equates = module->equates.v + mod_type->equates,
        .nequates = mod_type->nequates,
        .file_ty = NULL
    };
}


int query_check_inherits_conforms(
    const QueryCtx *ctx,
    const InheritSource *source,
    const TextSlice *params,
    uint32_t nparams,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    SemaNameRef proto_ref,
    bool *out_any_clause,
    int depth
) {
    const MsfSemaResult *result = ctx->result;
    TextSlice proto = query_resolve_ref(ctx, proto_ref);
    bool has_eq = ctx->bind == NULL &&
                  (source->file_ty != NULL
                      ? query_file_type_has_equates(result, source->file_ty)
                      : source->nequates > 0);
    bool any_unknown = false;

    for (uint32_t idx = 0; idx < source->ninherits; idx++) {
        SemaNameRef inh_ref = name_ref_id(source->names, source->inherits[idx]);
        int reaches = ctx->bind != NULL
            ? (bind_inherits_reach(ctx, inh_ref, proto_ref)
                ? MSF_SEMA_CONFORMS_YES
                : MSF_SEMA_CONFORMS_NO)
            : query_name_reaches(ctx, query_resolve_ref(ctx, inh_ref), proto, depth + 1);

        if (reaches == MSF_SEMA_CONFORMS_YES) {
            bool unconditional = ctx->bind != NULL
                ? source->nconditions == 0
                : (!source->extends ||
                   (source->nconditions == 0 && !source->has_member_conditions && !has_eq));
            if (unconditional) {
                return MSF_SEMA_CONFORMS_YES;
            }
            if (out_any_clause != NULL) {
                *out_any_clause = true;
            }

            int cond = check_conditions(
                ctx,
                params,
                nparams,
                args,
                nargs,
                arg_names,
                arg_tyargs,
                source->conditions,
                source->nconditions,
                source->names,
                ctx->bind == NULL && source->has_member_conditions,
                depth
            );

            for (size_t eq_idx = 0;
                 cond != MSF_SEMA_CONFORMS_NO && has_eq && eq_idx < source->nequates;
                 eq_idx++) {
                if (source->file_ty != NULL &&
                    !file_equate_in_type_scope(
                        result,
                        source->file_ty,
                        source->equates[eq_idx].scope)) {
                    continue;
                }

                int eq = match_equated_ty(
                    ctx,
                    params,
                    nparams,
                    args,
                    nargs,
                    arg_names,
                    arg_tyargs,
                    source->names,
                    source->equates[eq_idx].left,
                    source->names,
                    source->tyargs,
                    source->equates[eq_idx].right,
                    source->names,
                    source->tyargs,
                    depth + 1
                );
                if (eq == MSF_SEMA_CONFORMS_NO) {
                    cond = MSF_SEMA_CONFORMS_NO;
                } else if (eq == MSF_SEMA_CONFORMS_UNKNOWN) {
                    cond = MSF_SEMA_CONFORMS_UNKNOWN;
                }
            }

            if (cond == MSF_SEMA_CONFORMS_YES) {
                return MSF_SEMA_CONFORMS_YES;
            }
            if (cond == MSF_SEMA_CONFORMS_UNKNOWN) {
                any_unknown = true;
            }
        } else if (reaches == MSF_SEMA_CONFORMS_UNKNOWN) {
            any_unknown = true;
        }
    }

    return any_unknown ? MSF_SEMA_CONFORMS_UNKNOWN : MSF_SEMA_CONFORMS_NO;
}


/* ============================================================
 * BIND-TIME UNAPPLIED NAME WALK AND CONDITIONAL CLAUSE SCANNING
 * ============================================================ */

static bool slice_primary_kind(const QueryCtx *ctx, SemaNameRef name_ref, TextSlice *out_kind) {
    Bind *bind = ctx->bind;
    const MsfSemaResult *result = ctx->result;
    TextSlice slice = query_resolve_ref(ctx, name_ref);
    if (slice.text == NULL || slice.len > MAX_QUERY_NAME) {
        return false;
    }

    bool qualified = slice_has_dot(slice);
    if (!qualified && name_ref.names == result->names) {
        uint32_t resolved = nested_one(bind, name_ref.u.id);
        if (resolved != name_ref.u.id) {
            name_ref = name_ref_id(result->names, resolved);
            slice = query_resolve_ref(ctx, name_ref);
            qualified = slice_has_dot(slice);
            if (slice.text == NULL || slice.len > MAX_QUERY_NAME) {
                return false;
            }
        }
    }

    bool found = false;
    bool final_flag = false;
    TextSlice chosen_kind = { 0 };

    uint32_t file_id = name_ref.names == result->names
        ? name_ref.u.id
        : msf_names_find(result->names, slice.text, slice.len);
    const FileTypes *local_types = (file_id != UINT32_MAX && file_id != MSF_SEMA_NO_NAME)
        ? file_types(bind)
        : NULL;

    for (int32_t idx = local_types != NULL ? chain(&local_types->by_name, file_id) : -1;
         idx >= 0;
         idx = local_types->by_name.next[idx]) {
        const MsfSemaType *type = &result->types[idx];
        if (type->extends) {
            continue;
        }

        TextSlice cur_kind = query_slice_for_ctx(ctx, result->names, type->kind);
        if ((type->nested && !qualified) ||
            cur_kind.text == NULL ||
            (found && (!same_slice(chosen_kind, cur_kind) || final_flag != type->final))) {
            return false;
        }
        chosen_kind = cur_kind;
        final_flag = type->final;
        found = true;
    }

    uint8_t copy[MAX_QUERY_NAME];
    memcpy(copy, slice.text, slice.len);
    QueuedType hits[64];
    uint32_t nhits = types_seen(bind, copy, slice.len, hits, 64);

    for (uint32_t idx = 0; idx < nhits; idx++) {
        const MsfModule *module = bind->universe[hits[idx].module];
        const ModuleType *mod_type = &module->types.v[hits[idx].type];
        TextSlice cur_kind = query_slice_for_ctx(ctx, &module->names, mod_type->kind);

        if ((mod_type->nested && !qualified) ||
            cur_kind.text == NULL ||
            (found && (!same_slice(chosen_kind, cur_kind) || final_flag != mod_type->final))) {
            return false;
        }
        chosen_kind = cur_kind;
        final_flag = mod_type->final;
        found = true;
    }

    if (found) {
        *out_kind = chosen_kind;
    }
    return found;
}


static bool query_conforms_as_declared(const QueryCtx *ctx, SemaNameRef name_ref) {
    TextSlice kind_slice = { 0 };
    if (!ctx->bind->members_closed ||
        !slice_primary_kind(ctx, name_ref, &kind_slice) ||
        !slice_in_list(ctx->rules, ctx->rules->explicit_kinds, kind_slice)) {
        return false;
    }

    for (uint32_t idx = 0; idx < ctx->nwanted; idx++) {
        if (!slice_in_list(
                ctx->rules,
                ctx->rules->explicit_protocols,
                query_resolve_ref(ctx, ctx->wanted[idx]))) {
            return false;
        }
    }
    return true;
}


uint32_t protocols_meant_refs(
    Bind *bind,
    TextSlice name_slice,
    SemaNameRef *out_parts,
    uint32_t room
) {
    uint32_t count = 0;

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse && count == 0; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mid = msf_names_find(&module->names, name_slice.text, name_slice.len);
        if (mid == UINT32_MAX || chain(&module->types_by_name, mid) >= 0) {
            continue;
        }

        for (int32_t idx = chain(&module->aliases_by_name, mid);
             idx >= 0 && count < room;
             idx = module->aliases_by_name.next[idx]) {
            if (module->aliases.v[idx].type != MSF_SEMA_NO_NAME) {
                out_parts[count++] = name_ref_id(&module->names, module->aliases.v[idx].type);
            }
        }
    }

    return count;
}


static int bind_alias_conforms(
    const QueryCtx *ctx,
    SemaNameRef name_ref,
    TextSlice cur_slice,
    int depth
) {
    SemaNameRef parts[MAX_PROTO_SET];
    uint32_t nparts = protocols_meant_refs(ctx->bind, cur_slice, parts, MAX_PROTO_SET);
    if (nparts == 0) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    int alias_res = MSF_SEMA_CONFORMS_NO;
    for (uint32_t idx = 0; idx < nparts; idx++) {
        if (query_same_ref(ctx, parts[idx], name_ref)) {
            return MSF_SEMA_CONFORMS_UNKNOWN;
        }

        int one = query_conforms_name_walk(ctx, parts[idx], false, depth + 1);
        if (one > 0) {
            return MSF_SEMA_CONFORMS_YES;
        }
        if (one < 0) {
            alias_res = MSF_SEMA_CONFORMS_UNKNOWN;
        }
    }

    return alias_res;
}


static int walk_inherit_refs(
    const QueryCtx *ctx,
    const MsfNames *names,
    const uint32_t *inherits,
    uint32_t count,
    int depth,
    int acc
) {
    for (uint32_t idx = 0; idx < count; idx++) {
        int one = query_conforms_name_walk(ctx, name_ref_id(names, inherits[idx]), false, depth + 1);
        if (one > 0) {
            return MSF_SEMA_CONFORMS_YES;
        }
        if (one < 0) {
            acc = MSF_SEMA_CONFORMS_UNKNOWN;
        }
    }
    return acc;
}


static int bind_module_type_conforms(
    const QueryCtx *ctx,
    size_t mod_idx,
    const ModuleType *mod_type,
    bool as_declared,
    int depth
) {
    const MsfModule *module = ctx->bind->universe[mod_idx];
    if (mod_type->nested && !slice_has_dot(query_slice_for_ctx(ctx, &module->names, mod_type->name))) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    TextSlice kind_slice = mod_type->kind == MSF_SEMA_NO_NAME
        ? (TextSlice) { 0 }
        : query_slice_for_ctx(ctx, &module->names, mod_type->kind);

    int mod_res = (mod_idx != 0 && !as_declared && !is_protocol_word(ctx->rules, kind_slice))
        ? MSF_SEMA_CONFORMS_UNKNOWN
        : MSF_SEMA_CONFORMS_NO;

    MsfSemaFacts facts = (ctx->skip_fact != 0 || ctx->unknown_fact != 0)
        ? module_type_facts(ctx->bind, mod_idx, mod_type)
        : mod_type->facts;

    if (ctx->skip_fact != 0 && msf_sema_facts_has(facts, (unsigned)(ctx->skip_fact - 1))) {
        return MSF_SEMA_CONFORMS_NO;
    }
    if (ctx->unknown_fact != 0 && msf_sema_facts_has(facts, (unsigned)(ctx->unknown_fact - 1))) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }
    if (!mod_type->extends &&
        mod_type->implied != 0 &&
        query_module_implied_conforms(ctx, mod_type->implied, false, (TextSlice) { 0 }, depth)) {
        return MSF_SEMA_CONFORMS_YES;
    }
    if (mod_type->nested) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    if ((mod_idx == 0 || !as_declared) &&
        !mod_type->extends &&
        kind_slice.text != NULL &&
        bind_implied_conformance(
            ctx->bind,
            ctx->wanted,
            ctx->nwanted,
            kind_slice,
            -1,
            ctx->unknown_fact,
            ctx->skip_fact,
            ctx->seen,
            depth) != 0) {
        mod_res = MSF_SEMA_CONFORMS_UNKNOWN;
    }

    return walk_inherit_refs(
        ctx,
        &module->names,
        module->inherits.v + mod_type->inherits,
        mod_type->ninherits,
        depth,
        mod_res
    );
}


static int conforms_name_body(const QueryCtx *ctx, SemaNameRef name_ref, int depth) {
    const MsfSemaResult *result = ctx->result;
    uint8_t copy[MAX_QUERY_NAME];
    TextSlice pinned;
    if (!pin_slice(query_resolve_ref(ctx, name_ref), copy, &pinned)) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }

    uint32_t file_id = name_ref.names == result->names
        ? name_ref.u.id
        : msf_names_find(result->names, pinned.text, pinned.len);
    bool found = false;
    bool qualified_ref = slice_has_dot(pinned);
    int ans = MSF_SEMA_CONFORMS_NO;

    const FileTypes *local_types = (file_id != UINT32_MAX && file_id != MSF_SEMA_NO_NAME)
        ? file_types(ctx->bind)
        : NULL;

    for (int32_t type_idx = local_types != NULL ? chain(&local_types->by_name, file_id) : -1;
         type_idx >= 0;
         type_idx = local_types->by_name.next[type_idx]) {
        const MsfSemaType *type = &result->types[type_idx];
        if (ctx->skip_fact != 0 &&
            msf_sema_facts_has(type->facts, (unsigned)(ctx->skip_fact - 1))) {
            continue;
        }
        found = true;

        if ((!type->extends && type->nested && !qualified_ref) ||
            (ctx->unknown_fact != 0 &&
             msf_sema_facts_has(type->facts, (unsigned)(ctx->unknown_fact - 1)))) {
            return MSF_SEMA_CONFORMS_UNKNOWN;
        }

        int implied = (!type->extends && type->kind != MSF_SEMA_NO_NAME)
            ? bind_implied_conformance(
                ctx->bind,
                ctx->wanted,
                ctx->nwanted,
                query_slice_for_ctx(ctx, result->names, type->kind),
                type_idx,
                ctx->unknown_fact,
                ctx->skip_fact,
                ctx->seen,
                depth)
            : 0;

        if (implied > 0) {
            return MSF_SEMA_CONFORMS_YES;
        }
        if (!type->extends && type->nested) {
            return MSF_SEMA_CONFORMS_UNKNOWN;
        }
        if (implied < 0) {
            ans = MSF_SEMA_CONFORMS_UNKNOWN;
        }

        ans = walk_inherit_refs(
            ctx,
            result->names,
            result->inherits + type->inherits,
            type->ninherits,
            depth,
            ans
        );
        if (ans > 0) {
            return MSF_SEMA_CONFORMS_YES;
        }
    }

    bool use_cache =
        file_id != UINT32_MAX &&
        file_id != MSF_SEMA_NO_NAME &&
        pinned.len > 0 &&
        pinned.text[0] != 1;
    int as_declared = -1;
    int is_proto = -1;
    bool saw_alias = false;

    for (size_t mod_idx = 0; mod_idx < ctx->bind->nuniverse; mod_idx++) {
        const MsfModule *module = ctx->bind->universe[mod_idx];
        uint32_t mid = use_cache
            ? in_module(ctx->bind, mod_idx, file_id)
            : msf_names_find(&module->names, pinned.text, pinned.len);
        if (mid == UINT32_MAX) {
            continue;
        }

        if (chain(&module->aliases_by_name, mid) >= 0) {
            saw_alias = true;
        }

        for (int32_t idx = chain(&module->types_by_name, mid);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (mod_idx == 0 && mod_type->file == ctx->bind->file) {
                continue;
            }
            if (mod_type->extends) {
                if (is_proto < 0) {
                    is_proto = query_slice_is_protocol(ctx, pinned) ? 1 : 0;
                }
                if (is_proto > 0 || query_module_bare(ctx, mod_idx)) {
                    continue;
                }
            }

            found = true;
            if (as_declared < 0) {
                as_declared = query_conforms_as_declared(ctx, name_ref) ? 1 : 0;
            }

            int one = bind_module_type_conforms(ctx, mod_idx, mod_type, as_declared > 0, depth);
            if (one > 0) {
                return MSF_SEMA_CONFORMS_YES;
            }
            if (one < 0) {
                ans = MSF_SEMA_CONFORMS_UNKNOWN;
            }
        }
    }

    if (!found && saw_alias) {
        return bind_alias_conforms(ctx, name_ref, pinned, depth);
    }

    return found ? ans : MSF_SEMA_CONFORMS_UNKNOWN;
}


int query_conforms_name_walk(
    const QueryCtx *ctx,
    SemaNameRef name_ref,
    bool check_builtin_top,
    int depth
) {
    TextSlice dummy_kind = { 0 };
    if (check_builtin_top &&
        slice_in_list(ctx->rules, ctx->rules->tops, query_resolve_ref(ctx, name_ref)) &&
        !slice_primary_kind(ctx, name_ref, &dummy_kind)) {
        return ref_in_wanted(ctx, name_ref) ? MSF_SEMA_CONFORMS_YES : MSF_SEMA_CONFORMS_NO;
    }
    if (depth > ctx->max_depth) {
        return MSF_SEMA_CONFORMS_UNKNOWN;
    }
    if (ref_in_wanted(ctx, name_ref)) {
        return MSF_SEMA_CONFORMS_YES;
    }

    ConformsSeenRef local_seen;
    QueryCtx local_ctx;
    if (ctx->seen == NULL) {
        local_seen.n = 0;
        local_seen.cycle_hits = 0;
        local_ctx = *ctx;
        local_ctx.seen = &local_seen;
        ctx = &local_ctx;
    }

    ConformsSeenRef *seen = ctx->seen;
    int32_t slot = -1;
    for (uint32_t idx = 0; idx < seen->n; idx++) {
        if (query_same_ref(ctx, seen->name[idx], name_ref)) {
            if (seen->res[idx] == 2) {
                /* Active cycle break: mark transient so enclosing frames do not cache a false 0. */
                seen->cycle_hits++;
                return MSF_SEMA_CONFORMS_NO;
            }
            if (seen->res[idx] == 3) {
                slot = (int32_t)idx;
                break;
            }
            if (seen->res[idx] >= 0 || seen->depth[idx] <= depth) {
                return seen->res[idx];
            }
            slot = (int32_t)idx;
            break;
        }
    }

    if (slot < 0 && seen->n < 128) {
        slot = (int32_t)seen->n++;
        seen->name[slot] = name_ref;
    }
    if (slot >= 0) {
        seen->res[slot] = 2;
        seen->depth[slot] = (int8_t)depth;
    }

    uint32_t cycles_before = seen->cycle_hits;
    int ans = conforms_name_body(ctx, name_ref, depth);
    if (slot >= 0) {
        /* Do not poison the cache with a negative result that depended on an active cycle break. */
        if (ans != MSF_SEMA_CONFORMS_YES && seen->cycle_hits > cycles_before) {
            seen->res[slot] = 3;
        } else {
            seen->res[slot] = (int8_t)ans;
        }
        seen->depth[slot] = (int8_t)depth;
    }
    return ans;
}


static bool collect_clause_conds(
    const QueryCtx *ctx,
    const InheritSource *source,
    const MsfModule *module,
    SemaNameRef proto_ref,
    CondBuf *collect_conds,
    CondBuf *imported,
    int *how
) {
    for (uint32_t inh_idx = 0; inh_idx < source->ninherits; inh_idx++) {
        if (!bind_inherits_reach(ctx, name_ref_id(source->names, source->inherits[inh_idx]), proto_ref)) {
            continue;
        }
        if (source->nconditions == 0) {
            return true;
        }

        if (*how == 0) {
            const MsfSemaCondition *items = source->conditions;
            uint32_t count = source->nconditions;
            if (module != NULL) {
                cond_buf_clear(imported);
                import_module_conditions(
                    ctx->bind,
                    module,
                    (uint32_t)(source->conditions - module->conditions.v),
                    source->nconditions,
                    imported
                );
                items = cond_buf_cdata(imported);
                count = imported->count;
            }
            for (uint32_t c_idx = 0; c_idx < count; c_idx++) {
                cond_buf_push(collect_conds, items[c_idx], &ctx->bind->out->out_of_memory);
            }
        }
        *how = 1;
    }

    return false;
}


static int scan_bind_clauses(
    const QueryCtx *ctx,
    SemaNameRef outer_ref,
    SemaNameRef proto_ref,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    CondBuf *collect_conds,
    int depth
) {
    const MsfSemaResult *result = ctx->result;
    uint8_t outer_copy[MAX_QUERY_NAME];
    TextSlice pinned_outer;
    if (!pin_slice(query_resolve_ref(ctx, outer_ref), outer_copy, &pinned_outer)) {
        return collect_conds != NULL ? 0 : MSF_SEMA_CONFORMS_UNKNOWN;
    }

    SliceBuf params = { 0 };
    CondBuf imported = { 0 };
    uint32_t nparams = collect_conds != NULL
        ? 0
        : query_type_generic_params(ctx, pinned_outer, &params);
    const TextSlice *param_items = slice_buf_data(&params);
    bool any_clause = false;
    bool any_unknown = false;
    int how = 0;
    int ans = MSF_SEMA_CONFORMS_NO;

    uint32_t file_id = outer_ref.names == result->names
        ? outer_ref.u.id
        : msf_names_find(result->names, pinned_outer.text, pinned_outer.len);
    const FileTypes *local_types = (file_id != UINT32_MAX && file_id != MSF_SEMA_NO_NAME)
        ? file_types(ctx->bind)
        : NULL;

    for (int32_t idx = local_types != NULL ? chain(&local_types->by_name, file_id) : -1;
         idx >= 0;
         idx = local_types->by_name.next[idx]) {
        const MsfSemaType *type = &result->types[idx];
        if (ctx->skip_fact != 0 &&
            msf_sema_facts_has(type->facts, (unsigned)(ctx->skip_fact - 1))) {
            continue;
        }

        InheritSource source = query_file_inherit_source(result, type);
        if (collect_conds != NULL) {
            if (collect_clause_conds(ctx, &source, NULL, proto_ref, collect_conds, &imported, &how)) {
                return 2;
            }
            continue;
        }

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
            &any_clause,
            depth
        );
        if (res == MSF_SEMA_CONFORMS_YES) {
            ans = MSF_SEMA_CONFORMS_YES;
            goto done;
        }
        any_unknown |= res == MSF_SEMA_CONFORMS_UNKNOWN;
    }

    TypesOfName hits = types_named(ctx->bind, pinned_outer.text, pinned_outer.len);
    for (uint32_t idx = 0; idx < hits.count; idx++) {
        QueuedType hit = ctx->bind->type_hits.v[hits.first + idx];
        const MsfModule *module = ctx->bind->universe[hit.module];
        const ModuleType *mod_type = &module->types.v[hit.type];
        if (ctx->skip_fact != 0 &&
            msf_sema_facts_has(
                module_type_facts(ctx->bind, hit.module, mod_type),
                (unsigned)(ctx->skip_fact - 1))) {
            continue;
        }

        InheritSource source = query_module_inherit_source(module, mod_type);
        if (collect_conds != NULL) {
            if (collect_clause_conds(ctx, &source, module, proto_ref, collect_conds, &imported, &how)) {
                cond_buf_free(&imported);
                return 2;
            }
            continue;
        }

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
            &any_clause,
            depth
        );
        if (res == MSF_SEMA_CONFORMS_YES) {
            ans = MSF_SEMA_CONFORMS_YES;
            goto done;
        }
        any_unknown |= res == MSF_SEMA_CONFORMS_UNKNOWN;
    }

    cond_buf_free(&imported);
    if (collect_conds != NULL) {
        return how;
    }
    ans = (!any_clause || any_unknown) ? MSF_SEMA_CONFORMS_UNKNOWN : MSF_SEMA_CONFORMS_NO;

done:
    slice_buf_free(&params);
    return ans;
}


int conditional_conformance_ref(
    Bind *bind,
    uint32_t type_name,
    SemaNameRef proto_ref,
    CondBuf *conds
) {
    cond_buf_clear(conds);
    QueryCtx ctx = {
        .rules = bind->rules,
        .result = bind->out,
        .bind = bind,
        .max_depth = BIND_MAX_DEPTH
    };
    return scan_bind_clauses(
        &ctx,
        name_ref_id(bind->names, type_name),
        proto_ref,
        NULL,
        0,
        NULL,
        NULL,
        conds,
        0
    );
}


int conditional_conformance(Bind *bind, uint32_t type_name, uint32_t protocol, CondBuf *conds) {
    return conditional_conformance_ref(bind, type_name, name_ref_id(bind->names, protocol), conds);
}


int query_bind_arguments_meet_all(
    const QueryCtx *ctx,
    SemaNameRef outer_ref,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    int depth
) {
    int ans = MSF_SEMA_CONFORMS_UNKNOWN;

    for (uint32_t idx = 0; idx < ctx->nwanted; idx++) {
        int one = scan_bind_clauses(
            ctx,
            outer_ref,
            ctx->wanted[idx],
            args,
            nargs,
            arg_names,
            arg_tyargs,
            NULL,
            depth
        );
        if (one > 0) {
            return MSF_SEMA_CONFORMS_YES;
        }
        if (one == 0 && ans < 0) {
            ans = MSF_SEMA_CONFORMS_NO;
        }
    }

    return ans;
}
