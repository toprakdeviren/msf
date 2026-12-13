/*
 * generic_env.c — Scope & target `GenericEnv` closure construction and cache.
 *
 * Single owner of declarative scope-level generic requirement closure:
 *   - Order-independent same-type equivalence classes (union-find).
 *   - Structural concrete unification (`Array<T> == Array<U>` -> `T == U`;
 *     incompatible heads record `GENERIC_ENV_CONFLICT` with both conflicting
 *     types rather than silently picking one).
 *   - Prefix congruence (`A == B` -> `A.X == B.X`).
 *   - Protocol requirement propagation (`protocol Q: P where X: R` and
 *     `where X == Int` propagated through protocol inheritance into conforming
 *     generic paths).
 *   - Associated-type and protocol-`Self` identity preservation (`MsfDeclId`).
 *   - Explicit resource limit tracking (`DEP_MAX_PARTS`,
 *     `GENERIC_ENV_MAX_NODES`, `GENERIC_ENV_MAX_ITERS`) with zero silent
 *     truncation or partial-closure promotion.
 *
 * Lifecycle:
 *   - Built lazily per lexical scope after Pass-1 summaries are frozen.
 *   - Immutable once published into `Bind.generic_envs.by_scope[scope]`;
 *     never publishes a partially constructed environment on OOM.
 *   - Read-only queries over closed `GenericEnv` live in `generic_query.c`.
 */

#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <time.h>

_Static_assert(
    GENERIC_PATH_MAX_PARTS == DEP_MAX_PARTS,
    "GenericPath capacity must match DEP_MAX_PARTS"
);

/*
 * Sentinel stored in `by_scope[scope]` for scopes with zero requirements,
 * avoiding heap allocation on non-generic scopes.
 */
static GenericEnv g_empty_env_sentinel;
#define EMPTY_ENV_SENTINEL (&g_empty_env_sentinel)

/* Test-only allocation failure injection countdown (`0` = disabled). */
static _Atomic int g_alloc_fail_countdown = 0;

/* ============================================================================
 * ALLOCATION & CACHE LIFECYCLE
 * ============================================================================ */

void generic_env_set_alloc_fail(int countdown) {
    atomic_store_explicit(&g_alloc_fail_countdown, countdown, memory_order_relaxed);
}

static bool env_should_fail_alloc(void) {
    int cur = atomic_load_explicit(&g_alloc_fail_countdown, memory_order_relaxed);
    while (cur > 0) {
        if (atomic_compare_exchange_weak_explicit(
                &g_alloc_fail_countdown, &cur, cur - 1, memory_order_relaxed, memory_order_relaxed
            )) {
            return cur == 1;
        }
    }
    return false;
}

static void *env_calloc(size_t count, size_t size) {
    if (env_should_fail_alloc()) {
        return NULL;
    }
    return calloc(count, size);
}

static void *env_realloc(void *ptr, size_t size) {
    if (env_should_fail_alloc()) {
        return NULL;
    }
    return realloc(ptr, size);
}

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void free_generic_env(GenericEnv *env) {
    if (!env || env == EMPTY_ENV_SENTINEL) {
        return;
    }
    free(env->nodes);
    free(env->bounds);
    free(env);
}

void generic_env_cache_free(GenericEnvCache *cache) {
    if (!cache) {
        return;
    }
    if ((cache->hits || cache->misses || cache->empty_hits || cache->built) &&
        getenv("MSF_GENERIC_ENV_STATS")) {
        fprintf(
            stderr,
            "generic_env_stats: built=%llu empty_hits=%llu hits=%llu misses=%llu build_us=%.1f\n",
            (unsigned long long)cache->built,
            (unsigned long long)cache->empty_hits,
            (unsigned long long)cache->hits,
            (unsigned long long)cache->misses,
            (double)cache->build_ns / 1000.0
        );
    }
    for (size_t idx = 0; idx < cache->cap; idx++) {
        free_generic_env(cache->by_scope[idx]);
    }
    free(cache->by_scope);
    cache->by_scope = NULL;
    cache->cap = 0;
}

/* ============================================================================
 * PARAMETER & PROTOCOL-SELF DECLARATION IDENTITY
 * ============================================================================ */

static MsfDeclId no_decl_id(void) {
    return (MsfDeclId){.where = MSF_DECL_NONE};
}

static MsfDeclId enclosing_type_decl_id(const Bind *bind, int32_t scope_id) {
    if (!bind || scope_id < 0) {
        return no_decl_id();
    }

    const MsfSemaResult *out = bind->out;
    for (int32_t cur = scope_id; cur >= 0 && (size_t)cur < out->nscopes;
         cur = out->scopes[cur].parent) {
        const ScopeKept *kept = &bind->scope_kept.v[cur];
        int32_t type_idx = (kept->type_of >= 0) ? kept->type_of : kept->type_around;
        if (type_idx < 0 || (size_t)type_idx >= out->ntypes) {
            continue;
        }

        const MsfSemaType *type = &out->types[type_idx];
        if (!type->extends && type->decl != UINT32_MAX && type->decl < out->ndecls) {
            return msf_sema_file_decl(out, type->decl);
        }
        if (type->extends && type->target.where != MSF_DECL_NONE) {
            return type->target;
        }
        if (type->extends) {
            int32_t local_decl = -1;
            for (size_t idx = 0; idx < out->ntypes; idx++) {
                const MsfSemaType *cand = &out->types[idx];
                if (cand->extends || cand->name != type->name || cand->decl == UINT32_MAX ||
                    cand->decl >= out->ndecls) {
                    continue;
                }
                if (local_decl >= 0) {
                    local_decl = -1;
                    break;
                }
                local_decl = (int32_t)cand->decl;
            }
            if (local_decl >= 0) {
                return msf_sema_file_decl(out, (uint32_t)local_decl);
            }
        }
        return no_decl_id();
    }
    return no_decl_id();
}

int32_t generic_param_decl_in_scope(Bind *bind, int32_t scope_id, uint32_t name) {
    if (!bind || scope_id < 0 || name == MSF_SEMA_NO_NAME || name == self_name(bind)) {
        return -1;
    }

    const MsfSemaResult *out = bind->out;
    const FileDecls *fd = file_decls(bind);
    if (!fd) {
        return -1;
    }
    for (int32_t cur = scope_id; cur >= 0 && (size_t)cur < out->nscopes;
         cur = out->scopes[cur].parent) {
        for (int32_t decl_id = chain(&fd->by_scope, (uint32_t)cur);
             decl_id >= 0;
             decl_id = fd->by_scope.next[decl_id]) {
            if (out->decls[decl_id].parameter && out->decls[decl_id].name == name) {
                return decl_id;
            }
        }
    }
    return -1;
}

static MsfDeclId generic_root_decl_id(
    Bind *bind,
    int32_t scope_id,
    uint32_t name,
    int32_t local_decl
) {
    if (local_decl >= 0 && (size_t)local_decl < bind->out->ndecls) {
        return msf_sema_file_decl(bind->out, (uint32_t)local_decl);
    }
    if (name == self_name(bind)) {
        return enclosing_type_decl_id(bind, scope_id);
    }
    return no_decl_id();
}

MsfDeclId generic_param_decl_id_in_scope(Bind *bind, int32_t scope_id, uint32_t name) {
    int32_t local_decl = generic_param_decl_in_scope(bind, scope_id, name);
    return generic_root_decl_id(bind, scope_id, name, local_decl);
}

static uint32_t scope_depth_of(const MsfSemaResult *out, int32_t scope_id) {
    uint32_t depth = 0;
    for (int32_t cur = scope_id; cur >= 0 && (size_t)cur < out->nscopes;
         cur = out->scopes[cur].parent) {
        depth++;
    }
    return depth;
}

static GenericRank compute_rank(
    const MsfSemaResult *out,
    int32_t root_decl,
    uint32_t member_count
) {
    GenericRank rank = {0, 0, 1 + member_count};
    if (root_decl >= 0 && (size_t)root_decl < out->ndecls) {
        rank.depth = scope_depth_of(out, (int32_t)out->decls[root_decl].scope);
        rank.order = (uint32_t)root_decl;
    }
    return rank;
}

static bool rank_better(GenericRank left, GenericRank right) {
    if (left.parts != right.parts) {
        return left.parts < right.parts;
    }
    if (left.depth != right.depth) {
        return left.depth < right.depth;
    }
    return left.order < right.order;
}

bool types_generic_same_path(const GenericPath *left, const GenericPath *right) {
    if (left->root_name != right->root_name || left->nmembers != right->nmembers) {
        return false;
    }
    if (left->root_id.where != MSF_DECL_NONE || right->root_id.where != MSF_DECL_NONE) {
        if (!msf_decl_same(left->root_id, right->root_id)) {
            return false;
        }
    } else if (left->root_decl != right->root_decl) {
        return false;
    }
    for (uint32_t idx = 0; idx < left->nmembers; idx++) {
        if (left->members[idx] != right->members[idx]) {
            return false;
        }
    }
    return true;
}

/* ============================================================================
 * PARAMETRIC PATH EXTRACTION FROM MsfSemaTy
 * ============================================================================ */

static bool unroll_dep_chain(
    const MsfSemaResult *out,
    MsfSemaTy type,
    MsfSemaTy *root_out,
    uint32_t *members_out,
    uint32_t *member_count_out,
    bool *hit_limit_out
) {
    uint32_t reversed[DEP_MAX_PARTS];
    uint32_t count = 0;
    MsfSemaTy cur = type;

    while (cur.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        if (count >= DEP_MAX_PARTS) {
            if (hit_limit_out) {
                *hit_limit_out = true;
            }
            return false;
        }
        reversed[count++] = cur.name;
        if (!cur.nargs) {
            return false;
        }
        cur = out->tyargs[cur.args];
    }

    *root_out = cur;
    for (uint32_t idx = 0; idx < count; idx++) {
        members_out[idx] = reversed[count - 1 - idx];
    }
    *member_count_out = count;
    return true;
}

bool types_generic_extract_path(
    Bind *bind,
    const Chains *chains,
    int32_t scope_id,
    MsfSemaTy type,
    GenericPath *out_path,
    bool *hit_limit_out
) {
    memset(out_path, 0, sizeof *out_path);
    out_path->root_name = MSF_SEMA_NO_NAME;
    out_path->root_decl = -1;

    MsfSemaTy root = ty_none();
    uint32_t members[DEP_MAX_PARTS];
    uint32_t count = 0;
    if (!unroll_dep_chain(bind->out, type, &root, members, &count, hit_limit_out)) {
        return false;
    }

    bool param_like =
        (root.kind == MSF_SEMA_TY_GENERIC_PARAM || root.kind == MSF_SEMA_TY_DYNAMIC_SELF) &&
        (count > 0 || !root.nargs);
    bool bare_nominal =
        root.kind == MSF_SEMA_TY_NOMINAL && !root.nargs && !root.top &&
        (count > 0 || root.name != self_name(bind));
    if (!param_like && !bare_nominal) {
        return false;
    }

    int32_t decl_id = generic_param_decl_in_scope(bind, scope_id, root.name);
    if (root.name != self_name(bind) && decl_id < 0) {
        MsfSemaTy around = (scope_id >= 0) ? enclosing_ty(bind, (uint32_t)scope_id) : ty_none();
        if (chains && around.kind == MSF_SEMA_TY_NOMINAL &&
            type_is_protocol(bind, around.name) &&
            associated_of(bind, chains, around.name, root.name)) {
            if (count + 1 > DEP_MAX_PARTS) {
                if (hit_limit_out) {
                    *hit_limit_out = true;
                }
                return false;
            }
            out_path->root_name = self_name(bind);
            out_path->root_decl = -1;
            out_path->root_id = enclosing_type_decl_id(bind, scope_id);
            out_path->members[0] = root.name;
            if (count) {
                memcpy(out_path->members + 1, members, count * sizeof *members);
            }
            out_path->nmembers = count + 1;
            return true;
        }
        if (root.kind == MSF_SEMA_TY_NOMINAL) {
            return false;
        }
    }

    out_path->root_name = root.name;
    out_path->root_decl = decl_id;
    out_path->root_id = generic_root_decl_id(bind, scope_id, root.name, decl_id);
    if (count) {
        memcpy(out_path->members, members, count * sizeof *members);
    }
    out_path->nmembers = count;
    return true;
}

/* ============================================================================
 * UNION-FIND, NODE INTERNING & CONCRETE STRUCTURAL UNIFICATION
 * ============================================================================ */

static uint32_t uf_find(GenericEnv *env, uint32_t node_idx) {
    uint32_t root = node_idx;
    while (env->nodes[root].parent != root) {
        root = env->nodes[root].parent;
    }
    while (env->nodes[node_idx].parent != root) {
        uint32_t next = env->nodes[node_idx].parent;
        env->nodes[node_idx].parent = root;
        node_idx = next;
    }
    return root;
}

uint32_t types_generic_uf_find_const(const GenericEnv *env, uint32_t node_idx) {
    while (env->nodes[node_idx].parent != node_idx) {
        node_idx = env->nodes[node_idx].parent;
    }
    return node_idx;
}

int32_t types_generic_find_path(const GenericEnv *env, const GenericPath *path) {
    for (uint32_t idx = 0; idx < env->nnodes; idx++) {
        if (types_generic_same_path(&env->nodes[idx].path, path)) {
            return (int32_t)idx;
        }
    }
    return -1;
}

static int32_t intern_path(GenericEnv *env, Bind *bind, const GenericPath *path, bool *oom) {
    int32_t existing = types_generic_find_path(env, path);
    if (existing >= 0) {
        return existing;
    }
    if (env->nnodes >= GENERIC_ENV_MAX_NODES) {
        env->status = GENERIC_ENV_LIMIT;
        return -1;
    }
    if (env->nnodes == env->nodes_cap) {
        uint32_t cap = env->nodes_cap ? (env->nodes_cap * 2) : 16;
        if (cap > GENERIC_ENV_MAX_NODES) {
            cap = GENERIC_ENV_MAX_NODES;
        }
        GenericNode *grown = env_realloc(env->nodes, cap * sizeof *grown);
        if (!grown) {
            *oom = true;
            return -1;
        }
        env->nodes = grown;
        env->nodes_cap = cap;
    }

    uint32_t id = env->nnodes++;
    GenericNode *node_entry = &env->nodes[id];
    memset(node_entry, 0, sizeof *node_entry);
    node_entry->path = *path;
    node_entry->parent = id;
    node_entry->canon_node = id;
    node_entry->rank = compute_rank(bind->out, path->root_decl, path->nmembers);
    return (int32_t)id;
}

static bool add_extra_bound(GenericEnv *env, uint32_t node_idx, uint32_t bound) {
    if (bound == MSF_SEMA_NO_NAME) {
        return false;
    }
    uint32_t root = uf_find(env, node_idx);
    GenericNode *node_entry = &env->nodes[root];
    for (uint32_t idx = 0; idx < node_entry->nextra_bounds; idx++) {
        if (node_entry->extra_bounds[idx] == bound) {
            return false;
        }
    }
    size_t extra_cap = sizeof node_entry->extra_bounds / sizeof *node_entry->extra_bounds;
    if (node_entry->nextra_bounds < extra_cap) {
        node_entry->extra_bounds[node_entry->nextra_bounds++] = bound;
        return true;
    }
    node_entry->open = true;
    return false;
}

static void mark_conflict(
    GenericEnv *env,
    uint32_t cls_root,
    MsfSemaTy first_ty,
    MsfSemaTy second_ty
) {
    uint32_t root = uf_find(env, cls_root);
    if (!env->nodes[root].conflicting) {
        env->nodes[root].conflicting = true;
        env->nodes[root].conflict_a = first_ty;
        env->nodes[root].conflict_b = second_ty;
    }
    if (env->status == GENERIC_ENV_OK) {
        env->status = GENERIC_ENV_CONFLICT;
    }
}

static void unify_concrete_pair(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    uint32_t cls_root,
    MsfSemaTy left_ty,
    MsfSemaTy right_ty,
    int depth,
    bool *oom
);

static bool merge_classes(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    uint32_t id1,
    uint32_t id2,
    int depth,
    bool *oom
) {
    uint32_t root1 = uf_find(env, id1);
    uint32_t root2 = uf_find(env, id2);
    if (root1 == root2) {
        return false;
    }

    if (rank_better(env->nodes[root2].rank, env->nodes[root1].rank)) {
        uint32_t swap = root1;
        root1 = root2;
        root2 = swap;
    }

    bool both_concrete = env->nodes[root1].has_concrete && env->nodes[root2].has_concrete;
    MsfSemaTy concrete1 = env->nodes[root1].concrete;
    MsfSemaTy concrete2 = env->nodes[root2].concrete;
    bool any_conflict = env->nodes[root1].conflicting || env->nodes[root2].conflicting;

    env->nodes[root2].parent = root1;
    if (rank_better(
            env->nodes[env->nodes[root2].canon_node].rank,
            env->nodes[env->nodes[root1].canon_node].rank
        )) {
        env->nodes[root1].canon_node = env->nodes[root2].canon_node;
    }
    env->nodes[root1].open |= env->nodes[root2].open;
    for (uint32_t idx = 0; idx < env->nodes[root2].nextra_bounds; idx++) {
        add_extra_bound(env, root1, env->nodes[root2].extra_bounds[idx]);
    }
    if (any_conflict && !env->nodes[root1].conflicting) {
        env->nodes[root1].conflicting = true;
        env->nodes[root1].conflict_a = env->nodes[root2].conflict_a;
        env->nodes[root1].conflict_b = env->nodes[root2].conflict_b;
    }

    if (!env->nodes[root1].has_concrete && env->nodes[root2].has_concrete) {
        env->nodes[root1].has_concrete = true;
        env->nodes[root1].concrete = concrete2;
    } else if (both_concrete && !any_conflict) {
        unify_concrete_pair(env, bind, chains, root1, concrete1, concrete2, depth + 1, oom);
    }
    return true;
}

static bool bind_concrete(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    uint32_t node_idx,
    MsfSemaTy concrete,
    int depth,
    bool *oom
) {
    uint32_t root = uf_find(env, node_idx);
    if (env->nodes[root].conflicting) {
        return false;
    }
    if (!env->nodes[root].has_concrete) {
        env->nodes[root].has_concrete = true;
        env->nodes[root].concrete = concrete;
        return true;
    }
    unify_concrete_pair(
        env,
        bind,
        chains,
        root,
        env->nodes[root].concrete,
        concrete,
        depth + 1,
        oom
    );
    return false;
}

static void unify_concrete_pair(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    uint32_t cls_root,
    MsfSemaTy left_ty,
    MsfSemaTy right_ty,
    int depth,
    bool *oom
) {
    if (*oom) {
        return;
    }
    if (depth >= GENERIC_ENV_MAX_UNIFY_DEPTH) {
        env->status = GENERIC_ENV_LIMIT;
        return;
    }

    bool lim_left = false;
    bool lim_right = false;
    GenericPath path_left;
    GenericPath path_right;
    bool is_path_left =
        types_generic_extract_path(bind, chains, env->scope, left_ty, &path_left, &lim_left);
    bool is_path_right =
        types_generic_extract_path(bind, chains, env->scope, right_ty, &path_right, &lim_right);
    if (lim_left || lim_right) {
        env->status = GENERIC_ENV_LIMIT;
        return;
    }

    if (is_path_left && is_path_right) {
        int32_t id_left = intern_path(env, bind, &path_left, oom);
        int32_t id_right = *oom ? -1 : intern_path(env, bind, &path_right, oom);
        if (id_left >= 0 && id_right >= 0) {
            merge_classes(env, bind, chains, (uint32_t)id_left, (uint32_t)id_right, depth + 1, oom);
        }
        return;
    }
    if (is_path_left) {
        int32_t id_left = intern_path(env, bind, &path_left, oom);
        if (id_left >= 0) {
            bind_concrete(env, bind, chains, (uint32_t)id_left, right_ty, depth + 1, oom);
        }
        return;
    }
    if (is_path_right) {
        int32_t id_right = intern_path(env, bind, &path_right, oom);
        if (id_right >= 0) {
            bind_concrete(env, bind, chains, (uint32_t)id_right, left_ty, depth + 1, oom);
        }
        return;
    }

    if (left_ty.kind != right_ty.kind || left_ty.nargs != right_ty.nargs) {
        mark_conflict(env, cls_root, left_ty, right_ty);
        return;
    }
    if ((left_ty.kind == MSF_SEMA_TY_NOMINAL || left_ty.kind == MSF_SEMA_TY_EXISTENTIAL) &&
        left_ty.name != right_ty.name) {
        mark_conflict(env, cls_root, left_ty, right_ty);
        return;
    }
    for (uint32_t idx = 0; idx < left_ty.nargs && !*oom; idx++) {
        MsfSemaTy left_arg = bind->out->tyargs[left_ty.args + idx];
        MsfSemaTy right_arg = bind->out->tyargs[right_ty.args + idx];
        unify_concrete_pair(env, bind, chains, cls_root, left_arg, right_arg, depth + 1, oom);
    }
}

/* ============================================================================
 * SCOPE & PROTOCOL BOUND COLLECTION
 * ============================================================================ */

static bool env_push_bound(GenericEnv *env, uint32_t bound, bool *oom) {
    if (env->nbounds == env->bounds_cap) {
        uint32_t cap = env->bounds_cap ? (env->bounds_cap * 2) : 16;
        uint32_t *grown = env_realloc(env->bounds, cap * sizeof *grown);
        if (!grown) {
            *oom = true;
            return false;
        }
        env->bounds = grown;
        env->bounds_cap = cap;
    }
    env->bounds[env->nbounds++] = bound;
    return true;
}

static MsfSemaTy path_to_subject_ty(Bind *bind, const GenericPath *path) {
    MsfSemaTy cur = ty_generic_param(path->root_name, MSF_SEMA_NO_NAME);
    for (uint32_t idx = 0; idx < path->nmembers; idx++) {
        cur = ty_make_dependent(
            bind,
            cur,
            path->members[idx],
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME,
            0
        );
    }
    return cur;
}

void types_generic_add_unique_bound(U32Buf *dst, uint32_t bound, bool *open_out, bool *oom_out) {
    if (bound == MSF_SEMA_NO_NAME) {
        *open_out = true;
        return;
    }
    const uint32_t *cur = u32_buf_cdata(dst);
    for (uint32_t idx = 0; idx < dst->count; idx++) {
        if (cur[idx] == bound) {
            return;
        }
    }
    u32_buf_push(dst, bound, oom_out);
}

static uint32_t param_declared_bound(const Bind *bind, int32_t decl_id) {
    if (decl_id < 0 || (size_t)decl_id >= bind->out->ndecls) {
        return MSF_SEMA_NO_NAME;
    }
    MsfSemaTy type = bind->out->decls[decl_id].type;
    if (msf_sema_ty_is_metatype(type)) {
        type = msf_sema_ty_inner(bind->out->tyargs, type);
    }
    if (type.kind == MSF_SEMA_TY_GENERIC_PARAM || type.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        return type.bound;
    }
    if ((type.kind == MSF_SEMA_TY_NOMINAL || type.kind == MSF_SEMA_TY_EXISTENTIAL) &&
        type.name != bind->out->decls[decl_id].name) {
        return type.name;
    }
    return MSF_SEMA_NO_NAME;
}

static bool param_has_declared_bound(Bind *bind, int32_t decl_id) {
    if (param_declared_bound(bind, decl_id) != MSF_SEMA_NO_NAME) {
        return true;
    }
    if (decl_id < 0 || (size_t)decl_id >= bind->out->ndecls) {
        return false;
    }
    uint32_t named[2];
    return each_type_names(bind, bind->out->decls[decl_id].typed_node, named, 2) > 0;
}

void types_generic_collect_scope_bounds(
    Bind *bind,
    int32_t scope_id,
    const GenericPath *path,
    U32Buf *dst,
    bool *open_out,
    bool *oom_out
) {
    const MsfSemaResult *out = bind->out;
    if (!path->nmembers && path->root_decl >= 0) {
        uint32_t declared = param_declared_bound(bind, path->root_decl);
        if (declared != MSF_SEMA_NO_NAME) {
            types_generic_add_unique_bound(dst, declared, open_out, oom_out);
        }
        uint32_t named[GENERIC_ENV_BOUNDS_ROOM];
        uint32_t named_count = each_type_names(
            bind,
            out->decls[path->root_decl].typed_node,
            named,
            GENERIC_ENV_BOUNDS_ROOM
        );
        for (uint32_t idx = 0; idx < named_count && !*oom_out; idx++) {
            types_generic_add_unique_bound(dst, named[idx], open_out, oom_out);
        }
    }

    MsfSemaTy subject = path->nmembers ? path_to_subject_ty(bind, path) : ty_none();
    if (path->nmembers && subject.kind == MSF_SEMA_TY_NONE) {
        *oom_out = true;
        return;
    }

    for (int32_t cur = scope_id;
         cur >= 0 && (size_t)cur < out->nscopes && !*oom_out;
         cur = out->scopes[cur].parent) {
        uint32_t found[GENERIC_ENV_BOUNDS_ROOM];
        uint32_t found_count =
            path->nmembers
                ? where_dependent_bounds(bind, (uint32_t)cur, subject, found, GENERIC_ENV_BOUNDS_ROOM)
                : where_bounds(bind, (uint32_t)cur, path->root_name, found, GENERIC_ENV_BOUNDS_ROOM);
        for (uint32_t idx = 0; idx < found_count && !*oom_out; idx++) {
            types_generic_add_unique_bound(dst, found[idx], open_out, oom_out);
        }
    }

    MsfSemaTy around = (scope_id >= 0) ? enclosing_ty(bind, (uint32_t)scope_id) : ty_none();
    if (around.kind == MSF_SEMA_TY_NOMINAL) {
        for (size_t idx = 0; idx < out->ntypes && !*oom_out; idx++) {
            const MsfSemaType *type = &out->types[idx];
            if (type->extends || type->name != around.name || type->scope < 0) {
                continue;
            }
            int32_t decl_scope = out->scopes[type->scope].parent;
            if (decl_scope < 0) {
                continue;
            }
            uint32_t found[GENERIC_ENV_BOUNDS_ROOM];
            uint32_t found_count =
                path->nmembers
                    ? where_dependent_bounds(
                          bind,
                          (uint32_t)decl_scope,
                          subject,
                          found,
                          GENERIC_ENV_BOUNDS_ROOM
                      )
                    : where_bounds(
                          bind,
                          (uint32_t)decl_scope,
                          path->root_name,
                          found,
                          GENERIC_ENV_BOUNDS_ROOM
                      );
            for (uint32_t k = 0; k < found_count && !*oom_out; k++) {
                types_generic_add_unique_bound(dst, found[k], open_out, oom_out);
            }
        }
    }
}

/* ============================================================================
 * PREFIX CONGRUENCE & PROTOCOL REQUIREMENT PROPAGATION FIXED POINT
 * ============================================================================ */

static bool run_prefix_congruence_step(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    bool *oom
) {
    for (uint32_t idx = 0; idx < env->nnodes && !*oom; idx++) {
        if (env->nodes[idx].path.nmembers > 0) {
            GenericPath prefix = env->nodes[idx].path;
            prefix.nmembers--;
            intern_path(env, bind, &prefix, oom);
        }
    }

    bool changed = false;
    uint32_t count = env->nnodes;
    for (uint32_t i = 0; i < count && !*oom; i++) {
        if (env->nodes[i].path.nmembers == 0) {
            continue;
        }
        GenericPath prefix_i = env->nodes[i].path;
        uint32_t last_i = prefix_i.members[prefix_i.nmembers - 1];
        prefix_i.nmembers--;
        int32_t pref_i_id = types_generic_find_path(env, &prefix_i);
        if (pref_i_id < 0) {
            continue;
        }
        uint32_t root_pref_i = uf_find(env, (uint32_t)pref_i_id);

        for (uint32_t j = i + 1; j < count && !*oom; j++) {
            if (env->nodes[j].path.nmembers == 0) {
                continue;
            }
            if (env->nodes[j].path.members[env->nodes[j].path.nmembers - 1] != last_i) {
                continue;
            }
            if (uf_find(env, i) == uf_find(env, j)) {
                continue;
            }
            GenericPath prefix_j = env->nodes[j].path;
            prefix_j.nmembers--;
            int32_t pref_j_id = types_generic_find_path(env, &prefix_j);
            if (pref_j_id >= 0 && uf_find(env, (uint32_t)pref_j_id) == root_pref_i) {
                if (merge_classes(env, bind, chains, i, j, 0, oom)) {
                    changed = true;
                }
            }
        }
    }
    return changed;
}

static bool proto_side_to_path(
    Bind *bind,
    const Chains *chains,
    uint32_t proto,
    const GenericPath *owner_path,
    MsfSemaTy side,
    GenericPath *out_path,
    bool *hit_limit_out
) {
    MsfSemaTy root = ty_none();
    uint32_t suffix[DEP_MAX_PARTS];
    uint32_t suffix_count = 0;
    if (!unroll_dep_chain(bind->out, side, &root, suffix, &suffix_count, hit_limit_out)) {
        return false;
    }

    bool valid_root =
        (root.kind == MSF_SEMA_TY_GENERIC_PARAM ||
         root.kind == MSF_SEMA_TY_DYNAMIC_SELF ||
         root.kind == MSF_SEMA_TY_NOMINAL) &&
        !root.nargs && !root.top;
    if (suffix_count == 0 && !valid_root) {
        return false;
    }

    if (root.name != self_name(bind)) {
        if (!chains || !associated_of(bind, chains, proto, root.name)) {
            return false;
        }
        if (suffix_count + 1 > DEP_MAX_PARTS) {
            if (hit_limit_out) {
                *hit_limit_out = true;
            }
            return false;
        }
        if (suffix_count) {
            memmove(suffix + 1, suffix, suffix_count * sizeof *suffix);
        }
        suffix[0] = root.name;
        suffix_count++;
    }

    if (owner_path->nmembers + suffix_count > DEP_MAX_PARTS) {
        if (hit_limit_out) {
            *hit_limit_out = true;
        }
        return false;
    }
    *out_path = *owner_path;
    if (suffix_count) {
        memcpy(out_path->members + out_path->nmembers, suffix, suffix_count * sizeof *suffix);
    }
    out_path->nmembers += suffix_count;
    return true;
}

static bool propagate_protocol_requirements_step(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    bool *oom
) {
    bool changed = false;
    U32Buf cls_bounds = {0};
    CondBuf member_conds = {0};
    EquateBuf proto_equates = {0};

    uint32_t count = env->nnodes;
    for (uint32_t root = 0;
         root < count && !*oom && env->status != GENERIC_ENV_LIMIT;
         root++) {
        if (env->nodes[root].parent != root) {
            continue;
        }
        if (env->nodes[env->nodes[root].canon_node].synthetic) {
            continue;
        }

        u32_buf_clear(&cls_bounds);
        bool open = false;
        for (uint32_t idx = 0; idx < count && !*oom; idx++) {
            if (uf_find(env, idx) != root) {
                continue;
            }
            types_generic_collect_scope_bounds(
                bind,
                env->scope,
                &env->nodes[idx].path,
                &cls_bounds,
                &open,
                oom
            );
        }
        for (uint32_t idx = 0; idx < env->nodes[root].nextra_bounds && !*oom; idx++) {
            types_generic_add_unique_bound(
                &cls_bounds,
                env->nodes[root].extra_bounds[idx],
                &open,
                oom
            );
        }

        GenericPath owner_path = env->nodes[env->nodes[root].canon_node].path;
        const uint32_t *protos = u32_buf_cdata(&cls_bounds);
        for (uint32_t p_idx = 0;
             p_idx < cls_bounds.count && !*oom && env->status != GENERIC_ENV_LIMIT;
             p_idx++) {
            uint32_t proto = protos[p_idx];
            if (!type_is_protocol(bind, proto)) {
                continue;
            }
            if (!protocol_requirements_collect(bind, proto, &member_conds, &proto_equates)) {
                *oom = true;
                break;
            }

            const MsfSemaCondition *conds = cond_buf_cdata(&member_conds);
            for (uint32_t c_idx = 0; c_idx < member_conds.count && !*oom; c_idx++) {
                if (owner_path.nmembers >= DEP_MAX_PARTS) {
                    env->status = GENERIC_ENV_LIMIT;
                    break;
                }
                GenericPath child = owner_path;
                child.members[child.nmembers] = conds[c_idx].name;
                child.nmembers++;
                uint32_t before_count = env->nnodes;
                int32_t child_id = intern_path(env, bind, &child, oom);
                if (child_id >= 0) {
                    if (env->nnodes > before_count) {
                        env->nodes[child_id].synthetic = true;
                        changed = true;
                    }
                    if (add_extra_bound(env, (uint32_t)child_id, conds[c_idx].bound)) {
                        changed = true;
                    }
                }
            }

            const MsfSemaEquate *equates = equate_buf_cdata(&proto_equates);
            for (uint32_t e_idx = 0; e_idx < proto_equates.count && !*oom; e_idx++) {
                bool lim_left = false;
                bool lim_right = false;
                GenericPath path_left;
                GenericPath path_right;
                bool ok_left = proto_side_to_path(
                    bind,
                    chains,
                    proto,
                    &owner_path,
                    equates[e_idx].left,
                    &path_left,
                    &lim_left
                );
                bool ok_right = proto_side_to_path(
                    bind,
                    chains,
                    proto,
                    &owner_path,
                    equates[e_idx].right,
                    &path_right,
                    &lim_right
                );
                if (lim_left || lim_right) {
                    env->status = GENERIC_ENV_LIMIT;
                    break;
                }
                if (ok_left && ok_right) {
                    int32_t id_left = intern_path(env, bind, &path_left, oom);
                    int32_t id_right = *oom ? -1 : intern_path(env, bind, &path_right, oom);
                    if (id_left >= 0 && id_right >= 0 &&
                        merge_classes(
                            env,
                            bind,
                            chains,
                            (uint32_t)id_left,
                            (uint32_t)id_right,
                            0,
                            oom
                        )) {
                        changed = true;
                    }
                } else if (ok_left && ty_is_resolved(equates[e_idx].right) &&
                           !ty_is_parameter_like(equates[e_idx].right)) {
                    int32_t id_left = intern_path(env, bind, &path_left, oom);
                    if (id_left >= 0 &&
                        bind_concrete(
                            env,
                            bind,
                            chains,
                            (uint32_t)id_left,
                            equates[e_idx].right,
                            0,
                            oom
                        )) {
                        changed = true;
                    }
                } else if (ok_right && ty_is_resolved(equates[e_idx].left) &&
                           !ty_is_parameter_like(equates[e_idx].left)) {
                    int32_t id_right = intern_path(env, bind, &path_right, oom);
                    if (id_right >= 0 &&
                        bind_concrete(
                            env,
                            bind,
                            chains,
                            (uint32_t)id_right,
                            equates[e_idx].left,
                            0,
                            oom
                        )) {
                        changed = true;
                    }
                }
            }
        }
    }

    u32_buf_free(&cls_bounds);
    cond_buf_free(&member_conds);
    equate_buf_free(&proto_equates);
    return changed;
}

typedef struct {
    const GenericEnv *env;
    const Chains *chains;
} NormalizeTyCtx;

static MsfSemaTy normalize_concrete_ty(
    const GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    MsfSemaTy type,
    int depth
);

static MsfSemaTy normalize_concrete_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    const NormalizeTyCtx *norm = ctx;
    return normalize_concrete_ty(norm->env, bind, norm->chains, child, depth);
}

static MsfSemaTy normalize_concrete_ty(
    const GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    MsfSemaTy type,
    int depth
) {
    if (!ty_is_resolved(type) || depth > GENERIC_ENV_MAX_UNIFY_DEPTH) {
        return type;
    }

    GenericPath path;
    if (types_generic_extract_path(bind, chains, env->scope, type, &path, NULL)) {
        int32_t idx = types_generic_find_path(env, &path);
        if (idx >= 0) {
            const GenericNode *root = &env->nodes[types_generic_uf_find_const(env, (uint32_t)idx)];
            if (root->has_concrete && !root->conflicting) {
                return normalize_concrete_ty(env, bind, chains, root->concrete, depth + 1);
            }
        }
        return type;
    }

    NormalizeTyCtx norm = {env, chains};
    return ty_map_args(bind, type, depth, TY_MAP_DEFAULT, normalize_concrete_child, &norm);
}

static void build_class_bounds(GenericEnv *env, Bind *bind, bool *oom) {
    U32Buf tmp = {0};
    for (uint32_t root = 0; root < env->nnodes && !*oom; root++) {
        if (env->nodes[root].parent != root) {
            continue;
        }
        u32_buf_clear(&tmp);
        bool open = env->nodes[root].open;
        for (uint32_t idx = 0; idx < env->nnodes && !*oom; idx++) {
            if (uf_find(env, idx) != root) {
                continue;
            }
            types_generic_collect_scope_bounds(
                bind,
                env->scope,
                &env->nodes[idx].path,
                &tmp,
                &open,
                oom
            );
        }
        for (uint32_t idx = 0; idx < env->nodes[root].nextra_bounds && !*oom; idx++) {
            types_generic_add_unique_bound(
                &tmp,
                env->nodes[root].extra_bounds[idx],
                &open,
                oom
            );
        }

        env->nodes[root].bounds_first = env->nbounds;
        env->nodes[root].nbounds = 0;
        env->nodes[root].open = open;
        const uint32_t *items = u32_buf_cdata(&tmp);
        for (uint32_t idx = 0; idx < tmp.count && !*oom; idx++) {
            if (env_push_bound(env, items[idx], oom)) {
                env->nodes[root].nbounds++;
            }
        }
    }
    u32_buf_free(&tmp);
}

/* ============================================================================
 * SCOPE & TARGET ENVIRONMENT CONSTRUCTION
 * ============================================================================ */

static bool scope_chain_has_requirements(Bind *bind, int32_t scope_id) {
    const MsfSemaResult *out = bind->out;
    const FileEquates *fe = out->nequates ? file_equates(bind) : NULL;
    const FileDecls *fd = file_decls(bind);
    bool has_reqs = bind->rules->bounds.n && find_requirements(bind) && bind->nreqs > 0;

    for (int32_t cur = scope_id; cur >= 0 && (size_t)cur < out->nscopes;
         cur = out->scopes[cur].parent) {
        if (fe && chain(&fe->by_scope, (uint32_t)cur) >= 0) {
            return true;
        }
        if (has_reqs && chain(&bind->reqs_by_scope, (uint32_t)cur) >= 0) {
            return true;
        }
        for (int32_t decl_id = fd ? chain(&fd->by_scope, (uint32_t)cur) : -1;
             decl_id >= 0;
             decl_id = fd->by_scope.next[decl_id]) {
            if (out->decls[decl_id].parameter && param_has_declared_bound(bind, decl_id)) {
                return true;
            }
        }
    }

    MsfSemaTy around = (scope_id >= 0) ? enclosing_ty(bind, (uint32_t)scope_id) : ty_none();
    if (around.kind == MSF_SEMA_TY_NOMINAL) {
        for (size_t idx = 0; idx < out->ntypes; idx++) {
            const MsfSemaType *type = &out->types[idx];
            if (type->extends || type->name != around.name || type->scope < 0) {
                continue;
            }
            int32_t decl_scope = out->scopes[type->scope].parent;
            if (decl_scope < 0) {
                continue;
            }
            if (fe && chain(&fe->by_scope, (uint32_t)decl_scope) >= 0) {
                return true;
            }
            if (has_reqs && chain(&bind->reqs_by_scope, (uint32_t)decl_scope) >= 0) {
                return true;
            }
        }
    }
    return false;
}

static void ingest_scope_parameters(GenericEnv *env, Bind *bind, int32_t scope_id, bool *oom) {
    const MsfSemaResult *out = bind->out;
    const FileDecls *fd = file_decls(bind);
    if (!fd) {
        return;
    }

    for (int32_t cur = scope_id;
         cur >= 0 && (size_t)cur < out->nscopes && !*oom;
         cur = out->scopes[cur].parent) {
        for (int32_t decl_id = chain(&fd->by_scope, (uint32_t)cur);
             decl_id >= 0 && !*oom;
             decl_id = fd->by_scope.next[decl_id]) {
            if (!out->decls[decl_id].parameter) {
                continue;
            }
            if (generic_param_decl_in_scope(bind, scope_id, out->decls[decl_id].name) != decl_id) {
                continue;
            }
            if (!param_has_declared_bound(bind, decl_id)) {
                continue;
            }
            GenericPath path = {0};
            path.root_name = out->decls[decl_id].name;
            path.root_decl = decl_id;
            path.root_id = msf_sema_file_decl(out, (uint32_t)decl_id);
            intern_path(env, bind, &path, oom);
        }
    }
}

static void ingest_one_equate(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    const MsfSemaEquate *equate,
    bool *oom
) {
    bool lim_left = false;
    bool lim_right = false;
    GenericPath path_left;
    GenericPath path_right;
    bool ok_left =
        types_generic_extract_path(bind, chains, env->scope, equate->left, &path_left, &lim_left);
    bool ok_right =
        types_generic_extract_path(bind, chains, env->scope, equate->right, &path_right, &lim_right);
    if (lim_left || lim_right) {
        env->status = GENERIC_ENV_LIMIT;
        return;
    }

    if (ok_left && ok_right) {
        int32_t id_left = intern_path(env, bind, &path_left, oom);
        int32_t id_right = *oom ? -1 : intern_path(env, bind, &path_right, oom);
        if (id_left >= 0 && id_right >= 0) {
            merge_classes(env, bind, chains, (uint32_t)id_left, (uint32_t)id_right, 0, oom);
        }
    } else if (ok_left && ty_is_resolved(equate->right)) {
        int32_t id_left = intern_path(env, bind, &path_left, oom);
        if (id_left >= 0) {
            bind_concrete(env, bind, chains, (uint32_t)id_left, equate->right, 0, oom);
        }
    } else if (ok_right && ty_is_resolved(equate->left)) {
        int32_t id_right = intern_path(env, bind, &path_right, oom);
        if (id_right >= 0) {
            bind_concrete(env, bind, chains, (uint32_t)id_right, equate->left, 0, oom);
        }
    }
}

static void ingest_scope_equates(
    GenericEnv *env,
    Bind *bind,
    const Chains *chains,
    int32_t scope_id,
    const FileEquates *fe,
    bool *oom
) {
    const MsfSemaResult *out = bind->out;
    if (!fe || scope_id < 0) {
        return;
    }
    for (int32_t idx = chain(&fe->by_scope, (uint32_t)scope_id);
         idx >= 0 && !*oom;
         idx = fe->by_scope.next[idx]) {
        ingest_one_equate(env, bind, chains, &out->equates[idx], oom);
    }
}

static void close_generic_env(GenericEnv *env, Bind *bind, const Chains *chains, bool *oom) {
    if (!*oom && env->nnodes > 0 && env->status != GENERIC_ENV_LIMIT) {
        for (uint32_t iter = 0;
             iter < GENERIC_ENV_MAX_ITERS && !*oom && env->status != GENERIC_ENV_LIMIT;
             iter++) {
            bool changed = false;
            changed |= run_prefix_congruence_step(env, bind, chains, oom);
            if (!*oom && env->status != GENERIC_ENV_LIMIT) {
                changed |= propagate_protocol_requirements_step(env, bind, chains, oom);
            }
            if (!changed) {
                break;
            }
            if (iter + 1 == GENERIC_ENV_MAX_ITERS) {
                env->status = GENERIC_ENV_LIMIT;
            }
        }
    }

    if (!*oom && env->status != GENERIC_ENV_LIMIT) {
        for (uint32_t root = 0; root < env->nnodes && !*oom; root++) {
            if (env->nodes[root].parent == root && env->nodes[root].has_concrete &&
                !env->nodes[root].conflicting) {
                env->nodes[root].concrete =
                    normalize_concrete_ty(env, bind, chains, env->nodes[root].concrete, 0);
                if (bind->out->out_of_memory) {
                    *oom = true;
                }
            }
        }
    }

    if (!*oom && env->nnodes > 0 && env->status != GENERIC_ENV_LIMIT) {
        build_class_bounds(env, bind, oom);
    }
}

const GenericEnv *generic_env_for_scope(Bind *bind, const Chains *chains, int32_t scope_id) {
    if (!bind || scope_id < 0 || (size_t)scope_id >= bind->out->nscopes ||
        bind->out->out_of_memory) {
        return NULL;
    }

    GenericEnvCache *cache = &bind->generic_envs;
    if ((size_t)scope_id < cache->cap && cache->by_scope[scope_id]) {
        if (cache->by_scope[scope_id] == EMPTY_ENV_SENTINEL) {
            cache->empty_hits++;
            return NULL;
        }
        cache->hits++;
        return cache->by_scope[scope_id];
    }

    cache->misses++;
    if ((size_t)scope_id >= cache->cap) {
        size_t needed = bind->out->nscopes;
        GenericEnv **grown = env_realloc(cache->by_scope, needed * sizeof *grown);
        if (!grown) {
            bind->out->out_of_memory = true;
            return NULL;
        }
        memset(grown + cache->cap, 0, (needed - cache->cap) * sizeof *grown);
        cache->by_scope = grown;
        cache->cap = needed;
    }

    if (!scope_chain_has_requirements(bind, scope_id)) {
        cache->by_scope[scope_id] = EMPTY_ENV_SENTINEL;
        cache->empty_hits++;
        return NULL;
    }

    uint64_t start_ns = getenv("MSF_GENERIC_ENV_STATS") ? monotonic_ns() : 0;
    GenericEnv *env = env_calloc(1, sizeof *env);
    if (!env) {
        bind->out->out_of_memory = true;
        return NULL;
    }
    env->scope = scope_id;
    env->enclosing_id = enclosing_type_decl_id(bind, scope_id);
    env->status = GENERIC_ENV_OK;

    bool oom = false;
    const MsfSemaResult *out = bind->out;
    const FileEquates *fe = out->nequates ? file_equates(bind) : NULL;

    ingest_scope_parameters(env, bind, scope_id, &oom);
    for (int32_t cur = scope_id;
         cur >= 0 && (size_t)cur < out->nscopes && !oom;
         cur = out->scopes[cur].parent) {
        ingest_scope_equates(env, bind, chains, cur, fe, &oom);
    }

    MsfSemaTy around = enclosing_ty(bind, (uint32_t)scope_id);
    if (around.kind == MSF_SEMA_TY_NOMINAL) {
        const FileTypes *ft = file_types(bind);
        for (int32_t idx = ft ? chain(&ft->by_name, around.name) : -1;
             idx >= 0 && !oom;
             idx = ft->by_name.next[idx]) {
            const MsfSemaType *type = &out->types[idx];
            if (type->extends || type->scope < 0) {
                continue;
            }
            if (env->enclosing_id.where != MSF_DECL_NONE && type->decl != UINT32_MAX &&
                type->decl < out->ndecls &&
                !msf_decl_same(msf_sema_file_decl(out, type->decl), env->enclosing_id)) {
                continue;
            }
            int32_t decl_scope = out->scopes[type->scope].parent;
            if (decl_scope >= 0) {
                ingest_scope_equates(env, bind, chains, decl_scope, fe, &oom);
            }
        }
    }

    close_generic_env(env, bind, chains, &oom);

    if (oom || bind->out->out_of_memory) {
        bind->out->out_of_memory = true;
        free_generic_env(env);
        return NULL;
    }

    cache->by_scope[scope_id] = env;
    tyargs_pin(bind);
    cache->built++;
    if (start_ns) {
        cache->build_ns += monotonic_ns() - start_ns;
    }
    return env;
}

const GenericEnv *generic_env_for_target(
    Bind *bind,
    const Chains *chains,
    uint32_t target,
    bool *owned_out
) {
    *owned_out = false;
    if (!bind || target == MSF_SEMA_OUTSIDE || bind->out->out_of_memory) {
        return NULL;
    }
    if (!msf_sema_is_place(target)) {
        if (target >= bind->out->ndecls) {
            return NULL;
        }
        int32_t scope_id = (bind->out->decls[target].own >= 0)
                               ? bind->out->decls[target].own
                               : (int32_t)bind->out->decls[target].scope;
        return generic_env_for_scope(bind, chains, scope_id);
    }

    CondBuf own_conds = {0};
    CondBuf ext_conds = {0};
    EquateBuf own_eqs = {0};
    EquateBuf ext_eqs = {0};
    uint32_t own_cond_count = target_own_conditions(bind, target, &own_conds);
    uint32_t ext_cond_count = target_conditions(bind, target, &ext_conds);
    uint32_t own_eq_count = target_own_equates(bind, target, &own_eqs);
    uint32_t ext_eq_count = target_equates(bind, target, &ext_eqs);

    if (!own_cond_count && !ext_cond_count && !own_eq_count && !ext_eq_count) {
        cond_buf_free(&own_conds);
        cond_buf_free(&ext_conds);
        equate_buf_free(&own_eqs);
        equate_buf_free(&ext_eqs);
        return NULL;
    }

    GenericEnv *env = env_calloc(1, sizeof *env);
    if (!env) {
        bind->out->out_of_memory = true;
        cond_buf_free(&own_conds);
        cond_buf_free(&ext_conds);
        equate_buf_free(&own_eqs);
        equate_buf_free(&ext_eqs);
        return NULL;
    }
    env->scope = -1;
    env->status = GENERIC_ENV_OK;
    bool oom = false;

    const MsfSemaCondition *cond_items = cond_buf_cdata(&own_conds);
    for (uint32_t idx = 0; idx < own_cond_count && !oom; idx++) {
        GenericPath path = {.root_name = cond_items[idx].name, .root_decl = -1};
        int32_t node_idx = intern_path(env, bind, &path, &oom);
        if (node_idx >= 0) {
            add_extra_bound(env, (uint32_t)node_idx, cond_items[idx].bound);
        }
    }

    cond_items = cond_buf_cdata(&ext_conds);
    for (uint32_t idx = 0; idx < ext_cond_count && !oom; idx++) {
        GenericPath path = {.root_name = cond_items[idx].name, .root_decl = -1};
        int32_t node_idx = intern_path(env, bind, &path, &oom);
        if (node_idx >= 0) {
            add_extra_bound(env, (uint32_t)node_idx, cond_items[idx].bound);
        }
    }

    const MsfSemaEquate *eq_items = equate_buf_cdata(&own_eqs);
    for (uint32_t idx = 0; idx < own_eq_count && !oom; idx++) {
        ingest_one_equate(env, bind, chains, &eq_items[idx], &oom);
    }

    eq_items = equate_buf_cdata(&ext_eqs);
    for (uint32_t idx = 0; idx < ext_eq_count && !oom; idx++) {
        ingest_one_equate(env, bind, chains, &eq_items[idx], &oom);
    }

    close_generic_env(env, bind, chains, &oom);
    cond_buf_free(&own_conds);
    cond_buf_free(&ext_conds);
    equate_buf_free(&own_eqs);
    equate_buf_free(&ext_eqs);

    if (oom || bind->out->out_of_memory) {
        bind->out->out_of_memory = true;
        free_generic_env(env);
        return NULL;
    }
    *owned_out = true;
    return env;
}

void generic_env_release(const GenericEnv *env, bool owned) {
    if (owned && env) {
        free_generic_env((GenericEnv *)env);
    }
}
