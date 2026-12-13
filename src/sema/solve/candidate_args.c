/*
 * candidate_args.c
 *
 * Pre-stepped argument/closure preview (`type_if_stepped`, `candidate_closure_given_params`,
 * `literal_defaults_meet`), tentative argument-fixed type extraction (`candidate_fixed_by_argument`,
 * `candidate_converts_when_fixed`, `candidate_bind_equated`), and early argument rejection filters
 * (contextual members, nested literals, closure effects, static/instance level, and `inout`).
 *
 * Core question: before stepping downstream constraints, what type does a closure or operator
 * argument preview to against this candidate's parameter, and does any structural filter reject it?
 */
#include "candidate_internal.h"


/* ── Type parameters an argument fixes ─────────────────────────────────── */

/*
 * The type parameters a taken argument fixes: wherever `param` has an unbound variable of the
 * candidate's own (one made at or after `first_own`, the trial's first type) and `have` a known
 * type, at the same place of one shape (`T?` of `O??`: T is `O?`). Each such pair is appended to
 * vars and types. Past TYPE_DEPTH_LIMIT: none.
 */
void candidate_fixed_by_argument(
    Solver *solver,
    uint32_t have,
    uint32_t param,
    uint32_t first_own,
    U32Buf *vars,
    U32Buf *types,
    int depth
) {
    have = follow_bindings(solver, have), param = follow_bindings(solver, param);
    const SolverType *given = &solver->types[have], *place = &solver->types[param];
    if (depth > TYPE_DEPTH_LIMIT || given->kind == TYPE_VARIABLE || given->kind == TYPE_ERROR) {
        return;
    }
    if (place->kind == TYPE_VARIABLE) {
        if (param < first_own) {
            return;
        }
        if (u32_buf_push(vars, param, &solver->out_of_memory)) {
            if (!u32_buf_push(types, have, &solver->out_of_memory)) {
                vars->count--;
            }
        }
        return;
    }
    if (given->kind != place->kind || given->nargs != place->nargs ||
        (given->kind != TYPE_FUNCTION && given->name != place->name)) {
        return; /* (a function's name is its shape: a closure's has none) */
    }

    for (uint32_t i = 0; i < given->nargs; i++) {
        candidate_fixed_by_argument(
            solver, type_arg(solver, have, i), type_arg(solver, param, i), first_own, vars, types,
            depth + 1
        );
    }
}


/*
 * Does the argument convert to its parameter once the type parameters the arguments before it
 * fixed (candidate_fixed_by_argument) are what they were fixed to (`a.first ?? nil`: `nil` where
 * `T` is, T the `O?` that `a.first` made it)? Only what is known answers: ARGUMENT_FITS, else
 * ARGUMENT_NOT_KNOWN (those types may still turn out other: `T` of a `Derived` and a `Base`).
 * With no result context for an operator, a literal that cannot take or convert to the fixed
 * type can rule out a candidate. The tentative bindings are rolled back after these checks.
 */
ArgumentFit candidate_converts_when_fixed(
    Solver *solver,
    uint32_t arg,
    uint32_t param,
    int32_t rule,
    const uint32_t *vars,
    const uint32_t *types,
    uint32_t nfixed,
    bool check_literal,
    uint32_t arg_node
) {
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        return ARGUMENT_NOT_KNOWN;
    }
    for (uint32_t i = 0; i < nfixed; i++) {
        if (solver->types[vars[i]].kind == TYPE_VARIABLE &&
            solver->types[vars[i]].as.var.binding == NONE) {
            SOLVER_SET_TYPE_U32(solver, vars[i], as.var.binding, types[i]);
        }
    }
    int converts = converts_to(solver, arg, param, rule, 0);
    uint32_t have = follow_bindings(solver, arg);
    OptIndex literal = type_lit_of(solver, &solver->types[have]);
    bool unfit = false;
    if (check_literal && converts <= 0 && opt_has(literal) &&
        literal_fits(solver, have, param, arg_node, 0) == LITERAL_NO) {
        const MsfSemaLiteral *literal_rule = &solver->bind->rules->literals[opt_get(literal)];
        uint32_t name = literal_type_name(solver->bind, literal_rule);
        if (name != MSF_SEMA_NO_NAME) {
            uint32_t default_type = make_type(solver, TYPE_NOMINAL, name, NULL, 0);
            unfit = converts_to(solver, default_type, param, rule, 0) == 0;
        }
    }
    solver_trial_discard(solver, &trial);
    if (unfit) {
        return ARGUMENT_UNFIT;
    }
    if (converts == CONVERTS_LIMIT) {
        return ARGUMENT_LIMIT;
    }
    return converts > 0 ? ARGUMENT_FITS : ARGUMENT_NOT_KNOWN;
}


/*
 * Is the variable anywhere in the type (an occurs check)? Past TYPE_DEPTH_LIMIT the answer is
 * yes, so that a variable is never bound to a type it may be part of. (uninferred.c mentions
 * answers no there: it asks for another reason.)
 */
bool candidate_mentions_variable(Solver *solver, uint32_t type, uint32_t variable, int depth) {
    type = follow_bindings(solver, type);
    if (type == variable || depth > TYPE_DEPTH_LIMIT) {
        return true;
    }
    for (uint32_t i = 0; i < solver->types[type].nargs; i++) {
        if (candidate_mentions_variable(solver, type_arg(solver, type, i), variable, depth + 1)) {
            return true;
        }
    }
    return false;
}


/*
 * Binds, for a trial, the variables of the candidate's own requirements that a type parameter is
 * a type (`init<V>(format: Format) where Format == Style<V>`): each CONSTRAINT_EQUAL target_type
 * made, from constraint `first_constraint` on, between a variable and a type that does not
 * contain it. The variable is bound to that type as the call will have it once chosen: an
 * argument then goes to that type, not to any. All bindings are trail-logged and automatically
 * unwound when the enclosing `SolverTrial` is discarded.
 */
void candidate_bind_equated(Solver *solver, uint32_t first_constraint) {
    for (uint32_t i = first_constraint; i < solver->nconstraints; i++) {
        const Constraint *equal = &solver->constraints[i];
        if (equal->kind != CONSTRAINT_EQUAL || equal->done) {
            continue;
        }
        uint32_t left = follow_bindings(solver, equal->as.equal.lhs),
                 right = follow_bindings(solver, equal->as.equal.rhs);
        bool left_variable = solver->types[left].kind == TYPE_VARIABLE,
             right_variable = solver->types[right].kind == TYPE_VARIABLE;
        if (left_variable == right_variable) {
            continue;
        }
        uint32_t variable = left_variable ? left : right, type = left_variable ? right : left;
        if (candidate_mentions_variable(solver, type, variable, 0)) {
            continue;
        }
        SOLVER_SET_TYPE_U32(solver, variable, as.var.binding, type);
    }
}


/* ── A variable's type before it is stepped ────────────────────────────── */

/*
 * A variable's type as the constraints that define it would give it, where what they are made of
 * is known by now: the one conversion into it, or the one member not called (`x.first`) whose
 * result it is, chosen among the candidates its base type has (a nested, forced choose). An
 * optional whose wrapped type is still a variable (`x > 0 ? x : nil`, its join bound to `nil`'s
 * optional while `x`'s conversion waits) likewise resolves through the one pending conversion
 * into it. Nothing is stepped and nothing stays bound; the types the nested choice makes stay.
 * Returns NONE when it is not known, when more than one constraint defines it, or past
 * CHAIN_LIMIT definitions; any other type that is no variable is its own answer.
 */
static uint32_t type_if_stepped(Solver *solver, uint32_t type, int depth) {
    type = follow_bindings(solver, type);
    if (solver->types[type].kind != TYPE_VARIABLE) {
        if (solver->types[type].kind == TYPE_OPTIONAL && depth < CHAIN_LIMIT) {
            uint32_t wrapped = follow_bindings(solver, type_arg(solver, type, 0));
            if (solver->types[wrapped].kind == TYPE_VARIABLE) {
                const Constraint *definer = NULL;
                for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
                    const Constraint *constraint = &solver->constraints[i];
                    if (constraint->done || constraint->kind != CONSTRAINT_CONVERT ||
                        constraint->as.convert.want == NONE ||
                        follow_bindings(solver, constraint->as.convert.want) != type) {
                        continue;
                    }
                    if (definer) {
                        return type;
                    }
                    definer = constraint;
                }
                if (definer) {
                    uint32_t source = type_if_stepped(solver, definer->as.convert.have, depth + 1);
                    if (source != NONE && fully_known(solver, source, 0)) {
                        return solver->types[source].kind == TYPE_OPTIONAL ? source
                                                                           : make_optional(solver, source);
                    }
                }
            }
        }
        return type;
    }

    const Constraint *definer = NULL;
    for (uint32_t solving_at = 0, i; depth < CHAIN_LIMIT && next_solving(solver, &solving_at, &i);) {
        const Constraint *constraint = &solver->constraints[i];
        bool conversion_into = constraint->kind == CONSTRAINT_CONVERT &&
                               constraint->as.convert.want != NONE &&
                               follow_bindings(solver, constraint->as.convert.want) == type;
        bool member_result = constraint->kind == CONSTRAINT_MEMBER && !constraint->as.member.call &&
                             constraint->as.member.name != MSF_SEMA_NO_NAME &&
                             constraint->as.member.result != NONE &&
                             follow_bindings(solver, constraint->as.member.result) == type;
        if (constraint->done || !(conversion_into || member_result)) {
            continue;
        }
        if (definer) {
            return NONE;
        }
        definer = constraint;
    }
    if (!definer) {
        return NONE;
    }

    if (definer->kind == CONSTRAINT_CONVERT) {
        return type_if_stepped(solver, definer->as.convert.have, depth + 1);
    }
    uint32_t source = type_if_stepped(solver, definer->as.member.base, depth + 1);
    if (source == NONE || !fully_known(solver, source, 0)) {
        return NONE;
    }

    U32Buf targets = { 0 };
    bool open, on_type;
    uint32_t count = members_on(
        solver, source, definer->as.member.name, definer->node, &targets, &open, &on_type
    );
    if (!count || open || on_type) {
        u32_buf_free(&targets);
        return NONE;
    }
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        u32_buf_free(&targets);
        return NONE;
    }
    Constraint lookup = { .kind = CONSTRAINT_CHOICE,
                          .node = definer->node,
                          .as.choice = { .base = source,
                                         .result = new_variable(solver),
                                         .name = definer->as.member.name,
                                         .ncandidates = count } };
    lookup.as.choice.candidates = store_candidates(solver, u32_buf_cdata(&targets), NULL, count);
    u32_buf_free(&targets);
    if (solver->out_of_memory) { /* the candidates not kept */
        solver_trial_discard(solver, &trial);
        return NONE;
    }
    uint32_t chosen_type;
    Choice outcome;
    uint32_t chosen =
        choose(solver, &lookup, true, &chosen_type, NULL, NULL, &outcome, NULL, NULL);
    if (chosen == NONE || outcome != CHOICE_ONE) {
        solver_trial_discard(solver, &trial);
        return NONE;
    }
    uint32_t resolved = follow_bindings(solver, chosen_type);
    solver->ncandidates = trial.ncandidates;
    solver_trial_commit(solver, &trial);
    return resolved;
}


/*
 * The default type of the literals a variable stands for, when no other type is known of it: the
 * variable of a literal, or one only literals of one rule convert into (`[1, 2]`'s element), the
 * type their rule names (Int), as swiftc tries it when nothing else binds it. NONE: not such a
 * variable, literals of rules that differ (`[1, 2.5]`), or a rule whose type has no name. The type
 * returned is made anew on each call.
 */
uint32_t candidate_unplaced_literal_default(Solver *solver, uint32_t type) {
    Bind *bind = solver->bind;
    type = follow_bindings(solver, type);
    OptIndex lit_of =
        solver->types[type].kind == TYPE_VARIABLE ? solver->vars[solver->types[type].as.var.info].lit_of : OPT_NONE;
    for (uint32_t solving_at = 0, i; !opt_has(lit_of) && solver->types[type].kind == TYPE_VARIABLE &&
                                     next_solving(solver, &solving_at, &i);) {
        /* `[1, 2]`'s element: the literals going into it, all of one rule, nothing else */
        const Constraint *into = &solver->constraints[i];
        if (into->done || into->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, into->as.convert.want) != type) {
            continue;
        }
        const SolverType *from = &solver->types[follow_bindings(solver, into->as.convert.have)];
        if (from->kind != TYPE_VARIABLE || !opt_has(solver->vars[from->as.var.info].lit_of)) {
            return NONE;
        }
        lit_of = solver->vars[from->as.var.info].lit_of;
    }
    if (!opt_has(lit_of)) {
        return NONE;
    }

    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *into = &solver->constraints[i];
        if (!into->done && into->kind == CONSTRAINT_CONVERT &&
            follow_bindings(solver, into->as.convert.want) == type &&
            !opt_eq(
                type_lit_of(solver, &solver->types[follow_bindings(solver, into->as.convert.have)]), lit_of
            )) {
            return NONE; /* (literals of rules that differ: `[1, 2.5]`) */
        }
    }

    const MsfSemaLiteral *rule = &bind->rules->literals[opt_get(lit_of)];
    uint32_t name = literal_type_name(bind, rule);
    return name == MSF_SEMA_NO_NAME ? NONE : make_type(solver, TYPE_NOMINAL, name, NULL, 0);
}


/*
 * Does each literal argument that no place gives a type, going where the candidate has its own
 * type parameter, meet that parameter's constraints as its default type (`Double(exactly: 5)`:
 * Int, a BinaryInteger, not a BinaryFloatingPoint)? True also when the candidate's signature is
 * not known or the arguments do not go to its parameters. Each default type is made anew (the
 * types are not taken back).
 */
bool literal_defaults_meet(Solver *solver, const Constraint *choice, uint32_t target) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    if (target == MSF_SEMA_OUTSIDE || !target_signature(bind, target, &params) ||
        !match_args(
            solver, param_buf_cdata(&params), params.count, args, choice->as.choice.nargs,
            &param_of, choice->as.choice.is_operator
        )) {
        param_buf_free(&params);
        u32_buf_free(&param_of);
        return true;
    }

    const MsfSemaParam *param_items = param_buf_cdata(&params);
    const uint32_t *param_of_items = u32_buf_cdata(&param_of);
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        param_buf_free(&params);
        u32_buf_free(&param_of);
        return true;
    }
    bool met = true;
    CondBuf cond_buf = { 0 };
    uint32_t count = target_own_conditions(bind, target, &cond_buf);
    const MsfSemaCondition *conditions = cond_buf_cdata(&cond_buf);
    for (uint32_t i = 0; i < choice->as.choice.nargs && met; i++) {
        MsfSemaTy param =
            msf_sema_ty_peel_optionals(bind->out->tyargs, param_items[param_of_items[i]].type, NULL, NULL);
        uint32_t default_type = param.kind == MSF_SEMA_TY_GENERIC_PARAM && !param.nargs
                                    ? candidate_unplaced_literal_default(solver, args[i].t)
                                    : NONE;
        for (uint32_t k = 0; default_type != NONE && k < count && met; k++) {
            if (conditions[k].name == param.name &&
                candidate_type_meets_name(solver, default_type, conditions[k].bound, 0, false, NULL) ==
                    MEETS_SURELY_NOT) {
                met = false;
            }
        }
    }
    cond_buf_free(&cond_buf);
    solver_trial_discard(solver, &trial);
    param_buf_free(&params);
    u32_buf_free(&param_of);
    return met;
}


/*
 * An argument that is the result of an operator on two literals not chosen yet (`1...10`), going
 * where the parameter is a named type with arguments (`Range<Int>`): does the candidate surely not
 * take it? It does not when the operator's candidates on its literals' default type (Int), each of
 * two operands and each known to make a named generic type, make none of the parameter's type
 * (`...` makes a ClosedRange). What the literals themselves may be is literal_fits's question.
 * The lookup's type arguments are let go of afterwards; the metatype it makes is not.
 */
bool candidate_operator_result_unfit(Solver *solver, uint32_t have, uint32_t param) {
    Bind *bind = solver->bind;
    const SolverType *wanted = &solver->types[follow_bindings(solver, param)];
    have = follow_bindings(solver, have);
    if (solver->types[have].kind != TYPE_VARIABLE || !solver->vars[solver->types[have].as.var.info].of_literals ||
        wanted->kind != TYPE_NOMINAL) {
        return false;
    }
    const Constraint *operator_call = operator_made(solver, have);
    uint32_t op_args = NONE;
    uint32_t op_nargs = operator_call ? constraint_call_args(operator_call, &op_args) : 0;
    uint32_t op_name = operator_call ? constraint_name(operator_call) : MSF_SEMA_NO_NAME;
    if (!operator_call || op_nargs != 2 || op_name == MSF_SEMA_NO_NAME) {
        return false;
    }

    uint32_t default_type = NONE;
    for (uint32_t i = 0; i < 2 && default_type == NONE; i++) {
        default_type = candidate_unplaced_literal_default(solver, solver->call_args[op_args + i].t);
    }
    if (default_type == NONE) {
        return false;
    }

    uint32_t default_metatype = make_type(solver, TYPE_METATYPE, 0, &default_type, 1);
    U32Buf targets = { 0 };
    bool open = false, meta = false;
    uint32_t count =
        members_on(solver, default_metatype, op_name, operator_call->node, &targets, &open, &meta);
    if (open || !count || solver->out_of_memory) {
        u32_buf_free(&targets);
        return false;
    }

    size_t tyargs_before = bind->out->ntyargs;
    bool makes = false, known = true;
    const uint32_t *target_items = u32_buf_cdata(&targets);
    ParamBuf operands = { 0 };
    for (uint32_t k = 0; k < count && !makes && known; k++) {
        if (target_items[k] == MSF_SEMA_OUTSIDE ||
            !target_signature(bind, target_items[k], &operands) || operands.count != 2) {
            continue; /* (not of two operands: `1...`, `...1`) */
        }
        /* (a function's: its result) */
        MsfSemaTy result = ty_of_target(bind, solver->chains, target_items[k], 1);
        /* (`Self`, `Int`: the literals' own) */
        known = result.kind == MSF_SEMA_TY_NOMINAL && result.nargs;
        makes = known && result.name == wanted->name;
    }
    param_buf_free(&operands);
    u32_buf_free(&targets);
    bind->out->ntyargs = tyargs_before; /* (read for this only) */
    return known && !makes;
}


/*
 * A closure argument whose parameters' types are not known (`{ x in x.first }`), going where a
 * function whose parameters' types are known is (`(Int) -> S`): the function type it would have
 * with the parameters the place gives it, its result what its body comes to then
 * (type_if_stepped). A place's parameter that only literals go into counts as their default type
 * (`[1, 2].flatMap { x in x }`: x an Int). The closure's parameters are bound only while its
 * result is looked up. NONE: not such a closure, or its result is not known so. The function type
 * returned is new, with the closure's own marks, effects and thrown type.
 */
uint32_t candidate_closure_given_params(Solver *solver, uint32_t given, uint32_t place) {
    given = follow_bindings(solver, given), place = follow_bindings(solver, place);
    /* (the types grow while the result is looked up: no pointer into them is kept across it) */
    const uint32_t count = solver->types[given].nargs;
    if (solver->types[given].kind != TYPE_FUNCTION || solver->types[place].kind != TYPE_FUNCTION ||
        solver->types[place].nargs != count || !count ||
        solver->types[follow_bindings(solver, type_arg(solver, given, count - 1))].kind !=
            TYPE_VARIABLE) {
        return NONE;
    }

    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        return NONE;
    }

    U32Buf bound_params = { 0 };
    bool known = true;
    for (uint32_t i = 0; i + 1 < count && known; i++) {
        uint32_t closure_param = follow_bindings(solver, type_arg(solver, given, i)),
                 place_param = follow_bindings(solver, type_arg(solver, place, i));
        uint32_t literal_default =
            fully_known(solver, place_param, 0)
                ? NONE
                : candidate_unplaced_literal_default(solver, place_param);
        if (literal_default != NONE) { /* `[1, 2].flatMap { x in x }`: x an Int (its result one too) */
            place_param = literal_default;
        }
        known = solver->types[closure_param].kind == TYPE_VARIABLE &&
                fully_known(solver, place_param, 0);
        if (known) {
            if (!u32_buf_push(&bound_params, closure_param, &solver->out_of_memory)) {
                known = false;
                break;
            }
            SOLVER_SET_TYPE_U32(solver, closure_param, as.var.binding, place_param);
        }
    }
    uint32_t result = known && bound_params.count + 1 == count
                          ? type_if_stepped(solver, type_arg(solver, given, count - 1), 0)
                          : NONE;
    const uint32_t *bound_items = u32_buf_cdata(&bound_params);
    for (uint32_t i = 0; i < bound_params.count; i++) {
        SOLVER_SET_TYPE_U32(solver, bound_items[i], as.var.binding, NONE);
    }
    u32_buf_free(&bound_params);
    if (result == NONE || !fully_known(solver, result, 0)) { /* (known without the bindings) */
        solver_trial_discard(solver, &trial);
        return NONE;
    }

    U32Buf parts = { 0 };
    if (!u32_buf_reserve(&parts, count, &solver->out_of_memory)) {
        solver_trial_discard(solver, &trial);
        return NONE;
    }
    uint32_t *part_items = u32_buf_data(&parts);
    for (uint32_t i = 0; i + 1 < count; i++) {
        part_items[i] = type_arg(solver, place, i);
    }
    part_items[count - 1] = result;
    uint32_t function = make_type(solver, TYPE_FUNCTION, 0, part_items, count);
    u32_buf_free(&parts);
    if (function == solver->error_type) {
        solver_trial_discard(solver, &trial);
        return NONE;
    }
    uint32_t parts_at = solver->types[function].args;
    solver->types[function] = solver->types[given]; /* its marks, effects, what it throws */
    solver->types[function].args = parts_at;
    solver_trial_commit(solver, &trial);
    return function;
}


/* ── Arguments a candidate does not take ───────────────────────────────── */

/*
 * Is the variable `type` the place of a contextual member at `leaf` whose lookup is not stepped
 * yet (its CONSTRAINT_IMPLICIT_MEMBER not done: `.dogu` alone, not `.a.b`)? The first such
 * constraint at the leaf answers.
 */
static const Constraint *implicit_place_pending(Solver *solver, uint32_t leaf, uint32_t type) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *other = &solver->constraints[i];
        if (other->kind == CONSTRAINT_IMPLICIT_MEMBER && !other->done && other->node == leaf) {
            return follow_bindings(solver, other->as.implicit_member.place) == type ? other : NULL;
        }
    }
    return NULL;
}


/*
 * A known contextual type must supply a callable member whose own arguments fit.
 * Trial the inner call before committing the outer overload's contextual type.
 */
static bool contextual_call_may_fit(
    Solver *solver, const Constraint *member, uint32_t metatype, uint32_t expected,
    const U32Buf *targets, uint32_t count
) {
    const uint32_t stored = store_candidates(solver, u32_buf_cdata(targets), NULL, count);
    if (solver->out_of_memory) {
        return true;
    }
    Constraint choice = {
        .kind = CONSTRAINT_CHOICE,
        .node = member->node,
        .as.choice = { .base = bare_generic(solver, metatype),
                       .result = member->as.implicit_member.result,
                       .name = member->as.implicit_member.name,
                       .args = member->as.implicit_member.args,
                       .nargs = member->as.implicit_member.nargs,
                       .candidates = stored, .ncandidates = count, .call = true }
    };
    for (uint32_t i = 0; i < count; i++) {
        CandidateTrial trial = try_candidate(solver, &choice, i, expected);
        if ((trial.fits && trial.result_fits) || trial.hit_limit) {
            return true;
        }
    }
    return false;
}

/*
 * An argument that is a contextual member alone (`.dogu`, `.make(n: 1)`), not looked up yet, its
 * place the parameter: does the parameter's type, known, have no member of its name (an optional:
 * nor what it wraps)? Then the candidate does not take it (`f[.dogu]`: not `subscript(_:
 * Index)`). A parameter not known yet may have it: false.
 */
bool candidate_contextual_member_unfit(Solver *solver, const ConstraintArg *arg, uint32_t param) {
    Bind *bind = solver->bind;
    uint32_t have = follow_bindings(solver, arg->t);
    if (arg->node == NONE || solver->types[have].kind != TYPE_VARIABLE) {
        return false;
    }
    const MsfParserNode *at = node(bind, arg->node);
    bool chain = at->kind != MSF_PARSER_LEAF &&
                 node_has_kind_flag(bind, at->kind, MSF_SEMA_NK_CHAIN);
    uint32_t leaf = contextual_leaf(bind, chain ? kid(bind, at, 0) : arg->node), name;
    const Constraint *pending;
    if (leaf == UINT32_MAX || !member_name_leaf(bind, leaf, &name) ||
        !(pending = implicit_place_pending(solver, leaf, have))) {
        return false;
    }
    Constraint member = *pending;

    for (uint32_t type = follow_bindings(solver, param);;
         type = follow_bindings(solver, type_arg(solver, type, 0))) {
        uint8_t kind = solver->types[type].kind;
        if (kind != TYPE_NOMINAL && kind != TYPE_OPTIONAL && kind != TYPE_EXISTENTIAL) {
            return false; /* not known yet, a parameter: it may have it */
        }
        uint32_t metatype = make_type(solver, TYPE_METATYPE, 0, &type, 1);
        U32Buf targets = { 0 };
        bool open, meta;
        uint32_t count = members_on(solver, metatype, name, leaf, &targets, &open, &meta);
        bool has = open || count != 0;
        if (!open && meta && count && member.as.implicit_member.call &&
            fully_known(solver, type, 0)) {
            has = contextual_call_may_fit(solver, &member, metatype, param, &targets, count);
        }
        u32_buf_free(&targets);
        if (has) {
            return false;
        }
        if (kind != TYPE_OPTIONAL) {
            return true;
        }
    }
}


/*
 * An argument that is a contextual member alone, not looked up yet, going where the parameter is
 * an optional: is it one of the wrapped type, wrapped (`exact`, as candidate_wraps_into), rather
 * than one of the optional's own (`.none`)? It is when the optional has no member of its name (`x
 * ?? .green` of `(T?, () -> T?)`: `.green` a T, wrapped), or may have more than are known.
 */
bool candidate_contextual_member_wraps(Solver *solver, const ConstraintArg *arg, uint32_t param) {
    Bind *bind = solver->bind;
    uint32_t have = follow_bindings(solver, arg->t), optional = follow_bindings(solver, param);
    if (arg->node == NONE || solver->types[have].kind != TYPE_VARIABLE ||
        solver->types[optional].kind != TYPE_OPTIONAL) {
        return false;
    }
    const MsfParserNode *at = node(bind, arg->node);
    bool chain = at->kind != MSF_PARSER_LEAF &&
                 node_has_kind_flag(bind, at->kind, MSF_SEMA_NK_CHAIN);
    uint32_t leaf = contextual_leaf(bind, chain ? kid(bind, at, 0) : arg->node), name;
    if (leaf == UINT32_MAX || !member_name_leaf(bind, leaf, &name) ||
        !implicit_place_pending(solver, leaf, have)) {
        return false;
    }

    U32Buf targets = { 0 };
    bool open, meta;
    uint32_t on_optional = make_type(solver, TYPE_METATYPE, 0, &optional, 1);
    bool wraps = !members_on(solver, on_optional, name, leaf, &targets, &open, &meta) || open;
    u32_buf_free(&targets);
    return wraps;
}


/*
 * Does a literal inside the argument's type (`["a"]`: an Array of a literal; `Optional(1)`) go
 * where the parameter's type, part by part, has a type it surely cannot be (`[Int]`, `Bool?`)?
 * Then the candidate does not take the argument. An argument that is itself a literal is
 * literal_fits's question; past NESTED_CHECK_LIMIT: no.
 */
bool candidate_nested_literal_unfit(Solver *solver, uint32_t have, uint32_t param, int depth) {
    have = follow_bindings(solver, have), param = follow_bindings(solver, param);
    const SolverType *given = &solver->types[have], *wanted = &solver->types[param];
    if (depth > NESTED_CHECK_LIMIT ||
        (depth == 0 && given->kind == TYPE_VARIABLE && opt_has(solver->vars[given->as.var.info].lit_of))) {
        return false; /* (the argument itself a literal: literal_fits says) */
    }

    if (given->kind == TYPE_VARIABLE &&
        (wanted->kind == TYPE_METATYPE || wanted->kind == TYPE_FUNCTION)) {
        /* `Optional(1)` where an `Any.Type?` is: no literal makes a metatype or a function (nor
           does what only literals go into) */
        return opt_has(solver->vars[given->as.var.info].lit_of) ||
               candidate_unplaced_literal_default(solver, have) != NONE;
    }
    if (given->kind == TYPE_VARIABLE) {
        if (wanted->kind != TYPE_NOMINAL || !fully_known(solver, param, 0)) {
            return false;
        }
        if (opt_has(solver->vars[given->as.var.info].lit_of)) {
            return !literal_may_take(solver, have, param);
        }
        /* a collection literal's element (`["a"]`): the literals converting into it */
        for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
            const Constraint *into = &solver->constraints[i];
            uint32_t value = into->kind == CONSTRAINT_CONVERT && !into->done &&
                                     follow_bindings(solver, into->as.convert.want) == have
                                 ? follow_bindings(solver, into->as.convert.have)
                                 : NONE;
            if (value != NONE && solver->types[value].kind == TYPE_VARIABLE &&
                opt_has(solver->vars[solver->types[value].as.var.info].lit_of) && !literal_may_take(solver, value, param)) {
                return true;
            }
        }
        return false;
    }

    if (given->kind != wanted->kind || given->nargs != wanted->nargs ||
        (given->kind == TYPE_NOMINAL && given->name != wanted->name)) {
        return false;
    }
    if (given->kind != TYPE_NOMINAL && given->kind != TYPE_OPTIONAL) {
        return false;
    }
    for (uint32_t i = 0; i < given->nargs; i++) {
        if (candidate_nested_literal_unfit(
                solver, type_arg(solver, have, i), type_arg(solver, param, i), depth + 1
            )) {
            return true;
        }
    }
    return false;
}


/*
 * Is the argument a closure doing an effect (an `effect` rule's: a `try` not handled under it,
 * `throws` in its head) that the parameter's function type, its effects written, does not have
 * (`Task { try f() }` where `() async -> Success` is)? A closure's effects are its words' and its
 * body's, so the candidate does not take it.
 */
bool candidate_closure_exceeds(Solver *solver, uint32_t arg_node, uint32_t param) {
    Bind *bind = solver->bind;
    if (arg_node == NONE || !is_closure_kind(bind, node(bind, arg_node)->kind)) {
        return false;
    }
    const SolverType *wanted = &solver->types[follow_bindings(solver, param)];
    if (wanted->kind != TYPE_FUNCTION || !wanted->as.fn.effects_known) {
        return false;
    }

    const MsfParserNode *closure = node(bind, arg_node);
    uint32_t head = UINT32_MAX;
    for (uint32_t i = 0; i < closure->nkids && head == UINT32_MAX; i++) {
        if ((int32_t)node(bind, kid(bind, closure, i))->kind == solver->head_kind) {
            head = kid(bind, closure, i);
        }
    }
    for (uint32_t e = 0; e < bind->rules->neffects; e++) {
        const MsfSemaEffect *effect = &bind->rules->effects[e];
        bool allowed = wanted->as.fn.effects & (1u << e);
        if (!allowed && selects(bind, effect->kinds, closure->kind) &&
            node_does_effect(bind, (uint8_t)e, arg_node, head)) {
            return true;
        }
    }
    return false;
}


/*
 * Is the candidate of the other level than its base (`rank by level`)? On a value, a static
 * member is (the member step's `onvalue` fact); on a type, an instance member — either an
 * instance method (the step's `curried` fact) or an instance property (no signature and no type
 * declaration) — is. A base not known yet: no.
 */
bool candidate_other_level(Solver *solver, uint32_t base, uint32_t target) {
    Bind *bind = solver->bind;
    int32_t onval_idx = bind->rules->onvalue_step_rule;
    const MsfSemaStep *step = onval_idx >= 0 ? &bind->rules->steps[onval_idx] : NULL;
    MsfSemaFacts facts;
    if (!step || base == NONE || !facts_of_target(bind, target, &facts)) {
        return false;
    }
    uint32_t base_type = follow_bindings(solver, base);
    if (solver->types[base_type].kind == TYPE_VARIABLE || solver->types[base_type].kind == TYPE_ERROR) {
        return false;
    }

    bool on_type = solver->types[base_type].kind == TYPE_METATYPE;
    bool static_member = msf_sema_facts_has(facts, (unsigned)step->onvalue);
    if (!on_type) {
        return static_member;
    }
    bool function = step->curried >= 0 && msf_sema_facts_has(facts, (unsigned)step->curried);
    ParamBuf params = { 0 };
    bool has_sig = target_signature(bind, target, &params);
    param_buf_free(&params);
    bool property = !has_sig && !declares_type(solver, target);
    return !static_member && (function || property);
}


/*
 * Is the argument one written in place (`&it`: a node of the `writes passed argument` rule's
 * kind) where the candidate's parameter `param` is known not to be inout (neither its signature's
 * flag nor its function type's mark, the marks known)? Then the candidate does not take it.
 * A parameter past the marked ones counts as unmarked.
 */
static bool arg_is_inout(Bind *bind, uint32_t arg_node) {
    return arg_node != NONE &&
           node_has_kind_flag(bind, node(bind, arg_node)->kind, MSF_SEMA_NK_WRITES_ARGUMENT);
}

bool candidate_inout_into_plain(
    Solver *solver, uint32_t arg_node, uint32_t fn, const MsfSemaParam *params, uint32_t param
) {
    if (!arg_is_inout(solver->bind, arg_node)) {
        return false;
    }

    const SolverType *function = &solver->types[follow_bindings(solver, fn)];
    bool marked = (fn_param_flag(solver, function, param) & MSF_SEMA_TY_PARAM_MARKED) != 0;
    if ((params[param].flags & MSF_SEMA_PARAM_INOUT) || marked) {
        return false;
    }
    return function->kind == TYPE_FUNCTION && function->as.fn.marks_known;
}

bool candidate_plain_into_inout(
    Solver *solver, const Constraint *choice, uint32_t arg_node, const MsfSemaParam *params, uint32_t param
) {
    if (choice->as.choice.is_operator || arg_node == NONE ||
        !(params[param].flags & MSF_SEMA_PARAM_INOUT)) {
        return false;
    }
    return !arg_is_inout(solver->bind, arg_node);
}
