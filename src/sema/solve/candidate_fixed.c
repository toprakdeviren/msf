/*
 * candidate_fixed.c
 *
 * Trial-local fixed type-parameter bound penalties (`candidate_fixed_unmet_bounds`), uninferred
 * generic parameter counting (`candidate_count_uninferred_parameters`), `where` same-type equality
 * probing on fixed arguments (`candidate_check_fixed_equates`), and rootless keypath argument
 * parameter extraction (`candidate_fixed_by_keypath_argument`).
 *
 * Core question: once call arguments (or rootless keypaths) fix a candidate's generic parameters,
 * which bounds, same-type equalities, or uninferred parameters remain unsatisfied?
 */
#include "candidate_internal.h"


/*
 * Counts how many constraints on the candidate's own type parameter `var` (its single inline
 * bound plus every `where` condition on that parameter in `conditions[nconditions]`) the fixed
 * argument type `fixed_type` surely fails to meet. Avoids double-counting a bound that appears
 * both on the variable and in `conditions`.
 */
uint32_t candidate_fixed_unmet_bounds(
    Solver *solver,
    const CalleeParams *callee,
    const MsfSemaCondition *conditions,
    uint32_t nconditions,
    uint32_t var,
    uint32_t fixed_type
) {
    uint32_t var_id = follow_bindings(solver, var);
    uint32_t var_bound = solver->types[var_id].kind == TYPE_VARIABLE ? solver->vars[solver->types[var_id].as.var.info].bound
                                                                     : MSF_SEMA_NO_NAME;
    uint32_t unmet = 0;
    bool var_bound_checked = false;
    if (nconditions && callee->count) {
        const CalleeParam *items = callee->heap_items ? callee->heap_items : callee->inline_items;
        uint32_t param_name = MSF_SEMA_NO_NAME;
        for (uint32_t c = 0; c < callee->count; c++) {
            if (items[c].own && follow_bindings(solver, items[c].type) == var_id) {
                param_name = items[c].name;
                break;
            }
        }
        for (uint32_t k = 0; param_name != MSF_SEMA_NO_NAME && k < nconditions; k++) {
            if (conditions[k].name != param_name) {
                continue;
            }
            if (conditions[k].bound == var_bound) {
                var_bound_checked = true;
            }
            unmet += candidate_type_meets_name(solver, fixed_type, conditions[k].bound, 0, true, NULL) ==
                     MEETS_SURELY_NOT;
        }
    }
    if (!var_bound_checked && var_bound != MSF_SEMA_NO_NAME) {
        unmet += candidate_meets_bound(solver, fixed_type, var_id) == MEETS_SURELY_NOT;
    }
    return unmet;
}


static bool solver_type_mentions_var(Solver *solver, uint32_t type_id, uint32_t var_id, int depth) {
    if (depth > TYPE_DEPTH_LIMIT || type_id == NONE) {
        return false;
    }
    type_id = follow_bindings(solver, type_id);
    if (type_id == var_id) {
        return true;
    }
    uint32_t nargs = solver->types[type_id].nargs;
    for (uint32_t i = 0; i < nargs; i++) {
        if (solver_type_mentions_var(solver, type_arg(solver, type_id, i), var_id, depth + 1)) {
            return true;
        }
    }
    return false;
}


static bool declared_ty_mentions_name(const Bind *bind, MsfSemaTy ty, uint32_t name, int depth) {
    if (depth > TYPE_DEPTH_LIMIT || ty.kind == MSF_SEMA_TY_NONE) {
        return false;
    }
    if ((ty.kind == MSF_SEMA_TY_GENERIC_PARAM || ty.kind == MSF_SEMA_TY_NOMINAL) && !ty.nargs &&
        ty.name == name) {
        return true;
    }
    for (uint32_t i = 0; i < ty.nargs; i++) {
        if (declared_ty_mentions_name(bind, bind->out->tyargs[ty.args + i], name, depth + 1)) {
            return true;
        }
    }
    return false;
}


void candidate_count_uninferred_parameters(
    Solver *solver,
    uint32_t fn,
    uint32_t expected_result,
    uint32_t first_own,
    const CalleeParams *callee,
    U32Buf *fixed_var,
    U32Buf *fixed_type,
    CandidateTrial *trial
) {
    if (!trial->fits || solver->types[fn].kind != TYPE_FUNCTION || !solver->types[fn].nargs ||
        !callee->count) {
        return;
    }
    uint32_t ret_type = type_arg(solver, fn, solver->types[fn].nargs - 1);
    bool expected_known = solver->types[expected_result].kind != TYPE_VARIABLE;
    if (expected_known) {
        candidate_fixed_by_argument(
            solver, expected_result, ret_type, first_own, fixed_var, fixed_type, 0
        );
    }
    MsfSemaTy decl_ret = ty_of_target(solver->bind, solver->chains, trial->target, 1);
    const CalleeParam *items = callee->heap_items ? callee->heap_items : callee->inline_items;
    const uint32_t *vars = u32_buf_cdata(fixed_var);
    for (uint32_t c = 0; c < callee->count; c++) {
        if (!items[c].own) {
            continue;
        }
        uint32_t var_id = follow_bindings(solver, items[c].type);
        if (solver->types[var_id].kind != TYPE_VARIABLE) {
            continue;
        }
        bool fixed = false;
        for (uint32_t j = 0; j < fixed_var->count && !fixed; j++) {
            fixed = follow_bindings(solver, vars[j]) == var_id;
        }
        bool in_ret = solver_type_mentions_var(solver, ret_type, var_id, 0) ||
                      declared_ty_mentions_name(solver->bind, decl_ret, items[c].name, 0);
        if (!fixed && (expected_known || !in_ret)) {
            trial->measures[MSF_SEMA_BY_UNINFERRED]++;
        }
    }
}


static void check_fixed_var_against_known(
    Solver *solver, uint32_t var, uint32_t known, CandidateTrial *trial
) {
    if (opt_has(solver->vars[solver->types[var].as.var.info].lit_of)) {
        uint32_t lit_node = opt_or(solver->vars[solver->types[var].as.var.info].literal_node, NONE);
        if (literal_fits(solver, var, known, lit_node, 0) == LITERAL_NO) {
            trial->measures[MSF_SEMA_BY_UNMET]++;
            return;
        }
        if (candidate_literal_not_own(solver, var, known)) {
            trial->measures[MSF_SEMA_BY_LITERAL]++;
        }
        return;
    }

    for (uint32_t solving_at = 0, idx; next_solving(solver, &solving_at, &idx);) {
        const Constraint *other = &solver->constraints[idx];
        if (other->done || other->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, other->as.convert.want) != var) {
            continue;
        }
        uint32_t val = follow_bindings(solver, other->as.convert.have);
        if (val == var) {
            continue;
        }
        if (opt_has(type_lit_of(solver, &solver->types[val]))) {
            uint32_t lit_node = other->node != NONE
                                    ? other->node
                                    : (solver->types[val].kind == TYPE_VARIABLE
                                           ? opt_or(solver->vars[solver->types[val].as.var.info].literal_node, NONE)
                                           : NONE);
            if (literal_fits(solver, val, known, lit_node, 0) == LITERAL_NO) {
                trial->measures[MSF_SEMA_BY_UNMET]++;
                return;
            }
        } else if (solver->types[val].kind != TYPE_VARIABLE &&
                   solver->types[val].kind != TYPE_ERROR &&
                   converts_to(solver, val, known, -1, 0) == 0) {
            trial->measures[MSF_SEMA_BY_UNMET]++;
            return;
        }
    }

    uint32_t def = candidate_unplaced_literal_default(solver, var);
    if (def != NONE) {
        uint32_t target = known;
        while (solver->types[target].kind == TYPE_OPTIONAL) {
            target = follow_bindings(solver, type_arg(solver, target, 0));
        }
        if (solver->types[target].kind == TYPE_NOMINAL &&
            solver->types[target].name != solver->types[def].name) {
            trial->measures[MSF_SEMA_BY_LITERAL]++;
        }
    }
}


static void check_equated_pair(
    Solver *solver,
    uint32_t first_own,
    uint32_t lhs,
    uint32_t rhs,
    int depth,
    CandidateTrial *trial
) {
    lhs = follow_bindings(solver, lhs);
    rhs = follow_bindings(solver, rhs);
    if (lhs == rhs || depth > TYPE_DEPTH_LIMIT) {
        return;
    }
    const SolverType *lt = &solver->types[lhs], *rt = &solver->types[rhs];
    if (lt->kind == TYPE_ERROR || rt->kind == TYPE_ERROR) {
        return;
    }
    bool lv = lt->kind == TYPE_VARIABLE;
    bool rv = rt->kind == TYPE_VARIABLE;
    if (lv || rv) {
        if (lv != rv) {
            uint32_t var = lv ? lhs : rhs;
            uint32_t known = lv ? rhs : lhs;
            if (var < first_own && fully_known(solver, known, 0)) {
                check_fixed_var_against_known(solver, var, known, trial);
            }
        }
        return;
    }
    MatchResult eq = alike_checked(solver, lhs, rhs, 0);
    if (eq == MATCH_LIMIT) {
        trial->hit_limit = true;
        return;
    }
    if (eq == MATCH_FAIL) {
        if (fully_known(solver, lhs, 0) && fully_known(solver, rhs, 0)) {
            trial->measures[MSF_SEMA_BY_UNMET]++;
        }
        return;
    }
    if (lt->kind == rt->kind && lt->nargs == rt->nargs &&
        (lt->kind == TYPE_OPTIONAL || lt->kind == TYPE_TUPLE ||
         (lt->kind == TYPE_NOMINAL && lt->name == rt->name))) {
        uint32_t nargs = lt->nargs;
        for (uint32_t i = 0; i < nargs; i++) {
            check_equated_pair(
                solver, first_own, type_arg(solver, lhs, i), type_arg(solver, rhs, i), depth + 1,
                trial
            );
        }
    }
}


/*
 * Evaluates the candidate's own `where` same-type equalities (`Self.Element == C.Element`) once
 * call arguments have fixed the candidate's type parameters (`C = String`). Resolves trial-local
 * associated types on those fixed parameters inside a nested trial and penalizes equalities that
 * clash with known types or pending literal elements (`["en", "de"].contains(str)`).
 */
void candidate_check_fixed_equates(
    Solver *solver,
    uint32_t first_constraint,
    uint32_t first_own,
    const U32Buf *fixed_var,
    const U32Buf *fixed_type,
    CandidateTrial *trial
) {
    if (!trial->fits || !fixed_var->count || first_constraint >= solver->nconstraints) {
        return;
    }
    bool has_work = false;
    for (uint32_t c = first_constraint; c < solver->nconstraints && !has_work; c++) {
        const Constraint *con = &solver->constraints[c];
        if (con->done) {
            continue;
        }
        has_work = con->kind == CONSTRAINT_ASSOCIATED_TYPE ||
                   (con->kind == CONSTRAINT_EQUAL &&
                    follow_bindings(solver, con->as.equal.lhs) !=
                        follow_bindings(solver, con->as.equal.rhs));
    }
    if (!has_work) {
        return;
    }

    SolverTrial sub;
    if (!solver_trial_begin(solver, &sub)) {
        return;
    }
    const uint32_t *vars = u32_buf_cdata(fixed_var);
    const uint32_t *types = u32_buf_cdata(fixed_type);
    for (uint32_t i = 0; i < fixed_var->count; i++) {
        uint32_t v = follow_bindings(solver, vars[i]);
        uint32_t t = follow_bindings(solver, types[i]);
        if (solver->types[v].kind == TYPE_VARIABLE && v != t &&
            !candidate_mentions_variable(solver, t, v, 0)) {
            SOLVER_SET_TYPE_U32(solver, v, as.var.binding, t);
        }
    }

    uint32_t initial_end = solver->nconstraints;
    for (int pass = 0; pass < CHAIN_LIMIT; pass++) {
        bool progress = false;
        for (uint32_t c = first_constraint; c < solver->nconstraints; c++) {
            Constraint con = solver->constraints[c];
            if (con.done) {
                continue;
            }
            if (con.kind == CONSTRAINT_ASSOCIATED_TYPE) {
                uint32_t owner = follow_bindings(solver, con.as.assoc_type.owner);
                uint32_t res = follow_bindings(solver, con.as.assoc_type.result);
                if (solver->types[owner].kind != TYPE_VARIABLE && res >= first_own &&
                    solver->types[res].kind == TYPE_VARIABLE) {
                    StepResult sr = step_constraint(solver, c, false);
                    if (sr.schedule == STEP_DONE) {
                        solver_finish_constraint(solver, c, sr.outcome);
                        progress = true;
                    }
                } else if (solver->types[owner].kind != TYPE_VARIABLE &&
                           solver->types[res].kind != TYPE_VARIABLE &&
                           solver->types[res].kind != TYPE_ERROR) {
                    /* `candidate_bind_equated` already bound the associated-type result variable
                       to the equated RHS (e.g. `T.Element == Bool`). Probe the actual associated
                       type on the now-known owner and compare it with `res`. */
                    uint32_t probe = new_variable(solver);
                    uint32_t probe_c = add_constraint(
                        solver,
                        (Constraint){ .kind = CONSTRAINT_ASSOCIATED_TYPE,
                                      .node = con.node,
                                      .as.assoc_type = { .owner = owner,
                                                         .result = probe,
                                                         .name = con.as.assoc_type.name } }
                    );
                    if (probe_c != NONE) {
                        StepResult sr = step_constraint(solver, probe_c, false);
                        if (sr.schedule == STEP_DONE) {
                            solver_finish_constraint(solver, probe_c, sr.outcome);
                            uint32_t actual = follow_bindings(solver, probe);
                            if (solver->types[actual].kind != TYPE_VARIABLE &&
                                solver->types[actual].kind != TYPE_ERROR) {
                                check_equated_pair(solver, first_own, actual, res, 0, trial);
                            }
                            solver_finish_constraint(solver, c, sr.outcome);
                            progress = true;
                        }
                    }
                }
            } else if (con.kind == CONSTRAINT_EQUAL) {
                uint32_t lhs = follow_bindings(solver, con.as.equal.lhs);
                uint32_t rhs = follow_bindings(solver, con.as.equal.rhs);
                if (lhs == rhs) {
                    continue;
                }
                bool lv = solver->types[lhs].kind == TYPE_VARIABLE;
                bool rv = solver->types[rhs].kind == TYPE_VARIABLE;
                if (lv != rv) {
                    uint32_t var = lv ? lhs : rhs;
                    uint32_t other = lv ? rhs : lhs;
                    if (var >= first_own && !candidate_mentions_variable(solver, other, var, 0)) {
                        SOLVER_SET_TYPE_U32(solver, var, as.var.binding, other);
                        progress = true;
                    }
                } else if (lv && rv && (lhs >= first_own || rhs >= first_own)) {
                    uint32_t var = lhs >= first_own ? lhs : rhs;
                    uint32_t other = lhs >= first_own ? rhs : lhs;
                    SOLVER_SET_TYPE_U32(solver, var, as.var.binding, other);
                    progress = true;
                }
            }
        }
        if (!progress) {
            break;
        }
    }

    for (uint32_t c = first_constraint; c < initial_end; c++) {
        Constraint con = solver->constraints[c];
        if (!con.done && con.kind == CONSTRAINT_EQUAL) {
            check_equated_pair(solver, first_own, con.as.equal.lhs, con.as.equal.rhs, 0, trial);
        }
    }
    solver_trial_discard(solver, &sub);
}


/*
 * When `have` is a rootless keypath whose value type depends on `param`'s known root
 * (`KeyPath<Root, V>`), resolve its member chain read-only against `param`'s root (without
 * stepping constraints or emitting decisions) and extract callee type parameters fixed by V.
 */
void candidate_fixed_by_keypath_argument(
    Solver *solver,
    uint32_t have,
    uint32_t param,
    uint32_t first_own,
    U32Buf *fixed_var,
    U32Buf *fixed_type
) {
    have = follow_bindings(solver, have);
    param = follow_bindings(solver, param);
    if (solver->types[have].kind != TYPE_VARIABLE || solver->types[param].kind != TYPE_NOMINAL ||
        solver->types[param].nargs != 2) {
        return;
    }
    uint32_t kp_idx = NONE;
    for (uint32_t sa = 0, ci; next_solving(solver, &sa, &ci);) {
        const Constraint *con = &solver->constraints[ci];
        if (!con->done && con->kind == CONSTRAINT_KEYPATH &&
            follow_bindings(solver, con->as.keypath.result) == have) {
            kp_idx = ci;
            break;
        }
    }
    if (kp_idx == NONE) {
        return;
    }
    uint32_t root_var = follow_bindings(solver, solver->constraints[kp_idx].as.keypath.root);
    uint32_t val_var = follow_bindings(solver, solver->constraints[kp_idx].as.keypath.value);
    uint32_t param_root = follow_bindings(solver, type_arg(solver, param, 0));
    uint32_t param_val = follow_bindings(solver, type_arg(solver, param, 1));
    uint32_t cur_type = solver->types[root_var].kind == TYPE_VARIABLE ? param_root : root_var;
    if (solver->types[cur_type].kind == TYPE_VARIABLE ||
        solver->types[cur_type].kind == TYPE_ERROR) {
        return;
    }

    /* Walk the single-member chain from `root_var` to `val_var` using `members_on` + `target_type`,
       preserving the active callee parameters side channel. */
    CalleeParams saved_callee = solver_save_callee(solver);
    uint32_t cur_var = root_var;
    for (int step = 0; step < CHAIN_LIMIT && cur_var != val_var; step++) {
        uint32_t next_var = NONE, member_name = MSF_SEMA_NO_NAME, member_node = NONE;
        for (uint32_t sa = 0, ci; next_solving(solver, &sa, &ci);) {
            const Constraint *con = &solver->constraints[ci];
            if (!con->done && con->kind == CONSTRAINT_MEMBER && !con->as.member.call &&
                con->as.member.name != MSF_SEMA_NO_NAME &&
                follow_bindings(solver, con->as.member.base) == cur_var) {
                next_var = follow_bindings(solver, con->as.member.result);
                member_name = con->as.member.name;
                member_node = con->node;
                break;
            }
        }
        if (next_var == NONE) {
            solver_load_callee(solver, &saved_callee);
            callee_params_free(&saved_callee);
            return;
        }
        U32Buf cands = { 0 };
        bool open = false, on_type = false;
        uint32_t nc = members_on(solver, cur_type, member_name, member_node, &cands, &open, &on_type);
        if (nc != 1) {
            u32_buf_free(&cands);
            solver_load_callee(solver, &saved_callee);
            callee_params_free(&saved_callee);
            return;
        }
        uint32_t target = u32_buf_cdata(&cands)[0];
        u32_buf_free(&cands);
        if (target == MSF_SEMA_OUTSIDE) {
            solver_load_callee(solver, &saved_callee);
            callee_params_free(&saved_callee);
            return;
        }
        cur_type =
            follow_bindings(solver, target_type(solver, target, cur_type, false, member_node, NULL));
        if (solver->types[cur_type].kind == TYPE_VARIABLE ||
            solver->types[cur_type].kind == TYPE_ERROR) {
            solver_load_callee(solver, &saved_callee);
            callee_params_free(&saved_callee);
            return;
        }
        cur_var = next_var;
    }
    solver_load_callee(solver, &saved_callee);
    callee_params_free(&saved_callee);
    if (cur_var == val_var) {
        candidate_fixed_by_argument(solver, cur_type, param_val, first_own, fixed_var, fixed_type, 0);
    }
}
