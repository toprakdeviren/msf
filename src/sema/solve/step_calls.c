/*
 * step_calls.c
 *
 * Call and overload-choice constraint steps (`choice_step`, `apply_step`), contextual generic
 * result binding, call argument wiring, and `literal_coerced`.
 *
 * Core question: once candidates are selected (`choose.c`), how are call arguments, function
 * applications, and contextual generic results wired? Dispatched from `step.c:step_constraint`.
 */
#include "step_internal.h"

enum { MAX_SUPERCLASS_DEPTH = 64, MAX_TYPE_DEPTH = 8 };
#define LENGTH_OF(array) (sizeof(array) / sizeof((array)[0]))




/* ============================================================
 * CONSTRAINT_CHOICE: A CHOICE MADE
 * ============================================================ */

/* Is an argument of the choice of a type not known (a variable)? */
static bool argument_unknown(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
        if (solver->types[follow_bindings(solver, solver->call_args[choice->as.choice.args + i].t)]
                .kind == TYPE_VARIABLE) {
            return true;
        }
    }

    return false;
}


/*
 * The result of a closure of statements (its `return`s' values convert to it) given as an
 * argument, while that result is not known; NONE when the argument is no such closure, or its
 * result is known.
 */
static uint32_t statements_result(Solver *solver, uint32_t given) {
    const SolverType *type = &solver->types[follow_bindings(solver, given)];

    if (type->kind != TYPE_FUNCTION || !type->nargs) {
        return NONE;
    }

    uint32_t result =
        follow_bindings(solver, type_arg(solver, follow_bindings(solver, given), type->nargs - 1));

    return solver->types[result].kind == TYPE_VARIABLE && solver->vars[solver->types[result].as.var.info].of_statements
               ? result
               : NONE;
}


/*
 * A choice made not knowing what a closure of statements returns (`over { return 5 }`, of `() ->
 * Void` and `() -> Int`): what its `return`s give is not sure to be wrong where it goes. Each
 * conversion into the result not done yet loses its node, so that its failure is not reported.
 */
static void mark_returns_unsure(Solver *solver, uint32_t result) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        if (!solver->constraints[index].done && solver->constraints[index].kind == CONSTRAINT_CONVERT &&
            follow_bindings(solver, solver->constraints[index].as.convert.want) == result) {
            solver_set_constraint_node(solver, index, NONE);
        }
    }
}


/*
 * The member a value is called by when it is no function (`step … call "callAsFunction"`);
 * MSF_SEMA_NO_NAME when the rules name none.
 */
static uint32_t callable_member(Bind *bind) {
    return vocab_name(bind, bind->rules->vocab_callable_member);
}


/*
 * A call of a name none of whose candidates takes a call (none has a signature and none is a
 * type: a variable, a property), forced: the value is called through the member the rules name
 * for it (callable_member: `c(4)` is `c.callAsFunction(4)`). The choice becomes the name's value,
 * not called, of a new variable, and a new CONSTRAINT_MEMBER of the callable member on that value
 * takes the arguments and the result; the choice is stepped again. False when the choice is not
 * such a call.
 */
static bool call_value_by_member(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *choice,
    bool force,
    StepResult *step_out
) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    uint32_t callable = callable_member(bind);

    if (!force || !choice->as.choice.call || callable == MSF_SEMA_NO_NAME ||
        !choice->as.choice.ncandidates) {
        return false;
    }

    ParamBuf params = { 0 };
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        uint32_t target = solver->candidates[choice->as.choice.candidates + k];

        if (target_signature(bind, target, &params) || declares_type(solver, target)) {
            param_buf_free(&params);
            return false; /* a function among them, or a type: its call (an initializer's) */
        }
    }
    param_buf_free(&params);

    uint32_t value = new_variable(solver);
    Constraint named = *choice;
    named.as.choice.call = false;
    named.as.choice.result = value;
    named.as.choice.args = named.as.choice.nargs = 0;

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                              .node = choice->node,
                              .as.member = { .base = value,
                                             .result = choice->as.choice.result,
                                             .name = callable,
                                             .args = choice->as.choice.args,
                                             .nargs = choice->as.choice.nargs,
                                             .call = true } }
    );
    solver_replace_constraint(solver, constraint_index, named);
    if (solver->out_of_memory) {
        *step_out = step_stopped();
        return true;
    }
    *step_out = step_constraint(solver, constraint_index, force);
    return step_out->schedule == STEP_DONE;
}


/*
 * MSF_SOLVE_DBG, a debugging switch of the engine: each choice stepped at a node, on stderr
 * (where it is, its name, how many candidates, whether forced, the candidate chosen: -1 none).
 */
static void trace_choice(Solver *solver, const Constraint *choice, bool force, uint32_t chosen) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;

    if (!solver->trace_choice || choice->node == NONE) {
        return;
    }

    const MsfLexerToken *word = &bind->tokens[node(bind, choice->node)->first];
    fprintf(
        stderr, "ovl %u:%u %.*s cands=%u force=%d -> %d\n", word->line, word->col, (int)word->len,
        bind->src + word->pos, choice->as.choice.ncandidates, force, chosen == NONE ? -1 : (int)chosen
    );
}


/*
 * A choice that took no candidate (`outcome`), reported by what it is: a rule's ambiguity
 * (`converts … ambiguous`: none of them); an operator matching a pattern by `~=` (`case
 * "a"..."z"` of an Int: its node the pattern's, not a leaf, places.c match_kid) as a failed
 * conversion; an operator whose candidates are all a literal operand's own type's
 * (report_unfit_operand); another operator, by its operands (report_unmet_operand,
 * report_binary_operands); a call (report_mismatch). A name not called is not reported.
 */
static void report_unchosen(Solver *solver, const Constraint *choice, Choice outcome) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;

    if (outcome == CHOICE_AMBIGUOUS) {
        report_ambiguous(solver, choice);
    } else if (choice->as.choice.is_operator && choice->as.choice.nargs == 2 && choice->node != NONE &&
               node(bind, choice->node)->kind != MSF_PARSER_LEAF && !choice->as.choice.open) {
        report(
            solver, -1, choice->node, solver->call_args[choice->as.choice.args].t,
            solver->call_args[choice->as.choice.args + 1].t
        );
    } else if (choice->as.choice.by_literal) {
        report_unfit_operand(solver, choice);
    } else if (choice->as.choice.is_operator) {
        report_unmet_operand(solver, choice);
        report_binary_operands(solver, choice);
    } else if (choice->as.choice.call) {
        report_mismatch(solver, choice);
    }
}


/*
 * Is the choice made not knowing the argument of type `argument`? So it is for a member of a
 * guessed value (`on_guess`), and, forced, for an argument whose type is not known (but a
 * literal, a result of literals, a declaration's value or a key path not made yet: the choice
 * tells those), an error (not known either), or a closure of statements whose result is not
 * known (`returns`: statements_result, NONE none).
 */
static bool
argument_unsure(Solver *solver, uint32_t argument, uint32_t returns, bool on_guess, bool force) {
    const SolverType *given = &solver->types[follow_bindings(solver, argument)];

    return on_guess ||
           (force && ((given->kind == TYPE_VARIABLE && !opt_has(solver->vars[given->as.var.info].lit_of) &&
                       !solver->vars[given->as.var.info].of_literals && !solver->vars[given->as.var.info].awaited &&
                       !keypath_pending(solver, argument)) ||
                      given->kind == TYPE_ERROR || returns != NONE));
}


/*
 * Does the place of argument i (`slot`, when it is a variable) take an earlier argument too
 * (`f(i, d)` of `f<T>(_: T, _: T)`: one type parameter), the rules making that the call's
 * conflict (`constrains … conflicting`), not the conversion's? Each earlier argument's place is
 * asked of pack_slot, as the call's (`chosen_type`, `params`, `param_of`: the chosen's).
 */
static bool place_shared_by_earlier(
    Solver *solver,
    uint32_t chosen_type,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    uint32_t nargs,
    uint32_t i,
    uint32_t slot
) {
    uint32_t place = follow_bindings(solver, slot);
    bool shared = false;

    for (uint32_t k = 0; k < i && solver->bind->rules->constrains.conflicting >= 0 &&
                         solver->types[place].kind == TYPE_VARIABLE;
         k++) {
        shared |=
            follow_bindings(solver, pack_slot(solver, chosen_type, params, param_of, nargs, k, true)) ==
            place;
    }

    return shared;
}


/* A known argument can fix a parameter directly or through matching optional layers. */
static uint32_t fixed_target_from_arg(Solver *solver, uint32_t have, uint32_t slot, uint32_t target) {
    have = follow_bindings(solver, have);
    slot = follow_bindings(solver, slot);
    for (int depth = 0; depth < MAX_TYPE_DEPTH && solver->types[have].kind == TYPE_OPTIONAL &&
                        solver->types[slot].kind == TYPE_OPTIONAL;
         depth++) {
        have = follow_bindings(solver, type_arg(solver, have, 0));
        slot = follow_bindings(solver, type_arg(solver, slot, 0));
    }
    if (slot == target && solver->types[have].kind != TYPE_VARIABLE &&
        solver->types[have].kind != TYPE_ERROR && !opt_has(type_lit_of(solver, &solver->types[have]))) {
        return have;
    }
    return NONE;
}


/*
 * Test the argument conversions under a proposed binding. A mismatch wins over incomplete
 * information, but a binding is kept only when every argument is known to fit.
 */
static int result_binding_fit(
    Solver *solver, const Constraint *choice, uint32_t function, const MsfSemaParam *params,
    const uint32_t *param_of, uint32_t result, uint32_t proposal, bool commit
) {
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        return -1;
    }
    MatchResult mr = unify_checked(solver, result, proposal, 0);
    int fit = mr == MATCH_OK ? 1 : mr == MATCH_LIMIT ? -1 : 0;
    for (uint32_t index = 0; fit != 0 && index < choice->as.choice.nargs; index++) {
        uint32_t slot = pack_slot(solver, function, params, param_of, choice->as.choice.nargs, index, false);
        uint32_t have = follow_bindings(solver, solver->call_args[choice->as.choice.args + index].t);
        int converts;
        if (solver->types[have].guessed) {
            converts = -1;
        } else if (solver->types[have].kind == TYPE_VARIABLE &&
                   opt_has(solver->vars[solver->types[have].as.var.info].lit_of)) {
            LiteralFit literal = literal_fits(solver, have, slot, NONE, 0);
            if (commit && literal != LITERAL_YES) {
                /* An outer place can accept the literal after defaulting it to its own type. */
                const MsfSemaLiteral *rule =
                    &solver->bind->rules->literals[opt_get(solver->vars[solver->types[have].as.var.info].lit_of)];
                converts = converts_to(solver, literal_own_type(solver, rule), slot, -1, 0);
            } else {
                converts = literal == LITERAL_YES ? 1 : literal == LITERAL_NO ? 0 : -1;
            }
        } else {
            converts = fully_known(solver, have, 0) && fully_known(solver, slot, 0)
                           ? converts_to(solver, have, slot, -1, 0)
                           : -1;
        }
        fit = converts == 0 ? 0 : converts < 0 ? -1 : fit;
    }
    if (commit && fit > 0) {
        solver_trial_commit(solver, &trial);
    } else {
        solver_trial_discard(solver, &trial);
    }
    return fit;
}


/*
 * For an unconstrained result parameter, keep its argument-driven binding when it fits.
 * On a definite conflict, try the outer context if it is the spec's common type for
 * heterogeneous values. Only a complete solution may replace the argument-driven binding.
 */
static void contextual_generic_result(
    Solver *solver, const Constraint *choice, uint32_t function, const MsfSemaParam *params,
    const uint32_t *param_of, uint32_t result, uint32_t target
) {
    Bind *bind = solver->bind;
    result = follow_bindings(solver, result);
    if (choice->as.choice.nargs < 2 || solver->types[result].kind != TYPE_VARIABLE ||
        solver->vars[solver->types[result].as.var.info].bound != MSF_SEMA_NO_NAME ||
        !(bind->rules->rank & MSF_SEMA_RANK_RESULTS) || !bind->rules->tops.n) {
        return;
    }
    uint32_t expected = expected_of(solver, choice->as.choice.result);
    bool exp_nom_or_top_ex =
        solver->types[expected].kind == TYPE_NOMINAL ||
        (solver->types[expected].kind == TYPE_EXISTENTIAL && !solver->types[expected].nargs);
    if (!exp_nom_or_top_ex || solver->types[expected].guessed ||
        (choice->as.choice.base != NONE &&
         solver->types[follow_bindings(solver, choice->as.choice.base)].guessed)) {
        return;
    }
    if (!vocab_slot_equals_name(bind, bind->rules->tops.at, solver->types[expected].name)) {
        return;
    }

    bool own_result = false;
    for (uint32_t index = 0; index < solver->ncallee; index++) {
        if (solver->callee[index].own && follow_bindings(solver, solver->callee[index].type) == result) {
            own_result = true;
            break;
        }
    }
    CondBuf conds = { 0 };
    EquateBuf eqs = { 0 };
    bool has_reqs = !own_result || target_own_conditions(bind, target, &conds) ||
                    target_equates(bind, target, &eqs);
    cond_buf_free(&conds);
    equate_buf_free(&eqs);
    if (has_reqs) {
        return;
    }

    uint32_t fixed = NONE;
    for (uint32_t index = 0; fixed == NONE && index < choice->as.choice.nargs; index++) {
        uint32_t slot = pack_slot(solver, function, params, param_of, choice->as.choice.nargs, index, false);
        uint32_t argument = solver->call_args[choice->as.choice.args + index].t;
        fixed = fixed_target_from_arg(solver, argument, slot, result);
    }
    if (fixed != NONE && result_binding_fit(solver, choice, function, params, param_of, result, fixed, false) == 0) {
        result_binding_fit(solver, choice, function, params, param_of, result, expected, true);
    }
}


/* An erroneous operand or a forced choice with no operand type evidence leaves the target open. */
static bool operator_target_uncertain(Solver *solver, const Constraint *choice, bool force) {
    if (!choice->as.choice.is_operator)
        return false;
    bool untyped = force && choice->as.choice.nargs != 0;
    for (uint32_t index = 0; index < choice->as.choice.nargs; index++) {
        uint32_t argument = solver->call_args[choice->as.choice.args + index].t;
        const SolverType *type = &solver->types[follow_bindings(solver, argument)];
        if (type->kind == TYPE_ERROR)
            return true;
        untyped &= type->kind == TYPE_VARIABLE && !opt_has(solver->vars[type->as.var.info].lit_of) && !solver->vars[type->as.var.info].of_literals;
    }
    return untyped;
}

/*
 * When multiple non-inout arguments share a candidate's own type parameter (`a ?? b`,
 * `f(sub, base)`, `f(sub, sibling)`) and fixing the parameter to the first argument does not
 * fit all arguments, bind the parameter to the shared supertype or existential all fixed
 * arguments convert to when it satisfies the parameter's bounds.
 */
static void join_shared_callee_parameters(
    Solver *solver, const Constraint *choice, uint32_t function, const MsfSemaParam *params,
    const uint32_t *param_of, uint32_t target
) {
    Bind *bind = solver->bind;
    function = follow_bindings(solver, function);
    if (!choice->as.choice.call || choice->as.choice.nargs < 2 ||
        solver->types[function].kind != TYPE_FUNCTION || !solver->ncallee) {
        return;
    }

    EquateBuf eqs = { 0 };
    bool has_eqs = target_equates(bind, target, &eqs) != 0;
    equate_buf_free(&eqs);
    if (has_eqs) {
        return;
    }

    CondBuf conds = { 0 };
    uint32_t nconds = target_own_conditions(bind, target, &conds);
    const MsfSemaCondition *cond_items = cond_buf_cdata(&conds);

    for (uint32_t c = 0; c < solver->ncallee; c++) {
        if (!solver->callee[c].own) {
            continue;
        }
        uint32_t param_var = follow_bindings(solver, solver->callee[c].type);
        if (solver->types[param_var].kind != TYPE_VARIABLE) {
            continue;
        }

        U32Buf fixed = { 0 };
        bool any_inout = false;
        for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
            uint32_t slot = pack_slot(
                solver, function, params, param_of, choice->as.choice.nargs, i, false
            );
            uint32_t arg_ty = fixed_target_from_arg(
                solver, solver->call_args[choice->as.choice.args + i].t, slot, param_var
            );
            if (arg_ty == NONE) {
                continue;
            }
            if (param_of && params && (params[param_of[i]].flags & MSF_SEMA_PARAM_INOUT) != 0) {
                any_inout = true;
                break;
            }
            u32_buf_push(&fixed, arg_ty, &solver->out_of_memory);
        }

        const uint32_t *items = u32_buf_cdata(&fixed);
        if (!any_inout && fixed.count >= 2 &&
            result_binding_fit(
                solver, choice, function, params, param_of, param_var, items[0], false
            ) == 0) {
            uint32_t common = shared_element_type(solver, items, fixed.count);
            uint32_t var_bound = solver->vars[solver->types[param_var].as.var.info].bound;
            bool bounds_ok = common != NONE &&
                             (var_bound == MSF_SEMA_NO_NAME ||
                              !solver_type_surely_lacks(solver, common, var_bound));
            for (uint32_t k = 0; bounds_ok && k < nconds; k++) {
                if (cond_items[k].name == solver->callee[c].name &&
                    solver_type_surely_lacks(solver, common, cond_items[k].bound)) {
                    bounds_ok = false;
                }
            }
            if (bounds_ok) {
                result_binding_fit(
                    solver, choice, function, params, param_of, param_var, common, true
                );
            }
        }
        u32_buf_free(&fixed);
    }

    cond_buf_free(&conds);
}

/*
 * A choice among candidates (choose.c), made. Unforced it waits while choose does; forced, it
 * still waits for an advisory call whose argument is not known (a guess would type it), or when
 * choose still waits.
 *
 * No candidate chosen: a name's value may be called by its callable member
 * (call_value_by_member); else the decision is noted, the failure reported by what the choice is
 * (report_unchosen) and the result not known.
 *
 * Chosen: the decision is noted first (before anything makes another candidate's type: it reads
 * Solver.callee_*), the reference recorded (a guess for CHOICE_TIE and CHOICE_RECOVERY). A value
 * not called, or a callee of no function type, is of the chosen's type. A call converts each
 * argument to its parameter's place. An argument chosen not knowing it (argument_unsure, or a
 * second argument of one type parameter: place_shared_by_earlier) is unsure: its conversion's
 * failure is not reported, and the result is guessed. The type parameters nothing told are kept
 * (note_found) when the choice is sure.
 */
static bool probe_result_compatible(Solver *solver, uint32_t produced, uint32_t expected) {
    produced = follow_bindings(solver, produced);
    expected = follow_bindings(solver, expected);
    if (produced == solver->error_type || expected == solver->error_type ||
        solver->types[produced].kind == TYPE_VARIABLE ||
        solver->types[expected].kind == TYPE_VARIABLE ||
        is_void_type(solver, expected)) {
        return true;
    }
    return converts_to(solver, produced, expected, -1, 0) != 0;
}

StepResult
choice_step(Solver *solver, uint32_t constraint_index, const Constraint *choice, bool force) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;

    /* a guess would type the argument: it waits for the rest (undecided when nothing tells it) */
    if (choice->as.choice.advisory && force && argument_unknown(solver, choice)) {
        return step_wait();
    }

    uint32_t chosen_type;
    U32Buf param_of = { 0 };
    ParamBuf params = { 0 };
    Choice outcome;
    bool several = false;
    CalleeParams callee = { 0 };
    uint32_t chosen =
        choose(solver, choice, force, &chosen_type, &param_of, &params, &outcome, &several, &callee);

    trace_choice(solver, choice, force, chosen);

    if (chosen == NONE) {
        u32_buf_free(&param_of);
        param_buf_free(&params);
        if (outcome == CHOICE_WAIT) {
            return step_wait();
        }
        if (outcome == CHOICE_LIMIT) {
            note_limit_at_node(bind, choice->node);
            return finish_outcome(solver, choice->as.choice.result, OUTCOME_LIMIT);
        }

        StepResult member_step_result = step_wait();
        if (outcome == CHOICE_NONE &&
            call_value_by_member(solver, constraint_index, choice, force, &member_step_result)) {
            return member_step_result;
        }

        note_decision(solver, constraint_index, choice, NONE, outcome, several, NONE, NULL, NULL, 0);
        report_unchosen(solver, choice, outcome);
        return finish_outcome(
            solver, choice->as.choice.result,
            choice->as.choice.open ? OUTCOME_UNKNOWN : OUTCOME_UNSATISFIED
        );
    }

    const uint32_t *param_of_items = u32_buf_cdata(&param_of);
    const MsfSemaParam *param_items = param_buf_cdata(&params);
    uint32_t nparams = params.count;

    /* first: note_decision and note_found read Solver.callee, loaded from choose's result */
    solver_load_callee(solver, &callee);
    callee_params_free(&callee);
    uint32_t target = solver->candidates[choice->as.choice.candidates + chosen];
    if (outcome == CHOICE_ONE) {
        join_shared_callee_parameters(
            solver, choice, chosen_type, param_items, param_of_items, target
        );
    }
    uint32_t decision = note_decision(
        solver, constraint_index, choice, chosen, outcome, several, chosen_type, param_of_items,
        param_items, nparams
    );
    bool uncertain_operator = operator_target_uncertain(solver, choice, force);
    record(
        solver, choice->node, choice->as.choice.name, target, choice->as.choice.open,
        uncertain_operator || outcome == CHOICE_TIE || outcome == CHOICE_RECOVERY, outcome == CHOICE_RECOVERY
    );

    if (choice->as.choice.dynamic && choice->node != NONE && outcome == CHOICE_ONE) {
        solver_set_dynamic_target(solver, choice->node, opt_some(target));
    }

    chosen_type = follow_bindings(solver, chosen_type);
    const SolverType *function = &solver->types[chosen_type];

    /* `map(String.init)` of several alike: not known which */
    if (!choice->as.choice.call && init_name(bind, choice->as.choice.name) && outcome == CHOICE_TIE) {
        u32_buf_free(&param_of);
        param_buf_free(&params);
        return finish_unknown(solver, choice->as.choice.result);
    }

    StepOutcome choice_outcome = outcome == CHOICE_ONE      ? OUTCOME_OK
                                 : outcome == CHOICE_RECOVERY ? OUTCOME_UNSATISFIED
                                                              : OUTCOME_UNKNOWN;

    if (!choice->as.choice.call || function->kind != TYPE_FUNCTION) {
        if (!unify(solver, choice->as.choice.result, chosen_type, 0) &&
            solver->probing_closure &&
            !probe_result_compatible(solver, chosen_type, choice->as.choice.result)) {
            choice_outcome = OUTCOME_UNSATISFIED;
        }

        if (!choice->as.choice.call && outcome == CHOICE_ONE) { /* `Optional.none`: the type it names, bare */
            note_found(solver, constraint_index, target, choice->node, chosen_type, several);
        }
        u32_buf_free(&param_of);
        param_buf_free(&params);
        return step_done(choice_outcome);
    }

    uint32_t result = type_arg(solver, chosen_type, function->nargs - 1);

    /* what the call throws, once its arguments say (definite winner only) */
    if (outcome == CHOICE_ONE && opt_has(function->as.fn.thrown) && choice->node != NONE) {
        solver_set_thrown_of(solver, choice->node, function->as.fn.thrown);
    }

    if (outcome == CHOICE_ONE) {
        contextual_generic_result(solver, choice, chosen_type, param_items, param_of_items, result, target);
    }

    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    bool tie = outcome == CHOICE_TIE; /* one of several alike: a guess, all it gives too */
    /* a member of a guessed value (`(-w * y).addingProduct(x, z)`): its own */
    bool on_guess = choice->as.choice.base != NONE &&
                    solver->types[follow_bindings(solver, choice->as.choice.base)].guessed;
    bool any_guessed = tie || on_guess;
    bool unsure_arguments = on_guess; /* not the tie: what a tie's candidates leave untold, all do */

    for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
        uint32_t returns = statements_result(solver, args[i].t);
        bool unsure = argument_unsure(solver, args[i].t, returns, on_guess, force);
        bool guessed = tie || unsure;

        if (guessed && returns != NONE) {
            mark_returns_unsure(solver, returns);
        }

        /* the parameter's place (a pack's: its own element) */
        uint32_t slot = pack_slot(
            solver, chosen_type, param_items, param_of_items, choice->as.choice.nargs, i, true
        );
        note_closure_place(
            solver, args[i].node, slot, &solver->candidates[choice->as.choice.candidates + chosen]
        );

        /* a second argument of one type parameter: its conflict the call's, not its conversion's */
        if (place_shared_by_earlier(
                solver, chosen_type, param_items, param_of_items, choice->as.choice.nargs, i, slot
            )) {
            unsure = true;
            guessed = true;
        }

        unsure_arguments |= unsure;

        /* a key path whose place is one of several alike */
        if (tie && keypath_pending(solver, args[i].t)) {
            SOLVER_SET_TYPE_BOOL(solver, follow_bindings(solver, args[i].t), guessed, true);
        }

        /*
         * Chosen not knowing it (not a declaration's value its own statement gives): its
         * conversion's failure not sure, not reported; nor its result's.
         */
        any_guessed |= guessed;

        if (!guessed) { /* (the conversion below has no node of an operator's argument) */
            note_none_type(solver, args[i].node, args[i].t, slot);
        }

        bool suppress_record = outcome != CHOICE_ONE;
        uint32_t made = add_constraint(
            solver,
            (Constraint){ .kind = CONSTRAINT_CONVERT,
                          .node = choice->as.choice.is_operator || guessed ? NONE : args[i].node,
                          .as.convert = { .have = args[i].t,
                                          .want = slot,
                                          .rule = -1,
                                          .value_at = args[i].node == NONE ? OPT_NONE : opt_some(args[i].node),
                                          .speculative = suppress_record,
                                          .value_at_only = true } }
        );

        /* no node: not reported; its value's kept for the decisions (definite winner only, so
           tied/recovery candidates never leak speculative AppliedConversion records) */
        if (!suppress_record && (choice->as.choice.is_operator || guessed)) {
            note_conversion_value(solver, made, args[i].node);
        }
    }

    empty_packs(solver, chosen_type, param_items, nparams);
    result = materialize_packs(solver, result, true, 0);
    u32_buf_free(&param_of);
    param_buf_free(&params);

    if (any_guessed) {
        SOLVER_SET_TYPE_BOOL(solver, follow_bindings(solver, result), guessed, true);
    }

    decision_unsure(solver, decision, on_guess, unsure_arguments || uncertain_operator);
    uint32_t produced = own_init_result(solver, choice, result);
    if (!unify(solver, choice->as.choice.result, produced, 0) &&
        solver->probing_closure &&
        !probe_result_compatible(solver, produced, choice->as.choice.result)) {
        choice_outcome = OUTCOME_UNSATISFIED;
    }

    /*
     * A key path not made yet gives the result its type (`T` of `KeyPath<S, T>`): its place's
     * waits.
     */
    for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
        uint32_t res_id = follow_bindings(solver, choice->as.choice.result);
        if (keypath_pending(solver, args[i].t) && solver->types[res_id].kind == TYPE_VARIABLE) {
            SOLVER_SET_VAR_BOOL(solver, res_id, chosen, true);
        }
    }

    /* a tie's, no argument to tell more: what its first candidate leaves */
    if (!uncertain_operator && !unsure_arguments &&
        (outcome == CHOICE_ONE || (tie && !choice->as.choice.nargs))) {
        note_found(solver, constraint_index, target, choice->node, result, several || tie);
    }

    return step_done(uncertain_operator ? OUTCOME_UNKNOWN : choice_outcome);
}


/* ============================================================
 * CONSTRAINT_APPLY: A VALUE CALLED
 * ============================================================ */

/*
 * A type (`meta`, a metatype) called with one literal alone, unlabeled, of a `coerced` rule
 * (`Int32(5)`, `Self("AF")`), the type known through and through and one the literal may be of:
 * the literal and the call's result (`result`) are of that type, no initializer chosen. False
 * when the call is not that. `args`, `nargs`: the call's arguments in Solver.call_args.
 */
bool literal_coerced(Solver *solver, uint32_t meta, uint32_t args, uint32_t nargs, uint32_t result) {
    Bind *bind = solver->bind;
    meta = follow_bindings(solver, meta);

    if (nargs != 1 || solver->types[meta].kind != TYPE_METATYPE) {
        return false;
    }

    const ConstraintArg *arg = &solver->call_args[args];
    int32_t literal = arg->label == MSF_SEMA_NO_NAME && !arg->trailing && arg->node != NONE
                          ? literal_of(bind, arg->node)
                          : -1;
    const MsfSemaLiteral *rule = literal >= 0 ? &bind->rules->literals[literal] : NULL;
    uint32_t type = follow_bindings(solver, type_arg(solver, meta, 0));
    uint32_t place = type;

    if (!rule || !rule->coerced ||
        (solver->types[type].kind != TYPE_NOMINAL && !type_is_param_like(&solver->types[type])) ||
        !fully_known(solver, type, 0) || !literal_plain(bind, rule, arg->node) ||
        literal_place(solver, rule, literal_as(bind, rule, arg->node), &place) != LITERAL_YES ||
        place != type) {
        return false;
    }

    unify(solver, arg->t, type, 0);
    unify(solver, result, type, 0);
    return true;
}


/*
 * A value called (as.apply.callee: the callee's type; as.apply.result: the call's result). A type called with a
 * lone literal of a `coerced` rule: the literal as the type (literal_coerced). Else the
 * constraint is rewritten in place and stepped again: a type's call is a member call of its
 * initializers, a nominal value's is a member call of the callable member its node's step rule
 * names (`step … call "callAsFunction"`). A function value: each argument converts to its
 * parameter (no node: not reported) and the result is the function's. It waits while the callee
 * is not known; another kind of callee is not known.
 */
StepResult
apply_step(Solver *solver, uint32_t constraint_index, const Constraint *apply, bool force) {
    assert(apply->kind == CONSTRAINT_APPLY);
    uint32_t callee = follow_bindings(solver, apply->as.apply.callee);
    const SolverType *callee_type = &solver->types[callee];
    uint32_t result = apply->as.apply.result;

    if (callee_type->kind == TYPE_VARIABLE) {
        return wait_unless_forced(solver, result, force);
    }

    if (literal_coerced(solver, callee, apply->as.apply.args, apply->as.apply.nargs, result)) {
        return step_done(OUTCOME_OK); /* `Int32(5)`: 5 as an Int32 */
    }

    if (callee_type->kind == TYPE_METATYPE) { /* `T(…)`: T's initializers */
        solver_replace_constraint(
            solver,
            constraint_index,
            (Constraint){ .kind = CONSTRAINT_MEMBER,
                          .node = apply->node,
                          .as.member = { .base = callee,
                                         .result = result,
                                         .name = initializer_name(solver->bind),
                                         .args = apply->as.apply.args,
                                         .nargs = apply->as.apply.nargs,
                                         .call = true } }
        );
        if (solver->out_of_memory) {
            return step_stopped();
        }
        return step_constraint(solver, constraint_index, force);
    }

    const MsfSemaStep *rule =
        apply->node != NONE && node(solver->bind, apply->node)->kind != MSF_PARSER_LEAF
            ? step_rule(solver->bind, node(solver->bind, apply->node)->kind)
            : NULL;

    if (callee_type->kind == TYPE_NOMINAL && rule && rule->how == MSF_SEMA_STEP_CALL && rule->nname) {
        /* `c(4)`: the value's member of the rule's name (`call "callAsFunction"`) */
        solver_replace_constraint(
            solver,
            constraint_index,
            (Constraint){ .kind = CONSTRAINT_MEMBER,
                          .node = apply->node,
                          .as.member = { .base = callee,
                                         .result = result,
                                         .name = vocab_name(
                                             solver->bind,
                                             solver->bind->rules
                                                 ->step_name_vocab[rule - solver->bind->rules->steps]
                                         ),
                                         .args = apply->as.apply.args,
                                         .nargs = apply->as.apply.nargs,
                                         .call = true } }
        );
        if (solver->out_of_memory) {
            return step_stopped();
        }
        return step_constraint(solver, constraint_index, force);
    }

    if (callee_type->kind != TYPE_FUNCTION) {
        return finish_outcome(
            solver, result, callee_type->kind == TYPE_ERROR ? OUTCOME_UNKNOWN : OUTCOME_UNSATISFIED
        );
    }

    const ConstraintArg *args = solver->call_args + apply->as.apply.args;

    for (uint32_t i = 0; i < apply->as.apply.nargs && i + 1 < callee_type->nargs; i++) {
        uint32_t made = add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                  .node = NONE,
                                  .as.convert = { .have = args[i].t,
                                                  .want = type_arg(solver, callee, i),
                                                  .rule = -1 } }
        );
        if (args[i].node != NONE) {
            note_conversion_value(solver, made, args[i].node);
        }
    }

    MatchResult unified = unify_checked(solver, result, type_arg(solver, callee, callee_type->nargs - 1), 0);
    if (unified == MATCH_LIMIT) {
        note_limit_at_node(solver->bind, apply->node);
        return step_done(OUTCOME_LIMIT);
    }
    return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}


/* ============================================================
 * STEPPING
 * ============================================================ */

/*
 * One step of the constraint at `constraint_index`: returns a dual-axis `StepResult` separating
 * scheduling (`STEP_WAIT`, `STEP_DONE`, `STEP_STOPPED`) from semantic outcome (`OUTCOME_*`).
 * `force`: nothing else can go on.
 *
 * The step works on a copy of the constraint, as it may add constraints and so move them. A
 * conversion into the join of an `outer` node whose rule joins (`converts … joined`), whose type
 * its values did not give (joined_by_values): the place, not the first value, gives the join its
 * type, so the conversion is stepped without its node and rule (not reported), its value's node
 * noted for the decisions (note_conversion_value) on each step.
 *
 * Called by the rounds, by a step that rewrites its constraint, and by bridge.c (an associated
 * type made while a candidate's type is made, stepped at once).
 */
