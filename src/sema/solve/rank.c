/*
 * rank.c
 *
 * Declaration identity/deduplication (`same_declared`, `candidate_supersedes`, `several_take`)
 * and partial-order non-dominated candidate selection (`select_non_dominated`, `rank_trials`).
 *
 * Owner, extension-requirement, generic-signature, and parameter-narrowing specialization
 * comparators live in `rank_specialize.c`.
 */
#include "internal.h"

enum { TYPE_DEPTH_LIMIT = 8 };

/* Parameter flags that distinguish distinct function signatures (variadic, inout, autoclosure). */
enum {
    SIG_PARAM_FLAGS = MSF_SEMA_PARAM_VARIADIC | MSF_SEMA_PARAM_COLLECTED | MSF_SEMA_PARAM_INOUT |
                      MSF_SEMA_PARAM_BYNAME
};


/* ============================================================================
 * WRITTEN EQUIVALENCE AND DECLARATION IDENTITY
 * ============================================================================ */

static uint32_t strip_self_chain(Bind *bind, MsfSemaTy ty, uint32_t *out_parts, uint32_t room) {
    if (ty.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        MsfSemaTy root = ty_none();
        uint32_t parts[DEP_MAX_PARTS];
        uint32_t count = ty_dependent_parts(bind->out->tyargs, ty, &root, parts, DEP_MAX_PARTS);
        if (!count) {
            return 0;
        }
        if ((root.kind == MSF_SEMA_TY_GENERIC_PARAM || root.kind == MSF_SEMA_TY_NOMINAL) &&
            !root.nargs &&
            root.name == self_name(bind)) {
            if (count > room) {
                return 0;
            }
            memcpy(out_parts, parts, count * sizeof *parts);
            return count;
        }
        if (count + 1 > room ||
            (root.kind != MSF_SEMA_TY_GENERIC_PARAM && root.kind != MSF_SEMA_TY_NOMINAL) ||
            root.nargs) {
            return 0;
        }
        out_parts[0] = root.name;
        memcpy(out_parts + 1, parts, count * sizeof *parts);
        return count + 1;
    }

    if ((ty.kind == MSF_SEMA_TY_GENERIC_PARAM || ty.kind == MSF_SEMA_TY_NOMINAL) &&
        !ty.nargs &&
        ty.name != self_name(bind) &&
        room) {
        out_parts[0] = ty.name;
        return 1;
    }
    return 0;
}

bool rank_alike_written(Bind *bind, MsfSemaTy one, MsfSemaTy other, int depth) {
    if (same_ty(bind, one, other) == SAME_YES) {
        return true;
    }
    if (depth > TYPE_DEPTH_LIMIT || one.effects != other.effects) {
        return false;
    }

    uint32_t parts_one[DEP_MAX_PARTS];
    uint32_t parts_other[DEP_MAX_PARTS];
    uint32_t n_one = strip_self_chain(bind, one, parts_one, DEP_MAX_PARTS);
    uint32_t n_other = strip_self_chain(bind, other, parts_other, DEP_MAX_PARTS);
    if (n_one && n_one == n_other && memcmp(parts_one, parts_other, n_one * sizeof *parts_one) == 0) {
        return true;
    }
    if (!ty_same_head(one, other)) {
        return false;
    }
    for (uint32_t i = 0; i < one.nargs; i++) {
        if (!rank_alike_written(
                bind, bind->out->tyargs[one.args + i], bind->out->tyargs[other.args + i], depth + 1
            )) {
            return false;
        }
    }
    return true;
}

static MsfDeclId target_canonical_decl_id(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return (MsfDeclId){ .where = MSF_DECL_NONE };
    }
    if (msf_sema_is_place(target)) {
        uint32_t idx = msf_sema_place_index(target);
        if (idx >= bind->place_from.n) {
            return (MsfDeclId){ .where = MSF_DECL_NONE };
        }
        const PlaceFrom *from = &bind->place_from.v[idx];
        if (from->from == FROM_MODULE) {
            return (MsfDeclId){
                .module = bind->universe[from->module],
                .index = 0,
                .where = MSF_DECL_MODULE,
            };
        }
        return (MsfDeclId){
            .module = bind->universe[from->module],
            .index = from->index,
            .where = from->from == FROM_TOP ? MSF_DECL_TOP : MSF_DECL_MEMBER,
        };
    }
    if (target >= bind->out->ndecls) {
        return (MsfDeclId){ .where = MSF_DECL_NONE };
    }

    const MsfDecl *decl = &bind->out->decls[target];
    if (decl->entry_where != MSF_DECL_NONE) {
        return (MsfDeclId){
            .module = bind->out->module,
            .index = decl->entry,
            .where = decl->entry_where,
        };
    }
    return (MsfDeclId){
        .module = bind->out->module,
        .file = bind->file,
        .index = target,
        .where = MSF_DECL_FILE,
    };
}

static bool same_decl_identity(const Bind *bind, uint32_t one, uint32_t other) {
    if (same_target(bind->out, one, other)) {
        return true;
    }
    MsfDeclId id_one = target_canonical_decl_id(bind, one);
    MsfDeclId id_other = target_canonical_decl_id(bind, other);
    return id_one.where != MSF_DECL_NONE &&
           id_one.where == id_other.where &&
           id_one.module == id_other.module &&
           id_one.file == id_other.file &&
           id_one.index == id_other.index;
}

static bool same_binding(const MsfSemaResult *out, uint32_t one, uint32_t other) {
    if (one == MSF_SEMA_OUTSIDE || other == MSF_SEMA_OUTSIDE ||
        msf_sema_is_place(one) || msf_sema_is_place(other)) {
        return false;
    }
    uint32_t first_one = out->decls[one].same_as ? out->decls[one].same_as - 1 : one;
    uint32_t first_other = out->decls[other].same_as ? out->decls[other].same_as - 1 : other;
    return first_one == first_other;
}

bool protocol_requirement(Bind *bind, uint32_t target) {
    uint32_t owner = target_owner_name(bind, target);
    return owner != MSF_SEMA_NO_NAME &&
           type_is_protocol(bind, owner) &&
           !target_in_extension(bind, target);
}

static bool same_signature(
    Bind *bind,
    const Chains *chains,
    uint32_t one,
    uint32_t other,
    bool written
) {
    TyargsMark saved_tyargs = tyargs_mark(bind);
    ParamBuf one_params = { 0 };
    ParamBuf other_params = { 0 };
    bool one_has = target_signature(bind, one, &one_params);
    bool other_has = target_signature(bind, other, &other_params);
    bool same = one_has == other_has && one_params.count == other_params.count;
    const MsfSemaParam *one_items = param_buf_cdata(&one_params);
    const MsfSemaParam *other_items = param_buf_cdata(&other_params);

    for (uint32_t i = 0; same && i < one_params.count; i++) {
        if (one_items[i].label != other_items[i].label ||
            ((one_items[i].flags ^ other_items[i].flags) & SIG_PARAM_FLAGS) != 0 ||
            !(written ? rank_alike_written(bind, one_items[i].type, other_items[i].type, 0)
                      : same_ty(bind, one_items[i].type, other_items[i].type) == SAME_YES)) {
            same = false;
        }
    }
    param_buf_free(&one_params);
    param_buf_free(&other_params);
    if (!same) {
        tyargs_rewind(bind, saved_tyargs);
        return false;
    }

    MsfSemaTy one_value = ty_of_target(bind, chains, one, 1);
    MsfSemaTy other_value = ty_of_target(bind, chains, other, 1);
    one_value.calls = false;
    other_value.calls = false;
    bool result = written ? rank_alike_written(bind, one_value, other_value, 0)
                          : same_ty(bind, one_value, other_value) == SAME_YES;
    tyargs_rewind(bind, saved_tyargs);
    return result;
}

static bool same_conditions(
    const MsfSemaCondition *one,
    uint32_t one_count,
    const MsfSemaCondition *other,
    uint32_t other_count
) {
    if (one_count != other_count) {
        return false;
    }
    for (uint32_t i = 0; i < one_count; i++) {
        if (one[i].name != other[i].name || one[i].bound != other[i].bound) {
            return false;
        }
    }
    return true;
}

static bool same_equates(
    Bind *bind,
    const MsfSemaEquate *one,
    uint32_t one_count,
    const MsfSemaEquate *other,
    uint32_t other_count
) {
    if (one_count != other_count) {
        return false;
    }
    for (uint32_t i = 0; i < one_count; i++) {
        if (!rank_alike_written(bind, one[i].left, other[i].left, 0) ||
            !rank_alike_written(bind, one[i].right, other[i].right, 0)) {
            return false;
        }
    }
    return true;
}

static bool same_requirements(Bind *bind, uint32_t one, uint32_t other) {
    CondBuf one_conds = { 0 };
    CondBuf other_conds = { 0 };
    uint32_t one_n = target_conditions(bind, one, &one_conds);
    uint32_t other_n = target_conditions(bind, other, &other_conds);
    bool ok = same_conditions(
        cond_buf_cdata(&one_conds), one_n, cond_buf_cdata(&other_conds), other_n
    );
    if (ok) {
        one_n = target_own_conditions(bind, one, &one_conds);
        other_n = target_own_conditions(bind, other, &other_conds);
        ok = same_conditions(
            cond_buf_cdata(&one_conds), one_n, cond_buf_cdata(&other_conds), other_n
        );
    }
    cond_buf_free(&one_conds);
    cond_buf_free(&other_conds);
    if (!ok) {
        return false;
    }

    EquateBuf one_eqs = { 0 };
    EquateBuf other_eqs = { 0 };
    uint32_t one_eq_n = target_equates(bind, one, &one_eqs);
    uint32_t other_eq_n = target_equates(bind, other, &other_eqs);
    ok = same_equates(
        bind, equate_buf_cdata(&one_eqs), one_eq_n, equate_buf_cdata(&other_eqs), other_eq_n
    );
    if (ok) {
        one_eq_n = target_own_equates(bind, one, &one_eqs);
        other_eq_n = target_own_equates(bind, other, &other_eqs);
        ok = same_equates(
            bind, equate_buf_cdata(&one_eqs), one_eq_n, equate_buf_cdata(&other_eqs), other_eq_n
        );
    }
    equate_buf_free(&one_eqs);
    equate_buf_free(&other_eqs);
    return ok;
}

static bool same_declared(Bind *bind, const Chains *chains, uint32_t one, uint32_t other) {
    if (same_decl_identity(bind, one, other) || same_binding(bind->out, one, other)) {
        return true;
    }

    uint32_t owner = target_owner_name(bind, one);
    bool same_owner = owner != MSF_SEMA_NO_NAME && owner == target_owner_name(bind, other);
    bool body_and_ext_dup =
        same_owner && target_in_extension(bind, one) != target_in_extension(bind, other);
    bool dup_extension =
        same_owner && target_in_extension(bind, one) && target_in_extension(bind, other);
    bool two_proto_reqs = protocol_requirement(bind, one) && protocol_requirement(bind, other);
    bool foreign_dup = false;
    if (same_owner && msf_sema_is_place(one) && msf_sema_is_place(other)) {
        const PlaceFrom *from_one = &bind->place_from.v[msf_sema_place_index(one)];
        const PlaceFrom *from_other = &bind->place_from.v[msf_sema_place_index(other)];
        foreign_dup = from_one->module > 0 && from_one->module == from_other->module;
    }
    if (!body_and_ext_dup && !dup_extension && !two_proto_reqs && !foreign_dup) {
        return false;
    }
    return same_requirements(bind, one, other) && same_signature(bind, chains, one, other, true);
}

bool candidate_supersedes(Bind *bind, uint32_t over, uint32_t hidden) {
    if ((bind->rules->rank_by_mask & (1u << MSF_SEMA_BY_SPECIALIZED)) == 0) {
        return false;
    }

    TyargsMark saved_tyargs = tyargs_mark(bind);
    ParamBuf over_params = { 0 };
    ParamBuf hidden_params = { 0 };
    bool ok = target_signature(bind, over, &over_params) &&
              target_signature(bind, hidden, &hidden_params) &&
              over_params.count == hidden_params.count &&
              rank_compare_owners(
                  bind, target_owner_name(bind, over), target_owner_name(bind, hidden)
              ) < 0;
    const MsfSemaParam *over_items = param_buf_cdata(&over_params);
    const MsfSemaParam *hidden_items = param_buf_cdata(&hidden_params);
    for (uint32_t i = 0; ok && i < over_params.count; i++) {
        if (over_items[i].label != hidden_items[i].label ||
            ((over_items[i].flags ^ hidden_items[i].flags) & SIG_PARAM_FLAGS) != 0 ||
            !rank_alike_written(bind, over_items[i].type, hidden_items[i].type, 0)) {
            ok = false;
        }
    }
    param_buf_free(&over_params);
    param_buf_free(&hidden_params);
    tyargs_rewind(bind, saved_tyargs);
    return ok;
}

static bool candidate_witnesses_req(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    uint32_t impl_idx,
    uint32_t req_idx
) {
    if (!trials[req_idx].witnessed) {
        return false;
    }
    uint32_t impl_cand = solver->candidates[choice->as.choice.candidates + impl_idx];
    uint32_t req_cand = solver->candidates[choice->as.choice.candidates + req_idx];
    if (!msf_sema_is_place(req_cand)) {
        return false;
    }
    uint32_t witness_type = MSF_SEMA_NO_NAME;
    if (!witnessed_on(solver, req_cand, candidate_base(solver, choice, req_idx), &witness_type)) {
        return false;
    }

    const PlaceFrom *from = &solver->bind->place_from.v[msf_sema_place_index(req_cand)];
    MsfSemaWitness witness = requirement_witness(
        solver->bind, witness_type, from->module, from->index
    );
    MsfDeclId impl_id = target_canonical_decl_id(solver->bind, impl_cand);
    return witness.status == MSF_SEMA_WITNESS_FOUND &&
           impl_id.where != MSF_DECL_NONE &&
           msf_decl_same(witness.witness, impl_id);
}

bool several_take(Solver *solver, const Constraint *choice, const CandidateTrial *trials) {
    uint32_t first = NONE;
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        if (!trials[k].fits) {
            continue;
        }
        if (first == NONE) {
            first = k;
        } else {
            uint32_t cand_first = solver->candidates[choice->as.choice.candidates + first];
            uint32_t cand_k = solver->candidates[choice->as.choice.candidates + k];
            bool related_override =
                rank_compare_owners(
                    solver->bind,
                    target_owner_name(solver->bind, cand_first),
                    target_owner_name(solver->bind, cand_k)
                ) != 0 &&
                same_signature(solver->bind, solver->chains, cand_first, cand_k, false);
            bool same_sig_witness =
                ((trials[first].protocol_default &&
                  candidate_witnesses_req(solver, choice, trials, first, k)) ||
                 (trials[k].protocol_default &&
                  candidate_witnesses_req(solver, choice, trials, k, first))) &&
                same_signature(solver->bind, solver->chains, cand_first, cand_k, true);
            if (!same_declared(solver->bind, solver->chains, cand_first, cand_k) &&
                !related_override &&
                !same_sig_witness) {
                return true;
            }
        }
    }
    return false;
}


/* ============================================================================
 * PAIRWISE PARTIAL ORDER AND NON-DOMINATED SELECTION
 * ============================================================================ */

static bool declared_here(Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    return !msf_sema_is_place(target) ||
           bind->place_from.v[msf_sema_place_index(target)].module == 0;
}

static int compare_shadowing(
    Solver *solver,
    const CandidateTrial *one,
    const CandidateTrial *other
) {
    uint8_t policy = solver->bind->rules->rank_shadowed;
    if (!(policy & MSF_SEMA_SHADOW_MODULE)) {
        return 0;
    }
    bool here = declared_here(solver->bind, one->target);
    if (one->target == other->target ||
        here == declared_here(solver->bind, other->target) ||
        !same_signature(solver->bind, solver->chains, one->target, other->target, true)) {
        return 0;
    }

    const CandidateTrial *local = here ? one : other;
    const CandidateTrial *imported = here ? other : one;
    if ((policy & MSF_SEMA_SHADOW_UNLESS_UNWITNESSED) &&
        local->protocol_default &&
        !imported->protocol_default &&
        !imported->witnessed) {
        return 0;
    }
    return here ? -1 : 1;
}

static int compare_trials(
    Solver *solver,
    const CandidateTrial *one,
    const CandidateTrial *other,
    bool force,
    bool result_feeds_pending
) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;
    for (uint8_t i = 0; i < rules->nrank_by; i++) {
        uint8_t measure = rules->rank_by[i];
        uint8_t gates = rules->rank_when[measure];
        if ((gates & MSF_SEMA_RANK_WHEN_EXCEPT_NONE) && one->nones_not_own != other->nones_not_own) {
            return one->nones_not_own < other->nones_not_own ? -1 : 1;
        }
        if (!force) {
            if (gates & MSF_SEMA_RANK_WHEN_FORCED) {
                continue;
            }
            if ((gates & MSF_SEMA_RANK_WHEN_SETTLED) &&
                (one->measures[MSF_SEMA_BY_UNKNOWN] || other->measures[MSF_SEMA_BY_UNKNOWN]) &&
                !(measure == MSF_SEMA_BY_SPECIALIZED &&
                  rank_compare_owners(bind, one->owner_name, other->owner_name) != 0 &&
                  same_signature(bind, solver->chains, one->target, other->target, false))) {
                continue;
            }
            if ((gates & MSF_SEMA_RANK_WHEN_INDEPENDENT) &&
                result_feeds_pending &&
                !same_declared(bind, solver->chains, one->target, other->target) &&
                !(rank_compare_owners(bind, one->owner_name, other->owner_name) != 0 &&
                  same_signature(bind, solver->chains, one->target, other->target, false))) {
                continue;
            }
        }
        if (measure == MSF_SEMA_BY_OMITTED &&
            (force ||
             (!one->measures[MSF_SEMA_BY_UNKNOWN] && !other->measures[MSF_SEMA_BY_UNKNOWN])) &&
            rank_compare_specialized(bind, solver->chains, one, other) != 0) {
            continue;
        }

        int compared =
            measure == MSF_SEMA_BY_SPECIALIZED
                ? rank_compare_specialized(bind, solver->chains, one, other)
            : measure == MSF_SEMA_BY_SHADOWED
                ? compare_shadowing(solver, one, other)
            : measure == MSF_SEMA_BY_UNBOUND
                ? rank_compare_unbound_parameters(one, other)
            : measure == MSF_SEMA_BY_NARROWED
                ? rank_compare_narrowed_parameters(bind, one, other)
            : measure == MSF_SEMA_BY_OPTIONAL_RESULT
                ? rank_compare_optional_result(solver, one, other)
            : one->measures[measure] == other->measures[measure] ? 0
            : one->measures[measure] < other->measures[measure]  ? -1
                                                                 : 1;
        if (compared) {
            return compared;
        }
    }
    return 0;
}

static int compare_scalar_prefix(
    const MsfSemaTables *rules,
    const CandidateTrial *one,
    const CandidateTrial *other,
    bool force,
    bool shadow_active,
    bool unbound_active
) {
    for (uint8_t i = 0; i < rules->nrank_by; i++) {
        uint8_t measure = rules->rank_by[i];
        if (measure == MSF_SEMA_BY_SPECIALIZED ||
            measure == MSF_SEMA_BY_NARROWED ||
            measure == MSF_SEMA_BY_OPTIONAL_RESULT) {
            break;
        }
        if (measure == MSF_SEMA_BY_SHADOWED) {
            if (shadow_active) {
                break;
            }
            continue;
        }
        if (measure == MSF_SEMA_BY_UNBOUND) {
            if (unbound_active) {
                break;
            }
            continue;
        }
        uint8_t gates = rules->rank_when[measure];
        if ((gates & MSF_SEMA_RANK_WHEN_EXCEPT_NONE) && one->nones_not_own != other->nones_not_own) {
            return one->nones_not_own < other->nones_not_own ? -1 : 1;
        }
        if (!force) {
            if (gates & MSF_SEMA_RANK_WHEN_FORCED) {
                continue;
            }
            if ((gates & MSF_SEMA_RANK_WHEN_SETTLED) &&
                (one->measures[MSF_SEMA_BY_UNKNOWN] || other->measures[MSF_SEMA_BY_UNKNOWN])) {
                continue;
            }
            if (gates & MSF_SEMA_RANK_WHEN_INDEPENDENT) {
                break;
            }
        }
        if (one->measures[measure] != other->measures[measure]) {
            return one->measures[measure] < other->measures[measure] ? -1 : 1;
        }
    }
    return 0;
}

static int compare_candidate_pair(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    uint32_t left_idx,
    uint32_t right_idx,
    bool force,
    bool result_feeds_pending,
    bool check_implicit_witness
) {
    if (left_idx == right_idx) {
        return 0;
    }

    if (check_implicit_witness &&
        trials[left_idx].owner_name != trials[right_idx].owner_name &&
        rank_compare_owners(
            solver->bind, trials[left_idx].owner_name, trials[right_idx].owner_name
        ) == 0) {
        bool right_witnesses_left =
            trials[right_idx].protocol_default &&
            candidate_witnesses_req(solver, choice, trials, right_idx, left_idx);
        bool left_witnesses_right =
            trials[left_idx].protocol_default &&
            candidate_witnesses_req(solver, choice, trials, left_idx, right_idx);
        if (right_witnesses_left != left_witnesses_right) {
            int scalar = compare_scalar_prefix(
                solver->bind->rules,
                &trials[left_idx],
                &trials[right_idx],
                force,
                (solver->bind->rules->rank_shadowed & MSF_SEMA_SHADOW_MODULE) != 0,
                rank_compare_unbound_parameters(&trials[left_idx], &trials[right_idx]) != 0
            );
            if (scalar != 0) {
                return scalar;
            }
            return right_witnesses_left ? -1 : 1;
        }
    }

    int compared = compare_trials(
        solver, &trials[left_idx], &trials[right_idx], force, result_feeds_pending
    );
    if (compared != 0 || !check_implicit_witness) {
        return compared;
    }

    uint32_t base_left = candidate_base(solver, choice, left_idx);
    if (base_left != NONE && solver->types[follow_bindings(solver, base_left)].kind == TYPE_METATYPE) {
        base_left = follow_bindings(
            solver, type_arg(solver, follow_bindings(solver, base_left), 0)
        );
    }
    uint32_t base_right = candidate_base(solver, choice, right_idx);
    if (base_right != NONE &&
        solver->types[follow_bindings(solver, base_right)].kind == TYPE_METATYPE) {
        base_right = follow_bindings(
            solver, type_arg(solver, follow_bindings(solver, base_right), 0)
        );
    }

    uint32_t cand_left = solver->candidates[choice->as.choice.candidates + left_idx];
    uint32_t cand_right = solver->candidates[choice->as.choice.candidates + right_idx];
    bool left_beats_right =
        trials[right_idx].witnessed && implicit_init_target(solver, cand_left, base_left);
    bool right_beats_left =
        trials[left_idx].witnessed && implicit_init_target(solver, cand_right, base_right);
    if (!left_beats_right && !right_beats_left) {
        if (trials[right_idx].protocol_default &&
            candidate_witnesses_req(solver, choice, trials, right_idx, left_idx)) {
            left_beats_right = true;
        } else if (trials[left_idx].protocol_default &&
                   candidate_witnesses_req(solver, choice, trials, left_idx, right_idx)) {
            right_beats_left = true;
        }
    }
    if (left_beats_right && !right_beats_left) {
        return -1;
    }
    if (right_beats_left && !left_beats_right) {
        return 1;
    }
    return 0;
}

static uint32_t count_distinct_declared(
    Solver *solver,
    const Constraint *choice,
    const uint32_t *items,
    uint32_t count
) {
    Bind *bind = solver->bind;
    uint32_t ndistinct = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t target_i = solver->candidates[choice->as.choice.candidates + items[i]];
        bool dup = false;
        for (uint32_t prev = 0; prev < i; prev++) {
            uint32_t target_prev = solver->candidates[choice->as.choice.candidates + items[prev]];
            if (same_declared(bind, solver->chains, target_prev, target_i)) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            ndistinct++;
        }
    }
    return ndistinct;
}

void select_non_dominated(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    const uint32_t *eligible,
    uint32_t neligible,
    bool force,
    bool result_feeds_pending,
    bool check_implicit_witness,
    uint32_t *best_out,
    uint32_t *ntied_out
) {
    *best_out = NONE;
    *ntied_out = 0;
    if (neligible == 0) {
        return;
    }
    if (neligible == 1) {
        *best_out = eligible[0];
        *ntied_out = 1;
        return;
    }

    U32Buf pref_buf = { 0 };
    U32Buf min_buf = { 0 };
    if (!u32_buf_reserve(&pref_buf, neligible, &solver->out_of_memory) ||
        !u32_buf_reserve(&min_buf, neligible, &solver->out_of_memory)) {
        u32_buf_free(&pref_buf);
        u32_buf_free(&min_buf);
        return;
    }
    uint32_t *pref = u32_buf_data(&pref_buf);
    uint32_t *minimal = u32_buf_data(&min_buf);

    bool shadow_active = false;
    bool unbound_active = trials[eligible[0]].unbound_own_params != 0;
    bool first_here = declared_here(solver->bind, trials[eligible[0]].target);
    bool any_unknown = trials[eligible[0]].measures[MSF_SEMA_BY_UNKNOWN] != 0;
    for (uint32_t i = 1; i < neligible; i++) {
        if (declared_here(solver->bind, trials[eligible[i]].target) != first_here) {
            shadow_active = true;
        }
        if (trials[eligible[i]].unbound_own_params) {
            unbound_active = true;
        }
        if (trials[eligible[i]].measures[MSF_SEMA_BY_UNKNOWN]) {
            any_unknown = true;
        }
    }

    const uint32_t *pool = eligible;
    uint32_t npool = neligible;
    if (force || !any_unknown) {
        const MsfSemaTables *rules = solver->bind->rules;
        uint32_t best_pref = eligible[0];
        uint32_t npref = 1;
        pref[0] = eligible[0];
        for (uint32_t i = 1; i < neligible; i++) {
            int cmp = compare_scalar_prefix(
                rules, &trials[eligible[i]], &trials[best_pref], force, shadow_active,
                unbound_active
            );
            if (cmp < 0) {
                best_pref = eligible[i];
                pref[0] = eligible[i];
                npref = 1;
            } else if (cmp == 0) {
                pref[npref++] = eligible[i];
            }
        }
        pool = pref;
        npool = npref;
    }

    if (npool == 1) {
        *best_out = pool[0];
        *ntied_out = 1;
        u32_buf_free(&pref_buf);
        u32_buf_free(&min_buf);
        return;
    }

    uint32_t nminimal = 0;
    for (uint32_t i = 0; i < npool; i++) {
        bool dominated = false;
        for (uint32_t j = 0; j < npool; j++) {
            if (i == j) {
                continue;
            }
            if (compare_candidate_pair(
                    solver, choice, trials, pool[j], pool[i], force, result_feeds_pending,
                    check_implicit_witness
                ) < 0) {
                dominated = true;
                break;
            }
        }
        if (!dominated) {
            minimal[nminimal++] = pool[i];
        }
    }

    if (nminimal == 0) {
        uint32_t ndistinct = count_distinct_declared(solver, choice, pool, npool);
        *best_out = pool[0];
        *ntied_out = ndistinct > 1 ? ndistinct : 2;
    } else {
        *best_out = minimal[0];
        *ntied_out = count_distinct_declared(solver, choice, minimal, nminimal);
    }

    u32_buf_free(&pref_buf);
    u32_buf_free(&min_buf);
}

Ranking rank_trials(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    bool any_result_fits,
    bool force,
    bool result_feeds_pending
) {
    Ranking ranking = { .best = NONE, .labels_fit = NONE, .fixable = NONE };
    uint32_t ncandidates = choice->as.choice.ncandidates;
    if (!ncandidates) {
        return ranking;
    }

    U32Buf fit_buf = { 0 };
    U32Buf fix_buf = { 0 };
    if (!u32_buf_reserve(&fit_buf, ncandidates, &solver->out_of_memory) ||
        !u32_buf_reserve(&fix_buf, ncandidates, &solver->out_of_memory)) {
        u32_buf_free(&fit_buf);
        u32_buf_free(&fix_buf);
        return ranking;
    }

    uint32_t *fit_ids = u32_buf_data(&fit_buf);
    uint32_t *fix_ids = u32_buf_data(&fix_buf);
    uint32_t nfit = 0;
    uint32_t nfix = 0;
    for (uint32_t k = 0; k < ncandidates; k++) {
        const CandidateTrial *trial = &trials[k];
        if (trial->labels_fit) {
            ranking.labels_fit = k;
            ranking.nlabels_fit++;
        }
        if (trial->fixable_by_unwrap) {
            fix_ids[nfix++] = k;
        }
        if (trial->fits && (!any_result_fits || trial->result_fits)) {
            fit_ids[nfit++] = k;
        }
    }

    TyargsMark saved_tyargs = tyargs_mark(solver->bind);
    select_non_dominated(
        solver, choice, trials, fix_ids, nfix, force, result_feeds_pending, false,
        &ranking.fixable, &ranking.nfixable
    );
    if (!solver->out_of_memory) {
        select_non_dominated(
            solver, choice, trials, fit_ids, nfit, force, result_feeds_pending, true,
            &ranking.best, &ranking.ntied
        );
        if (ranking.best != NONE) {
            ranking.best_trial = trials[ranking.best];
        }
    }
    tyargs_rewind(solver->bind, saved_tyargs);

    u32_buf_free(&fit_buf);
    u32_buf_free(&fix_buf);
    return ranking;
}
