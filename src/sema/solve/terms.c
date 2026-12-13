/*
 * terms.c
 *
 * The solver's terms: its types and its constraints, made and read, and the stores they live in.
 *
 *   - A type is an index into solver->types (SolverType). The arguments of a structured type
 *     (`Array<Int>`: Int; a function: its parameters, then its result) lie in solver->pool, nargs
 *     of them from SolverType.args on. make_type copies them there; nothing writes them later.
 *   - A constraint is an index into solver->constraints. The arguments of a call it carries lie
 *     in solver->call_args, the candidates of a choice in solver->candidates (and their bases in
 *     solver->candidate_bases), from the variant's `args` and `candidates` offsets on.
 *
 * Every store grows as common.h's arrays do (MAKE_ROOM_FOR, PUSH). When memory runs out,
 * Solver.out_of_memory is set: a type made is then the error type, a constraint made is NONE, and
 * no constraint is made any more. solve_types gives the solve up.
 *
 * add_constraint is more than a store. Before it keeps a constraint, it marks on the types the
 * constraint mentions what later steps read of them: a choice's result, a choice's argument, the
 * place a value first converts to, a tuple element used by number, an operator whose operands
 * are all literals.
 *
 * This file does not decide which constraints are made (visit.c, names.c and the steps do), how
 * they are solved (step.c), or how a trial's terms are let go (components.c undo_trial).
 * name_add belongs to the name table (the bind's, not the solver's); it is here because the
 * makers of terms need it.
 */
#include "internal.h"


/*
 * The longest name name_add copies (on the stack, see there). A longer one is MSF_SEMA_NO_NAME,
 * the same value as memory running out; nothing reports it.
 */
enum { NAME_COPY_ROOM = 512 };


/*
 * The id of the name spelled by `text` in the name table, added when new. The text may lie in
 * the table itself (a part of a name already there), and adding may move the table: it is copied
 * first. MSF_SEMA_NO_NAME (UINT32_MAX): the text is longer than NAME_COPY_ROOM, or memory ran
 * out. Unlike rules_name, a failure here sets no out_of_memory flag.
 */
uint32_t name_add(Bind *bind, const uint8_t *text, uint32_t length) {
    uint8_t copy[NAME_COPY_ROOM];
    if (length > sizeof copy) {
        return MSF_SEMA_NO_NAME;
    }
    memcpy(copy, text, length);
    uint32_t id = msf_names_add(bind->names, copy, length);
    if (id == UINT32_MAX) {
        bind->out->out_of_memory = true;
    }
    return id;
}


/*
 * A new type of the kind, its name `name` (TYPE_NOMINAL, TYPE_PARAMETER: the type's name;
 * TYPE_TUPLE: its labels' shape; TYPE_FUNCTION: its parameters' shape, 0 none) and its nargs
 * arguments copied into the pool. Its index; the error type when memory ran out (out_of_memory
 * set).
 */
uint32_t make_type(Solver *solver, uint8_t kind, uint32_t name, const uint32_t *args, uint32_t nargs) {
    MAKE_ROOM_FOR(solver, solver->pool, solver->npool, solver->pool_cap, nargs);
    if (solver->npool + nargs > solver->pool_cap) {
        return solver->error_type;
    }

    uint32_t type = solver->ntypes;
    SolverType made = { .kind = kind, .nargs = nargs, .name = name, .args = solver->npool };
    if (kind == TYPE_VARIABLE) {
        uint32_t var_idx = solver->nvars;
        SolverVar var = { .bound = MSF_SEMA_NO_NAME };
        PUSH(solver, solver->vars, solver->nvars, solver->vars_cap, var);
        if (solver->nvars == var_idx) {
            return solver->error_type;
        }
        made.as.var.binding = NONE;
        made.as.var.info = var_idx;
    } else if (kind == TYPE_PARAMETER) {
        made.as.param.bound = MSF_SEMA_NO_NAME;
    } else if (kind == TYPE_DYNAMIC_SELF) {
        made.as.dyn_self.bound = MSF_SEMA_NO_NAME;
    } else if (kind == TYPE_DEPENDENT_MEMBER) {
        made.as.dep.bound = MSF_SEMA_NO_NAME;
        made.as.dep.assoc_protocol = MSF_SEMA_NO_NAME;
    }
    PUSH(solver, solver->types, solver->ntypes, solver->types_cap, made);
    if (solver->ntypes == type) {
        if (kind == TYPE_VARIABLE) {
            solver->nvars--;
        }
        return solver->error_type;
    }

    if (nargs) {
        memcpy(solver->pool + solver->npool, args, nargs * sizeof *args);
    }
    solver->npool += nargs;
    return type;
}


/* A new type variable, bound to nothing yet. */
uint32_t new_variable(Solver *solver) {
    return make_type(solver, TYPE_VARIABLE, 0, NULL, 0);
}


/* A new optional of the type (`T?`). */
uint32_t make_optional(Solver *solver, uint32_t type) {
    return make_type(solver, TYPE_OPTIONAL, MSF_SEMA_NO_NAME, &type, 1);
}


/* A new metatype of `inner` (`T.Type` or `P.Protocol`). */
uint32_t make_metatype(Solver *solver, uint32_t inner, uint8_t metatype_kind) {
    uint32_t made = make_type(solver, TYPE_METATYPE, MSF_SEMA_NO_NAME, &inner, 1);
    if (solver->types[made].kind == TYPE_METATYPE) {
        solver->types[made].as.metatype.metatype_kind = metatype_kind;
    }
    return made;
}


/* A structural existential (`Any`, `AnyObject`, `any P`, `any P & Q`), flattening nested protocol
   compositions. */
uint32_t make_existential(
    Solver *solver, const uint32_t *members, uint32_t nmembers, uint32_t builtin_name
) {
    if (nmembers == 0) {
        return builtin_name == MSF_SEMA_NO_NAME
                   ? solver->error_type
                   : make_type(solver, TYPE_EXISTENTIAL, builtin_name, NULL, 0);
    }
    U32Buf flat = { 0 };
    bool guessed = false;
    for (uint32_t i = 0; i < nmembers; i++) {
        uint32_t m = follow_bindings(solver, members[i]);
        const SolverType *mt = &solver->types[m];
        if (mt->kind == TYPE_ERROR) {
            u32_buf_free(&flat);
            return solver->error_type;
        }
        guessed |= mt->guessed;
        if (mt->kind == TYPE_EXISTENTIAL && mt->nargs > 0) {
            for (uint32_t k = 0; k < mt->nargs; k++) {
                uint32_t sub = type_arg(solver, m, k);
                if (!u32_buf_push(&flat, sub, &solver->out_of_memory)) {
                    u32_buf_free(&flat);
                    return solver->error_type;
                }
            }
        } else {
            if (!u32_buf_push(&flat, m, &solver->out_of_memory)) {
                u32_buf_free(&flat);
                return solver->error_type;
            }
        }
    }
    uint32_t count = flat.count;
    const uint32_t *items = u32_buf_cdata(&flat);
    uint32_t name = count == 1 ? solver->types[items[0]].name : MSF_SEMA_NO_NAME;
    uint32_t made = make_type(solver, TYPE_EXISTENTIAL, name, items, count);
    u32_buf_free(&flat);
    if (solver->types[made].kind == TYPE_EXISTENTIAL) {
        solver->types[made].guessed = guessed;
    }
    return made;
}


/* A structural opaque type (`some P`, `some (P & Q)`). */
uint32_t make_opaque(Solver *solver, uint32_t constraint, OptIndex hidden_by) {
    uint32_t made = make_type(solver, TYPE_OPAQUE, MSF_SEMA_NO_NAME, &constraint, 1);
    if (solver->types[made].kind == TYPE_OPAQUE) {
        solver->types[made].as.opaque.hidden_by = hidden_by;
    }
    return made;
}


/* A structural dependent member (`Base.Index`, `T.Iterator.Element`). */
uint32_t make_dependent_member(
    Solver *solver,
    uint32_t base,
    uint32_t member,
    uint32_t bound,
    uint32_t assoc_protocol,
    uint32_t assoc_decl,
    OptIndex seen_at
) {
    uint32_t made = make_type(solver, TYPE_DEPENDENT_MEMBER, member, &base, 1);
    if (solver->types[made].kind == TYPE_DEPENDENT_MEMBER) {
        solver->types[made].as.dep.bound = bound;
        solver->types[made].as.dep.assoc_protocol = assoc_protocol;
        solver->types[made].as.dep.assoc_decl = assoc_decl;
        solver->types[made].as.dep.seen_at = seen_at;
    }
    return made;
}


/* Extracts the root solver type and ordered member chain `members[0 .. n)` from a structural
   `TYPE_DEPENDENT_MEMBER` chain. Returns 0 when `type` is not a dependent member. */
uint32_t dependent_parts(
    Solver *solver, uint32_t type, uint32_t *root_out, uint32_t *members, uint32_t room
) {
    uint32_t rev[DEP_MAX_PARTS];
    uint32_t n = 0;
    uint32_t cur = follow_bindings(solver, type);
    while (cur != NONE && solver->types[cur].kind == TYPE_DEPENDENT_MEMBER &&
           solver->types[cur].nargs == 1) {
        if (n >= DEP_MAX_PARTS || n >= room) {
            return 0;
        }
        rev[n++] = solver->types[cur].name;
        cur = follow_bindings(solver, type_arg(solver, cur, 0));
    }
    if (!n) {
        return 0;
    }
    if (root_out) {
        *root_out = cur;
    }
    for (uint32_t i = 0; i < n; i++) {
        members[i] = rev[n - 1 - i];
    }
    return n;
}


/* The type's argument `index` (see the pool above). The caller keeps index below its nargs. */
uint32_t type_arg(Solver *solver, uint32_t type, uint32_t index) {
    return solver->pool[solver->types[type].args + index];
}


/*
 * What the type stands for: a variable's binding, followed to its end. A variable bound to
 * nothing is itself; a type that is not a variable, and NONE, are themselves too.
 */
uint32_t follow_bindings(Solver *solver, uint32_t type) {
    while (type != NONE && solver->types[type].kind == TYPE_VARIABLE &&
           solver->types[type].as.var.binding != NONE) {
        type = solver->types[type].as.var.binding;
    }
    return type;
}


/* ── Constraints ───────────────────────────────────────────────────────── */

/*
 * The result of a choice still to be made (a candidate chosen by a later step) is marked
 * `chosen`: its place tells only what is expected of it, not what it is.
 */
static void mark_choice_result(Solver *solver, const Constraint *constraint) {
    bool choice = constraint->kind == CONSTRAINT_CHOICE || constraint->kind == CONSTRAINT_OPERATOR ||
                  constraint->kind == CONSTRAINT_MEMBER || constraint->kind == CONSTRAINT_KEYPATH ||
                  constraint->kind == CONSTRAINT_KEYPATH_USE;
    uint32_t result = choice ? constraint_result(constraint) : NONE;
    if (result < solver->ntypes && solver->types[result].kind == TYPE_VARIABLE) {
        SOLVER_SET_VAR_BOOL(solver, result, chosen, true);
    }
}


/*
 * Each argument of a choice (CONSTRAINT_CHOICE, CONSTRAINT_OPERATOR, CONSTRAINT_MEMBER) that is a
 * variable is marked `argument`. A closure given as one whose result its `return`s give
 * (of_statements: `run(c, { … return Q(…) })`) has that result marked given_to the choice: the
 * constraint's index + 1, `index` being the one it is about to get.
 */
static void mark_choice_arguments(Solver *solver, const Constraint *constraint, uint32_t index) {
    bool choice = constraint->kind == CONSTRAINT_CHOICE || constraint->kind == CONSTRAINT_OPERATOR ||
                  constraint->kind == CONSTRAINT_MEMBER;
    uint32_t args_at = NONE;
    uint32_t nargs = choice ? constraint_call_args(constraint, &args_at) : 0;
    for (uint32_t i = 0; i < nargs; i++) {
        uint32_t given_type = follow_bindings(solver, solver->call_args[args_at + i].t);
        const SolverType *given = &solver->types[given_type];
        if (given->kind == TYPE_VARIABLE) {
            SOLVER_SET_VAR_BOOL(solver, given_type, argument, true);
        }

        uint32_t result = given->kind == TYPE_FUNCTION && given->nargs
                              ? follow_bindings(solver, type_arg(solver, given_type, given->nargs - 1))
                              : NONE;
        if (result != NONE && solver->types[result].kind == TYPE_VARIABLE &&
            cvar_of(solver, result)->of_statements) {
            SOLVER_SET_VAR_OPT(solver, result, given_to, opt_some(index));
        }
    }
}


/*
 * A variable's first conversion (CONSTRAINT_CONVERT) notes where it goes: `into` is the target
 * type + 1. Later conversions of it leave the note as it is (expected_of reads it: a choice's
 * place is known by then).
 */
static void note_first_conversion_target(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_CONVERT || constraint->as.convert.have >= solver->ntypes ||
        constraint->as.convert.want >= solver->ntypes) {
        return;
    }
    uint32_t from_id = follow_bindings(solver, constraint->as.convert.have);
    const SolverType *from = &solver->types[from_id];
    if (from->kind == TYPE_VARIABLE && !opt_has(type_cvar(solver, from)->into)) {
        SOLVER_SET_VAR_OPT(solver, from_id, into, opt_some(constraint->as.convert.want));
    }
}


/*
 * Per-parameter flags (MSF_SEMA_TY_PARAM_*) on a TYPE_FUNCTION: stored in Solver.fn_param_flags
 * only when at least one parameter has a non-zero flag (OPT_NONE otherwise). Always marks
 * `marks_known = true`. Safe inside active trials via SOLVER_SET_TYPE_* and trial rewind of
 * `nfn_param_flags`.
 */
void set_fn_param_flags(Solver *solver, uint32_t fn_id, const uint8_t *flags, uint32_t nparams) {
    if (solver->types[fn_id].kind != TYPE_FUNCTION) {
        return;
    }
    uint32_t nfn_params = solver->types[fn_id].nargs > 0 ? solver->types[fn_id].nargs - 1 : 0;
    uint32_t count = nparams < nfn_params ? nparams : nfn_params;
    bool any = false;
    for (uint32_t i = 0; i < count; i++) {
        if (flags[i] != 0) {
            any = true;
            break;
        }
    }
    if (!any) {
        SOLVER_SET_TYPE_OPT(solver, fn_id, as.fn.param_flags, OPT_NONE);
        SOLVER_SET_TYPE_BOOL(solver, fn_id, as.fn.marks_known, true);
        return;
    }
    MAKE_ROOM_FOR(
        solver, solver->fn_param_flags, solver->nfn_param_flags, solver->fn_param_flags_cap,
        nfn_params
    );
    if (solver->out_of_memory || solver->nfn_param_flags + nfn_params > solver->fn_param_flags_cap) {
        return;
    }
    uint32_t at = solver->nfn_param_flags;
    memcpy(solver->fn_param_flags + at, flags, count);
    if (nfn_params > count) {
        memset(solver->fn_param_flags + at + count, 0, nfn_params - count);
    }
    solver->nfn_param_flags += nfn_params;
    SOLVER_SET_TYPE_OPT(solver, fn_id, as.fn.param_flags, opt_from(at));
    SOLVER_SET_TYPE_BOOL(solver, fn_id, as.fn.marks_known, true);
}

void set_fn_param_flags_from_ty(Solver *solver, uint32_t fn_id, MsfSemaTy type) {
    if (solver->types[fn_id].kind != TYPE_FUNCTION) {
        return;
    }
    uint32_t nfn_params = solver->types[fn_id].nargs > 0 ? solver->types[fn_id].nargs - 1 : 0;
    uint32_t ntype_params =
        type.nargs > (uint32_t)type.thrown ? type.nargs - (uint32_t)type.thrown - 1 : 0;
    uint32_t count = ntype_params < nfn_params ? ntype_params : nfn_params;
    const MsfSemaTy *tyargs = solver->bind->out->tyargs;
    bool any = false;
    for (uint32_t i = 0; i < count; i++) {
        if (tyargs[type.args + i].param_flags != 0) {
            any = true;
            break;
        }
    }
    if (!any) {
        SOLVER_SET_TYPE_OPT(solver, fn_id, as.fn.param_flags, OPT_NONE);
        SOLVER_SET_TYPE_BOOL(solver, fn_id, as.fn.marks_known, true);
        return;
    }
    MAKE_ROOM_FOR(
        solver, solver->fn_param_flags, solver->nfn_param_flags, solver->fn_param_flags_cap,
        nfn_params
    );
    if (solver->out_of_memory || solver->nfn_param_flags + nfn_params > solver->fn_param_flags_cap) {
        return;
    }
    uint32_t at = solver->nfn_param_flags;
    for (uint32_t i = 0; i < count; i++) {
        solver->fn_param_flags[at + i] = tyargs[type.args + i].param_flags;
    }
    if (nfn_params > count) {
        memset(solver->fn_param_flags + at + count, 0, nfn_params - count);
    }
    solver->nfn_param_flags += nfn_params;
    SOLVER_SET_TYPE_OPT(solver, fn_id, as.fn.param_flags, opt_from(at));
    SOLVER_SET_TYPE_BOOL(solver, fn_id, as.fn.marks_known, true);
}

void set_fn_param_flags_from_params(
    Solver *solver,
    uint32_t fn_id,
    const MsfSemaParam *params,
    uint32_t nparams
) {
    if (solver->types[fn_id].kind != TYPE_FUNCTION) {
        return;
    }
    uint32_t nfn_params = solver->types[fn_id].nargs > 0 ? solver->types[fn_id].nargs - 1 : 0;
    uint32_t count = nparams < nfn_params ? nparams : nfn_params;
    bool any = false;
    for (uint32_t i = 0; i < count; i++) {
        if (params[i].flags & (MSF_SEMA_PARAM_INOUT | MSF_SEMA_PARAM_VARIADIC)) {
            any = true;
            break;
        }
    }
    if (!any) {
        SOLVER_SET_TYPE_OPT(solver, fn_id, as.fn.param_flags, OPT_NONE);
        SOLVER_SET_TYPE_BOOL(solver, fn_id, as.fn.marks_known, true);
        return;
    }
    MAKE_ROOM_FOR(
        solver, solver->fn_param_flags, solver->nfn_param_flags, solver->fn_param_flags_cap,
        nfn_params
    );
    if (solver->out_of_memory || solver->nfn_param_flags + nfn_params > solver->fn_param_flags_cap) {
        return;
    }
    uint32_t at = solver->nfn_param_flags;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t flags = 0;
        if (params[i].flags & MSF_SEMA_PARAM_INOUT) {
            flags |= MSF_SEMA_TY_PARAM_MARKED;
        }
        if (params[i].flags & MSF_SEMA_PARAM_VARIADIC) {
            flags |= MSF_SEMA_TY_PARAM_TAIL;
        }
        solver->fn_param_flags[at + i] = flags;
    }
    if (nfn_params > count) {
        memset(solver->fn_param_flags + at + count, 0, nfn_params - count);
    }
    solver->nfn_param_flags += nfn_params;
    SOLVER_SET_TYPE_OPT(solver, fn_id, as.fn.param_flags, opt_from(at));
    SOLVER_SET_TYPE_BOOL(solver, fn_id, as.fn.marks_known, true);
}

/*
 * A tuple element used by number (CONSTRAINT_MEMBER of no name, `member.tuple_index` the element's
 * index: `f(t).0`) of a choice's result: elements_used keeps the highest index + 1, so that a
 * candidate whose result has fewer elements does not fit.
 */
static void note_element_used_by_number(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_MEMBER || constraint->as.member.name != MSF_SEMA_NO_NAME ||
        constraint->as.member.base >= solver->ntypes) {
        return;
    }
    uint32_t base_id = follow_bindings(solver, constraint->as.member.base);
    const SolverType *base = &solver->types[base_id];
    uint32_t index = constraint->as.member.tuple_index;
    if (base->kind == TYPE_VARIABLE && type_cvar(solver, base)->chosen && index < UINT32_MAX &&
        type_cvar(solver, base)->elements_used < index + 1) {
        SOLVER_SET_VAR_U32(solver, base_id, elements_used, index + 1);
    }
}


/*
 * The result of an operator (CONSTRAINT_OPERATOR) whose every operand is a literal not awaited,
 * or itself such a result (`0.5 * 0.5 + 1`), is marked of_literals: its operands tell nothing of
 * it, its place may. An operator with no operands is not.
 */
static void mark_operator_of_literals(Solver *solver, const Constraint *constraint) {
    if (constraint->kind != CONSTRAINT_OPERATOR || constraint->as.op.result >= solver->ntypes ||
        solver->types[constraint->as.op.result].kind != TYPE_VARIABLE) {
        return;
    }
    bool literals = constraint->as.op.nargs > 0;
    for (uint32_t i = 0; i < constraint->as.op.nargs && literals; i++) {
        const SolverType *operand =
            &solver->types[follow_bindings(solver, solver->call_args[constraint->as.op.args + i].t)];
        literals = operand->kind == TYPE_VARIABLE && !type_cvar(solver, operand)->awaited &&
                   (opt_has(type_cvar(solver, operand)->lit_of) ||
                    type_cvar(solver, operand)->of_literals);
    }
    SOLVER_SET_VAR_BOOL(solver, constraint->as.op.result, of_literals, literals);
}


/*
 * The constraint kept (not done yet), and added to the component being solved when a step makes
 * it (component_add); its index.
 *
 * Before it is kept, the types it mentions are marked (the helpers above, in this order). The
 * marks stay even when keeping it fails: memory has run out then, and the solve is given up.
 *
 * NONE: memory ran out, now or before. Once it has, nothing more is made: a store that failed
 * (store_arguments, store_candidates, make_type) left the constraint's arguments, candidates or
 * types out, and reading them would read past what is there.
 */
uint32_t add_constraint(Solver *solver, Constraint constraint) {
    if (solver->out_of_memory) {
        return NONE;
    }

    uint32_t index = solver->nconstraints;
    constraint.done = false;
    mark_choice_result(solver, &constraint);
    mark_choice_arguments(solver, &constraint, index);
    note_first_conversion_target(solver, &constraint);
    note_element_used_by_number(solver, &constraint);
    mark_operator_of_literals(solver, &constraint);

    PUSH(solver, solver->constraints, solver->nconstraints, solver->constraints_cap, constraint);
    if (solver->nconstraints == index) {
        return NONE;
    }
    component_add(solver, index);
    return index;
}


/* The two types are to be one (CONSTRAINT_EQUAL); see add_constraint. */
void require_equal(Solver *solver, uint32_t one, uint32_t other) {
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_EQUAL, .as.equal = { .lhs = one, .rhs = other } }
    );
}


/*
 * A call's count arguments copied into solver->call_args; the index the first is at.
 * No arguments: the current end, nothing copied. Memory ran out: 0, which is also a valid index;
 * out_of_memory is set, so add_constraint refuses the constraint that would read them.
 */
uint32_t store_arguments(Solver *solver, const ConstraintArg *args, uint32_t count) {
    if (!count) {
        return solver->ncall_args;
    }
    MAKE_ROOM_FOR(solver, solver->call_args, solver->ncall_args, solver->call_args_cap, count);
    if (solver->ncall_args + count > solver->call_args_cap) {
        return 0;
    }

    uint32_t at = solver->ncall_args;
    memcpy(solver->call_args + at, args, count * sizeof *args);
    solver->ncall_args += count;
    return at;
}


/*
 * A choice's count candidate targets copied into solver->candidates, each with its base into
 * solver->candidate_bases (bases NULL: NONE each, the choice's own base); the index the first is
 * at. No candidates: the current end. Memory ran out: 0, as store_arguments.
 */
uint32_t store_candidates(
    Solver *solver,
    const uint32_t *targets,
    const uint32_t *bases,
    uint32_t count
) {
    if (!count) {
        return solver->ncandidates;
    }
    MAKE_ROOM_FOR(solver, solver->candidates, solver->ncandidates, solver->candidates_cap, count);
    MAKE_ROOM_FOR(
        solver, solver->candidate_bases, solver->ncandidates, solver->candidate_bases_cap, count
    );
    if (solver->ncandidates + count > solver->candidates_cap ||
        solver->ncandidates + count > solver->candidate_bases_cap) {
        return 0;
    }

    uint32_t at = solver->ncandidates;
    memcpy(solver->candidates + at, targets, count * sizeof *targets);
    for (uint32_t k = 0; k < count; k++) {
        solver->candidate_bases[at + k] = bases ? bases[k] : NONE;
    }
    solver->ncandidates += count;
    return at;
}


/*
 * The type the choice's candidate `index` is a member of: its own base, else the choice's
 * (as.choice.base).
 */
uint32_t candidate_base(Solver *solver, const Constraint *choice, uint32_t index) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    uint32_t base = solver->candidate_bases[choice->as.choice.candidates + index];
    return base != NONE ? base : choice->as.choice.base;
}
