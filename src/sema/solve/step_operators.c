/*
 * step_operators.c
 *
 * Operator constraint steps (`operator_step`, `operator_value_step`), operand candidate
 * gathering, literal-operand tie helpers, and `operator_made` / `operand_type_sure` /
 * `outside_deep_skip`.
 *
 * Core question: which operator candidates apply to given operands, and when is an operator
 * expression ready to become a `CONSTRAINT_CHOICE`? Dispatched from `step.c:step_constraint`.
 */
#include "step_internal.h"

enum { MAX_SUPERCLASS_DEPTH = 64, MAX_TYPE_DEPTH = 8 };
#define LENGTH_OF(array) (sizeof(array) / sizeof((array)[0]))



/* ============================================================
 * CONSTRAINT_OPERATOR: AN OPERATOR'S CANDIDATES
 * ============================================================ */

/* How many of the operation's operands are of a known type (not a variable). */
uint32_t known_operand_count(Solver *solver, const Constraint *operation) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    const ConstraintArg *args = solver->call_args + operation->as.op.args;
    uint32_t known = 0;

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        known += solver->types[follow_bindings(solver, args[i].t)].kind != TYPE_VARIABLE;
    }

    return known;
}


/*
 * Are two candidate bases one: the same type, or two types known through and through that are
 * alike (each mention of a type makes a type of its own: an operand's `Int` and the place's)?
 */
static bool same_base(Solver *solver, uint32_t one, uint32_t other) {
    if (one == other) {
        return true;
    }

    return one != NONE && other != NONE && fully_known(solver, one, 0) &&
           fully_known(solver, other, 0) && alike(solver, one, other, 0);
}


/*
 * Adds the candidate `target` on its base to `candidates` and `bases`. A declaration already
 * there (found on both operands' types) is not added again, unless `on_its_own` (the place's
 * type's: another Self) and on another base.
 */
static void add_candidate(
    Solver *solver,
    U32Buf *candidates,
    U32Buf *bases,
    uint32_t target,
    uint32_t base,
    bool on_its_own
) {
    const uint32_t *cand_items = u32_buf_cdata(candidates);
    const uint32_t *base_items = u32_buf_cdata(bases);
    for (uint32_t k = 0; k < candidates->count; k++) {
        if (same_target(solver->bind->out, cand_items[k], target) &&
            (!on_its_own || same_base(solver, base_items[k], base))) {
            return;
        }
    }

    if (u32_buf_reserve(candidates, candidates->count + 1, &solver->out_of_memory) &&
        u32_buf_reserve(bases, bases->count + 1, &solver->out_of_memory)) {
        u32_buf_data(candidates)[candidates->count++] = target;
        u32_buf_data(bases)[bases->count++] = base;
    }
}


/*
 * The operator's candidates at the outermost scope: the lookup of its name there (lookup.c
 * look_up_ref: the file, its module, what it imports when none has it) into `candidates`; how
 * many. *open: the lookup reached what is outside (one of the set may be there). The lookup's
 * targets are read, then let go (out->ntargets put back).
 */
static uint32_t
top_level_operators(Solver *solver, const Constraint *operation, U32Buf *candidates, bool *open) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    u32_buf_clear(candidates);
    size_t mark = out->ntargets; /* the lookup's targets: read, then let go */
    MsfSemaRef found = { .token = node(bind, operation->node)->first,
                         .name = operation->as.op.name,
                         .scope = 0,
                         .first = (uint32_t)mark,
                         .count = 0,
                         .leaf = UINT32_MAX,
                         .guess = false,
                         .open = false,
                         .recovered = false,
                         .element = false,
                         .builtin = false };
    *open = false;

    if (operation->as.op.name != MSF_SEMA_NO_NAME && look_up_ref(bind, solver->chains, &found)) {
        for (uint32_t k = 0; k < found.count; k++) {
            uint32_t target = out->targets[found.first + k];

            if (target == MSF_SEMA_OUTSIDE) {
                *open = true;
            } else if (!u32_buf_push(candidates, target, &solver->out_of_memory)) {
                break;
            }
        }
    }

    out->ntargets = mark;
    return candidates->count;
}


/*
 * The type of a known operand of the operation whose operand this operation's result is (the
 * first nominal one: `65...90` in `case 65...90` of a UInt8, matched by `~=`: UInt8; `x + (1 +
 * 2)`: x's); NONE when there is none.
 */
static uint32_t sibling_operand_type(Solver *solver, const Constraint *operation) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    uint32_t made = follow_bindings(solver, operation->as.op.result);

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *outer = &solver->constraints[index];

        if (outer->done || outer->kind != CONSTRAINT_OPERATOR) {
            continue;
        }

        const ConstraintArg *args = solver->call_args + outer->as.op.args;
        bool operand = false;
        uint32_t known = NONE;

        for (uint32_t k = 0; k < outer->as.op.nargs; k++) {
            uint32_t operand_type = follow_bindings(solver, args[k].t);
            operand |= operand_type == made;

            if (operand_type != made && known == NONE &&
                solver->types[operand_type].kind == TYPE_NOMINAL) {
                known = operand_type;
            }
        }

        if (operand) {
            return known;
        }
    }

    return NONE;
}


/*
 * The type the operation's result is expected to be when its operands tell nothing (`let k: Float
 * = 0.7 * 0.7`: Float; what it wraps where an optional is): none of them known, each a literal or
 * such an operation's result (their defaults a guess, the place's type a fact), and each literal
 * may be of the type. The type is the result's expected one (SolverType.expect), else a sibling
 * operand's (sibling_operand_type); NONE when there is none, or it is no nominal type.
 */
uint32_t expected_operator_type(Solver *solver, const Constraint *operation) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    const ConstraintArg *args = solver->call_args + operation->as.op.args;

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        if (!made_of_literals(solver, args[i].t, 0)) {
            return NONE; /* (`i + 1` after `var i = 0`: i's own statement tells it) */
        }
    }

    OptIndex expect = type_expect(solver, &solver->types[follow_bindings(solver, operation->as.op.result)]);
    uint32_t type =
        opt_has(expect) ? follow_bindings(solver, opt_get(expect)) : sibling_operand_type(solver, operation);

    type = without_optionals(solver, type);

    if (type == NONE || solver->types[type].kind != TYPE_NOMINAL ||
        top_name(solver, solver->types[type].name)) {
        return NONE;
    }

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) { /* `let s: String = 1 + 2`: not a String's */
        if (!literal_may_take(solver, args[i].t, type)) {
            return NONE;
        }
    }

    return type;
}


/*
 * The type the operation's result is expected to be (SolverType.expect: `out = "-0" +
 * s.dropFirst()`, a String; what it wraps where an optional is), when one of its operands is a
 * literal not known yet: that type's operators are candidates too (the literal may be of it);
 * NONE when no operand is such a literal, nothing is expected, or it is no nominal type.
 */
uint32_t expected_result_type(Solver *solver, const Constraint *operation) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    const ConstraintArg *args = solver->call_args + operation->as.op.args;
    bool literal = false;

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        const SolverType *operand = &solver->types[follow_bindings(solver, args[i].t)];
        literal |= operand->kind == TYPE_VARIABLE && opt_has(solver->vars[operand->as.var.info].lit_of);
    }

    uint32_t result = operation->as.op.result;
    OptIndex expect =
        result == NONE ? OPT_NONE : type_expect(solver, &solver->types[follow_bindings(solver, result)]);
    uint32_t type = !literal          ? NONE
                    : opt_has(expect) ? follow_bindings(solver, opt_get(expect))
                                      : sibling_operand_type(solver, operation);

    type = without_optionals(solver, type);

    return type != NONE && solver->types[type].kind == TYPE_NOMINAL &&
                   !top_name(solver, solver->types[type].name)
               ? type
               : NONE;
}


/*
 * The operation not chosen yet whose result is `result`, among the constraints being solved: a
 * CONSTRAINT_OPERATOR, or the choice an operator became (`choice.is_operator`); NULL when none is.
 */
const Constraint *operator_made(Solver *solver, uint32_t result) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *operation = &solver->constraints[index];
        bool is_op = operation->kind == CONSTRAINT_OPERATOR ||
                     (operation->kind == CONSTRAINT_CHOICE && operation->as.choice.is_operator);
        uint32_t made = is_op ? constraint_result(operation) : NONE;

        if (!operation->done && is_op && made != NONE && follow_bindings(solver, made) == result) {
            return operation;
        }
    }

    return NULL;
}


/* Is the operation applied in a node of one of `apply … literals`'s kinds (an Infix)? */
static bool applied_in_literals_node(Solver *solver, const Constraint *operation) {
    Bind *bind = solver->bind;
    uint32_t around = operation->node == NONE ? UINT32_MAX : bind->parent[operation->node];

    return around != UINT32_MAX &&
           node_has_kind_flag(bind, node(bind, around)->kind, MSF_SEMA_NK_APPLY_LITERAL);
}


/*
 * Do the literals the operation is made of not all have one own type (`1 + 2.5`, `2 * 3 + 1.5`)?
 * They are its literal operands and those of the operations of literals whose results its
 * operands are, each applied in an `apply … literals` node. *own: the own type's name of the
 * first literal met (MSF_SEMA_NO_NAME before it). A literal's own type is a preference, not what
 * the operator is chosen by: its candidates on each literal's own type are then.
 */
static bool literal_types_differ(Solver *solver, const Constraint *operation, uint32_t *own) {
    Bind *bind = solver->bind;

    if (!applied_in_literals_node(solver, operation)) {
        return false;
    }

    uint32_t args_at = NONE;
    uint32_t nargs = constraint_call_args(operation, &args_at);
    const ConstraintArg *args = nargs ? solver->call_args + args_at : NULL;

    for (uint32_t i = 0; i < nargs; i++) {
        uint32_t operand = follow_bindings(solver, args[i].t);
        const SolverType *type = &solver->types[operand];

        if (type->kind != TYPE_VARIABLE) {
            continue;
        }

        if (opt_has(solver->vars[type->as.var.info].lit_of)) {
            const MsfSemaLiteral *rule = &bind->rules->literals[opt_get(solver->vars[type->as.var.info].lit_of)];
            uint32_t name = literal_type_name(bind, rule);

            if (*own == MSF_SEMA_NO_NAME) {
                *own = name;
            } else if (*own != name) {
                return true;
            }
        } else if (solver->vars[type->as.var.info].of_literals) {
            const Constraint *inner = operator_made(solver, operand);

            if (inner && literal_types_differ(solver, inner, own)) {
                return true;
            }
        }
    }

    return false;
}


/* Do the literals the operation is made of not all have one own type (literal_types_differ)? */
bool operator_literals_differ(Solver *solver, const Constraint *operation) {
    uint32_t own = MSF_SEMA_NO_NAME;
    return literal_types_differ(solver, operation, &own);
}


/*
 * Is the literal an operand of an operation of literals (the outermost one whose result is made
 * of literals, each applied in an `apply … literals` node) whose literals' own types differ? Its
 * default waits: the operator is chosen by its candidates first (`1 + 2.5`: Double's `+`).
 */
bool literal_operator_decides(Solver *solver, uint32_t literal) {
    const Constraint *outer = NULL;

    for (uint32_t solving_at = 0, index; !outer && next_solving(solver, &solving_at, &index);) {
        const Constraint *operation = &solver->constraints[index];

        if (operation->done || operation->kind != CONSTRAINT_OPERATOR) {
            continue;
        }

        for (uint32_t a = 0; a < operation->as.op.nargs && !outer; a++) {
            if (follow_bindings(solver, solver->call_args[operation->as.op.args + a].t) == literal) {
                outer = operation;
            }
        }
    }

    if (!outer || !applied_in_literals_node(solver, outer)) {
        return false;
    }

    /* up to the outermost operation of literals whose operand this one's result is */
    for (const Constraint *up;
         outer->as.op.result != NONE &&
         type_of_literals(solver, &solver->types[follow_bindings(solver, outer->as.op.result)]);
         outer = up) {
        up = NULL;
        uint32_t made = follow_bindings(solver, outer->as.op.result);

        for (uint32_t solving_at = 0, index; !up && next_solving(solver, &solving_at, &index);) {
            const Constraint *operation = &solver->constraints[index];

            for (uint32_t a = 0; !operation->done && operation->kind == CONSTRAINT_OPERATOR &&
                                 a < operation->as.op.nargs && !up;
                 a++) {
                if (follow_bindings(solver, solver->call_args[operation->as.op.args + a].t) == made) {
                    up = operation;
                }
            }
        }

        if (!up || !applied_in_literals_node(solver, up)) {
            break;
        }
    }

    return operator_literals_differ(solver, outer);
}


/*
 * Of the operation's literal operands of different literal rules (`0 ... 1.0`), the index of the
 * first whose own type every other may be (Double: an integer literal may be one too); -1 when
 * none is, or the literal operands are all of one rule.
 */
static int32_t joined_literal_operand(Solver *solver, const Constraint *operation) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    Bind *bind = solver->bind;
    const ConstraintArg *args = solver->call_args + operation->as.op.args;
    int32_t found = -1;
    bool kinds_differ = false;
    OptIndex first = OPT_NONE; /* the first literal operand's rule */

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        const SolverType *operand = &solver->types[follow_bindings(solver, args[i].t)];

        if (operand->kind != TYPE_VARIABLE || !opt_has(solver->vars[operand->as.var.info].lit_of)) {
            continue;
        }

        kinds_differ |= opt_has(first) && !opt_eq(solver->vars[operand->as.var.info].lit_of, first);
        first = opt_has(first) ? first : solver->vars[operand->as.var.info].lit_of;

        const MsfSemaLiteral *candidate = &bind->rules->literals[opt_get(solver->vars[operand->as.var.info].lit_of)];
        uint32_t name = literal_type_name(bind, candidate);
        bool all = true, open = false;

        for (uint32_t j = 0; j < operation->as.op.nargs && all; j++) {
            const SolverType *other = &solver->types[follow_bindings(solver, args[j].t)];

            if (j != i && other->kind == TYPE_VARIABLE && opt_has(solver->vars[other->as.var.info].lit_of)) {
                all = type_reaches(
                          bind, name, bind->rules->literals[opt_get(solver->vars[other->as.var.info].lit_of)].as, &open
                      ) &&
                      !open;
            }
        }

        if (all && found < 0) {
            found = (int32_t)i;
        }
    }

    return kinds_differ ? found : -1;
}


/*
 * The operator's candidates on each literal operand's own type (`..<"x" + 1`: an Int's `+`, none
 * of which takes the range), added to candidates[] and bases[] after `count`; the new count.
 * When the literal operands differ in rule, only the one all may be is looked in
 * (joined_literal_operand: `0 ... 1.0`, Double's, not Int's too). `on_own`: each candidate on
 * the own type; else on the literal itself, whose place may make it another type (`0..<1` where a
 * `Range<UInt8>` is: Comparable's `..<` of UInt8s). *open: there may be more.
 */
static uint32_t literal_operand_candidates(
    Solver *solver,
    const Constraint *operation,
    U32Buf *candidates,
    U32Buf *bases,
    bool *open,
    bool on_own
) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    const ConstraintArg *args = solver->call_args + operation->as.op.args;
    int32_t joined = joined_literal_operand(solver, operation);
    U32Buf found = { 0 };

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        const SolverType *operand = &solver->types[follow_bindings(solver, args[i].t)];

        if (operand->kind != TYPE_VARIABLE || !opt_has(solver->vars[operand->as.var.info].lit_of) ||
            (joined >= 0 && (int32_t)i != joined)) {
            continue;
        }

        uint32_t own =
            literal_own_type(solver, &solver->bind->rules->literals[opt_get(solver->vars[operand->as.var.info].lit_of)]);
        uint32_t on_type = make_type(solver, TYPE_METATYPE, 0, &own, 1);
        bool members_open, meta;
        uint32_t nfound =
            members_on(solver, on_type, operation->as.op.name, operation->node, &found, &members_open, &meta);
        *open |= members_open;

        uint32_t literal = follow_bindings(solver, args[i].t);
        uint32_t on_literal = on_own ? on_type : make_type(solver, TYPE_METATYPE, 0, &literal, 1);
        const uint32_t *found_items = u32_buf_cdata(&found);

        for (uint32_t k = 0; k < nfound; k++) {
            add_candidate(solver, candidates, bases, found_items[k], on_literal, false);
        }
    }

    u32_buf_free(&found);
    return candidates->count;
}


/*
 * The operator's candidates (`apply`), into `candidates` and `bases`; how many. In order:
 *
 *   1. the members of each known operand's type, and of the type the result is expected to be
 *      (expected_operator_type, else expected_result_type), each on its type; not of a type every
 *      value converts to (`print(1 == 2)`: `top` has no operators to offer);
 *   2. with no operand known and nothing expected, when the literals' own types differ or a top
 *      type is expected: those on each literal operand's own type, before the outermost scope's;
 *   3. the outermost scope's (top_level_operators);
 *   4. none at all and the set closed: those on each literal operand's own type, as found on the
 *      literal (*by_literal: every candidate is one of those).
 *
 * *open: there may be more.
 */
static uint32_t operator_candidates(
    Solver *solver,
    const Constraint *operation,
    U32Buf *candidates,
    U32Buf *bases,
    bool *open,
    bool *by_literal
) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    const ConstraintArg *args = solver->call_args + operation->as.op.args;
    U32Buf found = { 0 };
    u32_buf_clear(candidates);
    u32_buf_clear(bases);
    *open = false;
    *by_literal = false;

    uint32_t expected = expected_operator_type(solver, operation);

    if (expected == NONE) {
        expected = expected_result_type(solver, operation);
    }

    uint32_t exp_fb = expected == NONE ? NONE : follow_bindings(solver, expected);
    bool top_expected =
        exp_fb != NONE &&
        (solver->types[exp_fb].kind == TYPE_NOMINAL ||
         (solver->types[exp_fb].kind == TYPE_EXISTENTIAL && !solver->types[exp_fb].nargs)) &&
        top_name(solver, solver->types[exp_fb].name);

    if (top_expected) {
        /*
         * `print(1 == 2)`: a type every value converts to has no operators to offer; the operands'
         * types tell (a literal's own, below).
         */
        expected = NONE;
    }

    /* the operands' types, then the place's last */
    for (uint32_t i = 0; i < operation->as.op.nargs + (expected != NONE); i++) {
        uint32_t type = i < operation->as.op.nargs ? follow_bindings(solver, args[i].t) : expected;
        if (i < operation->as.op.nargs && type_is_implicit_opt(&solver->types[type])) {
            type = follow_bindings(solver, type_arg(solver, type, 0));
        }

        if (solver->types[type].kind == TYPE_VARIABLE) {
            continue;
        }

        uint32_t on_type = make_type(solver, TYPE_METATYPE, 0, &type, 1);
        bool members_open, meta;
        uint32_t nfound =
            members_on(solver, on_type, operation->as.op.name, operation->node, &found, &members_open, &meta);
        *open |= members_open;
        const uint32_t *found_items = u32_buf_cdata(&found);

        /*
         * The place's type's are on it too (`"-0" + sub`: RangeReplaceableCollection's `+` with
         * Self a String, beside the one on Substring).
         */
        for (uint32_t k = 0; k < nfound; k++) {
            add_candidate(solver, candidates, bases, found_items[k], on_type, true);
        }
    }

    /* (before the outermost scope's: on the literals' own types) */
    if (expected == NONE && !known_operand_count(solver, operation) &&
        (operator_literals_differ(solver, operation) || top_expected)) {
        literal_operand_candidates(solver, operation, candidates, bases, open, true);
    }

    bool outside_open;
    uint32_t nfound = top_level_operators(solver, operation, &found, &outside_open);
    *open |= outside_open;
    const uint32_t *found_items = u32_buf_cdata(&found);

    for (uint32_t k = 0; k < nfound; k++) {
        add_candidate(solver, candidates, bases, found_items[k], NONE, false);
    }

    if (!candidates->count && !*open) {
        literal_operand_candidates(solver, operation, candidates, bases, open, false);
        *by_literal = candidates->count > 0;
    }

    u32_buf_free(&found);
    return candidates->count;
}


/* The `fixity` rule of the node the operator at the leaf `op` is applied in; NULL none. */
static const MsfSemaFixity *fixity_of(Bind *bind, uint32_t op) {
    uint32_t around = op == NONE ? UINT32_MAX : bind->parent[op];
    if (around == UINT32_MAX) {
        return NULL;
    }
    int32_t rule_index = msf_sema_chain_first(&bind->rules->by_fixity, node(bind, around)->kind);
    return rule_index >= 0 ? &bind->rules->fixities[rule_index] : NULL;
}


/*
 * Is the type of an operand one a diagnostic may name: a plain value? Not a variable nor an
 * error, not a type itself, not an optional (`a?.b += 1`'s, whose chain takes it), not a type
 * parameter (whose constraints are known only in part: `V.Scalar` of `SIMDScalar & Decodable`).
 * Used by report.c too.
 */
bool operand_type_sure(Solver *solver, uint32_t type) {
    const SolverType *resolved = &solver->types[follow_bindings(solver, type)];
    uint8_t kind = resolved->kind;

    return !(
        kind == TYPE_VARIABLE || kind == TYPE_ERROR || kind == TYPE_METATYPE || kind == TYPE_OPTIONAL ||
        type_is_param_like(resolved) || kind == TYPE_OPAQUE
    );
}


/*
 * Is the node where a value is: not under a node of a `skip … deep` rule (`#if swift(>=6.0)`)?
 * Used by report.c too.
 */
bool outside_deep_skip(Bind *bind, uint32_t at) {
    for (uint32_t up = at; up != UINT32_MAX; up = bind->parent[up]) {
        if (node_has_kind_flag(bind, node(bind, up)->kind, MSF_SEMA_NK_SKIP_DEEP)) {
            return false;
        }
    }

    return true;
}


/*
 * Is the operation sure that no candidate takes its operands: each operand's type known and a
 * plain value (operand_type_sure), and the operator where a value is (outside_deep_skip)?
 */
static bool sure_operands(Solver *solver, const Constraint *operation) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    const ConstraintArg *args = solver->call_args + operation->as.op.args;

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        if (!operand_type_sure(solver, args[i].t)) {
            return false;
        }
    }

    return outside_deep_skip(solver->bind, operation->node);
}


/*
 * Pushes the operator's diagnostic `diag` at its leaf ({name}: the operator), when there is one
 * (diag >= 0), all the file's members are known, and its operands are sure (sure_operands).
 */
static void report_operator(Solver *solver, const Constraint *operation, int16_t diag) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    Bind *bind = solver->bind;

    if (diag < 0 || operation->node == NONE || !bind->members_closed ||
        !sure_operands(solver, operation)) {
        return;
    }

    PUSH(
        bind->out, bind->out->diags, bind->out->ndiags, bind->out->diags_cap,
        ((MsfSemaDiag){ .diag = (uint32_t)diag,
                        .token = node(bind, operation->node)->first,
                        .name = operation->as.op.name,
                        .other = MSF_SEMA_NO_NAME,
                        .third = MSF_SEMA_NO_NAME })
    );
}


/*
 * An operator with no candidate at all (`operators … unfound d '++' e`), reported when all that
 * the file imports is known: the diagnostic its spelling has (only the rule's first spellings
 * have one: the table's LENGTH_OF(unfound_op_diags) slots), else d.
 */
static void report_unfound_operator(Solver *solver, const Constraint *operation) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;

    if (!bind->closed || operation->node == NONE) {
        return;
    }

    const MsfLexerToken *word = &bind->tokens[node(bind, operation->node)->first];

    for (uint32_t spelling_index = 0;
         spelling_index < rules->unfound_ops.n && spelling_index < LENGTH_OF(rules->unfound_op_diags);
         spelling_index++) {
        const uint32_t *spelling = &rules->spellings[2 * (rules->unfound_ops.at + spelling_index)];

        if (same_bytes(bind->src + word->pos, word->len, rules->text + spelling[0], spelling[1])) {
            report_operator(solver, operation, rules->unfound_op_diags[spelling_index]);
            return;
        }
    }

    report_operator(solver, operation, rules->operator_unfound);
}


/*
 * Keeps, in place and in order, the candidates that have the fact the node the operator at `op`
 * is applied in asks for (`fixity Prefix prefix_operator`: `-a` a prefix one's); how many are
 * kept. A candidate whose facts are not known is kept. With no such rule, all are.
 */
static uint32_t
filter_by_fixity(Solver *solver, uint32_t op, uint32_t *candidates, uint32_t *bases, uint32_t count) {
    Bind *bind = solver->bind;
    const MsfSemaFixity *rule = fixity_of(bind, op);
    int16_t fact = rule ? rule->fact : -1;

    if (fact < 0) {
        return count;
    }

    uint32_t kept = 0;

    for (uint32_t k = 0; k < count; k++) {
        MsfSemaFacts facts;

        if (facts_of_target(bind, candidates[k], &facts) && !msf_sema_facts_has(facts, fact)) {
            continue;
        }

        candidates[kept] = candidates[k];
        bases[kept++] = bases[k];
    }

    return kept;
}


/*
 * The operator's candidates on the types a known operand converts to by a pair (a `converts …
 * except` list: types the rules say convert to each other, whatever else they declare; `when
 * convert … pair`), into candidates[] and bases[] (nothing there yet); how many. A spelling that
 * ends in `*` (a pattern of names) is no such type. *open: there may be more.
 */
static uint32_t paired_operand_candidates(
    Solver *solver, const Constraint *operation, U32Buf *candidates, U32Buf *bases, bool *open
) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;
    const ConstraintArg *args = solver->call_args + operation->as.op.args;
    U32Buf found = { 0 };
    u32_buf_clear(candidates);
    u32_buf_clear(bases);

    for (uint32_t i = 0; i < operation->as.op.nargs; i++) {
        uint32_t operand = follow_bindings(solver, args[i].t);

        if (solver->types[operand].kind != TYPE_NOMINAL) {
            continue;
        }

        MsfSemaList pairs = rules->interconverts;
        for (uint32_t p = 0; p + 1 < pairs.n; p += 2) {
            uint32_t a = spelling_name(bind, pairs, p);
            uint32_t b = spelling_name(bind, pairs, p + 1);
            uint32_t other_name = solver->types[operand].name == a   ? b
                                  : solver->types[operand].name == b ? a
                                                                     : MSF_SEMA_NO_NAME;
            if (other_name == MSF_SEMA_NO_NAME || other_name == solver->types[operand].name) {
                continue;
            }
            uint32_t other = make_type(solver, TYPE_NOMINAL, other_name, NULL, 0);
            uint32_t on_type = make_type(solver, TYPE_METATYPE, 0, &other, 1);
            bool members_open, meta;
            uint32_t nfound = members_on(
                solver, on_type, operation->as.op.name, operation->node, &found, &members_open,
                &meta
            );
            *open |= members_open;
            const uint32_t *found_items = u32_buf_cdata(&found);
            for (uint32_t k = 0; k < nfound; k++) {
                add_candidate(solver, candidates, bases, found_items[k], on_type, false);
            }
        }
    }

    u32_buf_free(&found);
    return candidates->count;
}


/*
 * An operator applied to its operands (`a - b`). Unforced it waits until every operand's type is
 * known; forced, it goes on with what is known. Its candidates (operator_candidates, kept by the
 * fixity of the node it is in; none: those of a type an operand converts to by a pair) become a
 * CONSTRAINT_CHOICE in place (`is_operator = true`) that is stepped at once: the others' types
 * then follow from the one chosen (`outer != limit.outer`). With no candidate, and the set
 * closed, the operator is reported (none of the fixity: its fixity's diagnostic; none at all:
 * report_unfound_operator), and its result is not known. False also when memory ran out storing
 * the candidates: the constraint stays as it was.
 */
/*
 * Does the target's signature mark parameter 0 as `inout` (`MSF_SEMA_PARAM_INOUT`: compound
 * assignment and mutating binary operators like `+=`)?
 */
static bool operator_takes_first_inout(Bind *bind, uint32_t target) {
    ParamBuf params = { 0 };
    bool inout = target_signature(bind, target, &params) && params.count >= 1 &&
                 (param_buf_cdata(&params)[0].flags & MSF_SEMA_PARAM_INOUT) != 0;
    param_buf_free(&params);
    return inout;
}


/*
 * The `WHOLE_OF_VALUE` unwrap constraint of an optional chain node `chain_node` whose wrapped type
 * matches `lhs_type` (`a?.b` in `a?.b += 1`); NONE if `chain_node` is not an optional chain.
 */
static uint32_t optional_chain_whole(Solver *solver, uint32_t chain_node, uint32_t lhs_type) {
    Bind *bind = solver->bind;
    if (chain_node == NONE ||
        !node_has_kind_flag(bind, node(bind, chain_node)->kind, MSF_SEMA_NK_CHAIN)) {
        return NONE;
    }
    uint32_t lhs = follow_bindings(solver, lhs_type);
    for (uint32_t i = solver->nconstraints; i-- > 0;) {
        const Constraint *c = &solver->constraints[i];
        if (c->kind == CONSTRAINT_UNWRAP && c->as.unwrap.mode == WHOLE_OF_VALUE &&
            c->node == chain_node && follow_bindings(solver, c->as.unwrap.wrapped) == lhs) {
            return i;
        }
    }
    return NONE;
}


/*
 * An operator whose first operand is an optional chain (`a?.b += 1`): when no operator matches the
 * optional chain's wrapped type (`Int?`), look up operators taking parameter 0 `inout` on the
 * chain's unwrapped value (`Int`), and if any exist, apply the operator to the unwrapped value and
 * wrap the operator's result once as an optional (`()?`). Returns the filtered candidate count.
 */
static uint32_t compound_chain_candidates(
    Solver *solver,
    const Constraint *operation,
    U32Buf *candidates,
    U32Buf *bases,
    bool *open,
    bool *by_literal,
    uint32_t *unwrap_out,
    uint32_t *args_out
) {
    *unwrap_out = NONE;
    *args_out = operation->as.op.args;
    if (operation->as.op.nargs != 2) {
        return 0;
    }

    ConstraintArg orig[2] = { solver->call_args[operation->as.op.args],
                              solver->call_args[operation->as.op.args + 1] };
    uint32_t unwrap_idx = optional_chain_whole(solver, orig[0].node, orig[0].t);
    if (unwrap_idx == NONE) {
        return 0;
    }

    uint32_t unwrapped_lhs = follow_bindings(solver, solver->constraints[unwrap_idx].as.unwrap.result);
    if (solver->types[unwrapped_lhs].kind == TYPE_VARIABLE) {
        return 0;
    }

    ConstraintArg unwrapped[2] = { { .t = unwrapped_lhs, .label = orig[0].label, .node = orig[0].node },
                                   orig[1] };
    uint32_t saved_nargs = solver->ncall_args;
    uint32_t new_args = store_arguments(solver, unwrapped, 2);
    if (solver->out_of_memory) {
        return 0;
    }

    Constraint probe = *operation;
    probe.as.op.args = new_args;
    bool probe_open = false, probe_lit = false;
    uint32_t found = operator_candidates(solver, &probe, candidates, bases, &probe_open, &probe_lit);
    uint32_t count = filter_by_fixity(
        solver, operation->node, u32_buf_data(candidates), u32_buf_data(bases), found
    );
    uint32_t kept = 0;
    uint32_t *cand_items = u32_buf_data(candidates);
    uint32_t *base_items = u32_buf_data(bases);
    for (uint32_t i = 0; i < count; i++) {
        if (operator_takes_first_inout(solver->bind, cand_items[i])) {
            cand_items[kept] = cand_items[i];
            base_items[kept] = base_items[i];
            kept++;
        }
    }
    candidates->count = bases->count = kept;
    if (!kept) {
        solver->ncall_args = saved_nargs;
        return 0;
    }

    *open = probe_open;
    *by_literal = probe_lit;
    *unwrap_out = unwrap_idx;
    *args_out = new_args;
    return kept;
}


static bool all_candidates_first_inout(Bind *bind, const U32Buf *candidates) {
    if (!candidates->count) {
        return false;
    }
    const uint32_t *items = u32_buf_cdata(candidates);
    for (uint32_t i = 0; i < candidates->count; i++) {
        if (!operator_takes_first_inout(bind, items[i])) {
            return false;
        }
    }
    return true;
}


StepResult
operator_step(Solver *solver, uint32_t constraint_index, const Constraint *operation, bool force) {
    assert(operation->kind == CONSTRAINT_OPERATOR);
    if (!force && known_operand_count(solver, operation) < operation->as.op.nargs) {
        return step_wait();
    }

    U32Buf candidates = { 0 }, bases = { 0 };
    bool open, by_literal;
    uint32_t found = operator_candidates(solver, operation, &candidates, &bases, &open, &by_literal);
    uint32_t count = filter_by_fixity(
        solver, operation->node, u32_buf_data(&candidates), u32_buf_data(&bases), found
    );
    candidates.count = bases.count = count;

    if (!count && operation->as.op.nargs) { /* none of its own: those of the type it converts to by a pair */
        bool paired_open = false;
        uint32_t paired = paired_operand_candidates(solver, operation, &candidates, &bases, &paired_open);
        count = filter_by_fixity(
            solver, operation->node, u32_buf_data(&candidates), u32_buf_data(&bases), paired
        );
        candidates.count = bases.count = count;
        open |= paired_open;
    }

    uint32_t chain_unwrap = NONE;
    uint32_t op_args = operation->as.op.args;
    if (!count || all_candidates_first_inout(solver->bind, &candidates)) {
        U32Buf chain_cands = { 0 }, chain_bases = { 0 };
        bool chain_open = false, chain_lit = false;
        uint32_t chain_count = compound_chain_candidates(
            solver, operation, &chain_cands, &chain_bases, &chain_open, &chain_lit, &chain_unwrap,
            &op_args
        );
        if (chain_count) {
            u32_buf_free(&candidates);
            u32_buf_free(&bases);
            candidates = chain_cands;
            bases = chain_bases;
            count = chain_count;
            open = chain_open;
            by_literal = chain_lit;
        } else {
            u32_buf_free(&chain_cands);
            u32_buf_free(&chain_bases);
        }
    }

    if (solver->out_of_memory) {
        u32_buf_free(&candidates);
        u32_buf_free(&bases);
        return step_stopped();
    }

    if (!count && !open) { /* the operands known: all its candidates */
        const MsfSemaFixity *rule = fixity_of(solver->bind, operation->node);

        if (found) { /* `a+`: no postfix `+` */
            report_operator(solver, operation, rule ? rule->diag : -1);
        } else { /* `a^^`: none declared */
            report_unfound_operator(solver, operation);
        }
    }

    if (!count) {
        u32_buf_free(&candidates);
        u32_buf_free(&bases);
        return finish_outcome(solver, operation->as.op.result, open ? OUTCOME_UNKNOWN : OUTCOME_UNSATISFIED);
    }

    uint32_t stored = store_candidates(solver, u32_buf_cdata(&candidates), u32_buf_cdata(&bases), count);
    u32_buf_free(&candidates);
    u32_buf_free(&bases);

    if (solver->out_of_memory) { /* not kept: the constraint stays as it was (add_constraint) */
        return step_stopped();
    }

    uint32_t choice_result = operation->as.op.result;
    if (chain_unwrap != NONE) {
        Constraint unwrap_updated = solver->constraints[chain_unwrap];
        unwrap_updated.as.unwrap.mode = WHOLE_NOT_VALUE;
        solver_replace_constraint(solver, chain_unwrap, unwrap_updated);
        choice_result = new_variable(solver);
        uint32_t whole_node = operation->node != NONE &&
                                      solver->bind->parent[operation->node] != UINT32_MAX
                                  ? solver->bind->parent[operation->node]
                                  : NONE;
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_UNWRAP,
                                  .node = whole_node,
                                  .as.unwrap = { .wrapped = operation->as.op.result,
                                                 .result = choice_result,
                                                 .mode = WHOLE_OF_VALUE } }
        );
    }

    solver_replace_constraint(
        solver,
        constraint_index,
        (Constraint){ .kind = CONSTRAINT_CHOICE,
                      .node = operation->node,
                      .as.choice = { .base = NONE,
                                     .result = choice_result,
                                     .name = operation->as.op.name,
                                     .args = op_args,
                                     .nargs = operation->as.op.nargs,
                                     .candidates = stored,
                                     .ncandidates = count,
                                     .call = true,
                                     .open = open,
                                     .by_literal = by_literal,
                                     .is_operator = true } }
    );
    if (solver->out_of_memory) {
        return step_stopped();
    }
    return step_constraint(solver, constraint_index, force);
}


/*
 * An operator as a value (`reduce(0, +)`; `op_value.function`: its function type). Once that type
 * is known (its place's), the operator is applied to operands of its parameters' types, its result
 * the function's: a new CONSTRAINT_OPERATOR. It waits while the type is not known (forced: it
 * is not known). A type that is no function ends the step with nothing decided (finish_outcome
 * keeps a type that is known).
 */
StepResult operator_value_step(Solver *solver, const Constraint *operator_value, bool force) {
    assert(operator_value->kind == CONSTRAINT_OPERATOR_VALUE);
    uint32_t function = follow_bindings(solver, operator_value->as.op_value.function);
    const SolverType *type = &solver->types[function];

    if (type->kind == TYPE_VARIABLE) {
        return wait_unless_forced(solver, function, force);
    }

    if (type->kind != TYPE_FUNCTION || type->nargs < 1) {
        return finish_outcome(
            solver, function, type->kind == TYPE_ERROR ? OUTCOME_UNKNOWN : OUTCOME_UNSATISFIED
        );
    }

    uint32_t count = type->nargs - 1;
    ConstraintArgBuf operands = { 0 };
    if (!constraint_arg_buf_reserve(&operands, count, &solver->out_of_memory)) {
        return step_stopped();
    }
    ConstraintArg *operand_items = constraint_arg_buf_data(&operands);
    for (uint32_t i = 0; i < count; i++) {
        operand_items[i] = (ConstraintArg){ .t = type_arg(solver, function, i),
                                            .label = MSF_SEMA_NO_NAME,
                                            .trailing = false,
                                            .node = NONE,
                                            .forward = false };
    }

    uint32_t stored = store_arguments(solver, operand_items, count);
    constraint_arg_buf_free(&operands);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_OPERATOR,
                              .node = operator_value->node,
                              .as.op = { .result = type_arg(solver, function, count),
                                         .name = operator_value->as.op_value.name,
                                         .args = stored,
                                         .nargs = count } }
    );
    return step_done(OUTCOME_OK);
}
