/*
 * choose.c
 *
 * Final overload selection and choice orchestration (`choose`, `unmet_requirement`), literal tie
 * resolution (`literal_tie_winner`), awaited-literal deferral (`awaits_literal_argument`), and
 * reference recording (`record`, `record_element`).
 *
 * Core question: given speculative trials (`candidate.c`) and partial-order ranking (`rank.c`),
 * what decision (`CHOICE_ONE`, `CHOICE_WAIT`, `CHOICE_TIE`, `CHOICE_AMBIGUOUS`, `CHOICE_RECOVERY`,
 * `CHOICE_NONE`, `CHOICE_LIMIT`) should be returned and which final trial committed?
 *
 * Owns Solver.trying_at (via `try_candidates`), Solver.guessing, Solver.recorded, and
 * Bind.closure_places.
 */
#include "candidate_internal.h"

/* ── Choosing ──────────────────────────────────────────────────────────── */

/*
 * The literal whose conversion into the choice's argument `nth` is not made yet (`[1].map {
 * f($0) }`: `$0` is the element's; `reduce(0, +)`: `+`'s first operand is the result's); NONE when
 * the argument is known, is itself a literal, or no literal converts into it.
 */
static uint32_t awaited_literal(Solver *solver, const Constraint *choice, uint32_t nth) {
    uint32_t arg = follow_bindings(solver, solver->call_args[choice->as.choice.args + nth].t);
    if (solver->types[arg].kind != TYPE_VARIABLE || opt_has(solver->vars[solver->types[arg].as.var.info].lit_of)) {
        return NONE;
    }
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *pending = &solver->constraints[index];
        if (pending->done || pending->kind != CONSTRAINT_CONVERT) {
            continue;
        }
        uint32_t source = follow_bindings(solver, pending->as.convert.have);
        if (follow_bindings(solver, pending->as.convert.want) == arg &&
            solver->types[source].kind == TYPE_VARIABLE &&
            opt_has(solver->vars[solver->types[source].as.var.info].lit_of)) {
            return source;
        }
    }
    return NONE;
}


/*
 * Is an argument of the choice a value whose type a literal's is to give (awaited_literal)? A
 * choice forced before that literal's conversion would take any candidate that fits a type not
 * known, not the one the literal makes.
 */
static bool awaits_literal_argument(Solver *solver, const Constraint *choice) {
    for (uint32_t nth = 0; nth < choice->as.choice.nargs; nth++) {
        if (awaited_literal(solver, choice, nth) != NONE) {
            return true;
        }
    }
    return false;
}

/* An unwrap can still give an otherwise unknown argument its type. */
static bool argument_awaits_unwrap(Solver *solver, const Constraint *choice) {
    for (uint32_t index = 0; index < choice->as.choice.nargs; index++) {
        uint32_t argument = follow_bindings(solver, solver->call_args[choice->as.choice.args + index].t);
        if (solver->types[argument].kind != TYPE_VARIABLE) {
            continue;
        }
        for (uint32_t solving_at = 0, constraint_index;
             next_solving(solver, &solving_at, &constraint_index);) {
            const Constraint *constraint = &solver->constraints[constraint_index];
            if (!constraint->done && constraint->kind == CONSTRAINT_UNWRAP &&
                !constraint->as.unwrap.mode &&
                follow_bindings(solver, constraint->as.unwrap.result) == argument) {
                return true;
            }
        }
    }
    return false;
}

/* Another argument can fix a generic parameter before its conversion is stepped. */
static uint32_t fixed_literal_place(
    Solver *solver, const Constraint *choice, uint32_t fn, const MsfSemaParam *params,
    const uint32_t *param_of, uint32_t place, uint32_t first_own
) {
    U32Buf variables = { 0 }, types = { 0 };
    for (uint32_t index = 0; index < choice->as.choice.nargs; index++) {
        uint32_t argument = follow_bindings(solver, solver->call_args[choice->as.choice.args + index].t);
        if (!solver->types[argument].guessed && fully_known(solver, argument, 0)) {
            candidate_fixed_by_argument(
                solver, argument, argument_place(solver, fn, params, param_of[index]),
                first_own, &variables, &types, 0
            );
        }
    }
    uint32_t fixed = NONE;
    const uint32_t *variable_items = u32_buf_cdata(&variables);
    const uint32_t *type_items = u32_buf_cdata(&types);
    for (uint32_t index = 0; index < variables.count; index++) {
        if (variable_items[index] != place) {
            continue;
        }
        if (fixed != NONE && !alike(solver, fixed, type_items[index], 0)) {
            fixed = NONE;
            break;
        }
        fixed = type_items[index];
    }
    u32_buf_free(&variables);
    u32_buf_free(&types);
    return fixed;
}


/*
 * Does the chosen candidate (its function type `fn`) take each awaited literal's argument
 * (awaited_literal) where a type is that is no variable and that the literal may be (`+(Double,
 * Double)` of `reduce(0, +)` on Doubles: the 0 a Double)? Then the literal cannot make another
 * candidate the one, and the choice need not wait for it.
 */
static bool awaited_literals_fit(
    Solver *solver,
    const Constraint *choice,
    uint32_t fn,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    uint32_t first_own
) {
    for (uint32_t nth = 0; nth < choice->as.choice.nargs; nth++) {
        uint32_t literal = awaited_literal(solver, choice, nth);
        if (literal == NONE) {
            continue;
        }
        uint32_t place = follow_bindings(solver, argument_place(solver, fn, params, param_of[nth]));
        uint32_t argument = follow_bindings(solver, solver->call_args[choice->as.choice.args + nth].t);
        if (solver->types[place].kind == TYPE_VARIABLE && solver->vars[solver->types[argument].as.var.info].of_statements) {
            place = fixed_literal_place(solver, choice, fn, params, param_of, place, first_own);
            if (place == NONE || solver->out_of_memory ||
                literal_fits(solver, literal, place, NONE, 0) != LITERAL_YES) {
                return false;
            }
            continue;
        }
        if (solver->types[place].kind == TYPE_VARIABLE ||
            literal_fits(
                solver, literal, place, solver->call_args[choice->as.choice.args + nth].node, 0
            ) == LITERAL_NO) {
            return false;
        }
    }
    return true;
}


/* Is a literal's default still to be taken (a CONSTRAINT_LITERAL_DEFAULT not done)? */
static bool literal_default_pending(Solver *solver) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        if (!solver->constraints[i].done && solver->constraints[i].kind == CONSTRAINT_LITERAL_DEFAULT) {
            return true;
        }
    }
    return false;
}


/*
 * Is an argument of the choice a closure whose parameters' types are not known, where the chosen
 * candidate's function (`fn`) gives them a type not known either (`[1, 2].flatMap { x in x }`: the
 * literals' element), while a literal's default may still tell it? The closure's body tells the
 * candidate once it does, not before.
 */
static bool closure_awaits_literal(
    Solver *solver,
    const Constraint *choice,
    uint32_t fn,
    const MsfSemaParam *params,
    const uint32_t *param_of
) {
    for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
        uint32_t given = follow_bindings(solver, solver->call_args[choice->as.choice.args + i].t);
        uint32_t place = follow_bindings(solver, argument_place(solver, fn, params, param_of[i]));
        const SolverType *closure = &solver->types[given], *wanted = &solver->types[place];
        if (closure->kind != TYPE_FUNCTION || wanted->kind != TYPE_FUNCTION ||
            closure->nargs != wanted->nargs) {
            continue;
        }
        for (uint32_t p = 0; p + 1 < closure->nargs; p++) {
            if (solver->types[follow_bindings(solver, type_arg(solver, given, p))].kind ==
                    TYPE_VARIABLE &&
                !fully_known(solver, type_arg(solver, place, p), 0)) {
                return literal_default_pending(solver);
            }
        }
    }
    return false;
}


/*
 * Tries each of the choice's candidates into trials[]. Meanwhile Solver.trying_at is the choice's
 * node, so that type_meets_name sees the requirements around where the candidates are used; it is
 * restored afterwards. Returns whether some candidate that takes the call has a value that
 * converts to the type expected (`rank results`): then those whose value does not are left out of
 * the ranking.
 */
static bool try_candidates(
    Solver *solver, const Constraint *choice, uint32_t expected_result, CandidateTrial *trials
) {
    bool any_result_fits = false;
    OptIndex saved_trying_at = solver->trying_at;
    solver->trying_at = opt_from(choice->node);
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        trials[k] = try_candidate(solver, choice, k, expected_result);
        any_result_fits |= trials[k].fits && trials[k].result_fits;
    }
    solver->trying_at = saved_trying_at;
    return any_result_fits;
}



/*
 * A forced choice whose best trials tie, each making a literal other than its own type
 * (`Double(exactly: 5)`: Float16, Float, Double): the one that fits keeping every literal its own
 * type, its constraints met by its literals' default types (`<Source: BinaryInteger>`, an Int),
 * when there is exactly one best such (swiftc: SK_NonDefaultLiteral scores the whole solution
 * before declarations are compared). NONE otherwise. The default types are made anew for each
 * candidate looked at (literal_defaults_meet).
 */
static uint32_t literal_tie_winner(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    bool any_result_fits,
    bool force,
    bool result_feeds_pending
) {
    uint32_t ncandidates = choice->as.choice.ncandidates;
    U32Buf keep_buf = { 0 };
    if (!u32_buf_reserve(&keep_buf, ncandidates, &solver->out_of_memory)) {
        return NONE;
    }
    uint32_t *keep_ids = u32_buf_data(&keep_buf);
    uint32_t nkeep = 0;
    for (uint32_t k = 0; k < ncandidates; k++) {
        if (!trials[k].fits || (any_result_fits && !trials[k].result_fits) ||
            trials[k].measures[MSF_SEMA_BY_LITERAL] || trials[k].nones_not_own ||
            !literal_defaults_meet(
                solver, choice, solver->candidates[choice->as.choice.candidates + k]
            )) {
            continue;
        }
        keep_ids[nkeep++] = k;
    }
    uint32_t keeping = NONE, nkeeping = 0;
    if (!solver->out_of_memory) {
        select_non_dominated(
            solver, choice, trials, keep_ids, nkeep, force, result_feeds_pending, false,
            &keeping, &nkeeping
        );
    }
    u32_buf_free(&keep_buf);
    return !solver->out_of_memory && nkeeping == 1 ? keeping : NONE;
}


static bool node_in_closures(
    const Bind *bind, uint32_t node_id, const uint32_t *closures, uint32_t nclosures
) {
    if (node_id == NONE || node_id >= bind->tree->nnodes) {
        return false;
    }
    const MsfParserNode *target = node(bind, node_id);
    for (uint32_t i = 0; i < nclosures; i++) {
        const MsfParserNode *cl = node(bind, closures[i]);
        if (target->first >= cl->first && target->end <= cl->end) {
            return true;
        }
    }
    return false;
}

static bool has_new_error_diag(const Bind *bind, size_t saved_ndiags) {
    const MsfSemaResult *out = bind->out;
    for (size_t i = saved_ndiags; i < out->ndiags; i++) {
        uint32_t id = out->diags[i].diag;
        if (id < bind->rules->ndiags && !bind->rules->diags[id].warning) {
            return true;
        }
    }
    return false;
}

static bool constraint_in_probe_phase(uint8_t kind, uint32_t phase) {
    switch (phase) {
    case 0:
        return kind == CONSTRAINT_OPERATOR || kind == CONSTRAINT_OPERATOR_VALUE ||
               kind == CONSTRAINT_MEMBER || kind == CONSTRAINT_IMPLICIT_MEMBER ||
               kind == CONSTRAINT_CHOICE || kind == CONSTRAINT_APPLY ||
               kind == CONSTRAINT_UNWRAP || kind == CONSTRAINT_ELEMENT ||
               kind == CONSTRAINT_ASSOCIATED_TYPE || kind == CONSTRAINT_KEYPATH ||
               kind == CONSTRAINT_KEYPATH_USE;
    case 1:
        return kind == CONSTRAINT_LITERAL_DEFAULT;
    case 2:
        return kind == CONSTRAINT_CLOSURE_RESULT;
    case 3:
        return kind == CONSTRAINT_CONVERT || kind == CONSTRAINT_EQUAL;
    default:
        return false;
    }
}

/*
 * Speculatively binds a tied candidate's parameter types to a call's closure arguments and
 * solves constraints inside those closures' bodies within an isolated SolverTrial. Returns false
 * when the closure body cannot satisfy this candidate's parameter/return types.
 */
static bool probe_closure_candidate(
    Solver *solver,
    const Constraint *choice,
    uint32_t candidate_index,
    const uint32_t *closures,
    uint32_t nclosures
) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    SolverTrial probe;
    if (!solver_trial_begin(solver, &probe)) {
        return true;
    }
    size_t saved_ndiags = out->ndiags;
    size_t saved_nunknowns = out->nunknowns;
    bool saved_probing = solver->probing_closure;
    solver->probing_closure = true;

    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    U32Buf saved_idx_buf = { 0 };
    Constraint *saved_constraints = NULL;
    uint32_t nsaved = 0;
    bool viable = true;

    for (uint32_t solving_at = 0, idx; next_solving(solver, &solving_at, &idx);) {
        if (!solver->constraints[idx].done &&
            node_in_closures(bind, solver->constraints[idx].node, closures, nclosures)) {
            if (!u32_buf_push(&saved_idx_buf, idx, &solver->out_of_memory)) {
                break;
            }
        }
    }
    nsaved = saved_idx_buf.count;
    if (nsaved > 0 && !solver->out_of_memory) {
        saved_constraints = malloc((size_t)nsaved * sizeof *saved_constraints);
        if (!saved_constraints) {
            solver->out_of_memory = true;
            nsaved = 0;
        } else {
            const uint32_t *indices = u32_buf_cdata(&saved_idx_buf);
            for (uint32_t j = 0; j < nsaved; j++) {
                saved_constraints[j] = solver->constraints[indices[j]];
            }
        }
    }

    uint32_t target = solver->candidates[choice->as.choice.candidates + candidate_index];
    uint32_t fn = target_type(
        solver, target, candidate_base(solver, choice, candidate_index), true, choice->node, &params
    );
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    if (solver->types[fn].kind != TYPE_FUNCTION ||
        !match_args(
            solver, param_buf_cdata(&params), params.count, args, choice->as.choice.nargs,
            &param_of, choice->as.choice.is_operator
        )) {
        viable = false;
    }

    if (viable) {
        const MsfSemaParam *param_items = param_buf_cdata(&params);
        const uint32_t *param_of_items = u32_buf_cdata(&param_of);
        for (uint32_t i = 0; i < choice->as.choice.nargs && viable; i++) {
            uint32_t slot = argument_place(solver, fn, param_items, param_of_items[i]);
            uint32_t arg_t = follow_bindings(solver, args[i].t);
            bool is_cl = args[i].node != UINT32_MAX &&
                         args[i].node < bind->tree->nnodes &&
                         is_closure_kind(bind, node(bind, args[i].node)->kind) &&
                         solver->types[arg_t].kind == TYPE_FUNCTION &&
                         solver->types[arg_t].as.fn.is_closure;
            if (is_cl) {
                uint32_t slot_t = follow_bindings(solver, slot);
                while (solver->types[slot_t].kind == TYPE_OPTIONAL) {
                    slot_t = follow_bindings(solver, type_arg(solver, slot_t, 0));
                }
                if (solver->types[slot_t].kind == TYPE_FUNCTION &&
                    solver->types[arg_t].nargs > 0 && solver->types[slot_t].nargs > 0) {
                    uint32_t arg_nparams = solver->types[arg_t].nargs - 1;
                    uint32_t slot_nparams = solver->types[slot_t].nargs - 1;
                    if (arg_nparams == slot_nparams) {
                        for (uint32_t p = 0; p < arg_nparams && viable; p++) {
                            if (!unify(solver, type_arg(solver, arg_t, p),
                                       type_arg(solver, slot_t, p), 0)) {
                                viable = false;
                            }
                        }
                    }
                    uint32_t arg_ret = follow_bindings(solver, type_arg(solver, arg_t, arg_nparams));
                    uint32_t slot_ret = follow_bindings(solver, type_arg(solver, slot_t, slot_nparams));
                    if (viable) {
                        if (solver->types[arg_ret].kind == TYPE_VARIABLE ||
                            solver->types[slot_ret].kind == TYPE_VARIABLE) {
                            if (!unify(solver, arg_ret, slot_ret, 0)) {
                                viable = false;
                            }
                        } else if (!is_void_type(solver, slot_ret) &&
                                   converts_to(solver, arg_ret, slot_ret, -1, 0) == 0) {
                            viable = false;
                        }
                    }
                }
            } else if (slot != NONE && !solver->types[arg_t].guessed) {
                (void)unify(solver, arg_t, slot, 0);
            }
        }
    }

    for (uint32_t round = 0; round < 24 && viable && !solver->out_of_memory; round++) {
        bool progress = false;
        for (uint32_t solving_at = 0, idx; next_solving(solver, &solving_at, &idx);) {
            if (solver->constraints[idx].done ||
                (idx < probe.nconstraints &&
                 !node_in_closures(bind, solver->constraints[idx].node, closures, nclosures))) {
                continue;
            }
            StepResult step = step_constraint(solver, idx, false);
            if (step.schedule == STEP_DONE) {
                solver_finish_constraint(solver, idx, step.outcome);
                progress = true;
                if (step.outcome == OUTCOME_UNSATISFIED || has_new_error_diag(bind, saved_ndiags)) {
                    viable = false;
                    break;
                }
            } else if (step.schedule == STEP_STOPPED) {
                break;
            }
        }
        if (!viable || progress || solver->out_of_memory) {
            continue;
        }
        bool forced_any = false;
        for (uint32_t phase = 0; phase < 4 && !forced_any && viable; phase++) {
            for (uint32_t solving_at = 0, idx; next_solving(solver, &solving_at, &idx);) {
                if (solver->constraints[idx].done ||
                    (idx < probe.nconstraints &&
                     !node_in_closures(bind, solver->constraints[idx].node, closures, nclosures)) ||
                    !constraint_in_probe_phase(solver->constraints[idx].kind, phase)) {
                    continue;
                }
                StepResult step = step_constraint(solver, idx, true);
                if (step.schedule == STEP_DONE) {
                    solver_finish_constraint(solver, idx, step.outcome);
                    forced_any = true;
                    if (step.outcome == OUTCOME_UNSATISFIED ||
                        has_new_error_diag(bind, saved_ndiags)) {
                        viable = false;
                    }
                    break;
                } else if (step.schedule == STEP_STOPPED) {
                    forced_any = false;
                    break;
                }
            }
        }
        if (!forced_any) {
            break;
        }
    }

    param_buf_free(&params);
    u32_buf_free(&param_of);
    solver->probing_closure = saved_probing;
    out->ndiags = saved_ndiags;
    out->nunknowns = saved_nunknowns;
    solver_trial_discard(solver, &probe);
    if (saved_constraints) {
        const uint32_t *indices = u32_buf_cdata(&saved_idx_buf);
        for (uint32_t j = 0; j < nsaved; j++) {
            solver->constraints[indices[j]] = saved_constraints[j];
        }
        free(saved_constraints);
    }
    u32_buf_free(&saved_idx_buf);
    return viable;
}

/*
 * Breaks a forced overload tie when a call passes at least one closure argument whose return
 * type is still an unbound variable: candidates whose closure body fails to typecheck are pruned
 * and the remaining viable candidates are re-ranked.
 */
static void filter_ties_by_closure_body(
    Solver *solver,
    const Constraint *choice,
    CandidateTrial *trials,
    bool any_result_fits,
    bool force,
    bool result_feeds_pending,
    Ranking *ranking
) {
    Bind *bind = solver->bind;
    if (!force || solver->probing_closure || !choice->as.choice.call || ranking->ntied <= 1) {
        return;
    }
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    uint32_t closures[16];
    uint32_t nclosures = 0;
    for (uint32_t i = 0; i < choice->as.choice.nargs && nclosures < 16; i++) {
        uint32_t arg_node = args[i].node;
        if (arg_node == UINT32_MAX || arg_node >= bind->tree->nnodes ||
            !is_closure_kind(bind, node(bind, arg_node)->kind)) {
            continue;
        }
        uint32_t arg_t = follow_bindings(solver, args[i].t);
        if (solver->types[arg_t].kind != TYPE_FUNCTION ||
            !solver->types[arg_t].as.fn.is_closure ||
            solver->types[arg_t].as.fn.result_written ||
            solver->types[arg_t].nargs == 0) {
            continue;
        }
        uint32_t ret = follow_bindings(
            solver, type_arg(solver, arg_t, solver->types[arg_t].nargs - 1)
        );
        if (solver->types[ret].kind == TYPE_VARIABLE) {
            closures[nclosures++] = arg_node;
        }
    }
    if (nclosures == 0) {
        return;
    }

    uint32_t ncandidates = choice->as.choice.ncandidates;
    BoolBuf viable_buf = { 0 };
    if (!bool_buf_reserve(&viable_buf, ncandidates, &solver->out_of_memory)) {
        bool_buf_free(&viable_buf);
        return;
    }
    bool *viable = bool_buf_data(&viable_buf);
    uint32_t nfit = 0, nviable = 0;
    for (uint32_t k = 0; k < ncandidates; k++) {
        viable[k] = false;
        if (!trials[k].fits || (any_result_fits && !trials[k].result_fits)) {
            continue;
        }
        nfit++;
        viable[k] = probe_closure_candidate(solver, choice, k, closures, nclosures);
        if (viable[k]) {
            nviable++;
        }
    }
    if (nviable > 0 && nviable < nfit && !solver->out_of_memory) {
        for (uint32_t k = 0; k < ncandidates; k++) {
            if (trials[k].fits && !viable[k]) {
                trials[k].fits = false;
            }
        }
        *ranking = rank_trials(solver, choice, trials, any_result_fits, force, result_feeds_pending);
    }
    bool_buf_free(&viable_buf);
}


/*
 * Chooses among the choice's candidates (see the file's header). Returns the chosen candidate's
 * index among the choice's candidates, or NONE when none is chosen; *outcome says how it came to
 * that, on every path. A choice not forced waits (CHOICE_WAIT) when none fits or several tie; a
 * forced one may still wait for a literal's conversion or default that would tell the candidate.
 *
 * On a chosen candidate the outputs are its function type made again (*fn; committed into the
 * solver or enclosing trial), its parameters (params, *nparams_out when not NULL), the parameter
 * of each argument (param_of), and its callee type parameters (*callee_out when not NULL). The
 * solver's own `guessing` and `callee_*` side channels are always restored before returning, so
 * nested calls never clobber an outer trial. On any NONE return (including early wait/failure
 * after building the chosen candidate's type), the guarded trial is discarded and solver state is
 * left unchanged. *several (when not NULL) is written on every path past the first wait: whether
 * more than one declaration takes the call (several_take). While the candidates are tried,
 * Solver.trying_at is this choice's node; it is restored afterwards.
 */
DEFINE_INLINE_BUF(TrialBuf, trial_buf, CandidateTrial, TRIALS_INLINE, 32)

uint32_t choose(
    Solver *solver,
    const Constraint *choice,
    bool force,
    uint32_t *fn,
    U32Buf *param_of,
    ParamBuf *params,
    Choice *outcome,
    bool *several,
    CalleeParams *callee_out
) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    TrialBuf trial_buf = { 0 };
    if (!trial_buf_reserve(&trial_buf, choice->as.choice.ncandidates, &solver->out_of_memory)) {
        *outcome = CHOICE_NONE;
        return NONE;
    }
    CandidateTrial *trials = trial_buf_data(&trial_buf);
    U32Buf local_param_of = { 0 };
    ParamBuf local_params = { 0 };
    U32Buf *obuf = param_of ? param_of : &local_param_of;
    ParamBuf *pbuf = params ? params : &local_params;
    uint32_t chosen_result = NONE;
    /* forced, an argument whose type a literal's conversion is to give: that conversion first (it
       tells the type), unless the candidate chosen takes the literal as it is (awaited_literals_fit) */
    bool awaits_literal = force && awaits_literal_argument(solver, choice);
    uint32_t expected_result = expected_of(solver, choice->as.choice.result);
    /* a choice of no arguments whose result is an argument of a choice not made yet (`f(x:
       a.reversed())`): that one first */
    bool result_feeds_pending = !choice->as.choice.nargs &&
                                solver->types[expected_result].kind == TYPE_VARIABLE &&
                                solver->vars[solver->types[expected_result].as.var.info].argument;

    if (!force && choice->as.choice.is_operator && choice->as.choice.nargs == 2 &&
        choice->as.choice.ncandidates > 1) {
        uint32_t a0 = follow_bindings(solver, solver->call_args[choice->as.choice.args].t);
        uint32_t a1 = follow_bindings(solver, solver->call_args[choice->as.choice.args + 1].t);
        if (solver->types[a0].kind == TYPE_OPTIONAL && type_is_none(&solver->types[a1])) {
            uint32_t inner = follow_bindings(solver, type_arg(solver, a0, 0));
            if (solver->types[inner].kind == TYPE_VARIABLE &&
                !opt_has(solver->vars[solver->types[inner].as.var.info].lit_of)) {
                *outcome = CHOICE_WAIT;
                goto done;
            }
        }
    }

    bool any_result_fits = try_candidates(solver, choice, expected_result, trials);
    if (solver->out_of_memory) {
        *outcome = CHOICE_NONE;
        goto done;
    }
    Ranking ranking = rank_trials(solver, choice, trials, any_result_fits, force, result_feeds_pending);
    if (solver->out_of_memory) {
        *outcome = CHOICE_NONE;
        goto done;
    }

    /* If a resource limit prevented proving the best candidate or ruling out any candidate,
       do not commit a definite winner or emit a false mismatch. */
    bool limit_blocks = false;
    for (uint32_t k = 0; !limit_blocks && k < choice->as.choice.ncandidates; k++) {
        if (trials[k].hit_limit) {
            limit_blocks = true;
        }
    }
    if (limit_blocks) {
        *outcome = force ? CHOICE_LIMIT : CHOICE_WAIT;
        goto done;
    }
    if (awaits_literal && (ranking.best == NONE || ranking.ntied > 1 || !choice->as.choice.call)) {
        *outcome = CHOICE_WAIT; /* not one that takes it as it is: the literal's conversion first */
        goto done;
    }
    if (!force && choice->as.choice.ncandidates > 1 && ranking.best != NONE &&
        ranking.best_trial.measures[MSF_SEMA_BY_UNKNOWN] &&
        argument_awaits_unwrap(solver, choice) && several_take(solver, choice, trials)) {
        *outcome = CHOICE_WAIT;
        goto done;
    }

    *outcome = CHOICE_ONE;
    if (several) {
        *several = several_take(solver, choice, trials);
    }

    /* A forced call none takes: one candidate to report its arguments' diagnostics against. */
    if (ranking.best == NONE && force && ranking.nlabels_fit == 1 && choice->as.choice.call &&
        (bind->rules->rank & MSF_SEMA_RANK_LABELS)) {
        /* `rank labels`: none takes their types, one their labels (reported after) */
        ranking.best = ranking.labels_fit;
        ranking.ntied = 1;
        *outcome = CHOICE_RECOVERY;
    }
    if (ranking.best == NONE && force && ranking.nfixable == 1 && choice->as.choice.call &&
        (bind->rules->rank & MSF_SEMA_RANK_LABELS)) {
        ranking.best = ranking.fixable; /* none takes their types, one only lacks an unwrap (reported
                                           after) */
        ranking.ntied = 1;
        *outcome = CHOICE_RECOVERY;
    }
    if (ranking.best == NONE) {
        *outcome = force ? CHOICE_NONE : CHOICE_WAIT;
        goto done;
    }

    /* Several alike: wait while more may be known; forced, settle. */
    if (ranking.ntied > 1 && !force) {
        *outcome = CHOICE_WAIT;
        goto done;
    }
    if (ranking.ntied > 1 && ranking.best_trial.measures[MSF_SEMA_BY_LITERAL]) {
        uint32_t winner =
            literal_tie_winner(solver, choice, trials, any_result_fits, force, result_feeds_pending);
        if (winner != NONE) {
            ranking.best = winner, ranking.best_trial = trials[winner], ranking.ntied = 1;
        }
    }
    if (ranking.ntied > 1) {
        filter_ties_by_closure_body(
            solver, choice, trials, any_result_fits, force, result_feeds_pending, &ranking
        );
    }
    if (ranking.ntied > 1 && ambiguous_call(solver, choice, trials, any_result_fits)) {
        /*
         * When every tied candidate is a local declaration living in a mutually exclusive branch
         * of the same unresolved `#if` conditional (`#if ... #else ...`), treat the choice as an
         * unresolved conditional tie rather than a hard `ambiguous_use` diagnostic.
         */
        bool apart_conditionals = bind->rules->conditional.node >= 0;
        uint32_t first_tied_node = UINT32_MAX;
        for (uint32_t k = 0; apart_conditionals && k < choice->as.choice.ncandidates; k++) {
            if (!trials[k].fits ||
                (any_result_fits && !trials[k].result_fits)) {
                continue;
            }
            uint32_t target = solver->candidates[choice->as.choice.candidates + k];
            if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target)) {
                apart_conditionals = false;
                break;
            }
            uint32_t decl_node = bind->out->decls[target].node;
            if (first_tied_node == UINT32_MAX) {
                first_tied_node = decl_node;
                continue;
            }
            /* Walk up from both decl nodes to see if they diverge inside a shared conditional. */
            uint32_t a_branch = UINT32_MAX, b_branch = UINT32_MAX, shared_cond = UINT32_MAX;
            for (uint32_t ca = decl_node, pa = bind->parent[ca]; pa != UINT32_MAX;
                 ca = pa, pa = bind->parent[pa]) {
                if (node(bind, pa)->kind != bind->rules->conditional.node) {
                    continue;
                }
                for (uint32_t cb = first_tied_node, pb = bind->parent[cb]; pb != UINT32_MAX;
                     cb = pb, pb = bind->parent[pb]) {
                    if (pb == pa) {
                        shared_cond = pa;
                        a_branch = selects(bind, bind->rules->conditional.branches, node(bind, ca)->kind)
                                       ? ca
                                       : pa;
                        b_branch = selects(bind, bind->rules->conditional.branches, node(bind, cb)->kind)
                                       ? cb
                                       : pb;
                        break;
                    }
                }
                if (shared_cond != UINT32_MAX) {
                    break;
                }
            }
            if (shared_cond == UINT32_MAX || a_branch == b_branch) {
                apart_conditionals = false;
            }
        }
        if (!apart_conditionals) {
            *outcome = CHOICE_AMBIGUOUS;
            goto done;
        }
    }
    if (ranking.ntied > 1) {
        *outcome = CHOICE_TIE;
    }

    /* The chosen one's type, made in a guarded trial (discarded on any early wait/failure). */
    SolverTrial final_trial;
    if (!solver_trial_begin(solver, &final_trial)) {
        *outcome = force ? CHOICE_NONE : CHOICE_WAIT;
        goto done;
    }
    solver->guessing = ranking.ntied > 1;
    *fn = target_type(
        solver, solver->candidates[choice->as.choice.candidates + ranking.best],
        candidate_base(solver, choice, ranking.best), choice->as.choice.call, choice->node, pbuf
    );
    solver->guessing = final_trial.guessing;
    const MsfSemaParam *param_items = param_buf_cdata(pbuf);
    if (choice->as.choice.call &&
        !match_args(
            solver, param_items, pbuf->count, solver->call_args + choice->as.choice.args,
            choice->as.choice.nargs, obuf, choice->as.choice.is_operator
        )) {
        solver_trial_discard(solver, &final_trial);
        *outcome = force ? CHOICE_NONE : CHOICE_WAIT;
        goto done;
    }
    const uint32_t *param_of_items = u32_buf_cdata(obuf);
    if (awaits_literal &&
        !awaited_literals_fit(solver, choice, *fn, param_items, param_of_items, final_trial.ntypes)) {
        solver_trial_discard(solver, &final_trial);
        *outcome = CHOICE_WAIT;
        goto done;
    }
    if (ranking.ntied > 1 && choice->as.choice.call &&
        closure_awaits_literal(solver, choice, *fn, param_items, param_of_items)) {
        solver_trial_discard(solver, &final_trial);
        *outcome = CHOICE_WAIT; /* the literal's default first: it tells the closure's body */
        goto done;
    }
    if (callee_out) {
        *callee_out = solver_save_callee(solver);
        if (solver_oom(solver)) {
            callee_params_free(callee_out);
            solver_trial_discard(solver, &final_trial);
            *outcome = CHOICE_WAIT;
            goto done;
        }
    }
    solver_load_callee(solver, &final_trial.callee);
    if (solver_oom(solver)) {
        if (callee_out) {
            callee_params_free(callee_out);
        }
        solver_trial_discard(solver, &final_trial);
        *outcome = CHOICE_WAIT;
        goto done;
    }
    solver_trial_commit(solver, &final_trial);
    chosen_result = ranking.best;

done:
    u32_buf_free(&local_param_of);
    param_buf_free(&local_params);
    trial_buf_free(&trial_buf);
    return chosen_result;
}


/*
 * A call none of whose candidates takes its arguments, though some would but for what the
 * extension they are members of requires (`a == b` of two `K?`, K no Equatable: Optional's `==`
 * where `Wrapped: Equatable`): the type that does not meet the requirement (*type) and the
 * protocol it lacks (*bound), on which the candidates that lack one agree. False when a candidate
 * fits, when none lacks one, or when they differ. For report.c's diagnostic; the candidates are
 * tried again, without Solver.trying_at.
 */
bool unmet_requirement(Solver *solver, const Constraint *choice, uint32_t *type, uint32_t *bound) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    bool found = false;
    OptIndex saved_trying_at = solver->trying_at;
    solver->trying_at = opt_from(choice->node);
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        CandidateTrial trial =
            try_candidate(solver, choice, k, expected_of(solver, choice->as.choice.result));
        if (trial.fits) {
            solver->trying_at = saved_trying_at;
            return false;
        }
        if (!trial.unmet) {
            continue;
        }
        if (found && (trial.unmet_type != *type || trial.unmet_bound != *bound)) {
            solver->trying_at = saved_trying_at;
            return false;
        }
        *type = trial.unmet_type, *bound = trial.unmet_bound;
        found = true;
    }
    solver->trying_at = saved_trying_at;
    return found;
}


/* ── What is chosen, as a reference ────────────────────────────────────── */

/* Is the node a chain's subscript step (`step … subscript`; `[i]` of `a[i]`)? */
static bool subscript_node(const Bind *bind, uint32_t id) {
    const MsfSemaStep *step = step_rule(bind, node(bind, id)->kind);
    return step && step->how == MSF_SEMA_STEP_SUBSCRIPT;
}


/*
 * Records the target chosen for the name at node `at` (a leaf, or a subscript step: its first
 * token) as the name's reference, once per node (Solver.recorded). When the walk's lookup made a
 * reference at that token (several targets), it is narrowed to the chosen one. Otherwise (a name
 * after a dot, an operator: none made) a reference is made, of the one target, with the outside
 * as a second when the candidates may be more (`open`). `guess`: chosen among several alike, or
 * for a diagnostic (CHOICE_TIE, CHOICE_RECOVERY), not known to be it (MsfSemaRef.guess);
 * `recovered`: the one whose labels take the call (MsfSemaRef.recovered).
 *
 * Returns false when memory ran out, and when the lookup's reference does not have the target and
 * the name is not an initializer's (nothing recorded); else true, also when there is nothing to
 * record (no node, no target, recorded already).
 */
bool record(
    Solver *solver, uint32_t at, uint32_t name, uint32_t target, bool open, bool guess, bool recovered
) {
    if (solver->probing_closure) {
        return true;
    }
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    if (at == NONE || target == NONE || solver->recorded[at] ||
        (node(bind, at)->kind != MSF_PARSER_LEAF && !subscript_node(bind, at))) {
        return true;
    }

    uint32_t token = node(bind, at)->first;
    int32_t found = ref_search(out->refs, bind->nbase_refs, NULL, token);
    if (found >= 0) { /* the lookup's: narrowed */
        MsfSemaRef *ref = &out->refs[found];
        for (uint32_t k = 0; k < ref->count; k++) {
            if (out->targets[ref->first + k] == target) {
                out->targets[ref->first] = target;
                solver_set_recorded(solver, at, ref->count > 1 ? RECORDED_OF_SEVERAL : RECORDED);
                ref->count = 1;
                ref->guess |= guess;
                ref->recovered |= recovered;
                return true;
            }
        }
        if (!init_name(bind, name)) { /* a target it does not have: not recorded */
            return false;
        }
        /* `S(x: 1)`: the token names the type (the lookup's reference), and the initializer it
           calls is one of its own (made after the lookup's: ref_for finds the type's first) */
    }

    solver_set_recorded(solver, at, RECORDED);
    if (name == MSF_SEMA_NO_NAME && !name_of(bind, at, &name)) {
        return true;
    }
    MsfSemaRef ref = { .token = token,
                       .name = name,
                       .first = (uint32_t)out->ntargets,
                       .leaf = UINT32_MAX,
                       .guess = guess,
                       .open = open,
                       .recovered = recovered };
    size_t before = out->ntargets;
    APPEND(out, out->targets, out->ntargets, out->targets_cap, target);
    if (out->ntargets == before) {
        return false;
    }
    ref.count++;
    if (open) {
        before = out->ntargets;
        APPEND(out, out->targets, out->ntargets, out->targets_cap, MSF_SEMA_OUTSIDE);
        if (out->ntargets == before) {
            return false;
        }
        ref.count++;
    }
    return add_ref(out, ref);
}


/*
 * Records a tuple's element named at the leaf `at` (`t.0`, `t.x`): a reference with no target
 * (`first = 0, count = 0`), its 0-based `index`, and `name` (the written label or
 * MSF_SEMA_NO_NAME for positional access), flagged as a part of the value itself. False only
 * when memory ran out.
 */
bool record_element(Solver *solver, uint32_t at, uint32_t name, uint32_t index) {
    if (solver->probing_closure) {
        return true;
    }
    Bind *bind = solver->bind;
    if (at == NONE || solver->recorded[at] || node(bind, at)->kind != MSF_PARSER_LEAF) {
        return true;
    }
    solver_set_recorded(solver, at, RECORDED);
    MsfSemaRef ref = { .token = node(bind, at)->first,
                       .name = name,
                       .first = 0,
                       .count = 0,
                       .leaf = UINT32_MAX,
                       .element_index = index,
                       .element = true };
    return add_ref(bind->out, ref);
}
