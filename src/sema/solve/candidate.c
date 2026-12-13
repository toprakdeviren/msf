/*
 * candidate.c
 *
 * Speculative single-candidate trial driver (`try_candidate`, `try_call`, `try_value`,
 * `take_arguments`, `argument_fit`, `check_requirements`).
 *
 * Core question: can this single candidate be applied to the choice inside an isolated
 * `SolverTrial`, and what ranking measures (`CandidateTrial`) does it produce? Does not rank
 * candidates (`rank.c`) or commit final choices (`choose.c`).
 */
#include "candidate_internal.h"


/*
 * A trial's start: what the candidate's declaration alone says, before any argument is looked
 * at. Its owner, whether it is a protocol's default or a requirement standing for a witness, how
 * many requirements it is declared under, and the `avoided` and `level` measures. The trial fits,
 * and its result fits, until something says otherwise.
 */
static CandidateTrial declared_trial(Solver *solver, uint32_t target, uint32_t base) {
    Bind *bind = solver->bind;
    EquateBuf equates = { 0 };
    CondBuf conditions = { 0 };
    CandidateTrial trial = { .fits = true,
                             .target = target,
                             .owner_name = target_owner_name(bind, target),
                             .result_fits = true };
    trial.protocol_default = trial.owner_name != MSF_SEMA_NO_NAME && target_in_extension(bind, target) &&
                             type_is_protocol(bind, trial.owner_name);
    trial.witnessed = witnessed_on(solver, target, base, NULL);
    trial.requirements = 2 * target_equates(bind, target, &equates) +
                         target_conditions(bind, target, &conditions);
    equate_buf_free(&equates);
    cond_buf_free(&conditions);

    MsfSemaFacts declared;
    bool has_facts = facts_of_target(bind, target, &declared);
    trial.measures[MSF_SEMA_BY_AVOIDED] =
        has_facts && msf_sema_facts_some(declared, bind->rules->rank_avoided);
    trial.measures[MSF_SEMA_BY_DISFAVORED] =
        has_facts && msf_sema_facts_some(declared, bind->rules->rank_disfavored);
    trial.measures[MSF_SEMA_BY_LEVEL] = candidate_other_level(solver, base, target);
    trial.measures[MSF_SEMA_BY_DIRECT_INIT] = 1;
    return trial;
}


/*
 * Does an argument of type `given` (a named type) going where the candidate's type parameter
 * `place` (a variable) is conflict with an earlier argument that goes to the same parameter
 * (`~= <T>(a: T, b: T)` of a ClosedRange<String> and an Int: one T, of neither's type)? Two
 * conflict when neither is alike the other and neither converts to the other. shared_param[] and
 * shared_arg[] are the earlier arguments' parameters and types.
 */
static bool conflicts_with_shared(
    Solver *solver,
    const uint32_t *shared_param,
    const uint32_t *shared_arg,
    uint32_t nshared,
    uint32_t place,
    uint32_t given,
    bool inout,
    bool *hit_limit
) {
    for (uint32_t j = 0; j < nshared; j++) {
        if (shared_param[j] != place) {
            continue;
        }
        MatchResult eq = alike_checked(solver, shared_arg[j], given, 0);
        if (eq == MATCH_LIMIT) {
            *hit_limit = true;
            continue;
        }
        if (eq == MATCH_OK) {
            continue;
        }
        int c1 = converts_to(solver, given, shared_arg[j], -1, 0);
        int c2 = converts_to(solver, shared_arg[j], given, -1, 0);
        if (c1 == CONVERTS_LIMIT || c2 == CONVERTS_LIMIT) {
            *hit_limit = true;
            continue;
        }
        uint32_t pair[2] = { shared_arg[j], given };
        if (c1 == 0 && c2 == 0 && (inout || shared_element_type(solver, pair, 2) == NONE)) {
            return true;
        }
    }
    return false;
}


/*
 * Does the argument `arg` (its type `have`: its own, or the function candidate_closure_given_params
 * made of it) go to the candidate's parameter `param_index` (its type `param`, of the function type
 * `fn`), at the place of the `converts` rule `rule` (-1 none)? The filters are asked in order, each
 * only while the argument may still go:
 *
 *   - `&x` where a pointer is (pointer_converts); else `&x` where the parameter is surely not
 *     inout (candidate_inout_into_plain) does not go; else the literal's rule (literal_fits), then
 *     converts_to;
 *   - an argument not known to convert whose type surely lacks the parameter's constraint
 *     (candidate_meets_bound) does not go;
 *   - a collection literal that does not convert as a whole answers for its elements
 *     (candidate_collection_converts);
 *   - a closure doing an effect its parameter does not have, a literal inside the argument that
 *     its part of the parameter cannot be, and, when there are other candidates, a contextual
 *     member the parameter has no member of and an operator's result of another type than the
 *     parameter's, do not go.
 *
 * Never ARGUMENT_NOT_THAT_KIND.
 */
static ArgumentFit argument_fit(
    Solver *solver,
    const Constraint *choice,
    const ConstraintArg *arg,
    uint32_t fn,
    const MsfSemaParam *params,
    uint32_t param_index,
    uint32_t have,
    uint32_t param,
    int32_t rule
) {
    uint32_t pointee;
    ArgumentFit converts = pointer_converts(solver, rule, arg->node, have, param, &pointee);
    if (converts == ARGUMENT_NOT_THAT_KIND &&
        (candidate_inout_into_plain(solver, arg->node, fn, params, param_index) ||
         candidate_plain_into_inout(solver, choice, arg->node, params, param_index))) {
        converts = ARGUMENT_UNFIT; /* `&x` into non-inout or plain `x` into `inout` */
    } else if (converts == ARGUMENT_NOT_THAT_KIND) { /* not `&x` where a pointer is */
        converts = literal_fits(solver, have, param, arg->node, 0) != LITERAL_NO
                       ? converts_to(solver, have, param, rule, 0)
                       : ARGUMENT_UNFIT;
    }
    if (converts < 0 && candidate_meets_bound(solver, have, param) == MEETS_SURELY_NOT) {
        converts = ARGUMENT_UNFIT; /* `UInt32(s)`, s a Substring: not `init<T: BinaryInteger>(_: T)` */
    }
    if (converts == ARGUMENT_UNFIT && literal_fits(solver, have, param, arg->node, 0) != LITERAL_NO) {
        ArgumentFit elements = candidate_collection_converts(solver, have, param);
        converts = elements == ARGUMENT_NOT_THAT_KIND ? converts : elements;
    }
    if (converts == ARGUMENT_UNFIT && implicitly_unwraps(solver, have, param)) {
        uint32_t unwrapped =
            follow_bindings(solver, type_arg(solver, follow_bindings(solver, have), 0));
        ArgumentFit uptr = pointer_converts(solver, rule, arg->node, unwrapped, param, &pointee);
        converts = uptr != ARGUMENT_NOT_THAT_KIND ? uptr
                                                  : converts_to(solver, unwrapped, param, rule, 0);
    }
    if (converts == ARGUMENT_UNFIT) {
        return ARGUMENT_UNFIT;
    }

    bool unfit =
        candidate_closure_exceeds(solver, arg->node, param) ||
        candidate_nested_literal_unfit(solver, have, param, 0) || /* `W(["a"])` of `init(_: [Int])` */
        (choice->as.choice.ncandidates > 1 && candidate_contextual_member_unfit(solver, arg, param)) ||
        (choice->as.choice.ncandidates > 1 && /* `Int.random(in: 1...10)`: not `random(in: Range<Self>)` */
         candidate_operator_result_unfit(solver, have, param));
    return unfit ? ARGUMENT_UNFIT : converts;
}


/*
 * Checks a called candidate's arguments against its parameters (`fn`, params, param_of as
 * match_args made them), one by one, and counts their measures in *trial: `unknown` (not known
 * to convert yet), `unmet` (a type an argument fixes for the candidate's own type parameter that
 * surely lacks its constraint), `exact`, `literal` and nones_not_own. An argument the candidate
 * does not take makes the trial unfit; the arguments after it are still looked at while each one
 * not taken only lacks an unwrap (unwrap_fixes). Returns whether some argument was not taken and
 * all such only lack an unwrap. `first_own` is the trial's first type: the variables made from it
 * on are the candidate's own.
 */
static bool take_arguments(
    Solver *solver,
    const Constraint *choice,
    uint32_t fn,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    uint32_t first_own,
    uint32_t first_constraint,
    uint32_t expected_result,
    bool check_literal,
    CandidateTrial *trial
) {
    Bind *bind = solver->bind;
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    bool all_fixable = true, any_failed = false; /* the arguments not taken: all fixable by unwrap */
    CalleeParams callee = solver_save_callee(solver);
    CondBuf own_cond_buf = { 0 };
    uint32_t nown_conditions = target_own_conditions(bind, trial->target, &own_cond_buf);
    const MsfSemaCondition *own_conditions = cond_buf_cdata(&own_cond_buf);
    U32Buf shared_param = { 0 }, shared_arg = { 0 };
    U32Buf fixed_var = { 0 }, fixed_type = { 0 };
    for (uint32_t i = 0;
         (trial->fits || (any_failed && all_fixable)) && i < choice->as.choice.nargs; i++) {
        uint32_t param = pack_slot(solver, fn, params, param_of, choice->as.choice.nargs, i, false);
        uint32_t have = args[i].t;
        if (choice->as.choice.ncandidates > 1) {
            /* `a.flatMap { x in x.first }`: its result where the parameters are this candidate's
               tells which fits */
            uint32_t closure = candidate_closure_given_params(solver, have, param);
            have = closure == NONE ? have : closure;
        }

        uint32_t given = follow_bindings(solver, have), place = follow_bindings(solver, param);
        if (solver->types[place].kind == TYPE_VARIABLE && solver->types[given].kind == TYPE_NOMINAL &&
            !opt_has(solver->types[given].as.nominal.lit_of)) {
            bool inout = param_of && params && (params[param_of[i]].flags & MSF_SEMA_PARAM_INOUT) != 0;
            if (trial->fits &&
                conflicts_with_shared(
                    solver, u32_buf_cdata(&shared_param), u32_buf_cdata(&shared_arg),
                    shared_param.count, place, given, inout, &trial->hit_limit
                )) {
                trial->fits = false;
                any_failed = true;
                all_fixable = false;
            }
            if (u32_buf_push(&shared_param, place, &solver->out_of_memory)) {
                if (!u32_buf_push(&shared_arg, given, &solver->out_of_memory)) {
                    shared_param.count--;
                }
            }
        }

        int32_t rule = args[i].node == NONE ? -1 : place_rule(bind, args[i].node);
        ArgumentFit converts =
            argument_fit(solver, choice, &args[i], fn, params, param_of[i], have, param, rule);
        if (converts < 0 && fixed_var.count) { /* what the earlier arguments fixed may say */
            converts = candidate_converts_when_fixed(
                solver, have, param, rule, u32_buf_cdata(&fixed_var), u32_buf_cdata(&fixed_type),
                fixed_var.count, check_literal, args[i].node
            );
        }
        if (converts == ARGUMENT_UNFIT) {
            trial->fits = false;
            any_failed = true;
            all_fixable &= unwrap_fixes(solver, rule, have, param);
        }
        if (converts == ARGUMENT_LIMIT) {
            trial->hit_limit = true;
        }
        if (converts < 0) { /* may convert: not known yet */
            trial->measures[MSF_SEMA_BY_UNKNOWN]++;
        }

        if (converts != ARGUMENT_UNFIT) {
            uint32_t first = fixed_var.count;
            candidate_fixed_by_argument(solver, have, param, first_own, &fixed_var, &fixed_type, 0);
            if (fixed_var.count == first) {
                candidate_fixed_by_keypath_argument(
                    solver, have, param, first_own, &fixed_var, &fixed_type
                );
            }
            const uint32_t *var_items = u32_buf_cdata(&fixed_var);
            const uint32_t *type_items = u32_buf_cdata(&fixed_type);
            for (uint32_t j = first; j < fixed_var.count; j++) {
                trial->measures[MSF_SEMA_BY_UNMET] += candidate_fixed_unmet_bounds(
                    solver, &callee, own_conditions, nown_conditions, var_items[j], type_items[j]
                );
            }
        }

        bool is_interconv = false;
        if (converts != ARGUMENT_UNFIT) {
            uint32_t given_f = follow_bindings(solver, have);
            uint32_t place_f = follow_bindings(solver, param);
            const SolverType *ht = &solver->types[given_f];
            const SolverType *pt = &solver->types[place_f];
            if (ht->kind == TYPE_NOMINAL && pt->kind == TYPE_NOMINAL && !ht->nargs && !pt->nargs &&
                ht->name != pt->name && interconverts_pair(solver->bind, ht->name, pt->name)) {
                is_interconv = true;
            }
            if (choice->as.choice.nargs == 1 && trial->owner_name != MSF_SEMA_NO_NAME &&
                ht->kind == TYPE_NOMINAL && pt->kind == TYPE_NOMINAL &&
                init_name(solver->bind, choice->as.choice.name) &&
                alike(solver, given_f, place_f, 0) &&
                spelled_in(solver->bind, solver->bind->rules->all_pointers, trial->owner_name)) {
                trial->measures[MSF_SEMA_BY_DIRECT_INIT] = 0;
            }
        }
        trial->measures[MSF_SEMA_BY_INTERCONVERTED] += is_interconv;
        trial->measures[MSF_SEMA_BY_EXACT] +=
            converts != ARGUMENT_UNFIT &&
            (candidate_wraps_into(solver, have, param) ||
             candidate_contextual_member_wraps(solver, &args[i], param));
        trial->measures[MSF_SEMA_BY_LITERAL] +=
            converts != ARGUMENT_UNFIT && candidate_literal_not_own(solver, have, param);
        if (converts != ARGUMENT_UNFIT && type_is_none(&solver->types[given])) {
            uint32_t nil_place = place;
            const uint32_t *fv = u32_buf_cdata(&fixed_var);
            const uint32_t *ft = u32_buf_cdata(&fixed_type);
            for (uint32_t j = 0; j < fixed_var.count; j++) {
                if (fv[j] == place) {
                    nil_place = ft[j];
                    break;
                }
            }
            trial->nones_not_own += candidate_none_not_own(solver, have, nil_place);
        }
    }
    candidate_check_fixed_equates(solver, first_constraint, first_own, &fixed_var, &fixed_type, trial);
    candidate_count_uninferred_parameters(
        solver, fn, expected_result, first_own, &callee, &fixed_var, &fixed_type, trial
    );
    cond_buf_free(&own_cond_buf);
    callee_params_free(&callee);
    u32_buf_free(&shared_param);
    u32_buf_free(&shared_arg);
    u32_buf_free(&fixed_var);
    u32_buf_free(&fixed_type);
    return any_failed && all_fixable;
}


/*
 * Counts, while the trial fits, the measures a called candidate's parameters give (its function
 * type `fn`): `plain` for each that is a variable (a generic one's), and `effectful` for the
 * effects each function parameter asks for (`async throws` over `async`; a typed throw alone
 * counts one).
 */
static void count_parameter_measures(
    Solver *solver, const Constraint *choice, uint32_t fn, CandidateTrial *trial
) {
    if (trial->fits && !choice->as.choice.on_value && init_name(solver->bind, choice->as.choice.name) &&
        protocol_requirement(solver->bind, trial->target)) {
        trial->measures[MSF_SEMA_BY_PLAIN]++;
        trial->measures[MSF_SEMA_BY_UNKNOWN]++;
    }
    for (uint32_t i = 0; trial->fits && i + 1 < solver->types[fn].nargs; i++) {
        const SolverType *parameter = &solver->types[follow_bindings(solver, type_arg(solver, fn, i))];
        trial->measures[MSF_SEMA_BY_PLAIN] += parameter->kind == TYPE_VARIABLE;
        if (parameter->kind == TYPE_FUNCTION) {
            trial->measures[MSF_SEMA_BY_EFFECTFUL] +=
                parameter->as.fn.effects ? (uint32_t)__builtin_popcount(parameter->as.fn.effects)
                                         : opt_has(parameter->as.fn.thrown);
        }
    }
}


static bool result_forced_unwrapped(Solver *solver, uint32_t call_res) {
    call_res = follow_bindings(solver, call_res);
    if (solver->types[call_res].kind != TYPE_VARIABLE) {
        return false;
    }
    for (uint32_t solving_at = 0, idx; next_solving(solver, &solving_at, &idx);) {
        const Constraint *con = &solver->constraints[idx];
        if (!con->done && con->kind == CONSTRAINT_UNWRAP && con->as.unwrap.mode == 0 &&
            !(con->node != NONE && optional_pattern(solver->bind, con->node)) &&
            follow_bindings(solver, con->as.unwrap.wrapped) == call_res) {
            return true;
        }
    }
    return false;
}


/*
 * Counts `omitted`: the candidate's parameters that no argument goes to (a default's, a
 * variadic's). Only for a trial that fits with every argument known: one not known yet may fit
 * the other candidate's parameter (`AS(w)`, w a `String(…)` not chosen yet: not `init(_: Sub)`
 * for leaving no default out).
 */
static void count_omitted(
    Solver *solver,
    const Constraint *choice,
    const uint32_t *param_of,
    uint32_t nparams,
    CandidateTrial *trial
) {
    if (!trial->fits || !nparams) {
        return;
    }
    BoolBuf given_to = { 0 };
    if (!bool_buf_reserve(&given_to, nparams, &solver->out_of_memory)) {
        return;
    }
    bool *given_items = bool_buf_data(&given_to);
    memset(given_items, 0, nparams * sizeof *given_items);
    for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
        if (param_of[i] < nparams) {
            given_items[param_of[i]] = true;
        }
    }
    for (uint32_t i = 0; i < nparams; i++) {
        trial->measures[MSF_SEMA_BY_OMITTED] += !given_items[i];
    }
    bool_buf_free(&given_to);
}


/*
 * The trial of a called candidate (its function type `fn`, its parameters params[nparams]): do
 * the arguments' labels go to its parameters (param_of receives the parameter of each argument),
 * do the arguments go there (take_arguments), and does its result go with how the call's result
 * is used (`f(t).0`: a tuple of so many) and with what is expected of it (`expected_result`, when
 * the spec ranks results)? Counts the measures of the arguments and of the parameters. Returns
 * take_arguments's answer: some argument was not taken, and each such only lacks an unwrap.
 */
static bool try_call(
    Solver *solver,
    const Constraint *choice,
    uint32_t fn,
    const MsfSemaParam *params,
    uint32_t nparams,
    U32Buf *param_of,
    uint32_t first_own,
    uint32_t first_constraint,
    uint32_t expected_result,
    CandidateTrial *trial
) {
    Bind *bind = solver->bind;
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    bool function = solver->types[fn].kind == TYPE_FUNCTION;
    trial->labels_fit = function &&
                        match_args(
                            solver, params, nparams, args, choice->as.choice.nargs, param_of,
                            choice->as.choice.is_operator
                        );
    trial->fits = trial->labels_fit;

    const uint32_t *param_of_items = u32_buf_cdata(param_of);
    bool check_literal = choice->as.choice.is_operator &&
                         solver->types[expected_result].kind == TYPE_VARIABLE;
    bool unwrap_fixes_all = take_arguments(
        solver, choice, fn, params, param_of_items, first_own, first_constraint, expected_result,
        check_literal, trial
    );
    if (trial->fits && function &&
        pack_call_shape_mismatch(
            solver, fn, params, nparams, args, choice->as.choice.nargs, param_of_items, NULL, NULL
        )) {
        trial->fits = false;
        trial->labels_fit = false;
    }
    count_parameter_measures(solver, choice, fn, trial);
    count_omitted(solver, choice, param_of_items, nparams, trial);
    for (uint32_t i = 0; trial->fits && i < nparams; i++) {
        trial->measures[MSF_SEMA_BY_VARIADIC] +=
            (params[i].flags & (MSF_SEMA_PARAM_VARIADIC | MSF_SEMA_PARAM_COLLECTED)) != 0;
    }

    const SolverType *call_result = &solver->types[follow_bindings(solver, choice->as.choice.result)];
    if (trial->fits && function && call_result->kind == TYPE_VARIABLE &&
        solver->vars[call_result->as.var.info].elements_used) {
        /* `f(t).0`: a tuple of so many, or not known yet */
        uint32_t result_index = solver->types[fn].nargs - 1;
        const SolverType *result =
            &solver->types[follow_bindings(solver, type_arg(solver, fn, result_index))];
        trial->fits = result->kind == TYPE_VARIABLE ||
                      (result->kind == TYPE_TUPLE &&
                       result->nargs >= solver->vars[call_result->as.var.info].elements_used);
    }
    if (trial->fits && function && result_forced_unwrapped(solver, choice->as.choice.result)) {
        uint32_t ret = follow_bindings(solver, type_arg(solver, fn, solver->types[fn].nargs - 1));
        const SolverType *rt = &solver->types[ret];
        if (rt->kind != TYPE_VARIABLE && rt->kind != TYPE_ERROR && rt->kind != TYPE_OPTIONAL &&
            !written_optional(solver, rt)) {
            trial->result_fits = false;
        }
    }
    /* what the result is expected to be (`let r: String = f(…)`: a result no String) */
    if (trial->fits && function && (bind->rules->rank & MSF_SEMA_RANK_RESULTS) &&
        solver->types[expected_result].kind != TYPE_VARIABLE) {
        int rc = candidate_result_converts(
            solver, choice->as.choice.result, type_arg(solver, fn, solver->types[fn].nargs - 1),
            expected_result
        );
        if (rc == CONVERTS_LIMIT) {
            trial->hit_limit = true;
        } else if (rc == 0) {
            trial->result_fits = false;
        }
    }
    return unwrap_fixes_all;
}


/*
 * The trial of a candidate not called, whose value (of type `fn`) is the choice's result (`let g:
 * (Int) -> Int = f`). Its labels fit. Its result fits when nothing known is expected
 * (`expected_result` a variable), when the spec ranks no results, or when its value converts to
 * the type expected. It counts `unapplied` when it is a function (`a.count`: a method's, not
 * called), and `plain` for its function's generic parameters. It fits unless the expected
 * function's parameters surely lack its own constraints (candidate_unapplied_bounds_met).
 */
static void try_value(
    Solver *solver,
    const Constraint *choice,
    uint32_t fn,
    const MsfSemaParam *params,
    uint32_t nparams,
    uint32_t expected_result,
    CandidateTrial *trial
) {
    Bind *bind = solver->bind;
    trial->labels_fit = true;
    trial->result_fits = true;
    if (solver->types[expected_result].kind != TYPE_VARIABLE &&
        (bind->rules->rank & MSF_SEMA_RANK_RESULTS)) {
        int rc = candidate_result_converts(solver, choice->as.choice.result, fn, expected_result);
        if (rc == CONVERTS_LIMIT) {
            trial->hit_limit = true;
        } else if (rc == 0) {
            trial->result_fits = false;
        }
    }
    trial->measures[MSF_SEMA_BY_UNAPPLIED] = solver->types[fn].kind == TYPE_FUNCTION;
    trial->fits = candidate_unapplied_bounds_met(solver, fn, expected_result);
    for (uint32_t i = 0;
         trial->fits && solver->types[fn].kind == TYPE_FUNCTION && i + 1 < solver->types[fn].nargs;
         i++) {
        trial->measures[MSF_SEMA_BY_PLAIN] +=
            solver->types[follow_bindings(solver, type_arg(solver, fn, i))].kind == TYPE_VARIABLE;
        if (i < nparams && params[i].label != MSF_SEMA_NO_NAME) {
            trial->measures[MSF_SEMA_BY_EXACT]++;
        }
    }
}


/*
 * Checks, while the trial fits, the requirements of the candidate's declaration: its `where A ==
 * B` hold on the base (target_equates_hold); the base does not surely lack the protocol the
 * candidate is a member of, nor what its extension requires of `Self`; and, for a call whose
 * labels fit, the arguments meet what it requires of its own type parameters (candidate_own_bounds_met),
 * what its extension requires of its type's (candidate_conditions_met), and, where a parameter is
 * its protocol's `Self`, that protocol. Any of them failing makes the trial unfit. When the reason
 * is a type that lacks a protocol, trial->unmet says which (unmet_requirement's diagnostic).
 */
static void check_requirements(
    Solver *solver,
    const Constraint *choice,
    uint32_t target,
    uint32_t base,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    CandidateTrial *trial
) {
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    Lacking lacking = { .known = false };
    bool self_lacks = false;
    MatchResult eq_hold = trial->fits ? target_equates_hold(solver, target, base) : MATCH_FAIL;
    if (eq_hold == MATCH_LIMIT) {
        trial->hit_limit = true;
    }
    bool eq_ok = eq_hold != MATCH_FAIL;
    bool owner_lacked =
        trial->fits && eq_ok &&
        candidate_base_lacks_owner(solver, base, choice->node, trial->owner_name, &lacking);
    bool conditions_lacked =
        trial->fits && eq_ok && candidate_base_lacks_conditions(solver, target, base, choice->node);
    trial->fits = trial->fits && eq_ok && /* `where A == B` */
                  !owner_lacked && !conditions_lacked;

    if (trial->fits && choice->as.choice.call && trial->labels_fit) { /* `where A: P`; `Self: P` */
        bool own_met =
            candidate_own_bounds_met(solver, target, params, param_of, args, choice->as.choice.nargs);
        bool met = own_met &&
                   candidate_conditions_met(
                       solver, target, params, param_of, args, choice->as.choice.nargs, trial
                   );
        trial->unmet = own_met && !met;
        self_lacks = met &&
                     candidate_self_argument_lacks_owner(
                         solver, trial->owner_name, params, param_of, args,
                         choice->as.choice.nargs, &lacking
                     );
        trial->fits = met && !self_lacks;
    }

    if ((owner_lacked || self_lacks) && lacking.known) { /* `K? != K?`: Equatable's, its K not */
        trial->unmet = true;
        trial->unmet_type = lacking.type, trial->unmet_bound = lacking.bound;
    }
}


/*
 * Tries candidate `candidate` of the choice: makes its type (target_type), binds for the trial
 * the variables its own `where A == B` make types (candidate_bind_equated), checks the call's
 * arguments against its parameters (try_call) or, not called, its value against `expected_result`,
 * the type expected of the choice's result, a variable when none is (try_value), then its
 * declaration's requirements (check_requirements). A trial that does not fit is fixable_by_unwrap
 * when its labels fit, each argument it does not take only lacks an unwrap, and its `where A == B`
 * hold.
 *
 * The entire candidate evaluation runs inside a `SolverTrial` and is discarded before returning:
 * every solver allocation, constraint, pre-trial mutation, node/decl cache write, and side channel
 * (`callee_*`, `trying_at`, `guessing`) is restored atomically.
 */
CandidateTrial
try_candidate(Solver *solver, const Constraint *choice, uint32_t candidate, uint32_t expected_result) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    if (solver_oom(solver)) {
        return (CandidateTrial){ 0 };
    }
    SolverTrial scope;
    if (!solver_trial_begin(solver, &scope)) {
        return (CandidateTrial){ 0 };
    }
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    uint32_t target = solver->candidates[choice->as.choice.candidates + candidate],
             base = candidate_base(solver, choice, candidate);
    uint32_t fn = follow_bindings(
        solver, target_type(solver, target, base, choice->as.choice.call, choice->node, &params)
    );
    candidate_bind_equated(solver, scope.nconstraints);

    const MsfSemaParam *param_items = param_buf_cdata(&params);
    CandidateTrial trial = declared_trial(solver, target, base);
    bool unwrap_fixes_all = false;
    if (choice->as.choice.call) {
        unwrap_fixes_all = try_call(
            solver, choice, fn, param_items, params.count, &param_of, scope.ntypes,
            scope.nconstraints, expected_result, &trial
        );
    } else {
        try_value(solver, choice, fn, param_items, params.count, expected_result, &trial);
    }
    check_requirements(
        solver, choice, target, base, param_items, u32_buf_cdata(&param_of), &trial
    );
    if (trial.fits) {
        for (uint32_t i = 0; i < solver->ncallee; i++) {
            if (!solver->callee[i].own) {
                continue;
            }
            trial.total_own_params++;
            uint32_t resolved = follow_bindings(solver, solver->callee[i].type);
            if (solver->types[resolved].kind == TYPE_VARIABLE) {
                trial.unbound_own_params++;
            }
        }
    }
    trial.fixable_by_unwrap = !trial.fits && choice->as.choice.call && trial.labels_fit &&
                              unwrap_fixes_all && target_equates_hold(solver, target, base) == MATCH_OK;

    u32_buf_free(&param_of);
    param_buf_free(&params);
    solver_trial_discard(solver, &scope);
    return trial;
}
