/*
 * rank_specialize.c
 *
 * Candidate specialization and parameter-narrowing comparators (`rank_compare_owners`,
 * `rank_compare_specialized`, `rank_compare_unbound_parameters`,
 * `rank_compare_narrowed_parameters`, `rank_compare_optional_result`).
 *
 * Evaluates owner conformance reachability, extension `where` requirement implication via
 * `GenericEnv`, generic signature subsumption (`signature_subsumes`), and parameter narrowing
 * rules for `rank.c`.
 */
#include "internal.h"

enum { SPECIALIZE_DEPTH_LIMIT = 8 };


/* ============================================================================
 * OWNER AND CONDITION COMPARATORS
 * ============================================================================ */

int rank_compare_owners(Bind *bind, uint32_t one, uint32_t other) {
    if (one == MSF_SEMA_NO_NAME || other == MSF_SEMA_NO_NAME || one == other) {
        return 0;
    }

    bool open = false;
    bool one_reaches = type_reaches_name(bind, one, other, &open);
    bool other_reaches = type_reaches_name(bind, other, one, &open);
    if (one_reaches != other_reaches) {
        return one_reaches ? -1 : 1;
    }

    bool one_proto = type_is_protocol(bind, one);
    bool other_proto = type_is_protocol(bind, other);
    return one_proto == other_proto ? 0 : (one_proto ? 1 : -1);
}

static uint32_t condition_names(const MsfSemaCondition *conditions, uint32_t count) {
    uint32_t first = count ? conditions[0].name : MSF_SEMA_NO_NAME;
    for (uint32_t i = 1; i < count; i++) {
        if (conditions[i].name != first) {
            return 2;
        }
    }
    return count ? 1 : 0;
}

static bool conditions_cover(
    Bind *bind,
    const MsfSemaCondition *mine,
    uint32_t nmine,
    const MsfSemaCondition *theirs,
    uint32_t ntheirs,
    bool any_name
) {
    bool open = false;
    for (uint32_t i = 0; i < ntheirs; i++) {
        bool covered = false;
        for (uint32_t k = 0; k < nmine && !covered; k++) {
            covered = (any_name || mine[k].name == theirs[i].name) &&
                      (mine[k].bound == theirs[i].bound ||
                       type_reaches_name(bind, mine[k].bound, theirs[i].bound, &open));
        }
        if (!covered) {
            return false;
        }
    }
    return true;
}

static uint32_t own_type_param_names(Bind *bind, uint32_t target, U32Buf *names) {
    u32_buf_clear(names);
    if (target == MSF_SEMA_OUTSIDE) {
        return 0;
    }
    if (!msf_sema_is_place(target)) {
        const MsfSemaResult *out = bind->out;
        int32_t own = own_scope(bind, &out->decls[target]);
        const FileDecls *file = own >= 0 ? file_decls(bind) : NULL;
        for (int32_t decl_idx = file ? chain(&file->by_scope, (uint32_t)own) : -1;
             decl_idx >= 0;
             decl_idx = file->by_scope.next[decl_idx]) {
            if (out->decls[decl_idx].parameter) {
                u32_buf_push(names, out->decls[decl_idx].name, &bind->out->out_of_memory);
            }
        }
        return names->count;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from == FROM_MODULE) {
        return 0;
    }
    const MsfModule *module = bind->universe[from->module];
    const ModuleDecl *decl = module_decl_at(module, from->from, from->index);
    for (uint32_t i = 0; i < decl->nparams; i++) {
        uint32_t name = msf_names_add_from(
            bind->names, &module->names, module->params.v[decl->params + i]
        );
        if (name != UINT32_MAX) {
            u32_buf_push(names, name, &bind->out->out_of_memory);
        }
    }
    return names->count;
}

static uint32_t own_type_parameters(Bind *bind, uint32_t target) {
    U32Buf names = { 0 };
    uint32_t count = own_type_param_names(bind, target, &names);
    u32_buf_free(&names);
    return count;
}

static int compare_conditions(Bind *bind, uint32_t one, uint32_t other) {
    CondBuf mine_buf = { 0 };
    CondBuf theirs_buf = { 0 };
    uint32_t nmine = target_own_conditions(bind, one, &mine_buf);
    uint32_t ntheirs = target_own_conditions(bind, other, &theirs_buf);
    const MsfSemaCondition *mine = cond_buf_cdata(&mine_buf);
    const MsfSemaCondition *theirs = cond_buf_cdata(&theirs_buf);

    int result = 0;
    if (!nmine && !ntheirs) {
        result = 0;
    } else if (!nmine || !ntheirs) {
        uint32_t own_count = own_type_parameters(bind, one);
        uint32_t other_count = own_type_parameters(bind, other);
        result = own_count != UINT32_MAX && own_count == other_count ? (nmine ? -1 : 1) : 0;
    } else {
        bool any_name = condition_names(mine, nmine) == 1 && condition_names(theirs, ntheirs) == 1;
        bool one_covers = conditions_cover(bind, mine, nmine, theirs, ntheirs, any_name);
        bool other_covers = conditions_cover(bind, theirs, ntheirs, mine, nmine, any_name);
        result = one_covers == other_covers ? 0 : (one_covers ? -1 : 1);
    }

    cond_buf_free(&mine_buf);
    cond_buf_free(&theirs_buf);
    return result;
}


/* ============================================================================
 * GENERIC SIGNATURE AND EXTENSION REQUIREMENT SUBSUMPTION
 * ============================================================================ */

typedef struct {
    const uint32_t *gen_names;
    uint32_t ngen;
    const MsfSemaTy *subst;
} SubstTyCtx;

static MsfSemaTy subst_sema_ty(
    Bind *bind,
    MsfSemaTy ty,
    const uint32_t *gen_names,
    uint32_t ngen,
    const MsfSemaTy *subst,
    int depth
);

static MsfSemaTy subst_sema_ty_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    const SubstTyCtx *subst_ctx = ctx;
    return subst_sema_ty(
        bind, child, subst_ctx->gen_names, subst_ctx->ngen, subst_ctx->subst, depth
    );
}

static MsfSemaTy subst_sema_ty(
    Bind *bind,
    MsfSemaTy ty,
    const uint32_t *gen_names,
    uint32_t ngen,
    const MsfSemaTy *subst,
    int depth
) {
    if (depth > SPECIALIZE_DEPTH_LIMIT) {
        return ty;
    }
    if ((ty.kind == MSF_SEMA_TY_GENERIC_PARAM || ty.kind == MSF_SEMA_TY_NOMINAL) &&
        !ty.nargs &&
        !ty.pack) {
        for (uint32_t i = 0; i < ngen; i++) {
            if (gen_names[i] == ty.name && subst[i].kind != MSF_SEMA_TY_NONE) {
                return subst[i];
            }
        }
        return ty;
    }

    SubstTyCtx subst_ctx = { gen_names, ngen, subst };
    return ty_map_args(bind, ty, depth, TY_MAP_RETURN_ORIG_OOM, subst_sema_ty_child, &subst_ctx);
}

static bool spec_ty_meets_bound(
    Bind *bind,
    const Chains *chains,
    const GenericEnv *spec_env,
    MsfSemaTy spec_ty,
    uint32_t req_bound,
    const CondBuf *spec_own_conds,
    const CondBuf *spec_ext_conds,
    bool *hit_limit
) {
    if (req_bound == MSF_SEMA_NO_NAME) {
        return true;
    }
    if (generic_env_ty_meets_bound(spec_env, bind, chains, spec_ty, req_bound, hit_limit)) {
        return true;
    }
    if (hit_limit && *hit_limit) {
        return false;
    }

    bool open = false;
    if (spec_ty.kind == MSF_SEMA_TY_GENERIC_PARAM) {
        const MsfSemaCondition *own_items = cond_buf_cdata(spec_own_conds);
        for (uint32_t i = 0; i < spec_own_conds->count; i++) {
            if (own_items[i].name == spec_ty.name &&
                (own_items[i].bound == req_bound ||
                 type_reaches_name(bind, own_items[i].bound, req_bound, &open))) {
                return true;
            }
        }
        const MsfSemaCondition *ext_items = cond_buf_cdata(spec_ext_conds);
        for (uint32_t i = 0; i < spec_ext_conds->count; i++) {
            if (ext_items[i].name == spec_ty.name &&
                (ext_items[i].bound == req_bound ||
                 type_reaches_name(bind, ext_items[i].bound, req_bound, &open))) {
                return true;
            }
        }
    }
    return false;
}

static bool ty_subsumes_pattern(
    Bind *bind,
    const Chains *chains,
    const GenericEnv *spec_env,
    MsfSemaTy gen_ty,
    MsfSemaTy spec_ty,
    const uint32_t *gen_names,
    uint32_t ngen_names,
    MsfSemaTy *subst,
    const CondBuf *spec_own_conds,
    const CondBuf *spec_ext_conds,
    bool *hit_limit,
    int depth
) {
    if (depth > SPECIALIZE_DEPTH_LIMIT) {
        if (hit_limit) {
            *hit_limit = true;
        }
        return false;
    }
    if ((gen_ty.kind == MSF_SEMA_TY_GENERIC_PARAM || gen_ty.kind == MSF_SEMA_TY_NOMINAL) &&
        !gen_ty.nargs &&
        !gen_ty.pack) {
        for (uint32_t i = 0; i < ngen_names; i++) {
            if (gen_names[i] == gen_ty.name) {
                if (gen_ty.bound != MSF_SEMA_NO_NAME &&
                    !spec_ty_meets_bound(
                        bind, chains, spec_env, spec_ty, gen_ty.bound, spec_own_conds,
                        spec_ext_conds, hit_limit
                    )) {
                    return false;
                }
                if (subst[i].kind == MSF_SEMA_TY_NONE) {
                    subst[i] = spec_ty;
                    return true;
                }
                return rank_alike_written(bind, subst[i], spec_ty, 0) ||
                       generic_env_ty_equals(spec_env, bind, chains, subst[i], spec_ty, hit_limit);
            }
        }
    }
    if (!gen_ty.nargs && rank_alike_written(bind, gen_ty, spec_ty, depth)) {
        return true;
    }

    if (gen_ty.kind == MSF_SEMA_TY_NOMINAL &&
        !gen_ty.nargs &&
        !gen_ty.top &&
        gen_ty.name != MSF_SEMA_NO_NAME &&
        (spec_ty.kind == MSF_SEMA_TY_NOMINAL ||
         spec_ty.kind == MSF_SEMA_TY_GENERIC_PARAM ||
         spec_ty.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) &&
        !spec_ty.nargs &&
        !spec_ty.top) {
        if (spec_ty_meets_bound(
                bind, chains, spec_env, spec_ty, gen_ty.name, spec_own_conds, spec_ext_conds,
                hit_limit
            )) {
            return true;
        }
        if (hit_limit && *hit_limit) {
            return false;
        }
    }

    if (gen_ty.kind == MSF_SEMA_TY_EXISTENTIAL &&
        gen_ty.nargs > 0 &&
        (spec_ty.kind == MSF_SEMA_TY_NOMINAL ||
         spec_ty.kind == MSF_SEMA_TY_GENERIC_PARAM ||
         spec_ty.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) &&
        !spec_ty.nargs &&
        !spec_ty.top) {
        bool all_met = true;
        for (uint32_t k = 0; all_met && k < gen_ty.nargs; k++) {
            MsfSemaTy proto = bind->out->tyargs[gen_ty.args + k];
            if (proto.kind != MSF_SEMA_TY_NOMINAL ||
                proto.name == MSF_SEMA_NO_NAME ||
                !spec_ty_meets_bound(
                    bind, chains, spec_env, spec_ty, proto.name, spec_own_conds, spec_ext_conds,
                    hit_limit
                )) {
                all_met = false;
            }
        }
        if (all_met && !(hit_limit && *hit_limit)) {
            return true;
        }
        if (hit_limit && *hit_limit) {
            return false;
        }
    }

    if (gen_ty.kind != spec_ty.kind ||
        gen_ty.nargs != spec_ty.nargs ||
        gen_ty.name != spec_ty.name ||
        (gen_ty.kind == MSF_SEMA_TY_METATYPE && gen_ty.metatype_kind != spec_ty.metatype_kind) ||
        (gen_ty.kind == MSF_SEMA_TY_OPTIONAL && gen_ty.iuo != spec_ty.iuo)) {
        return false;
    }

    for (uint32_t i = 0; i < gen_ty.nargs; i++) {
        if (!ty_subsumes_pattern(
                bind, chains, spec_env, bind->out->tyargs[gen_ty.args + i],
                bind->out->tyargs[spec_ty.args + i], gen_names, ngen_names, subst, spec_own_conds,
                spec_ext_conds, hit_limit, depth + 1
            )) {
            return false;
        }
    }
    return true;
}

static bool requirements_implied_by_target(
    Bind *bind,
    const Chains *chains,
    uint32_t spec_target,
    const CondBuf *spec_own,
    const CondBuf *spec_ext,
    const MsfSemaCondition *gen_conds,
    uint32_t nconds,
    const MsfSemaEquate *gen_eqs,
    uint32_t neqs,
    const uint32_t *gen_names,
    const MsfSemaTy *subst,
    uint32_t ngen,
    bool *hit_limit
) {
    const GenericEnv *spec_env = NULL;
    bool spec_owned = false;
    bool env_loaded = false;
    bool ok = true;

    for (uint32_t c = 0; ok && c < nconds; c++) {
        MsfSemaTy subject = { .kind = MSF_SEMA_TY_GENERIC_PARAM, .name = gen_conds[c].name };
        bool mapped = false;
        uint32_t head = MSF_SEMA_NO_NAME;
        uint32_t tail = MSF_SEMA_NO_NAME;
        if (split_dotted_name(bind, gen_conds[c].name, &head, &tail)) {
            MsfSemaTy root = { .kind = MSF_SEMA_TY_GENERIC_PARAM, .name = head };
            for (uint32_t i = 0; i < ngen; i++) {
                if (gen_names[i] == head) {
                    mapped = true;
                    root = subst[i];
                    break;
                }
            }
            if (mapped && root.kind == MSF_SEMA_TY_NONE) {
                ok = false;
                break;
            }
            subject = ty_make_dependent(
                bind, root, tail, MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME, UINT32_MAX
            );
        } else {
            for (uint32_t i = 0; i < ngen; i++) {
                if (gen_names[i] == gen_conds[c].name) {
                    mapped = true;
                    subject = subst[i];
                    break;
                }
            }
            if (mapped && subject.kind == MSF_SEMA_TY_NONE) {
                ok = false;
                break;
            }
        }

        if (spec_ty_meets_bound(
                bind, chains, NULL, subject, gen_conds[c].bound, spec_own, spec_ext, hit_limit
            )) {
            continue;
        }
        if (!env_loaded) {
            spec_env = generic_env_for_target(bind, chains, spec_target, &spec_owned);
            env_loaded = true;
            if (spec_env && generic_env_status(spec_env) == GENERIC_ENV_LIMIT) {
                if (hit_limit) {
                    *hit_limit = true;
                }
                ok = false;
                break;
            }
        }
        if (!spec_ty_meets_bound(
                bind, chains, spec_env, subject, gen_conds[c].bound, spec_own, spec_ext, hit_limit
            )) {
            ok = false;
        }
    }

    if (ok && neqs > 0) {
        if (!env_loaded) {
            spec_env = generic_env_for_target(bind, chains, spec_target, &spec_owned);
            env_loaded = true;
            if (spec_env && generic_env_status(spec_env) == GENERIC_ENV_LIMIT) {
                if (hit_limit) {
                    *hit_limit = true;
                }
                ok = false;
            }
        }
        for (uint32_t e = 0; ok && e < neqs; e++) {
            MsfSemaTy lhs = ngen ? subst_sema_ty(bind, gen_eqs[e].left, gen_names, ngen, subst, 0)
                                 : gen_eqs[e].left;
            MsfSemaTy rhs = ngen ? subst_sema_ty(bind, gen_eqs[e].right, gen_names, ngen, subst, 0)
                                 : gen_eqs[e].right;
            if (!generic_env_ty_equals(spec_env, bind, chains, lhs, rhs, hit_limit)) {
                ok = false;
            }
        }
    }

    generic_env_release(spec_env, spec_owned);
    return ok && !(hit_limit && *hit_limit);
}

static bool signature_subsumes(
    Bind *bind,
    const Chains *chains,
    uint32_t gen_target,
    const ParamBuf *gen_params,
    uint32_t spec_target,
    const ParamBuf *spec_params,
    bool *hit_limit
) {
    U32Buf gen_names = { 0 };
    uint32_t ngen = own_type_param_names(bind, gen_target, &gen_names);
    TyBuf subst_buf = { 0 };
    if (ngen && !ty_buf_reserve(&subst_buf, ngen, &bind->out->out_of_memory)) {
        u32_buf_free(&gen_names);
        return false;
    }
    MsfSemaTy *subst = ty_buf_data(&subst_buf);
    for (uint32_t i = 0; i < ngen; i++) {
        subst[i] = ty_none();
    }

    CondBuf spec_own = { 0 };
    CondBuf spec_ext = { 0 };
    CondBuf gen_own = { 0 };
    target_own_conditions(bind, spec_target, &spec_own);
    target_conditions(bind, spec_target, &spec_ext);

    const MsfSemaParam *gitems = param_buf_cdata(gen_params);
    const MsfSemaParam *sitems = param_buf_cdata(spec_params);
    const uint32_t *gnames = u32_buf_cdata(&gen_names);
    bool ok = true;
    for (uint32_t i = 0; ok && i < gen_params->count; i++) {
        ok = ty_subsumes_pattern(
            bind, chains, NULL, gitems[i].type, sitems[i].type, gnames, ngen, subst, &spec_own,
            &spec_ext, hit_limit, 0
        );
    }

    EquateBuf gen_eqs = { 0 };
    if (ok) {
        target_own_conditions(bind, gen_target, &gen_own);
        target_own_equates(bind, gen_target, &gen_eqs);
        ok = requirements_implied_by_target(
            bind, chains, spec_target, &spec_own, &spec_ext, cond_buf_cdata(&gen_own),
            gen_own.count, equate_buf_cdata(&gen_eqs), gen_eqs.count, gnames, subst, ngen,
            hit_limit
        );
    }

    equate_buf_free(&gen_eqs);
    cond_buf_free(&spec_own);
    cond_buf_free(&spec_ext);
    cond_buf_free(&gen_own);
    ty_buf_free(&subst_buf);
    u32_buf_free(&gen_names);
    return ok && !(hit_limit && *hit_limit);
}

static int compare_parameter_specialization(
    Bind *bind,
    const Chains *chains,
    uint32_t one,
    uint32_t other
) {
    if (same_target(bind->out, one, other)) {
        return 0;
    }

    ParamBuf one_params = { 0 };
    ParamBuf other_params = { 0 };
    bool ok = target_signature(bind, one, &one_params) &&
              target_signature(bind, other, &other_params) &&
              one_params.count == other_params.count &&
              one_params.count > 0;
    const MsfSemaParam *one_items = param_buf_cdata(&one_params);
    const MsfSemaParam *other_items = param_buf_cdata(&other_params);
    for (uint32_t i = 0; ok && i < one_params.count; i++) {
        ok = one_items[i].label == other_items[i].label &&
             ((one_items[i].flags ^ other_items[i].flags) & MSF_SEMA_PARAM_INOUT) == 0;
    }

    int result = 0;
    if (ok) {
        bool lim1 = false;
        bool lim2 = false;
        bool other_covers_one =
            signature_subsumes(bind, chains, other, &other_params, one, &one_params, &lim1);
        bool one_covers_other =
            signature_subsumes(bind, chains, one, &one_params, other, &other_params, &lim2);
        if (!lim1 && !lim2) {
            result = other_covers_one == one_covers_other ? 0 : (other_covers_one ? -1 : 1);
        }
    }

    param_buf_free(&one_params);
    param_buf_free(&other_params);
    return result;
}

static bool extension_requirements_implied(
    Bind *bind,
    const Chains *chains,
    uint32_t gen_target,
    uint32_t spec_target,
    bool include_owner,
    bool *hit_limit
) {
    CondBuf gen_conds = { 0 };
    CondBuf spec_own = { 0 };
    CondBuf spec_ext = { 0 };
    EquateBuf gen_eqs = { 0 };
    uint32_t nc = target_conditions(bind, gen_target, &gen_conds);
    uint32_t ne = target_equates(bind, gen_target, &gen_eqs);
    uint32_t self_id = self_name(bind);

    if (include_owner && self_id != MSF_SEMA_NO_NAME) {
        uint32_t gen_owner = target_owner_name(bind, gen_target);
        if (gen_owner != MSF_SEMA_NO_NAME && type_is_protocol(bind, gen_owner)) {
            MsfSemaCondition own_cond = { .name = self_id, .bound = gen_owner };
            if (cond_buf_push(&gen_conds, own_cond, &bind->out->out_of_memory)) {
                nc = gen_conds.count;
            }
        }
    }

    bool ok = true;
    if (nc || ne) {
        target_own_conditions(bind, spec_target, &spec_own);
        target_conditions(bind, spec_target, &spec_ext);
        if (include_owner && self_id != MSF_SEMA_NO_NAME) {
            uint32_t spec_owner = target_owner_name(bind, spec_target);
            if (spec_owner != MSF_SEMA_NO_NAME && type_is_protocol(bind, spec_owner)) {
                MsfSemaCondition own_cond = { .name = self_id, .bound = spec_owner };
                cond_buf_push(&spec_ext, own_cond, &bind->out->out_of_memory);
            }
        }
        ok = requirements_implied_by_target(
            bind, chains, spec_target, &spec_own, &spec_ext, cond_buf_cdata(&gen_conds), nc,
            equate_buf_cdata(&gen_eqs), ne, NULL, NULL, 0, hit_limit
        );
    }

    cond_buf_free(&gen_conds);
    cond_buf_free(&spec_own);
    cond_buf_free(&spec_ext);
    equate_buf_free(&gen_eqs);
    return ok;
}

static int compare_extension_requirements(
    Bind *bind,
    const Chains *chains,
    uint32_t one,
    uint32_t other,
    bool include_owner
) {
    bool lim1 = false;
    bool lim2 = false;
    bool one_implies_other =
        extension_requirements_implied(bind, chains, other, one, include_owner, &lim1);
    bool other_implies_one =
        extension_requirements_implied(bind, chains, one, other, include_owner, &lim2);
    if (lim1 || lim2 || one_implies_other == other_implies_one) {
        return 0;
    }
    return one_implies_other ? -1 : 1;
}


/* ============================================================================
 * SPECIALIZED AND NARROWED RANKING AXES
 * ============================================================================ */

int rank_compare_specialized(
    Bind *bind,
    const Chains *chains,
    const CandidateTrial *one,
    const CandidateTrial *other
) {
    const MsfSemaTables *rules = bind->rules;
    for (uint8_t step = 0; step < rules->nrank_specialized; step++) {
        switch (rules->rank_specialized[step]) {
        case MSF_SEMA_SPEC_NON_DEFAULT: {
            const CandidateTrial *not_default = one->protocol_default ? other : one;
            if (one->protocol_default != other->protocol_default &&
                one->owner_name != MSF_SEMA_NO_NAME &&
                other->owner_name != MSF_SEMA_NO_NAME &&
                !not_default->witnessed) {
                return one->protocol_default ? 1 : -1;
            }
            break;
        }
        case MSF_SEMA_SPEC_OWNER: {
            int owners = rank_compare_owners(bind, one->owner_name, other->owner_name);
            if (owners) {
                return owners;
            }
            if (one->owner_name != other->owner_name) {
                if (one->owner_name != MSF_SEMA_NO_NAME &&
                    other->owner_name != MSF_SEMA_NO_NAME &&
                    type_is_protocol(bind, one->owner_name) &&
                    type_is_protocol(bind, other->owner_name)) {
                    int cross = compare_extension_requirements(
                        bind, chains, one->target, other->target, true
                    );
                    if (cross) {
                        return cross;
                    }
                }
                return 0;
            }
            break;
        }
        case MSF_SEMA_SPEC_REQUIREMENTS:
            if (one->owner_name == other->owner_name &&
                one->owner_name != MSF_SEMA_NO_NAME &&
                (one->requirements || other->requirements)) {
                int reqs = compare_extension_requirements(
                    bind, chains, one->target, other->target, false
                );
                if (reqs) {
                    return reqs;
                }
            }
            break;
        case MSF_SEMA_SPEC_CONDITIONS:
            if (one->owner_name == other->owner_name) {
                int conds = compare_conditions(bind, one->target, other->target);
                if (conds) {
                    return conds;
                }
            }
            break;
        case MSF_SEMA_SPEC_PARAMETERS:
            if (one->owner_name == other->owner_name) {
                int params = compare_parameter_specialization(
                    bind, chains, one->target, other->target
                );
                if (params) {
                    return params;
                }
            }
            break;
        }
    }
    return 0;
}

static bool param_is_generic_metatype(const MsfSemaResult *out, MsfSemaTy ty) {
    return ty.kind == MSF_SEMA_TY_METATYPE &&
           ty.nargs == 1 &&
           out->tyargs[ty.args].kind == MSF_SEMA_TY_GENERIC_PARAM;
}

int rank_compare_unbound_parameters(const CandidateTrial *one, const CandidateTrial *other) {
    if (one->owner_name == MSF_SEMA_NO_NAME ||
        one->owner_name != other->owner_name ||
        one->total_own_params == 0 ||
        other->total_own_params == 0 ||
        one->unbound_own_params == other->unbound_own_params) {
        return 0;
    }
    return one->unbound_own_params < other->unbound_own_params ? -1 : 1;
}

int rank_compare_narrowed_parameters(
    Bind *bind,
    const CandidateTrial *one,
    const CandidateTrial *other
) {
    if (one->owner_name == MSF_SEMA_NO_NAME || one->owner_name != other->owner_name) {
        return 0;
    }

    uint32_t n_one = own_type_parameters(bind, one->target);
    uint32_t n_other = own_type_parameters(bind, other->target);
    if (n_one != UINT32_MAX && n_other != UINT32_MAX && (n_one == 0) != (n_other == 0)) {
        ParamBuf generic_params = { 0 };
        ParamBuf fixed_params = { 0 };
        uint32_t generic = n_one != 0 ? one->target : other->target;
        uint32_t concrete = n_one != 0 ? other->target : one->target;
        bool same_count = target_signature(bind, generic, &generic_params) &&
                          target_signature(bind, concrete, &fixed_params) &&
                          generic_params.count == fixed_params.count;
        bool more_specific = false;
        for (uint32_t i = 0; same_count && i < generic_params.count; i++) {
            const MsfSemaParam *gen_param = &param_buf_cdata(&generic_params)[i];
            const MsfSemaParam *fix_param = &param_buf_cdata(&fixed_params)[i];
            if (gen_param->label != fix_param->label) {
                more_specific = false;
                break;
            }
            if (param_is_generic_metatype(bind->out, gen_param->type) &&
                fix_param->type.kind == MSF_SEMA_TY_METATYPE &&
                !param_is_generic_metatype(bind->out, fix_param->type)) {
                more_specific = true;
            } else if (gen_param->type.kind == MSF_SEMA_TY_NOMINAL &&
                       fix_param->type.kind == MSF_SEMA_TY_NOMINAL &&
                       gen_param->type.name != MSF_SEMA_NO_NAME &&
                       gen_param->type.name == fix_param->type.name &&
                       gen_param->type.nargs > 0 &&
                       gen_param->type.nargs == fix_param->type.nargs) {
                more_specific = true;
            }
        }
        param_buf_free(&generic_params);
        param_buf_free(&fixed_params);
        if (more_specific) {
            return n_one == 0 ? -1 : 1;
        }
    }

    ParamBuf p_one = { 0 };
    ParamBuf p_other = { 0 };
    int param_win = 0;
    if (target_signature(bind, one->target, &p_one) &&
        target_signature(bind, other->target, &p_other) &&
        p_one.count == p_other.count) {
        for (uint32_t i = 0; i < p_one.count; i++) {
            const MsfSemaParam *left = &param_buf_cdata(&p_one)[i];
            const MsfSemaParam *right = &param_buf_cdata(&p_other)[i];
            if (left->label != right->label) {
                param_win = 0;
                break;
            }
            bool left_meta = left->type.kind == MSF_SEMA_TY_METATYPE;
            bool right_meta = right->type.kind == MSF_SEMA_TY_METATYPE;
            bool left_anyobj = (left->type.kind == MSF_SEMA_TY_EXISTENTIAL ||
                                left->type.kind == MSF_SEMA_TY_NOMINAL) &&
                               !left->type.nargs &&
                               is_any_object_name(bind, left->type.name);
            bool right_anyobj = (right->type.kind == MSF_SEMA_TY_EXISTENTIAL ||
                                 right->type.kind == MSF_SEMA_TY_NOMINAL) &&
                                !right->type.nargs &&
                                is_any_object_name(bind, right->type.name);
            bool left_elem = left->type.kind == MSF_SEMA_TY_NOMINAL &&
                             spelled_in(bind, bind->rules->pointer_elements, left->type.name);
            bool right_elem = right->type.kind == MSF_SEMA_TY_NOMINAL &&
                              spelled_in(bind, bind->rules->pointer_elements, right->type.name);
            bool left_ptr = left->type.kind == MSF_SEMA_TY_NOMINAL &&
                            spelled_in(bind, bind->rules->readonly_pointers, left->type.name);
            bool right_ptr = right->type.kind == MSF_SEMA_TY_NOMINAL &&
                             spelled_in(bind, bind->rules->readonly_pointers, right->type.name);
            int cmp = 0;
            if ((left_meta && right_anyobj) || (left_elem && right_ptr)) {
                cmp = -1;
            } else if ((right_meta && left_anyobj) || (right_elem && left_ptr)) {
                cmp = 1;
            }
            if (cmp != 0) {
                if (param_win != 0 && param_win != cmp) {
                    param_win = 0;
                    break;
                }
                param_win = cmp;
            }
        }
    }
    param_buf_free(&p_one);
    param_buf_free(&p_other);
    return param_win;
}

int rank_compare_optional_result(
    Solver *solver,
    const CandidateTrial *one,
    const CandidateTrial *other
) {
    if (one->owner_name != MSF_SEMA_NO_NAME || other->owner_name != MSF_SEMA_NO_NAME) {
        return 0;
    }

    Bind *bind = solver->bind;
    MsfSemaTy first_ret = ty_of_target(bind, solver->chains, one->target, 0);
    MsfSemaTy second_ret = ty_of_target(bind, solver->chains, other->target, 0);
    bool first_opt = first_ret.kind == MSF_SEMA_TY_OPTIONAL;
    bool second_opt = second_ret.kind == MSF_SEMA_TY_OPTIONAL;
    if (first_opt == second_opt) {
        return 0;
    }

    ParamBuf first_params = { 0 };
    ParamBuf second_params = { 0 };
    bool binary_opt_fn = target_signature(bind, one->target, &first_params) &&
                         target_signature(bind, other->target, &second_params) &&
                         first_params.count == 2 &&
                         second_params.count == 2 &&
                         param_buf_cdata(&first_params)[0].type.kind == MSF_SEMA_TY_OPTIONAL &&
                         param_buf_cdata(&second_params)[0].type.kind == MSF_SEMA_TY_OPTIONAL &&
                         param_buf_cdata(&first_params)[1].type.kind == MSF_SEMA_TY_FUNCTION &&
                         param_buf_cdata(&second_params)[1].type.kind == MSF_SEMA_TY_FUNCTION;
    param_buf_free(&first_params);
    param_buf_free(&second_params);
    return binary_opt_fn ? (!first_opt ? -1 : 1) : 0;
}
