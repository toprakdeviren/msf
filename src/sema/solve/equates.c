/*
 * equates.c
 *
 * Generic parameter bounds and structural same-type (`where A == B`) resolution for parameters
 * and dependent member chains (`TYPE_DEPENDENT_MEMBER`), with zero fixed-buffer dotted-string
 * concatenation or `.` splitting.
 */
#include "internal.h"

enum { DEPENDENT_MAX_DEPTH = 6 };
enum { BOUNDS_ROOM = 16 };


/* ── A type parameter's constraints ────────────────────────────────────── */

static uint32_t declared_type_bound(const Bind *bind, MsfSemaTy declared, uint32_t name) {
    if (msf_sema_ty_is_metatype(declared)) {
        declared = msf_sema_ty_inner(bind->out->tyargs, declared);
    }
    if (declared.kind == MSF_SEMA_TY_GENERIC_PARAM || declared.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        return declared.bound;
    }
    if ((declared.kind == MSF_SEMA_TY_NOMINAL || declared.kind == MSF_SEMA_TY_EXISTENTIAL) &&
        declared.name != name) {
        return declared.name;
    }
    return MSF_SEMA_NO_NAME;
}


static uint32_t extended_parameter_bound(Solver *solver, int32_t scope, uint32_t name) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    size_t mark = out->ntargets;
    MsfSemaRef ref = { .token = 0,
                       .name = name,
                       .scope = (uint32_t)scope,
                       .first = (uint32_t)mark,
                       .count = 0,
                       .leaf = UINT32_MAX };
    uint32_t bound = MSF_SEMA_NO_NAME;

    if (look_up_ref(bind, solver->chains, &ref) && ref.count == 1 &&
        generic_target(bind, out->targets[ref.first])) {
        MsfSemaTy own = ty_of_target(bind, solver->chains, out->targets[ref.first], 1);
        bound = declared_type_bound(bind, own, name);
    }

    out->ntargets = mark;
    return bound;
}


static uint32_t declared_bound(Solver *solver, int32_t scope, uint32_t name) {
    Bind *bind = solver->bind;
    const MsfSemaResult *out = bind->out;
    int32_t first = scope;
    for (; scope >= 0; scope = out->scopes[scope].parent) {
        for (int32_t d = chain(solver->chains, chain_key((uint32_t)scope, name)); d >= 0;
             d = out->decls[d].next) {
            if (!out->decls[d].parameter) {
                continue;
            }
            return declared_type_bound(bind, out->decls[d].type, name);
        }
    }
    if (first < 0) {
        return MSF_SEMA_NO_NAME;
    }

    if (name == self_name(bind)) {
        MsfSemaTy ctx = contextual_self_ty(bind, (uint32_t)first);
        if (ctx.kind == MSF_SEMA_TY_DYNAMIC_SELF || ctx.kind == MSF_SEMA_TY_GENERIC_PARAM) {
            return ctx.bound;
        }
        return MSF_SEMA_NO_NAME;
    }
    return extended_parameter_bound(solver, first, name);
}


static uint32_t
declared_each_bounds(Solver *solver, int32_t scope, uint32_t name, uint32_t *names, uint32_t room) {
    const MsfSemaResult *out = solver->bind->out;
    for (; scope >= 0; scope = out->scopes[scope].parent) {
        for (int32_t d = chain(solver->chains, chain_key((uint32_t)scope, name)); d >= 0;
             d = out->decls[d].next) {
            if (out->decls[d].parameter) {
                return each_type_names(solver->bind, out->decls[d].typed_node, names, room);
            }
        }
    }
    return 0;
}


bool declared_generic_parameter(Solver *solver, uint32_t at, uint32_t name) {
    if (at == NONE) {
        return false;
    }
    const MsfSemaResult *out = solver->bind->out;
    for (int32_t scope = (int32_t)scope_at(solver->bind, at, UINT32_MAX); scope >= 0;
         scope = out->scopes[scope].parent) {
        for (int32_t d = chain(solver->chains, chain_key((uint32_t)scope, name)); d >= 0;
             d = out->decls[d].next) {
            if (out->decls[d].parameter) {
                return true;
            }
        }
    }
    return false;
}


uint32_t parameter_bounds(
    Solver *solver,
    uint32_t name,
    uint32_t given,
    uint32_t at,
    uint32_t *bounds,
    uint32_t room,
    bool *open
) {
    Bind *bind = solver->bind;
    int32_t first = at == NONE ? -1 : (int32_t)scope_at(bind, at, UINT32_MAX);
    uint32_t count = 0;

    if (given == MSF_SEMA_NO_NAME) {
        given = declared_bound(solver, first, name);
    }
    if (given != MSF_SEMA_NO_NAME && given != name && room) {
        bounds[count++] = given;
    } else if (given == MSF_SEMA_NO_NAME) {
        uint32_t named[BOUNDS_ROOM];
        uint32_t nnamed = declared_each_bounds(solver, first, name, named, BOUNDS_ROOM);
        for (uint32_t i = 0; i < nnamed && count < room; i++) {
            *open |= named[i] == MSF_SEMA_NO_NAME;
            if (named[i] != MSF_SEMA_NO_NAME) {
                bounds[count++] = named[i];
            }
        }
    }

    const FileDecls *fd = first >= 0 ? file_decls(bind) : NULL;
    const MsfSemaResult *out = bind->out;
    if (first >= 0 && count < room) {
        uint32_t env_bounds[BOUNDS_ROOM];
        bool env_open = false;
        MsfSemaTy subj = ty_generic_param(name, MSF_SEMA_NO_NAME);
        uint32_t nenv = generic_env_bounds_for_ty(
            bind, solver->chains, first, subj, env_bounds, BOUNDS_ROOM, &env_open
        );
        *open |= env_open;
        for (uint32_t i = 0; i < nenv && count < room; i++) {
            bool seen = env_bounds[i] == MSF_SEMA_NO_NAME;
            *open |= seen;
            for (uint32_t k = 0; k < count && !seen; k++) {
                seen = bounds[k] == env_bounds[i];
            }
            if (!seen) {
                bounds[count++] = env_bounds[i];
            }
        }
    }
    U32Buf implied = {0};
    for (int32_t scope = first; scope >= 0 && count < room; scope = out->scopes[scope].parent) {
        int32_t parent_scope = out->scopes[scope].parent;
        int32_t check_scopes[2] = { scope, parent_scope };
        for (int s_idx = 0; fd && s_idx < 2 && count < room; s_idx++) {
            int32_t ds = check_scopes[s_idx];
            if (ds < 0 || (s_idx == 1 && ds == scope)) {
                continue;
            }
            for (int32_t d = chain(&fd->by_scope, (uint32_t)ds); d >= 0 && count < room;
                 d = fd->by_scope.next[d]) {
                const MsfDecl *decl = &out->decls[d];
                if (decl->own != scope) {
                    continue;
                }
                implied.count = 0;
                implied_bounds_in_decl(bind, (uint32_t)d, name, &implied);
                const uint32_t *imp = u32_buf_cdata(&implied);
                for (uint32_t c = 0; c < implied.count && count < room; c++) {
                    if (imp[c] == MSF_SEMA_NO_NAME) {
                        continue;
                    }
                    bool seen = false;
                    for (uint32_t k = 0; k < count && !seen; k++) {
                        seen = bounds[k] == imp[c];
                    }
                    if (!seen) {
                        bounds[count++] = imp[c];
                    }
                }
            }
        }
    }
    u32_buf_free(&implied);
    return count;
}


uint32_t dependent_where_bounds(
    Solver *solver, uint32_t dep_type, uint32_t at, uint32_t *bounds, uint32_t room, bool *open_out
) {
    Bind *bind = solver->bind;
    if (at == NONE || !room) {
        return 0;
    }
    MsfSemaTy subject;
    if (!export_type(solver, dep_type, &subject, 0)) {
        return 0;
    }
    int32_t scope = (int32_t)scope_at(bind, at, UINT32_MAX);
    return generic_env_bounds_for_ty(bind, solver->chains, scope, subject, bounds, room, open_out);
}


/* ── Canonical GenericEnv resolution for parameters and dependent chains ── */

static uint32_t build_rigid_chain(
    Solver *solver, uint32_t root_name, const uint32_t *members, uint32_t nmembers, uint32_t at, int depth
) {
    uint32_t root = make_type(solver, TYPE_PARAMETER, root_name, NULL, 0);
    bool open = false;
    uint32_t root_bound = MSF_SEMA_NO_NAME;
    parameter_bounds(solver, root_name, MSF_SEMA_NO_NAME, at, &root_bound, 1, &open);
    if (solver->types[root].kind == TYPE_PARAMETER) {
        solver->types[root].as.param.bound = root_bound;
        solver->types[root].as.param.seen_at = opt_from(at);
        if (root_name == self_name(solver->bind)) {
            solver->types[root].param_protocol_self = true;
        }
    }
    uint32_t cur = root;
    for (uint32_t i = 0; i < nmembers; i++) {
        cur = parameter_member(solver, cur, members[i], at, depth + 1);
    }
    return cur;
}


static uint32_t scope_equated_member(
    Solver *solver,
    uint32_t at,
    uint32_t root_name,
    const uint32_t *members,
    uint32_t nmembers,
    int depth
) {
    if (at == NONE) {
        return NONE;
    }
    Bind *bind = solver->bind;
    int32_t scope = (int32_t)scope_at(bind, at, UINT32_MAX);
    const GenericEnv *env = generic_env_for_scope(bind, solver->chains, scope);
    if (!env) {
        return NONE;
    }
    int32_t root_decl = generic_param_decl_in_scope(bind, scope, root_name);
    MsfSemaTy concrete = ty_none();
    GenericPath canon = { 0 };
    GenericEnvResult res = generic_env_resolve_chain(
        env, bind, root_name, root_decl, members, nmembers, &concrete, &canon
    );
    if (res == GENERIC_RES_LIMIT) {
        note_limit_at_node(bind, at);
        return NONE;
    }
    if (res == GENERIC_RES_CONFLICT) {
        return NONE;
    }
    if (res == GENERIC_RES_CONCRETE) {
        return instantiate_written(solver, concrete, at);
    }
    if (res == GENERIC_RES_CANONICAL && depth < DEPENDENT_MAX_DEPTH) {
        bool same = canon.root_name == root_name && canon.root_decl == root_decl &&
                    canon.nmembers == nmembers &&
                    (!nmembers || memcmp(canon.members, members, nmembers * sizeof *members) == 0);
        if (!same) {
            return build_rigid_chain(solver, canon.root_name, canon.members, canon.nmembers, at, depth + 1);
        }
    }
    return NONE;
}


uint32_t parameter_equated(Solver *solver, uint32_t name, uint32_t at) {
    if (at == NONE) {
        return NONE;
    }
    Bind *bind = solver->bind;
    int32_t scope = (int32_t)scope_at(bind, at, UINT32_MAX);
    const GenericEnv *env = generic_env_for_scope(bind, solver->chains, scope);
    if (!env) {
        return NONE;
    }
    int32_t decl = generic_param_decl_in_scope(bind, scope, name);
    MsfSemaTy concrete = ty_none();
    GenericEnvResult res =
        generic_env_resolve_chain(env, bind, name, decl, NULL, 0, &concrete, NULL);
    if (res == GENERIC_RES_LIMIT) {
        note_limit_at_node(bind, at);
        return NONE;
    }
    if (res == GENERIC_RES_CONCRETE) {
        return instantiate_written(solver, concrete, at);
    }
    return NONE;
}


bool parameter_unconstrained(Solver *solver, uint32_t name, uint32_t at) {
    if (at == NONE || !declared_generic_parameter(solver, at, name)) {
        return false;
    }
    uint32_t bounds[BOUNDS_ROOM];
    bool open = false;
    if (parameter_bounds(solver, name, MSF_SEMA_NO_NAME, at, bounds, BOUNDS_ROOM, &open) || open) {
        return false;
    }
    Bind *bind = solver->bind;
    int32_t scope = (int32_t)scope_at(bind, at, UINT32_MAX);
    const GenericEnv *env = generic_env_for_scope(bind, solver->chains, scope);
    if (!env) {
        return true;
    }
    int32_t decl = generic_param_decl_in_scope(bind, scope, name);
    return generic_env_resolve_chain(env, bind, name, decl, NULL, 0, NULL, NULL) == GENERIC_RES_NONE;
}


/* ── Protocol `where` equations and path shortenings ───────────────────── */

/* Substitutes `Self` (and bare associated types of `bounds[0..nbounds)`) in `t` with `root_ty`,
   preserving structural optional/nominal/tuple wrappers (`Self.WrappedElement?` -> `L.WrappedElement?`). */
typedef struct {
    const Chains *chains;
    MsfSemaTy root_ty;
    const uint32_t *bounds;
    uint32_t nbounds;
} SubstSelfCtx;

static MsfSemaTy substitute_self_with_owner(
    Bind *bind, const Chains *chains, MsfSemaTy root_ty, const uint32_t *bounds, uint32_t nbounds,
    MsfSemaTy t, int depth
);

static MsfSemaTy substitute_self_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    const SubstSelfCtx *s = ctx;
    return substitute_self_with_owner(
        bind, s->chains, s->root_ty, s->bounds, s->nbounds, child, depth
    );
}

static MsfSemaTy substitute_self_with_owner(
    Bind *bind,
    const Chains *chains,
    MsfSemaTy root_ty,
    const uint32_t *bounds,
    uint32_t nbounds,
    MsfSemaTy t,
    int depth
) {
    if (!ty_is_resolved(t) || depth > TYPE_DEPTH) {
        return t;
    }
    if (t.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        MsfSemaTy base = bind->out->tyargs[t.args];
        MsfSemaTy sub_base =
            substitute_self_with_owner(bind, chains, root_ty, bounds, nbounds, base, depth + 1);
        return ty_make_dependent(bind, sub_base, t.name, t.bound, t.assoc_protocol, t.assoc_decl);
    }
    if (t.nargs) {
        SubstSelfCtx sctx = { chains, root_ty, bounds, nbounds };
        t = ty_map_args(bind, t, depth, TY_MAP_DEFAULT, substitute_self_child, &sctx);
        if (t.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }
    if ((t.kind == MSF_SEMA_TY_GENERIC_PARAM || t.kind == MSF_SEMA_TY_DYNAMIC_SELF) && !t.nargs) {
        if (t.protocol_self || t.name == self_name(bind)) {
            return root_ty;
        }
        for (uint32_t i = 0; i < nbounds; i++) {
            if (associated_of(bind, chains, bounds[i], t.name)) {
                uint32_t bound = t.bound;
                uint32_t decl = assoc_decl_in(bind, chains, bounds[i], t.name, &bound);
                return ty_make_dependent(bind, root_ty, t.name, bound, bounds[i], decl);
            }
        }
    }
    if (t.kind == MSF_SEMA_TY_NOMINAL && !t.nargs && !t.top) {
        if (t.name == self_name(bind)) {
            return root_ty;
        }
        for (uint32_t i = 0; i < nbounds; i++) {
            if (associated_of(bind, chains, bounds[i], t.name)) {
                uint32_t bound = MSF_SEMA_NO_NAME;
                uint32_t decl = assoc_decl_in(bind, chains, bounds[i], t.name, &bound);
                return ty_make_dependent(bind, root_ty, t.name, bound, bounds[i], decl);
            }
        }
    }
    return t;
}


static bool extract_solver_param_chain(
    Solver *solver,
    uint32_t owner,
    uint32_t member,
    uint32_t *root_id_out,
    uint32_t *members_out,
    uint32_t *nmembers_out
) {
    owner = follow_bindings(solver, owner);
    const SolverType *ot = &solver->types[owner];
    if (ot->kind == TYPE_PARAMETER || ot->kind == TYPE_DYNAMIC_SELF) {
        *root_id_out = owner;
        members_out[0] = member;
        *nmembers_out = 1;
        return true;
    }
    if (ot->kind == TYPE_DEPENDENT_MEMBER) {
        uint32_t root_id = NONE;
        uint32_t np = dependent_parts(solver, owner, &root_id, members_out, DEP_MAX_PARTS - 1);
        if (!np || root_id == NONE ||
            (solver->types[root_id].kind != TYPE_PARAMETER &&
             solver->types[root_id].kind != TYPE_DYNAMIC_SELF)) {
            return false;
        }
        *root_id_out = root_id;
        members_out[np] = member;
        *nmembers_out = np + 1;
        return true;
    }
    return false;
}


static uint32_t protocol_equated_type(
    Solver *solver,
    uint32_t root_id,
    const uint32_t *chain_members,
    uint32_t nchain,
    const uint32_t *bounds,
    uint32_t nbounds,
    uint32_t at,
    int depth
) {
    Bind *bind = solver->bind;
    if (depth > DEPENDENT_MAX_DEPTH || !nbounds) {
        return NONE;
    }

    MsfSemaTy equated = ty_none();
    bool found = false;
    for (uint32_t i = 0; i < nbounds && !found; i++) {
        found = equated_self_type(bind, bounds[i], chain_members, nchain, &equated);
    }
    if (!found) {
        return NONE;
    }

    MsfSemaTy root_ty;
    if (!export_type(solver, root_id, &root_ty, 0)) {
        return solver->error_type;
    }
    MsfSemaTy rooted =
        substitute_self_with_owner(bind, solver->chains, root_ty, bounds, nbounds, equated, 0);
    if (rooted.kind == MSF_SEMA_TY_NONE) {
        return solver->error_type;
    }

    /* Instantiate directly using `written_at(at)` while bounding recursion depth via `depth`. */
    if (rooted.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        uint32_t rparts[DEP_MAX_PARTS];
        MsfSemaTy rbase = ty_none();
        uint32_t nr = ty_dependent_parts(bind->out->tyargs, rooted, &rbase, rparts, DEP_MAX_PARTS);
        if (nr && rbase.name == root_ty.name) {
            uint32_t cur = root_id;
            for (uint32_t k = 0; k < nr; k++) {
                cur = parameter_member(solver, cur, rparts[k], at, depth + 1);
            }
            return cur;
        }
    }
    if (msf_sema_ty_is_optional(rooted)) {
        MsfSemaTy inner = msf_sema_ty_inner(bind->out->tyargs, rooted);
        uint32_t rparts[DEP_MAX_PARTS];
        MsfSemaTy rbase = ty_none();
        uint32_t nr = ty_dependent_parts(bind->out->tyargs, inner, &rbase, rparts, DEP_MAX_PARTS);
        if (nr && rbase.name == root_ty.name) {
            uint32_t cur = root_id;
            for (uint32_t k = 0; k < nr; k++) {
                cur = parameter_member(solver, cur, rparts[k], at, depth + 1);
            }
            uint32_t opt = make_optional(solver, cur);
            if (solver->types[opt].kind == TYPE_OPTIONAL) {
                solver->types[opt].as.optional.implicit = rooted.iuo;
                solver->types[opt].as.optional.explicit_optional = rooted.explicit_optional;
            }
            return opt;
        }
    }
    return instantiate_written(solver, rooted, at);
}


static uint32_t shortened_by_protocols(
    Solver *solver,
    uint32_t root_id,
    const uint32_t *chain_members,
    uint32_t nchain,
    const uint32_t *bounds,
    uint32_t nbounds,
    uint32_t at,
    int depth
) {
    Bind *bind = solver->bind;
    for (uint32_t i = 0; i < nbounds; i++) {
        uint32_t shorter[DEP_MAX_PARTS];
        uint32_t nshort = 0;
        if (equated_member_chain(bind, bounds[i], chain_members, nchain, shorter, &nshort) &&
            nshort < nchain) {
            uint32_t cur = root_id;
            for (uint32_t k = 0; k < nshort; k++) {
                cur = parameter_member(solver, cur, shorter[k], at, depth + 1);
            }
            return cur;
        }
    }
    return NONE;
}


static void rigid_member_info(
    Solver *solver,
    uint32_t owner,
    uint32_t member,
    uint32_t at,
    uint32_t *bound_out,
    uint32_t *proto_out,
    uint32_t *decl_out
) {
    Bind *bind = solver->bind;
    *bound_out = MSF_SEMA_NO_NAME;
    *proto_out = MSF_SEMA_NO_NAME;
    *decl_out = 0;

    MsfSemaTy owner_ty;
    if (export_type(solver, owner, &owner_ty, 0)) {
        MsfSemaTy associated = ty_generic_param(member, MSF_SEMA_NO_NAME);
        MsfSemaTy witness = witness_alias(bind, solver->chains, owner_ty, associated);
        if (ty_is_parameter_like(witness) && witness.bound != MSF_SEMA_NO_NAME) {
            *bound_out = witness.bound;
        }
    }

    uint32_t owner_bounds[BOUNDS_ROOM];
    uint32_t nbounds = 0;
    bool open = false;
    const SolverType *ot = &solver->types[owner];
    if (ot->kind == TYPE_PARAMETER || ot->kind == TYPE_DYNAMIC_SELF) {
        nbounds = parameter_bounds(
            solver, ot->name, type_bound(solver, ot), at, owner_bounds, BOUNDS_ROOM, &open
        );
    } else if (ot->kind == TYPE_DEPENDENT_MEMBER) {
        if (ot->as.dep.bound != MSF_SEMA_NO_NAME) {
            owner_bounds[nbounds++] = ot->as.dep.bound;
        }
        nbounds += dependent_where_bounds(
            solver, owner, at, owner_bounds + nbounds, BOUNDS_ROOM - nbounds, NULL
        );
    }

    for (uint32_t i = 0; i < nbounds; i++) {
        uint32_t declared = MSF_SEMA_NO_NAME;
        uint32_t d = assoc_decl_in(bind, solver->chains, owner_bounds[i], member, &declared);
        if (*proto_out == MSF_SEMA_NO_NAME && associated_of(bind, solver->chains, owner_bounds[i], member)) {
            *proto_out = owner_bounds[i];
            *decl_out = d;
        }
        bool refines = *bound_out != MSF_SEMA_NO_NAME && declared != MSF_SEMA_NO_NAME &&
                       declared != *bound_out && type_reaches_name(bind, declared, *bound_out, &open);
        if (declared != MSF_SEMA_NO_NAME && (*bound_out == MSF_SEMA_NO_NAME || refines)) {
            *bound_out = declared;
            *proto_out = owner_bounds[i];
            if (d) {
                *decl_out = d;
            }
        }
    }
}


uint32_t parameter_member(Solver *solver, uint32_t owner, uint32_t member, uint32_t at, int depth) {
    owner = follow_bindings(solver, owner);
    if (!type_is_param_like(&solver->types[owner])) {
        return solver->error_type;
    }

    uint32_t root_id = NONE;
    uint32_t chain_members[DEP_MAX_PARTS];
    uint32_t nchain = 0;
    if (!extract_solver_param_chain(solver, owner, member, &root_id, chain_members, &nchain)) {
        return solver->error_type;
    }
    uint32_t root_name = solver->types[root_id].name;

    uint32_t by_scope =
        depth < DEPENDENT_MAX_DEPTH
            ? scope_equated_member(solver, at, root_name, chain_members, nchain, depth)
            : NONE;
    if (by_scope != NONE) {
        return by_scope;
    }

    uint32_t root_bounds[BOUNDS_ROOM];
    bool open = false;
    uint32_t nbounds = parameter_bounds(
        solver, root_name, type_bound(solver, &solver->types[root_id]), at, root_bounds, BOUNDS_ROOM, &open
    );

    uint32_t by_protocols = protocol_equated_type(
        solver, root_id, chain_members, nchain, root_bounds, nbounds, at, depth
    );
    if (by_protocols != NONE) {
        return by_protocols;
    }

    if (depth < DEPENDENT_MAX_DEPTH) {
        uint32_t shorter = shortened_by_protocols(
            solver, root_id, chain_members, nchain, root_bounds, nbounds, at, depth
        );
        if (shorter != NONE) {
            return shorter;
        }
    }

    uint32_t bound = MSF_SEMA_NO_NAME, assoc_proto = MSF_SEMA_NO_NAME, assoc_decl = 0;
    rigid_member_info(solver, owner, member, at, &bound, &assoc_proto, &assoc_decl);
    uint32_t dep = make_dependent_member(
        solver, owner, member, bound, assoc_proto, assoc_decl, opt_from(at)
    );
    if (solver->types[dep].kind == TYPE_DEPENDENT_MEMBER && bound == MSF_SEMA_NO_NAME) {
        uint32_t wbounds[4];
        if (dependent_where_bounds(solver, dep, at, wbounds, 4, NULL)) {
            solver->types[dep].as.dep.bound = wbounds[0];
        }
    }
    return dep;
}
