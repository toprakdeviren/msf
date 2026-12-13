/*
 * step.c
 *
 * Constraint dispatcher (`step_constraint`) and component-level solving loop (`solve_all`,
 * `solve_rounds`, `ForcePhase` scheduling).
 *
 * Core question: in what order are constraints stepped and forced until a fixed point or limit?
 * Individual constraint families live in `step_convert.c`, `step_operators.c`, `step_members.c`,
 * `step_calls.c`, and `keypaths.c`.
 */
#include "step_internal.h"

enum { MAX_ROUNDS = 50000000 };
#define LENGTH_OF(array) (sizeof(array) / sizeof((array)[0]))

StepResult step_constraint(Solver *solver, uint32_t constraint_index, bool force) {
    Constraint constraint = solver->constraints[constraint_index]; /* a copy: stepping may grow them */
    StepResult result = step_done(OUTCOME_OK);

    switch (constraint.kind) {
    case CONSTRAINT_EQUAL: {
        MatchResult matched =
            unify_checked(solver, constraint.as.equal.lhs, constraint.as.equal.rhs, 0);
        if (matched == MATCH_LIMIT && constraint.node != NONE) {
            note_limit_at_node(solver->bind, constraint.node);
        }
        result = step_done(
            matched == MATCH_OK      ? OUTCOME_OK
            : matched == MATCH_LIMIT ? OUTCOME_LIMIT
                                     : OUTCOME_UNSATISFIED
        );
        break;
    }
    case CONSTRAINT_CONVERT:
        if (constraint.as.convert.rule >= 0 &&
            solver->bind->rules->converts[constraint.as.convert.rule].joined &&
            !joined_by_values(solver, constraint.as.convert.want)) {
            if (constraint.node != NONE) {
                note_conversion_value(solver, constraint_index, constraint.node); /* (no report, kept) */
            }
            /*
             * For a branch-joining expression (`if`/`switch`) placed in a known context (e.g.
             * `let x: Int = if b { 1 } else { "a" }`), report branch mismatches using the
             * enclosing place's `converts` rule rather than suppressing them.
             */
            int32_t outer_rule = -1;
            if (constraint.node != NONE &&
                solver->bind->rules->converts[constraint.as.convert.rule].with < 0) {
                Bind *bind = solver->bind;
                uint32_t top = constraint.node;
                while (bind->parent[top] != UINT32_MAX &&
                       (outer_alone_kid(solver, bind->parent[top], 0) != UINT32_MAX ||
                        outer_branch_node(solver, bind->parent[top], 0))) {
                    top = bind->parent[top];
                }
                if (outer_branch_node(solver, top, 0)) {
                    outer_rule = place_rule(bind, top);
                }
            }
            if (outer_rule >= 0) {
                constraint.as.convert.rule = outer_rule;
            } else {
                /* the join's type is its place's (`return c ? x : 1.5`): not the first value's */
                constraint.node = NONE;
                constraint.as.convert.rule = -1;
            }
        }
        result = convert_step(solver, constraint_index, &constraint, force);
        break;
    case CONSTRAINT_LITERAL_DEFAULT:
        result = literal_default_step(solver, &constraint, force);
        break;
    case CONSTRAINT_CLOSURE_RESULT:
        result = closure_result_step(solver, &constraint, force);
        break;
    case CONSTRAINT_UNWRAP:
        result = unwrap_step(solver, constraint_index, &constraint, force);
        break;
    case CONSTRAINT_OPERATOR:
        result = operator_step(solver, constraint_index, &constraint, force);
        break;
    case CONSTRAINT_OPERATOR_VALUE:
        result = operator_value_step(solver, &constraint, force);
        break;
    case CONSTRAINT_ASSOCIATED_TYPE:
        result = associated_type_step(solver, &constraint, force);
        break;
    case CONSTRAINT_ELEMENT:
        result = element_step(solver, &constraint, force);
        break;
    case CONSTRAINT_IMPLICIT_MEMBER:
        result = implicit_member_step(solver, constraint_index, &constraint, force);
        break;
    case CONSTRAINT_MEMBER:
        result = member_step(solver, constraint_index, &constraint, force);
        break;
    case CONSTRAINT_CHOICE:
        result = choice_step(solver, constraint_index, &constraint, force);
        break;
    case CONSTRAINT_APPLY:
        result = apply_step(solver, constraint_index, &constraint, force);
        break;
    case CONSTRAINT_KEYPATH:
        result = keypath_step(solver, &constraint, force);
        break;
    case CONSTRAINT_KEYPATH_USE:
        result = keypath_use_step(solver, &constraint, force);
        break;
    }

    if (solver_oom(solver) && result.schedule != STEP_DONE) {
        result = step_stopped();
    }
    assert(step_result_valid(result));
    return result;
}


/* ============================================================
 * FORCING: WHICH CONSTRAINT IS FORCED FIRST
 * ============================================================ */

/*
 * The phases of forcing, in order. When a round finishes nothing, the constraints the earliest
 * phase admits are forced in the component's order, then the next phase's, until one forced step
 * finishes; only that one is forced in the round (force_one):
 *
 *   FORCE_KNOWN_ELEMENT             a known value into a collection literal's `placed` element
 *                                   its place did not tell (known_element_forcible);
 *   FORCE_DECLARATION_LITERAL       the default of a literal that is a declaration's value or
 *                                   goes into one, after the known elements: `var v = [0, ca]` is
 *                                   of ca's type, not the literal's (declaration_literal_forcible);
 *   FORCE_INNERMOST_CHOICE          a choice whose candidates are known, none of whose arguments
 *                                   is another choice's result not made yet: from the inside out
 *                                   (choice_forcible, no_argument_pending);
 *   FORCE_LITERAL_DEFAULT           a literal's default that waits for nothing (`..<1` looks its
 *                                   operator up then), a closure's result (default_forcible);
 *   FORCE_ANY_CHOICE                any choice whose candidates are known (choice_forcible);
 *   FORCE_ALL_BUT_WAITING_LITERALS  anything but a literal whose default waits for its place;
 *   FORCE_WAITING_LITERALS          those literals too, after ripen_uninferred.
 *
 * A use's conversion of a declaration's value not known yet is never forced
 * (use_of_declaration_value): a declaration is of its own statement, not of its uses (Swift
 * infers none from them; taking a use's place for it was a guess: `var d = c ? a : b` an [UInt8]
 * for `&d`). It stays not known, its use's conversion not done.
 */

/*
 * Is the operator's result expected to be a generic type (expected_result_type) one of whose
 * arguments each literal operand may be (`0..<1` where `Range<UInt8>` is: UInt8s)? Then its place
 * tells the literals (not `1 + 2` where a String is: no literal may be one).
 */
static bool literals_take_argument(Solver *solver, const Constraint *operation) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    uint32_t expected = expected_result_type(solver, operation);

    if (expected == NONE || !solver->types[expected].nargs) {
        return false;
    }

    const ConstraintArg *args = solver->call_args + operation->as.op.args;

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        const SolverType *operand = &solver->types[follow_bindings(solver, args[i].t)];

        if (operand->kind != TYPE_VARIABLE || !opt_has(solver->vars[operand->as.var.info].lit_of)) {
            continue;
        }

        bool takes = false;

        for (uint32_t k = 0; k < solver->types[expected].nargs && !takes; k++) {
            takes = literal_may_take(
                solver, args[i].t, follow_bindings(solver, type_arg(solver, expected, k))
            );
        }

        if (!takes) {
            return false;
        }
    }

    return true;
}


/*
 * Are the types a member or an operator (a CONSTRAINT_MEMBER or CONSTRAINT_OPERATOR) is looked up
 * in known enough to force it? A member's: its base's type known. An operator's: an operand's
 * type known, a type its result is expected to be, a place whose arguments its literals may be,
 * or literals whose own types differ (its candidates on each, before a literal operand takes its
 * default: `ch == "y"`, Character's). Not yet: its candidates are not known (a literal's default
 * may tell them).
 */
static bool lookup_types_known(Solver *solver, const Constraint *constraint) {
    if (constraint->kind == CONSTRAINT_MEMBER) {
        return solver->types[follow_bindings(solver, constraint->as.member.base)].kind != TYPE_VARIABLE;
    }

    assert(constraint->kind == CONSTRAINT_OPERATOR);
    return known_operand_count(solver, constraint) > 0 ||
           expected_operator_type(solver, constraint) != NONE ||
           /* `0..<1` where `Range<UInt8>` is: chosen by the place, before the literals' defaults */
           literals_take_argument(solver, constraint) ||
           /* `1 + 2.5`: by its literals' own types */
           operator_literals_differ(solver, constraint);
}


/*
 * Marks, in Solver.pending_marks (grown to the types there are now, zeroed as it grows), each type
 * that is the result of a constraint being solved and not done (a choice's, a member's, an
 * element's: `for k in 0..<3`). *count: how many types the marks cover (a type made later is not
 * marked); each type marked is pushed on *marked (*nmarked of them, *room their room) for
 * clear_pending_results. The marks; NULL when memory ran out (Solver.out_of_memory).
 */
static const uint8_t *
mark_pending_results(Solver *solver, uint32_t *count, uint32_t **marked, size_t *nmarked, size_t *room) {
    if (solver->npending_marks < solver->ntypes) {
        uint8_t *grown = realloc(solver->pending_marks, solver->ntypes);

        if (!grown) {
            solver->out_of_memory = true;
            return NULL;
        }

        memset(grown + solver->npending_marks, 0, solver->ntypes - solver->npending_marks);
        solver->pending_marks = grown;
        solver->npending_marks = solver->ntypes;
    }

    *count = solver->npending_marks;
    *nmarked = 0;

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *constraint = &solver->constraints[index];

        if (constraint->done ||
            !(constraint->kind == CONSTRAINT_CHOICE || constraint->kind == CONSTRAINT_MEMBER ||
              constraint->kind == CONSTRAINT_OPERATOR || constraint->kind == CONSTRAINT_APPLY ||
              constraint->kind == CONSTRAINT_ELEMENT || constraint->kind == CONSTRAINT_UNWRAP ||
              constraint->kind == CONSTRAINT_ASSOCIATED_TYPE || constraint->kind == CONSTRAINT_KEYPATH ||
              constraint->kind == CONSTRAINT_KEYPATH_USE)) {
            continue;
        }

        /* not made yet: a choice's, an element's (`for k in 0..<3`) */
        uint32_t result = follow_bindings(solver, constraint_result(constraint));

        if (result >= *count || solver->pending_marks[result]) {
            continue;
        }

        solver->pending_marks[result] = 1;
        PUSH(solver, *marked, *nmarked, *room, result);
    }

    return solver->out_of_memory ? NULL : solver->pending_marks;
}


/* Clears the marks mark_pending_results made: the types marked[0 .. nmarked). */
static void clear_pending_results(Solver *solver, const uint32_t *marked, size_t nmarked) {
    for (size_t k = 0; k < nmarked; k++) {
        solver->pending_marks[marked[k]] = 0;
    }
}


/*
 * Is none of the choice's arguments another choice's result not made yet (pending[type], for a
 * type under `count`; pending NULL: none is)? A choice is forced from the inside out: what it is
 * given first. Two kinds of argument do not hold it back:
 *
 *   - an operator of literals looked up where its place's type is (expected_operator_type) does
 *     not wait for an operand that is such an operator too (`0.5 * 0.5` in `let p: Float = 0.5 *
 *     0.5 + 1`): that one tells nothing until this one is made;
 *   - a call of a function or a type (not a value's member, which its value's literals may still
 *     tell: `a[0..<2]`) does not wait for an argument that is an operator of two literal operands
 *     (`Options(rawValue: 1 << 40)`): the parameter tells the literals' type, not their defaults.
 *     `1...` (one operand) is a range whatever it goes to: it is made first.
 */
static bool
no_argument_pending(Solver *solver, const Constraint *choice, const uint8_t *pending, uint32_t count) {
    uint32_t args_at = NONE;
    uint32_t nargs = constraint_call_args(choice, &args_at);
    const ConstraintArg *args = nargs ? solver->call_args + args_at : NULL;
    bool outer_of_literals =
        choice->kind == CONSTRAINT_OPERATOR && expected_operator_type(solver, choice) != NONE;
    bool called = choice->kind == CONSTRAINT_CHOICE && choice->as.choice.call &&
                  !choice->as.choice.is_operator &&
                  (choice->as.choice.base == NONE ||
                   solver->types[follow_bindings(solver, choice->as.choice.base)].kind == TYPE_METATYPE);

    for (uint32_t i = 0; pending && i < nargs; i++) {
        uint32_t arg = follow_bindings(solver, args[i].t);

        if (!(arg < count && pending[arg])) {
            continue;
        }

        bool literals = type_of_literals(solver, &solver->types[arg]);

        if (literals && outer_of_literals) {
            continue;
        }

        if (literals && called) {
            const Constraint *made = operator_made(solver, arg);

            if (made && constraint_call_args(made, NULL) == 2) {
                continue;
            }
        }

        return false;
    }

    return true;
}


/*
 * Is the collection whose `placed` element is `element` waiting to convert to a choice's result
 * not made yet (convert_step; `a["k"] = ["c": "N", "d": Odd()]`)? The result may still tell it.
 */
static bool place_chosen_later(Solver *solver, uint32_t element) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *conversion = &solver->constraints[index];

        if (conversion->done || conversion->kind != CONSTRAINT_CONVERT) {
            continue;
        }

        uint32_t collection = follow_bindings(solver, conversion->as.convert.have),
                 place = follow_bindings(solver, conversion->as.convert.want);
        const SolverType *collection_type = &solver->types[collection];

        if (collection_type->kind != TYPE_NOMINAL || !opt_has(collection_type->as.nominal.lit_of) ||
            solver->types[place].kind != TYPE_VARIABLE || !solver->vars[solver->types[place].as.var.info].chosen) {
            continue;
        }

        for (uint32_t k = 0; k < collection_type->nargs; k++) {
            if (follow_bindings(solver, type_arg(solver, collection, k)) == element) {
                return true;
            }
        }
    }

    return false;
}


/*
 * Is the choice among a type's initializers as a value, not called (`map(String.init)`), where
 * what its place expects is not known yet? The calls around it first: the place may tell it. (`f
 * { … }`, a call by a trailing closure alone, is a choice not called too: not this.)
 */
static bool initializers_unexpected(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    uint32_t result = follow_bindings(solver, choice->as.choice.result);
    OptIndex expect = type_expect(solver, &solver->types[result]);
    uint32_t expected = opt_has(expect) ? follow_bindings(solver, opt_get(expect)) : NONE;

    return !choice->as.choice.call && choice->as.choice.ncandidates > 1 &&
           init_name(solver->bind, choice->as.choice.name) &&
           solver->types[result].kind == TYPE_VARIABLE &&
           (expected == NONE || solver->types[expected].kind == TYPE_VARIABLE);
}


/*
 * Does a value not known yet, and no literal, go where the literal goes (`max(x ?? 0, 1)`: x ?? 0
 * with 1 into T); is that place a choice's result not made yet (`max(0, max(a[0], a[1]))`: T one
 * with the subscripts' results); or is the literal, or its place, an argument of a choice not made
 * yet or of a member called on what is not known yet? Its default waits: that value, that
 * member's parameter, may tell the place.
 */
static bool shares_with_unknown(Solver *solver, uint32_t literal) {
    uint32_t into = literal_destination(solver, literal);

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *constraint = &solver->constraints[index];

        if (constraint->done) {
            continue;
        }

        bool called = (constraint->kind == CONSTRAINT_MEMBER && constraint->as.member.call) ||
                      constraint->kind == CONSTRAINT_CHOICE;
        uint32_t args_at = NONE;
        uint32_t nargs = called ? constraint_call_args(constraint, &args_at) : 0;

        for (uint32_t a = 0; a < nargs; a++) {
            /*
             * An argument of a choice not made yet (`[UInt8](repeating: 0, count: 16 * 1024)`: its
             * other argument a choice's result), of a member called on what is not known yet
             * (`toks[0].firstIndex(of: "/")`, toks a choice's): its parameter first.
             */
            if (follow_bindings(solver, solver->call_args[args_at + a].t) == into ||
                follow_bindings(solver, solver->call_args[args_at + a].t) == literal) {
                return true;
            }
        }

        if (into == literal) {
            continue;
        }

        if (constraint->kind == CONSTRAINT_CHOICE || constraint->kind == CONSTRAINT_MEMBER ||
            constraint->kind == CONSTRAINT_OPERATOR) {
            uint32_t result = constraint_result(constraint);
            if (result != NONE && follow_bindings(solver, result) == into) {
                return true;
            }
        }

        if (constraint->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, constraint->as.convert.want) != into) {
            continue;
        }

        uint32_t have_id = follow_bindings(solver, constraint->as.convert.have);
        const SolverType *have = &solver->types[have_id];

        if (have_id != literal && have->kind == TYPE_VARIABLE && !opt_has(solver->vars[have->as.var.info].lit_of)) {
            return true;
        }
    }

    return false;
}


/*
 * Does the literal (of the CONSTRAINT_LITERAL_DEFAULT) go into a declaration's value not known
 * yet, in a use of it, not its own value (`case "+":` of `switch op`, op a pattern's whose place
 * is not known yet; not `let b = Box(value: 42)`)? Its default waits for what tells the
 * declaration.
 */
static bool use_of_awaited(Solver *solver, const Constraint *literal_default) {
    assert(literal_default->kind == CONSTRAINT_LITERAL_DEFAULT);
    uint32_t literal = follow_bindings(solver, literal_default->as.literal_default.type),
             into = literal_destination(solver, literal);

    return into != literal && solver->types[into].kind == TYPE_VARIABLE &&
           solver->vars[solver->types[into].as.var.info].awaited && !opt_has(solver->vars[solver->types[into].as.var.info].lit_of) &&
           !own_literal(solver, literal_default->node, into);
}


/*
 * Does the literal (of the CONSTRAINT_LITERAL_DEFAULT) go into the join of an `outer` node (`c ?
 * 1 : 0`'s variable) that converts, not done yet, into a place whose type is known (`-> Double?`)?
 * Its default waits: the place tells what the literals are, as it does where there is no join
 * between (`return 1`).
 */
static bool place_decides_literal(Solver *solver, const Constraint *literal_default) {
    assert(literal_default->kind == CONSTRAINT_LITERAL_DEFAULT);
    uint32_t literal = follow_bindings(solver, literal_default->as.literal_default.type),
             into = literal_destination(solver, literal);

    for (int hop = 0; hop < 8 && into != literal && type_joined(solver, &solver->types[into]); hop++) {
        uint32_t next_into = NONE;
        for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
            const Constraint *other = &solver->constraints[index];
            if (other->done || other->kind != CONSTRAINT_CONVERT ||
                follow_bindings(solver, other->as.convert.have) != into) {
                continue;
            }
            uint32_t want = follow_bindings(solver, other->as.convert.want);
            if (solver->types[want].kind != TYPE_VARIABLE) {
                return true;
            }
            if (type_joined(solver, &solver->types[want])) {
                next_into = want;
            }
        }
        if (next_into == NONE || next_into == into) {
            break;
        }
        into = next_into;
    }

    return false;
}


/*
 * Does the default of the literal (of the CONSTRAINT_LITERAL_DEFAULT) wait for what its place is
 * told by: a declaration's value it is a use of (use_of_awaited), a join's place
 * (place_decides_literal)?
 */
static bool literal_waits(Solver *solver, const Constraint *literal_default) {
    return use_of_awaited(solver, literal_default) || place_decides_literal(solver, literal_default);
}


/*
 * FORCE_KNOWN_ELEMENT: a conversion of a known value into a collection literal's `placed`
 * element (the place told it nothing: a value's), unless the collection waits to convert to a
 * choice's result not made yet (place_chosen_later).
 */
static bool known_element_forcible(Solver *solver, const Constraint *constraint) {
    return constraint->kind == CONSTRAINT_CONVERT &&
           solver->types[follow_bindings(solver, constraint->as.convert.have)].kind != TYPE_VARIABLE &&
           solver->types[follow_bindings(solver, constraint->as.convert.want)].kind == TYPE_VARIABLE &&
           solver->vars[solver->types[follow_bindings(solver, constraint->as.convert.want)].as.var.info].placed &&
           !place_chosen_later(solver, follow_bindings(solver, constraint->as.convert.want));
}


/*
 * FORCE_DECLARATION_LITERAL: the default of a literal that is a declaration's value (`awaited`)
 * or goes into one (`early`), unless something not known yet shares its place
 * (shares_with_unknown) or an operator of literals decides it (literal_operator_decides).
 */
static bool declaration_literal_forcible(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_LITERAL_DEFAULT) {
        return false;
    }

    uint32_t literal_id = follow_bindings(solver, constraint->as.literal_default.type);
    const SolverType *literal = &solver->types[literal_id];

    return (type_is_awaited(solver, literal) || type_is_early(solver, literal)) &&
           !shares_with_unknown(solver, literal_id) &&
           !literal_operator_decides(solver, literal_id);
}


/*
 * FORCE_INNERMOST_CHOICE, FORCE_ANY_CHOICE: a choice whose candidates are known: a
 * CONSTRAINT_CHOICE (not initializers as a value whose place is not known yet:
 * initializers_unexpected), or a member or an operator whose lookup types are known
 * (lookup_types_known).
 */
static bool choice_forcible(Solver *solver, const Constraint *constraint) {
    return (constraint->kind == CONSTRAINT_CHOICE && !initializers_unexpected(solver, constraint)) ||
           ((constraint->kind == CONSTRAINT_MEMBER || constraint->kind == CONSTRAINT_OPERATOR) &&
            lookup_types_known(solver, constraint));
}


/*
 * FORCE_LITERAL_DEFAULT: a closure's result default, or a literal's default that waits for
 * nothing: no value not known shares its place, its place is told by nothing else
 * (literal_waits), no operator of literals decides it.
 */
static bool default_forcible(Solver *solver, const Constraint *constraint) {
    return constraint->kind == CONSTRAINT_CLOSURE_RESULT ||
           (constraint->kind == CONSTRAINT_LITERAL_DEFAULT &&
            !shares_with_unknown(solver, follow_bindings(solver, constraint->as.literal_default.type)) &&
            !literal_waits(solver, constraint) &&
            !literal_operator_decides(
                solver, follow_bindings(solver, constraint->as.literal_default.type)
            ));
}


/*
 * Is the constraint a use's conversion of a declaration's value not known yet: its value one
 * (`awaited`) converted elsewhere than where the pattern declares it (`case (let p, _)` is its
 * own), or a rule's conversion into one (assigned_to_awaited)? Never forced (ForcePhase).
 */
static bool use_of_declaration_value(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_CONVERT) {
        return false;
    }

    uint32_t value = follow_bindings(solver, constraint->as.convert.have);

    return (solver->types[value].kind == TYPE_VARIABLE && solver->vars[solver->types[value].as.var.info].awaited &&
            !declared_at(solver, conversion_node(constraint), value)) ||
           assigned_to_awaited(solver, constraint, follow_bindings(solver, constraint->as.convert.want));
}


static bool has_pending_literal_default(Solver *solver) {
    for (uint32_t sa = 0, ci; next_solving(solver, &sa, &ci);) {
        if (!solver->constraints[ci].done &&
            solver->constraints[ci].kind == CONSTRAINT_LITERAL_DEFAULT) {
            return true;
        }
    }
    return false;
}

static bool operator_choice_waits_for_literals(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_CHOICE || !constraint->as.choice.is_operator ||
        constraint->as.choice.nargs == 0) {
        return false;
    }
    uint32_t res_t = follow_bindings(solver, constraint->as.choice.result);
    if (solver->types[res_t].kind != TYPE_VARIABLE || opt_has(solver->vars[solver->types[res_t].as.var.info].expect)) {
        return false;
    }
    for (uint32_t a = 0; a < constraint->as.choice.nargs; a++) {
        uint32_t at = follow_bindings(solver, solver->call_args[constraint->as.choice.args + a].t);
        const SolverType *t = &solver->types[at];
        if (!(t->kind == TYPE_VARIABLE && opt_has(solver->vars[t->as.var.info].lit_of))) {
            return false;
        }
    }
    return has_pending_literal_default(solver);
}

static bool call_has_pending_op_arg(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_CHOICE || !constraint->as.choice.call ||
        constraint->as.choice.is_operator || constraint->as.choice.ncandidates <= 1) {
        return false;
    }
    for (uint32_t a = 0; a < constraint->as.choice.nargs; a++) {
        if (solver->call_args[constraint->as.choice.args + a].label != MSF_SEMA_NO_NAME) {
            continue;
        }
        uint32_t at = follow_bindings(solver, solver->call_args[constraint->as.choice.args + a].t);
        if (solver->types[at].kind != TYPE_VARIABLE) {
            continue;
        }
        for (uint32_t sa = 0, ci; next_solving(solver, &sa, &ci);) {
            const Constraint *c = &solver->constraints[ci];
            if (!c->done &&
                ((c->kind == CONSTRAINT_OPERATOR &&
                  follow_bindings(solver, c->as.op.result) == at) ||
                 (c->kind == CONSTRAINT_CHOICE && c->as.choice.is_operator &&
                  follow_bindings(solver, c->as.choice.result) == at))) {
                return has_pending_literal_default(solver);
            }
        }
    }
    return false;
}

static bool innermost_call_waits_for_literals(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_CHOICE || !constraint->as.choice.call ||
        constraint->as.choice.is_operator || constraint->as.choice.ncandidates <= 1) {
        return false;
    }
    for (uint32_t a = 0; a < constraint->as.choice.nargs; a++) {
        if (solver->call_args[constraint->as.choice.args + a].label != MSF_SEMA_NO_NAME) {
            continue;
        }
        uint32_t at = follow_bindings(solver, solver->call_args[constraint->as.choice.args + a].t);
        const SolverType *t = &solver->types[at];
        if (t->kind != TYPE_VARIABLE || opt_has(solver->vars[t->as.var.info].lit_of)) {
            continue;
        }
        bool is_implicit_member = false;
        for (uint32_t sa = 0, ci; next_solving(solver, &sa, &ci);) {
            const Constraint *c = &solver->constraints[ci];
            if (!c->done && c->kind == CONSTRAINT_IMPLICIT_MEMBER) {
                uint32_t cr = constraint_result(c);
                if (cr != NONE && follow_bindings(solver, cr) == at) {
                    is_implicit_member = true;
                    break;
                }
            }
        }
        if (!is_implicit_member) {
            return has_pending_literal_default(solver);
        }
    }
    return false;
}

/*
 * Is the constraint at `index` one the phase forces? `pending`, `count`: the choices' results not
 * made yet (mark_pending_results), which FORCE_INNERMOST_CHOICE asks for.
 */
static bool forced_in_phase(
    Solver *solver, uint32_t index, uint8_t phase, const uint8_t *pending, uint32_t count
) {
    const Constraint *constraint = &solver->constraints[index];

    switch (phase) {
    case MSF_SEMA_FORCE_KNOWN_ELEMENT:
        return known_element_forcible(solver, constraint);
    case MSF_SEMA_FORCE_DECLARATION_LITERAL:
        return declaration_literal_forcible(solver, constraint);
    case MSF_SEMA_FORCE_INNERMOST_CHOICE:
        return choice_forcible(solver, constraint) &&
               no_argument_pending(solver, constraint, pending, count) &&
               !operator_choice_waits_for_literals(solver, constraint) &&
               !innermost_call_waits_for_literals(solver, constraint);
    case MSF_SEMA_FORCE_LITERAL_DEFAULT:
        if (default_forcible(solver, constraint)) {
            return true;
        }
        if (constraint->kind == CONSTRAINT_LITERAL_DEFAULT && !literal_waits(solver, constraint)) {
            return type_joined(solver, &solver->types[literal_destination(
                solver, follow_bindings(solver, constraint->as.literal_default.type)
            )]);
        }
        return false;
    case MSF_SEMA_FORCE_ANY_CHOICE:
        return choice_forcible(solver, constraint) &&
               !operator_choice_waits_for_literals(solver, constraint) &&
               !call_has_pending_op_arg(solver, constraint);
    case MSF_SEMA_FORCE_NON_WAITING_LITERALS:
        /* a literal's default after what tells its place; a placed element whose elements do not
           fit the place waits for those elements' defaults first */
        if (constraint->kind == CONSTRAINT_OPERATOR) {
            uint32_t res_t = follow_bindings(solver, constraint->as.op.result);
            if (solver->types[res_t].kind == TYPE_VARIABLE &&
                !opt_has(solver->vars[solver->types[res_t].as.var.info].expect) &&
                has_pending_literal_default(solver)) {
                return false;
            }
        }
        if (operator_choice_waits_for_literals(solver, constraint) ||
            call_has_pending_op_arg(solver, constraint)) {
            return false;
        }
        return !use_of_declaration_value(solver, constraint) &&
               !(constraint->kind == CONSTRAINT_LITERAL_DEFAULT && literal_waits(solver, constraint)) &&
               !(constraint->kind == CONSTRAINT_CONVERT &&
                 type_placed(solver, &solver->types[follow_bindings(solver, constraint->as.convert.have)]) ==
                     PLACED_ELEMENT &&
                 solver->types[follow_bindings(solver, constraint->as.convert.want)].kind !=
                     TYPE_VARIABLE &&
                 !placed_elements_fit(
                     solver, follow_bindings(solver, constraint->as.convert.have),
                     follow_bindings(solver, constraint->as.convert.want)
                 ));
    case MSF_SEMA_FORCE_WAITING_LITERALS:
        return !use_of_declaration_value(solver, constraint);
    default:
        break;
    }

    return false;
}


/*
 * Is the constraint a conversion of a choice's result not made yet into a known place (its step
 * only notes what the result is expected to be: SolverType.expect)? Nearly the condition under
 * which convert_step notes it and waits, written again here; a declaration's value (`awaited`)
 * is left out.
 */
static bool expects_result(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_CONVERT) {
        return false;
    }

    const SolverType *have = &solver->types[follow_bindings(solver, constraint->as.convert.have)];

    return have->kind == TYPE_VARIABLE && solver->vars[have->as.var.info].chosen && !opt_has(solver->vars[have->as.var.info].lit_of) &&
           !solver->vars[have->as.var.info].awaited &&
           solver->types[follow_bindings(solver, constraint->as.convert.want)].kind != TYPE_VARIABLE;
}


/* ============================================================
 * ROUNDS
 * ============================================================ */

/*
 * Solves the file's constraints: components.c splits them and solves each component in turn
 * (solve_rounds). Kept as solve.c's entry point.
 */
void solve_all(Solver *solver) {
    solve_components(solver);
}


/*
 * Steps, unforced, each conversion of a choice's result not made yet into a known place
 * (expects_result): its step notes what the result is expected to be (`rank results`) before
 * the choices are stepped, and seldom finishes. True when one finished (it is marked done).
 */
static bool step_expected_results(Solver *solver) {
    bool progress = false;

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        if (!solver->constraints[index].done && expects_result(solver, &solver->constraints[index])) {
            StepResult step = step_constraint(solver, index, false);
            if (step.schedule == STEP_DONE) {
                solver_finish_constraint(solver, index, step.outcome);
                progress = true;
            } else if (step.schedule == STEP_STOPPED) {
                return false;
            }
        }
    }

    return progress;
}


/* Steps, unforced, every constraint not done. True when one finished (it is marked done). */
static bool step_unforced(Solver *solver) {
    bool progress = false;

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        if (!solver->constraints[index].done) {
            StepResult step = step_constraint(solver, index, false);
            if (step.schedule == STEP_DONE) {
                solver_finish_constraint(solver, index, step.outcome);
                progress = true;
            } else if (step.schedule == STEP_STOPPED) {
                return false;
            }
        }
    }

    return progress;
}


/*
 * Forces one constraint: phase by phase, the first constraint the phase admits whose forced step
 * finishes (a forced step may still wait: then the next one is tried). ripen_uninferred runs as
 * FORCE_WAITING_LITERALS begins: only the uses of declarations' values are left, and they tell
 * nothing of them. True when one finished (it is marked done); false when none could.
 */
static bool force_one(Solver *solver, const uint8_t *pending, uint32_t count) {
    const MsfSemaTables *rules = solver->bind->rules;

    for (uint8_t p = 0; p < rules->nforce_phases; p++) {
        if (p == rules->force_ripen_before) {
            ripen_uninferred(solver);
        }

        uint8_t phase = rules->force_phases[p];
        for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
            if (!solver->constraints[index].done &&
                forced_in_phase(solver, index, phase, pending, count)) {
                StepResult step = step_constraint(solver, index, true);
                if (step.schedule == STEP_DONE) {
                    solver_finish_constraint(solver, index, step.outcome);
                    return true;
                }
                if (step.schedule == STEP_STOPPED) {
                    return false;
                }
            }
        }
    }

    if (rules->force_ripen_before == rules->nforce_phases) {
        ripen_uninferred(solver);
    }

    return false;
}


/*
 * The rounds over the constraints of the component being solved (Solver.current; see the file's
 * header). Each round steps the expected results (step_expected_results), then everything
 * unforced (step_unforced); when neither finishes anything, it forces one constraint
 * (force_one), the choices' results not made yet marked for FORCE_INNERMOST_CHOICE. One forced
 * step, then unforced rounds again: what the forced one decided may let the others go on.
 *
 * The rounds end when a round finishes nothing, when memory runs out, or after MAX_ROUNDS.
 */
void solve_rounds(Solver *solver) {
    uint32_t *marked = NULL; /* the types mark_pending_results marked, to clear */
    size_t nmarked = 0, room = 0;
    uint32_t limit = solver->max_rounds ? solver->max_rounds : MAX_ROUNDS;
    bool hit_limit = false;

    for (uint32_t round = 0; round < limit && !solver_oom(solver); round++) {
        bool progress = step_expected_results(solver);

        progress |= step_unforced(solver);

        if (!progress) {
            uint32_t count = 0;
            const uint8_t *pending = mark_pending_results(solver, &count, &marked, &nmarked, &room);

            progress = force_one(solver, pending, count);

            if (pending) {
                clear_pending_results(solver, marked, nmarked);
            }
        }

        if (!progress) {
            break;
        }
        if (round + 1 == limit) {
            hit_limit = true;
        }
    }

    if (hit_limit && !solver_oom(solver)) {
        for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
            if (!solver->constraints[index].done) {
                solver_finish_constraint(solver, index, OUTCOME_LIMIT);
                uint32_t at = solver->constraints[index].node;
                if (at != NONE) {
                    note_limit_at_node(solver->bind, at);
                }
            }
        }
    }

    free(marked);
}
