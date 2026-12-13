/*
 * generic_query.c — Read-only queries over immutable `GenericEnv` closures.
 *
 * Answers equivalence-class resolution (`generic_env_resolve_chain`,
 * `generic_env_same_class`), conflict inspection (`generic_env_status`,
 * `generic_env_conflict_types`), closed and on-demand protocol bounds
 * (`generic_env_bounds_for_chain`, `generic_env_bounds_for_ty`), and
 * environment-aware type equality/conformance (`generic_env_ty_equals`,
 * `generic_env_ty_meets_bound`) without mutating published `GenericEnv` state.
 */

#include "internal.h"

/* ============================================================================
 * STATUS, CONFLICTS & EQUIVALENCE-CLASS RESOLUTION
 * ============================================================================ */

GenericEnvStatus generic_env_status(const GenericEnv *env) {
    return env ? env->status : GENERIC_ENV_OK;
}

bool generic_env_conflict_types(
    const GenericEnv *env,
    MsfSemaTy *first_out,
    MsfSemaTy *second_out
) {
    if (!env || env->status != GENERIC_ENV_CONFLICT) {
        return false;
    }
    for (uint32_t idx = 0; idx < env->nnodes; idx++) {
        if (env->nodes[idx].parent == idx && env->nodes[idx].conflicting) {
            if (first_out) {
                *first_out = env->nodes[idx].conflict_a;
            }
            if (second_out) {
                *second_out = env->nodes[idx].conflict_b;
            }
            return true;
        }
    }
    return false;
}

static int32_t lookup_chain(
    const GenericEnv *env,
    uint32_t root_name,
    int32_t root_decl,
    const uint32_t *members,
    uint32_t member_count
) {
    if (!env || member_count > DEP_MAX_PARTS) {
        return -1;
    }
    for (uint32_t idx = 0; idx < env->nnodes; idx++) {
        const GenericPath *path = &env->nodes[idx].path;
        if (path->root_name != root_name || path->nmembers != member_count) {
            continue;
        }
        if (root_decl >= 0) {
            if (path->root_decl != root_decl) {
                continue;
            }
        } else if (env->enclosing_id.where != MSF_DECL_NONE &&
                   path->root_id.where != MSF_DECL_NONE) {
            if (!msf_decl_same(path->root_id, env->enclosing_id)) {
                continue;
            }
        } else if (path->root_decl != root_decl) {
            continue;
        }

        bool match = true;
        for (uint32_t mem_idx = 0; mem_idx < member_count; mem_idx++) {
            if (path->members[mem_idx] != members[mem_idx]) {
                match = false;
                break;
            }
        }
        if (match) {
            return (int32_t)idx;
        }
    }
    return -1;
}

GenericEnvResult generic_env_resolve_chain(
    const GenericEnv *env,
    Bind *bind,
    uint32_t root_name,
    int32_t root_decl,
    const uint32_t *members,
    uint32_t member_count,
    MsfSemaTy *concrete_out,
    GenericPath *canon_out
) {
    (void)bind;
    if (!env) {
        return GENERIC_RES_NONE;
    }
    if (member_count > DEP_MAX_PARTS || env->status == GENERIC_ENV_LIMIT) {
        return GENERIC_RES_LIMIT;
    }

    int32_t idx = lookup_chain(env, root_name, root_decl, members, member_count);
    if (idx < 0) {
        return GENERIC_RES_NONE;
    }

    const GenericNode *root = &env->nodes[types_generic_uf_find_const(env, (uint32_t)idx)];
    if (root->conflicting) {
        return GENERIC_RES_CONFLICT;
    }
    if (root->has_concrete) {
        if (concrete_out) {
            *concrete_out = root->concrete;
        }
        return GENERIC_RES_CONCRETE;
    }
    const GenericNode *canon = &env->nodes[root->canon_node];
    if (canon_out) {
        *canon_out = canon->path;
    }
    return GENERIC_RES_CANONICAL;
}

bool generic_env_same_class(
    const GenericEnv *env,
    uint32_t root1,
    int32_t decl1,
    const uint32_t *members1,
    uint32_t count1,
    uint32_t root2,
    int32_t decl2,
    const uint32_t *members2,
    uint32_t count2
) {
    if (!env || env->status == GENERIC_ENV_LIMIT ||
        count1 > DEP_MAX_PARTS || count2 > DEP_MAX_PARTS) {
        return false;
    }
    int32_t id1 = lookup_chain(env, root1, decl1, members1, count1);
    int32_t id2 = lookup_chain(env, root2, decl2, members2, count2);
    if (id1 < 0 || id2 < 0) {
        return false;
    }
    return types_generic_uf_find_const(env, (uint32_t)id1) ==
           types_generic_uf_find_const(env, (uint32_t)id2);
}

/* ============================================================================
 * CLOSED & ON-DEMAND PROTOCOL BOUNDS
 * ============================================================================ */

uint32_t generic_env_bounds_for_chain(
    const GenericEnv *env,
    uint32_t root_name,
    int32_t root_decl,
    const uint32_t *members,
    uint32_t member_count,
    uint32_t *bounds_out,
    uint32_t room,
    bool *open_out
) {
    if (!env || !room) {
        return 0;
    }
    if (member_count > DEP_MAX_PARTS || env->status == GENERIC_ENV_LIMIT) {
        if (open_out) {
            *open_out = true;
        }
        return 0;
    }

    int32_t idx = lookup_chain(env, root_name, root_decl, members, member_count);
    if (idx < 0) {
        return 0;
    }
    const GenericNode *root = &env->nodes[types_generic_uf_find_const(env, (uint32_t)idx)];
    if (open_out && root->open) {
        *open_out = true;
    }

    uint32_t count = 0;
    for (uint32_t b_idx = 0; b_idx < root->nbounds && count < room; b_idx++) {
        bounds_out[count++] = env->bounds[root->bounds_first + b_idx];
    }
    return count;
}

/*
 * On-demand finite requirement expansion for deep queried paths (`A.X.X.X`):
 * derives bounds of the final associated type from its 1-shorter prefix's
 * protocol bounds without mutating the immutable `GenericEnv`.
 */
static void collect_bounds_for_path_ondemand(
    const GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    int32_t scope_id,
    const GenericPath *path,
    U32Buf *dst,
    bool *open_out,
    bool *oom_out,
    uint32_t depth
) {
    if (*oom_out || depth > DEP_MAX_PARTS) {
        return;
    }

    uint32_t env_bounds[GENERIC_ENV_BOUNDS_ROOM];
    bool env_open = false;
    uint32_t env_count = generic_env_bounds_for_chain(
        env,
        path->root_name,
        path->root_decl,
        path->members,
        path->nmembers,
        env_bounds,
        GENERIC_ENV_BOUNDS_ROOM,
        &env_open
    );
    if (env_open) {
        *open_out = true;
    }
    for (uint32_t idx = 0; idx < env_count && !*oom_out; idx++) {
        types_generic_add_unique_bound(dst, env_bounds[idx], open_out, oom_out);
    }

    types_generic_collect_scope_bounds(bind, scope_id, path, dst, open_out, oom_out);

    if (path->nmembers > 0 && !*oom_out) {
        GenericPath prefix = *path;
        prefix.nmembers--;
        uint32_t last_member = path->members[path->nmembers - 1];
        U32Buf pref_bounds = {0};
        collect_bounds_for_path_ondemand(
            env,
            bind,
            chains,
            scope_id,
            &prefix,
            &pref_bounds,
            open_out,
            oom_out,
            depth + 1
        );

        CondBuf member_conds = {0};
        EquateBuf proto_equates = {0};
        const uint32_t *protos = u32_buf_cdata(&pref_bounds);
        for (uint32_t idx = 0; idx < pref_bounds.count && !*oom_out; idx++) {
            uint32_t proto = protos[idx];
            if (!type_is_protocol(bind, proto)) {
                continue;
            }
            if (chains) {
                uint32_t assoc_bound = assoc_bound_in(bind, chains, proto, last_member);
                if (assoc_bound != MSF_SEMA_NO_NAME) {
                    types_generic_add_unique_bound(dst, assoc_bound, open_out, oom_out);
                }
            }
            if (!protocol_requirements_collect(bind, proto, &member_conds, &proto_equates)) {
                *oom_out = true;
                break;
            }
            const MsfSemaCondition *conds = cond_buf_cdata(&member_conds);
            for (uint32_t c_idx = 0; c_idx < member_conds.count && !*oom_out; c_idx++) {
                if (conds[c_idx].name == last_member) {
                    types_generic_add_unique_bound(dst, conds[c_idx].bound, open_out, oom_out);
                }
            }
        }
        cond_buf_free(&member_conds);
        equate_buf_free(&proto_equates);
        u32_buf_free(&pref_bounds);
    }
}

uint32_t generic_env_bounds_for_ty(
    Bind *bind,
    const Chains *chains,
    int32_t scope_id,
    MsfSemaTy type,
    uint32_t *bounds_out,
    uint32_t room,
    bool *open_out
) {
    if (!bind || scope_id < 0 || !room) {
        return 0;
    }
    const GenericEnv *env = generic_env_for_scope(bind, chains, scope_id);
    if (!env) {
        return 0;
    }
    if (env->status == GENERIC_ENV_LIMIT) {
        if (open_out) {
            *open_out = true;
        }
        return 0;
    }

    bool hit_limit = false;
    GenericPath path;
    if (!types_generic_extract_path(bind, chains, scope_id, type, &path, &hit_limit)) {
        if (hit_limit && open_out) {
            *open_out = true;
        }
        return 0;
    }

    U32Buf tmp = {0};
    bool open = false;
    bool oom = false;
    collect_bounds_for_path_ondemand(env, bind, chains, scope_id, &path, &tmp, &open, &oom, 0);
    if (oom) {
        bind->out->out_of_memory = true;
    }
    if (open_out && open) {
        *open_out = true;
    }

    uint32_t count = 0;
    const uint32_t *items = u32_buf_cdata(&tmp);
    for (uint32_t idx = 0; idx < tmp.count && count < room; idx++) {
        bounds_out[count++] = items[idx];
    }
    u32_buf_free(&tmp);
    return count;
}

/* ============================================================================
 * ENVIRONMENT-AWARE TYPE EQUALITY & BOUND SATISFACTION
 * ============================================================================ */

static bool resolve_path_concrete(
    const GenericEnv *env,
    Bind *bind,
    const GenericPath *path,
    MsfSemaTy *concrete_out,
    bool *hit_limit_out
) {
    GenericEnvResult res = generic_env_resolve_chain(
        env,
        bind,
        path->root_name,
        path->root_decl,
        path->members,
        path->nmembers,
        concrete_out,
        NULL
    );
    if (res == GENERIC_RES_LIMIT && hit_limit_out) {
        *hit_limit_out = true;
    }
    return res == GENERIC_RES_CONCRETE;
}

static bool ty_equals_in_env(
    const GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    MsfSemaTy one,
    MsfSemaTy other,
    bool *hit_limit_out,
    int depth
) {
    if (depth > 32) {
        if (hit_limit_out) {
            *hit_limit_out = true;
        }
        return false;
    }
    if (env && env->status == GENERIC_ENV_LIMIT) {
        if (hit_limit_out) {
            *hit_limit_out = true;
        }
        return false;
    }
    if (same_ty(bind, one, other) == SAME_YES) {
        return true;
    }

    if (env) {
        int32_t scope_id = env->scope;
        bool lim1 = false;
        bool lim2 = false;
        GenericPath path1;
        GenericPath path2;
        bool ok1 = types_generic_extract_path(bind, chains, scope_id, one, &path1, &lim1);
        bool ok2 = types_generic_extract_path(bind, chains, scope_id, other, &path2, &lim2);
        if (lim1 || lim2) {
            if (hit_limit_out) {
                *hit_limit_out = true;
            }
            return false;
        }
        if (ok1 && ok2) {
            if (types_generic_same_path(&path1, &path2)) {
                return true;
            }
            int32_t id1 = types_generic_find_path(env, &path1);
            int32_t id2 = types_generic_find_path(env, &path2);
            if (id1 >= 0 && id2 >= 0 &&
                types_generic_uf_find_const(env, (uint32_t)id1) ==
                    types_generic_uf_find_const(env, (uint32_t)id2)) {
                return true;
            }
        }

        MsfSemaTy concrete = ty_none();
        bool lim = false;
        if (ok1 && resolve_path_concrete(env, bind, &path1, &concrete, &lim)) {
            return ty_equals_in_env(env, bind, chains, concrete, other, hit_limit_out, depth + 1);
        }
        if (lim) {
            if (hit_limit_out) {
                *hit_limit_out = true;
            }
            return false;
        }
        if (ok2 && resolve_path_concrete(env, bind, &path2, &concrete, &lim)) {
            return ty_equals_in_env(env, bind, chains, one, concrete, hit_limit_out, depth + 1);
        }
        if (lim) {
            if (hit_limit_out) {
                *hit_limit_out = true;
            }
            return false;
        }
    }

    if (!ty_same_head(one, other)) {
        return false;
    }
    for (uint32_t idx = 0; idx < one.nargs; idx++) {
        if (!ty_equals_in_env(
                env,
                bind,
                chains,
                bind->out->tyargs[one.args + idx],
                bind->out->tyargs[other.args + idx],
                hit_limit_out,
                depth + 1
            )) {
            return false;
        }
    }
    return one.nargs > 0;
}

bool generic_env_ty_equals(
    const GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    MsfSemaTy one,
    MsfSemaTy other,
    bool *hit_limit_out
) {
    return ty_equals_in_env(env, bind, chains, one, other, hit_limit_out, 0);
}

static bool nominal_meets_bound(Bind *bind, MsfSemaTy type, uint32_t req_bound) {
    if (type.name == req_bound) {
        return true;
    }
    if (type.nargs > 0) {
        SemaNameRef wanted = name_ref_id(bind->names, req_bound);
        ConformsQueryOpts opts = {
            .bind = bind,
            .wanted = &wanted,
            .nwanted = 1,
        };
        return conforms_query_ty(&opts, type, 0) == MSF_SEMA_CONFORMS_YES;
    }
    bool open = false;
    return type_reaches_name(bind, type.name, req_bound, &open);
}

bool generic_env_ty_meets_bound(
    const GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    MsfSemaTy type,
    uint32_t req_bound,
    bool *hit_limit_out
) {
    if (req_bound == MSF_SEMA_NO_NAME) {
        return true;
    }
    if (env && env->status == GENERIC_ENV_LIMIT) {
        if (hit_limit_out) {
            *hit_limit_out = true;
        }
        return false;
    }

    bool open = false;
    if (type.kind == MSF_SEMA_TY_NOMINAL && !type.top) {
        return nominal_meets_bound(bind, type, req_bound);
    }
    if (type.kind == MSF_SEMA_TY_GENERIC_PARAM && type.bound != MSF_SEMA_NO_NAME &&
        (type.bound == req_bound || type_reaches_name(bind, type.bound, req_bound, &open))) {
        return true;
    }
    if (!env) {
        return false;
    }

    bool lim = false;
    GenericPath path;
    if (!types_generic_extract_path(bind, chains, env->scope, type, &path, &lim)) {
        if (lim && hit_limit_out) {
            *hit_limit_out = true;
        }
        return false;
    }

    MsfSemaTy concrete = ty_none();
    GenericEnvResult res = generic_env_resolve_chain(
        env,
        bind,
        path.root_name,
        path.root_decl,
        path.members,
        path.nmembers,
        &concrete,
        NULL
    );
    if (res == GENERIC_RES_LIMIT) {
        if (hit_limit_out) {
            *hit_limit_out = true;
        }
        return false;
    }
    if (res == GENERIC_RES_CONCRETE && concrete.kind == MSF_SEMA_TY_NOMINAL && !concrete.top) {
        if (nominal_meets_bound(bind, concrete, req_bound)) {
            return true;
        }
    }

    uint32_t bounds[GENERIC_ENV_BOUNDS_ROOM];
    bool bounds_open = false;
    uint32_t count = generic_env_bounds_for_chain(
        env,
        path.root_name,
        path.root_decl,
        path.members,
        path.nmembers,
        bounds,
        GENERIC_ENV_BOUNDS_ROOM,
        &bounds_open
    );
    for (uint32_t idx = 0; idx < count; idx++) {
        if (bounds[idx] == req_bound ||
            type_reaches_name(bind, bounds[idx], req_bound, &open)) {
            return true;
        }
    }
    return false;
}
