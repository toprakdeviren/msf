/*
 * candidate_bounds.c
 *
 * Protocol conformance, conditional conformance, and `where` clause requirement checks during
 * speculative candidate evaluation (`solver_type_surely_lacks`, `dependent_where_meets_bound`,
 * `candidate_type_meets_name`, `candidate_meets_bound`, base/self/unapplied bound checks).
 *
 * Core question: does an argument, base type, or unapplied function parameter surely fail to meet
 * a protocol or conditional conformance requirement of the candidate?
 */
#include "candidate_internal.h"


/*
 * The node of the choice whose candidates are being tried (try_candidates): where a candidate is
 * used, whose surrounding requirements may constrain a type parameter. NONE when no choice is
 * being tried. Solver.trying_at keeps it + 1, 0 for none; try_candidates is its only writer.
 */
static uint32_t trial_site(const Solver *solver) {
    return opt_or(solver->trying_at, NONE);
}


static bool
parameter_lacks(Solver *solver, uint32_t name, uint32_t declared_bound, uint32_t at, uint32_t bound);

/*
 * Do the arguments of `given`, a known type named `type_name` with arguments, meet what its
 * conditional conformance to the protocol `bound` requires of its parameters (`extension
 * Optional: Equatable where Wrapped: Equatable`)? MEETS_SURELY_NOT when one surely does not (the
 * first such, deepest first, is written to *lacking unless it is known already),
 * MEETS_NOT_KNOWN when one is not known, else MEETS_YES. A type whose declarations say no
 * conditional conformance, and one past NESTED_CHECK_LIMIT, meets it: MEETS_YES. `strict`: as in
 * candidate_type_meets_name.
 */
static Meets arguments_meet_conditions(
    Solver *solver,
    const SolverType *given,
    uint32_t type_name,
    uint32_t bound,
    int depth,
    bool strict,
    Lacking *lacking
);


/*
 * Checks whether any enclosing `where` bound on a dependent member `arg` at `site` meets `bound`.
 * Returns 1 if met, -1 if an open bound leaves it unknown, 0 otherwise.
 */
int dependent_where_meets_bound(
    Solver *solver, uint32_t arg, uint32_t site, uint32_t bound, bool check_conforms, bool check_alias
) {
    if (site == NONE) {
        return 0;
    }
    Bind *bind = solver->bind;
    uint32_t wbounds[8];
    bool wopen = false;
    uint32_t nw = dependent_where_bounds(solver, arg, site, wbounds, 8, &wopen);
    uint32_t bound_alias = check_alias ? aliased_type_name(bind, bound) : MSF_SEMA_NO_NAME;
    for (uint32_t k = 0; k < nw; k++) {
        bool unk = false;
        if (wbounds[k] == bound ||
            (check_alias && aliased_type_name(bind, wbounds[k]) == bound_alias) ||
            type_reaches_name(bind, wbounds[k], bound, &unk) ||
            (check_conforms && type_conforms_name(bind, wbounds[k], bound))) {
            return 1;
        }
        wopen |= unk;
    }
    return wopen ? -1 : 0;
}


/*
 * Does the type `arg` reach the protocol `bound` (conform to it, or inherit it)? MEETS_YES,
 * MEETS_SURELY_NOT (`Substring` for `BinaryInteger`), or MEETS_NOT_KNOWN (not a named type, its
 * conformances not all known). A type with arguments meets it as its conditional conformance's
 * requirements say of them (arguments_meet_conditions; *lacking says which argument lacks what).
 * A function and a tuple are no named types: nothing declares them to conform. `strict`: a type
 * parameter meets only what its declaration and the requirements around where it is written and
 * where it is used say (an extension's `where` adds to its constraint); without `strict`, it is
 * not known.
 */
Meets candidate_type_meets_name(
    Solver *solver, uint32_t arg, uint32_t bound, int depth, bool strict, Lacking *lacking
) {
    arg = follow_bindings(solver, arg);
    const SolverType *given = &solver->types[arg];
    if (depth > NESTED_CHECK_LIMIT) {
        return MEETS_NOT_KNOWN;
    }
    if (given->kind == TYPE_OPAQUE && given->nargs == 1) {
        return candidate_type_meets_name(
            solver, type_arg(solver, arg, 0), bound, depth + 1, strict, lacking
        );
    }
    if (given->kind == TYPE_EXISTENTIAL && given->nargs > 0) {
        Meets best = MEETS_SURELY_NOT;
        for (uint32_t i = 0; i < given->nargs; i++) {
            Meets m = candidate_type_meets_name(
                solver, type_arg(solver, arg, i), bound, depth + 1, strict, lacking
            );
            if (m == MEETS_YES) {
                return MEETS_YES;
            }
            if (m == MEETS_NOT_KNOWN) {
                best = MEETS_NOT_KNOWN;
            }
        }
        return best;
    }
    if (given->kind == TYPE_FUNCTION || given->kind == TYPE_METATYPE ||
        (given->kind == TYPE_VARIABLE && solver->vars[given->as.var.info].function)) {
        return MEETS_SURELY_NOT;
    }
    if (given->kind == TYPE_TUPLE) {
        return solver->bind->rules->membertypes.tuples_conform_to_none ? MEETS_SURELY_NOT
                                                                       : MEETS_NOT_KNOWN;
    }
    if (given->kind == TYPE_VARIABLE && opt_has(solver->vars[given->as.var.info].lit_of) &&
        bound != MSF_SEMA_NO_NAME && !top_name(solver, bound)) {
        Bind *bind = solver->bind;
        uint32_t lit_index = opt_get(solver->vars[given->as.var.info].lit_of);
        const MsfSemaLiteral *rule = &bind->rules->literals[lit_index];
        uint32_t lit_ty = literal_type_name(bind, rule);
        MsfSemaList as =
            literal_protocols(solver, arg, lit_index, opt_or(solver->vars[given->as.var.info].literal_node, NONE));
        if (lit_ty != MSF_SEMA_NO_NAME) {
            bool open = false;
            bool may_reach = type_reaches(bind, bound, as, &open) || open ||
                             type_reaches_name(bind, lit_ty, bound, &open) || open;
            for (uint32_t w = 0; !may_reach && w < rule->fallbacks.n; w++) {
                uint32_t fb_ty = spelling_name(bind, rule->fallbacks, w);
                if (fb_ty != MSF_SEMA_NO_NAME) {
                    may_reach = type_reaches_name(bind, fb_ty, bound, &open) || open;
                }
            }
            if (!may_reach) {
                return MEETS_SURELY_NOT;
            }
        }
    }

    uint32_t type_name =
        (given->kind == TYPE_NOMINAL || (given->kind == TYPE_EXISTENTIAL && !given->nargs))
            ? given->name
        : type_is_param_like(given)
            ? type_bound(solver, given)
        : given->kind == TYPE_OPTIONAL
            ? optional_type_name(solver->bind)
            : MSF_SEMA_NO_NAME;
    uint32_t used_at = trial_site(solver);
    bool unconstrained = false;
    if (strict && given->kind == TYPE_PARAMETER && type_name == MSF_SEMA_NO_NAME) {
        if (opt_has(given->as.param.seen_at)) {
            unconstrained = parameter_unconstrained(solver, given->name, opt_get(given->as.param.seen_at)) &&
                            (used_at == NONE || parameter_unconstrained(solver, given->name, used_at));
        } else if (used_at != NONE) {
            unconstrained = parameter_unconstrained(solver, given->name, used_at);
        }
    }
    if (unconstrained) {
        return MEETS_SURELY_NOT;
    }
    if (type_name != MSF_SEMA_NO_NAME) {
        if (type_name != bound && top_name(solver, bound)) {
            return MEETS_NOT_KNOWN;
        }
        bool open = false;
        uint32_t kind;
        bool is_final;
        if ((given->kind == TYPE_NOMINAL || (given->kind == TYPE_EXISTENTIAL && !given->nargs)) &&
            top_name(solver, type_name) && !kind_of_type(solver->bind, type_name, &kind, &is_final)) {
            return type_name == bound ? MEETS_YES : MEETS_SURELY_NOT;
        }
        if (type_name == bound || type_reaches_name(solver->bind, type_name, bound, &open) ||
            type_conforms_name(solver->bind, type_name, bound)) {
            return arguments_meet_conditions(solver, given, type_name, bound, depth, strict, lacking);
        }
        if (open) {
            return MEETS_NOT_KNOWN;
        }
    }

    if (given->kind == TYPE_DEPENDENT_MEMBER) {
        uint32_t dep_site = used_at != NONE ? used_at : opt_or(given->as.dep.seen_at, NONE);
        int wres = dependent_where_meets_bound(solver, arg, dep_site, bound, true, false);
        if (wres != 0) {
            return wres > 0 ? MEETS_YES : MEETS_NOT_KNOWN;
        }
    }
    if (strict && (given->kind == TYPE_PARAMETER || given->kind == TYPE_DYNAMIC_SELF)) {
        OptIndex seen = type_seen_at(given);
        uint32_t decl_bound = type_bound(solver, given);
        bool lacks = opt_has(seen)
                         ? (parameter_lacks(solver, given->name, decl_bound, opt_get(seen), bound) &&
                            (used_at == NONE ||
                             parameter_lacks(solver, given->name, decl_bound, used_at, bound)))
                         : (used_at != NONE && declared_generic_parameter(solver, used_at, given->name) &&
                            parameter_lacks(solver, given->name, decl_bound, used_at, bound));
        return lacks ? MEETS_SURELY_NOT : MEETS_NOT_KNOWN;
    }
    return type_name == MSF_SEMA_NO_NAME ? MEETS_NOT_KNOWN : MEETS_SURELY_NOT;
}


bool solver_type_surely_lacks(Solver *solver, uint32_t arg, uint32_t bound) {
    return candidate_type_meets_name(solver, arg, bound, 0, true, NULL) == MEETS_SURELY_NOT;
}


static Meets arguments_meet_conditions(
    Solver *solver,
    const SolverType *given,
    uint32_t type_name,
    uint32_t bound,
    int depth,
    bool strict,
    Lacking *lacking
) {
    if (depth > NESTED_CHECK_LIMIT ||
        (given->kind != TYPE_OPTIONAL && !(given->kind == TYPE_NOMINAL && given->nargs))) {
        return MEETS_YES;
    }
    CondBuf cond_buf = { 0 };
    if (conditional_conformance(solver->bind, type_name, bound, &cond_buf) != 1) {
        cond_buf_free(&cond_buf);
        return MEETS_YES;
    }
    const MsfSemaCondition *conditions = cond_buf_cdata(&cond_buf);
    uint32_t count = cond_buf.count;

    U32Buf params = { 0 };
    uint32_t nparams = params_of(solver->bind, type_name, &params);
    const uint32_t *param_items = u32_buf_cdata(&params);
    Meets result = MEETS_YES;
    for (uint32_t k = 0; k < count; k++) {
        uint32_t param_index = 0;
        while (param_index < nparams && param_items[param_index] != conditions[k].name) {
            param_index++;
        }
        if (param_index == nparams || param_index >= given->nargs) {
            result = MEETS_NOT_KNOWN;
            continue;
        }
        uint32_t argument = type_arg(solver, (uint32_t)(given - solver->types), param_index);
        Meets met =
            candidate_type_meets_name(solver, argument, conditions[k].bound, depth + 1, strict, lacking);
        if (met == MEETS_SURELY_NOT) {
            if (lacking && !lacking->known) {
                *lacking = (Lacking){ .known = true, .type = argument, .bound = conditions[k].bound };
            }
            u32_buf_free(&params);
            cond_buf_free(&cond_buf);
            return MEETS_SURELY_NOT;
        }
        if (met < 0) {
            result = MEETS_NOT_KNOWN;
        }
    }
    u32_buf_free(&params);
    cond_buf_free(&cond_buf);
    return result;
}


/*
 * A known argument going where a candidate's own type parameter is (`param`, a variable with its
 * constraint P: `T: P`): does its type reach P? MEETS_SURELY_NOT (`Substring` where `T:
 * BinaryInteger` is), MEETS_YES, or MEETS_NOT_KNOWN (no constraint, not a named type, its
 * conformances not all known).
 */
Meets candidate_meets_bound(Solver *solver, uint32_t arg, uint32_t param) {
    const SolverType *param_type = &solver->types[follow_bindings(solver, param)];
    if (param_type->kind != TYPE_VARIABLE || solver->vars[param_type->as.var.info].bound == MSF_SEMA_NO_NAME) {
        return MEETS_NOT_KNOWN;
    }
    return candidate_type_meets_name(solver, arg, solver->vars[param_type->as.var.info].bound, 0, false, NULL);
}


/*
 * Does the type parameter `name` (`Self`, `Base`) surely lack the protocol `bound` where it is
 * used (node `at`)? It does when none of the protocols its declaration (`declared_bound`, or what
 * its declaration says when MSF_SEMA_NO_NAME) and the `where` clauses around `at` say it conforms
 * to (parameter_bounds) reaches `bound`, all of them known. A parameter nothing is known of lacks
 * nothing.
 */
static bool
parameter_lacks(Solver *solver, uint32_t name, uint32_t declared_bound, uint32_t at, uint32_t bound) {
    uint32_t bounds[BOUNDS_ROOM];
    bool open = false;
    uint32_t nbounds = parameter_bounds(solver, name, declared_bound, at, bounds, BOUNDS_ROOM, &open);
    bool meets = !nbounds || open;
    for (uint32_t i = 0; i < nbounds && !meets; i++) {
        bool unknown = false;
        meets =
            bounds[i] == bound || type_reaches_name(solver->bind, bounds[i], bound, &unknown) || unknown;
    }
    return !meets;
}


/*
 * Does the type a candidate is looked up on (`base`; NONE for a name written alone: the type
 * around it, its `Self`) surely not conform to the protocol `bound`? A static member's base is its
 * metatype: the type itself is asked. A type parameter answers by what is known of it
 * (parameter_lacks), a named type by what it conforms to (`K?` for `Equatable`: Optional is
 * Equatable only where its Wrapped is). *lacking receives the argument of the type's conditional
 * conformance that does not meet it, when that is why (`K?`: its K).
 */
static bool base_lacks(Solver *solver, uint32_t base, uint32_t at, uint32_t bound, Lacking *lacking) {
    if (base != NONE &&
        solver->types[follow_bindings(solver, base)].kind == TYPE_METATYPE) { /* a static member */
        base = type_arg(solver, follow_bindings(solver, base), 0);
    }
    const SolverType *given = base == NONE ? NULL : &solver->types[follow_bindings(solver, base)];
    if (given && (given->kind == TYPE_PARAMETER || given->kind == TYPE_DYNAMIC_SELF)) {
        return parameter_lacks(solver, given->name, type_bound(solver, given), at, bound);
    }
    if (given && given->kind == TYPE_DEPENDENT_MEMBER) {
        uint32_t dep_id = follow_bindings(solver, base);
        uint32_t site = at != NONE ? at : opt_or(given->as.dep.seen_at, NONE);
        if (given->as.dep.bound != MSF_SEMA_NO_NAME) {
            bool unk = false;
            if (given->as.dep.bound == bound ||
                type_reaches_name(solver->bind, given->as.dep.bound, bound, &unk) || unk) {
                return false;
            }
        }
        if (site != NONE) {
            uint32_t wbounds[8];
            bool wopen = false;
            uint32_t nw = dependent_where_bounds(solver, dep_id, site, wbounds, 8, &wopen);
            if (wopen) {
                return false;
            }
            for (uint32_t k = 0; k < nw; k++) {
                bool unk = false;
                if (wbounds[k] == bound ||
                    type_reaches_name(solver->bind, wbounds[k], bound, &unk) || unk) {
                    return false;
                }
            }
        }
        return given->as.dep.bound != MSF_SEMA_NO_NAME;
    }
    if (!given) {
        return at != NONE &&
               parameter_lacks(solver, self_name(solver->bind), MSF_SEMA_NO_NAME, at, bound);
    }
    return candidate_type_meets_name(solver, base, bound, 0, true, lacking) == MEETS_SURELY_NOT;
}


/*
 * Does the base surely not conform to the protocol the candidate is a requirement or an extension
 * member of (`owner`, its owner's name)? An owner that is no protocol asks nothing.
 */
bool candidate_base_lacks_owner(
    Solver *solver, uint32_t base, uint32_t at, uint32_t owner, Lacking *lacking
) {
    if (owner == MSF_SEMA_NO_NAME || !type_is_protocol(solver->bind, owner)) {
        return false;
    }
    return base_lacks(solver, base, at, owner, lacking);
}


/*
 * Does the base surely lack what the extension the candidate is a member of requires of `Self`
 * (`extension Collection where Self: RangeReplaceableCollection`)?
 */
bool candidate_base_lacks_conditions(Solver *solver, uint32_t target, uint32_t base, uint32_t at) {
    CondBuf cond_buf = { 0 };
    uint32_t count = target_conditions(solver->bind, target, &cond_buf);
    const MsfSemaCondition *conditions = cond_buf_cdata(&cond_buf);
    for (uint32_t k = 0; k < count; k++) {
        if (conditions[k].name == self_name(solver->bind) &&
            base_lacks(solver, base, at, conditions[k].bound, NULL)) {
            cond_buf_free(&cond_buf);
            return true;
        }
    }
    cond_buf_free(&cond_buf);
    return false;
}


/*
 * Does an argument surely not conform to the protocol the candidate is a member of (`owner`),
 * where the candidate's parameter is that protocol's `Self` written bare (`nil == v` of
 * `Equatable`'s `==(Self, Self)`: v's type tells what the base, a `nil`, does not)? *lacking
 * receives the argument of a type's conditional conformance that does not meet it, when that is
 * why (`K?`: its K).
 */
bool candidate_self_argument_lacks_owner(
    Solver *solver,
    uint32_t owner,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    const ConstraintArg *args,
    uint32_t nargs,
    Lacking *lacking
) {
    if (owner == MSF_SEMA_NO_NAME || !type_is_protocol(solver->bind, owner)) {
        return false;
    }
    for (uint32_t i = 0; i < nargs; i++) {
        MsfSemaTy param = params[param_of[i]].type;
        if ((param.kind == MSF_SEMA_TY_GENERIC_PARAM || param.kind == MSF_SEMA_TY_DYNAMIC_SELF ||
             param.kind == MSF_SEMA_TY_NOMINAL) &&
            param.name == self_name(solver->bind) && !param.nargs) {
            uint32_t arg_t = follow_bindings(solver, args[i].t);
            if (candidate_type_meets_name(solver, arg_t, owner, 0, true, lacking) == MEETS_SURELY_NOT) {
                if (type_is_implicit_opt(&solver->types[arg_t])) {
                    uint32_t inner_arg = follow_bindings(solver, type_arg(solver, arg_t, 0));
                    if (candidate_type_meets_name(solver, inner_arg, owner, 0, true, lacking) !=
                        MEETS_SURELY_NOT) {
                        continue;
                    }
                }
                return true;
            }
        }
    }
    return false;
}


static uint32_t unwrapped_argument(Solver *solver, uint32_t arg, MsfSemaTy param) {
    uint32_t layers = 0;
    msf_sema_ty_peel_optionals(solver->bind->out->tyargs, param, &layers, NULL);
    arg = follow_bindings(solver, arg);
    for (uint32_t layer = 0; layer < layers && solver->types[arg].kind == TYPE_OPTIONAL; layer++) {
        arg = follow_bindings(solver, type_arg(solver, arg, 0));
    }
    return arg;
}


static Meets meets_condition(Solver *solver, uint32_t arg, MsfSemaTy param, MsfSemaCondition condition) {
    uint32_t unwrapped = unwrapped_argument(solver, arg, param);
    Meets m = candidate_type_meets_name(solver, unwrapped, condition.bound, 0, true, NULL);
    if (m == MEETS_SURELY_NOT && param.kind != MSF_SEMA_TY_OPTIONAL &&
        type_is_implicit_opt(&solver->types[unwrapped])) {
        uint32_t inner = follow_bindings(solver, type_arg(solver, unwrapped, 0));
        return candidate_type_meets_name(solver, inner, condition.bound, 0, true, NULL);
    }
    return m;
}


bool candidate_conditions_met(
    Solver *solver,
    uint32_t target,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    const ConstraintArg *args,
    uint32_t nargs,
    CandidateTrial *trial
) {
    CondBuf cond_buf = { 0 };
    uint32_t count = target_conditions(solver->bind, target, &cond_buf);
    const MsfSemaCondition *conditions = cond_buf_cdata(&cond_buf);
    for (uint32_t k = 0; k < count; k++) {
        for (uint32_t i = 0; i < nargs; i++) {
            MsfSemaTy param = params[param_of[i]].type;
            MsfSemaTy inner = msf_sema_ty_peel_optionals(solver->bind->out->tyargs, param, NULL, NULL);
            if ((inner.kind == MSF_SEMA_TY_GENERIC_PARAM ||
                 (inner.kind == MSF_SEMA_TY_NOMINAL && !inner.top)) &&
                inner.name == conditions[k].name && !inner.nargs &&
                meets_condition(solver, args[i].t, param, conditions[k]) == MEETS_SURELY_NOT) {
                trial->unmet_type = unwrapped_argument(solver, args[i].t, param);
                trial->unmet_bound = conditions[k].bound;
                cond_buf_free(&cond_buf);
                return false;
            }
        }
    }
    cond_buf_free(&cond_buf);
    return true;
}


bool candidate_own_bounds_met(
    Solver *solver,
    uint32_t target,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    const ConstraintArg *args,
    uint32_t nargs
) {
    CondBuf cond_buf = { 0 };
    uint32_t count = target_own_conditions(solver->bind, target, &cond_buf);
    const MsfSemaCondition *conditions = cond_buf_cdata(&cond_buf);
    for (uint32_t k = 0; k < count; k++) {
        for (uint32_t i = 0; i < nargs; i++) {
            MsfSemaTy param = params[param_of[i]].type;
            MsfSemaTy inner = msf_sema_ty_peel_optionals(solver->bind->out->tyargs, param, NULL, NULL);
            if ((inner.kind == MSF_SEMA_TY_GENERIC_PARAM ||
                 (inner.kind == MSF_SEMA_TY_NOMINAL && !inner.top)) &&
                inner.name == conditions[k].name && !inner.nargs &&
                candidate_type_meets_name(
                    solver, unwrapped_argument(solver, args[i].t, param), conditions[k].bound, 0,
                    true, NULL
                ) == MEETS_SURELY_NOT) {
                cond_buf_free(&cond_buf);
                return false;
            }
        }
    }
    cond_buf_free(&cond_buf);
    return true;
}


/*
 * A candidate not called, used where a function is expected (`map(String.init)` where a
 * `(Substring) -> T` is): false when a parameter type the expected function gives surely does not
 * meet the candidate's own constraint on its parameter there (`init?<T: CodingKey>(codingKey:
 * T)`); else true, also when either is no function or their arities differ.
 */
bool candidate_unapplied_bounds_met(Solver *solver, uint32_t fn, uint32_t expected) {
    fn = follow_bindings(solver, fn), expected = follow_bindings(solver, expected);
    const SolverType *candidate_fn = &solver->types[fn], *expected_fn = &solver->types[expected];
    if (candidate_fn->kind != TYPE_FUNCTION || expected_fn->kind != TYPE_FUNCTION ||
        candidate_fn->nargs != expected_fn->nargs) {
        return true;
    }
    for (uint32_t i = 0; i + 1 < candidate_fn->nargs; i++) {
        if (candidate_meets_bound(solver, type_arg(solver, expected, i), type_arg(solver, fn, i)) ==
            MEETS_SURELY_NOT) {
            return false;
        }
    }
    return true;
}
