/*
 * step_members.c
 *
 * Member, associated-type, sequence-element, implicit-member, and tuple-element constraint steps
 * (`associated_type_step`, `element_step`, `implicit_member_step`, `member_step`) plus
 * `fully_known`.
 *
 * Core question: how are dot-members, implicit `.member` lookups, initializers, tuple elements,
 * sequence elements, and associated types resolved? Dispatched from `step.c:step_constraint`.
 */
#include "step_internal.h"

enum { MAX_SUPERCLASS_DEPTH = 64, MAX_TYPE_DEPTH = 8 };
#define LENGTH_OF(array) (sizeof(array) / sizeof((array)[0]))



/* ============================================================
 * CONSTRAINT_ASSOCIATED_TYPE: `Owner.Name`
 * ============================================================ */

/*
 * `Owner.name` of a nominal owner by one measure of the `witness` rule; NONE when not found so.
 * MSF_SEMA_WITNESS_PARAMETER: the owner's own type parameter of the name, its argument. The other
 * measures: what the owner's witness of the associated type says (`typealias Element = Bound`:
 * of the owner's arguments; the outer type's parameter, of arguments not known here: the error
 * type). *witness: the owner's witness, looked up once for all the measures (*looked).
 */
static uint32_t witness_by_measure(
    Solver *solver, uint32_t owner, uint32_t name, uint8_t measure, WitnessOf *witness, bool *looked
) {
    Bind *bind = solver->bind;
    const SolverType *owner_type = &solver->types[owner];
    U32Buf names = { 0 };
    uint32_t count = context_params_of(bind, owner_type->name, owner_type->nargs, &names);
    const uint32_t *name_items = u32_buf_cdata(&names);

    if (measure == MSF_SEMA_WITNESS_PARAMETER) { /* its own parameter of the name: its argument */
        for (uint32_t i = 0; i < count && i < owner_type->nargs; i++) {
            if (name_items[i] == name) {
                u32_buf_free(&names);
                return type_arg(solver, owner, i);
            }
        }
        u32_buf_free(&names);
        return NONE;
    }

    /* (a protocol's associated type's name, of a type declared once) */
    uint32_t said = MSF_SEMA_NO_NAME;

    if (!*looked) { /* (once for all the measures: a lookup) */
        *looked = true;
        witness->count = UINT32_MAX;

        if (name != owner_type->name && witnessable(bind, solver->chains, owner_type->name, name) &&
            declared_once(bind, owner_type->name)) {
            *witness = witness_of(bind, solver->chains, owner_type->name, name);
        }
    }

    /* its parameter: its argument's (`parameter`), not an alias */
    if (witness->count != UINT32_MAX && !witness->own_parameter) {
        said = witness_by(bind, solver->chains, witness, measure);
    }

    /* `typealias Element = Bound`: of its arguments (ClosedRange<Int>) */
    if (said != MSF_SEMA_NO_NAME && said != name) {
        TypeParamMap own = { .count = 0, .fresh = false };

        for (uint32_t i = 0; i < count && i < owner_type->nargs; i++) {
            type_param_map_add(solver, &own, name_items[i], type_arg(solver, owner, i));
        }

        bool own_parameter = map_find(&own, said) != NONE;

        /* `Dictionary.Keys`'s `Element = Key`: Key its outer's, of arguments not known here */
        if (!own_parameter && outer_parameter(bind, owner_type->name, said)) {
            type_param_map_free(&own);
            u32_buf_free(&names);
            return solver->error_type;
        }

        uint32_t resolved = instantiate_type(
            solver, upgrade_protocol_value(bind, named_ty(bind, MSF_SEMA_TY_NOMINAL, said)), &own, 0
        );
        type_param_map_free(&own);
        u32_buf_free(&names);
        return resolved;
    }

    u32_buf_free(&names);
    return NONE;
}


/*
 * The type an associated type of `owner` is found to be through an alias (`typealias Input =
 * Value` of IntStyle<Int>: Int), as written there: a copy of it marked with the dotted name
 * (`IntStyle<Int>.Input`, SolverType.written), which a message shows. The type itself when it is
 * no nominal or tuple type, or the name cannot be made.
 */
static uint32_t written_as_member(Solver *solver, uint32_t type, uint32_t owner, uint32_t member) {
    Bind *bind = solver->bind;
    type = follow_bindings(solver, type);
    MsfSemaTy owner_sc;
    const SolverType *found = &solver->types[type];

    if ((found->kind != TYPE_NOMINAL && found->kind != TYPE_TUPLE &&
         found->kind != TYPE_EXISTENTIAL) ||
        !export_type(solver, owner, &owner_sc, 0)) {
        return type;
    }

    uint32_t name = dotted_name(bind, ty_spelled_canonical(bind, owner_sc, false), member);
    if (name == MSF_SEMA_NO_NAME) {
        return type;
    }

    uint32_t count = solver->types[type].nargs;
    U32Buf args = { 0 };
    if (count && !u32_buf_reserve(&args, count, &solver->out_of_memory)) {
        return type;
    }
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t i = 0; i < count; i++) {
        arg_items[i] = type_arg(solver, type, i);
    }

    uint32_t copy =
        make_type(solver, solver->types[type].kind, solver->types[type].name, arg_items, count);
    u32_buf_free(&args);
    if (copy == solver->error_type) {
        return copy;
    }
    SolverType made = solver->types[type];
    made.args = solver->types[copy].args;
    made.written = opt_some(name);
    solver->types[copy] = made;
    return copy;
}


/*
 * `Owner.name` that none of the `witness` rule's measures finds by a name: an alias of more than
 * one name (`String.UTF8View.Element = UTF8.CodeUnit`), as written (types/named.c member_type),
 * then a nested type declared of the dotted name (`String.Index`). The error type when there is
 * none, or for an alias not followed here (`Range.Element`, where `Range` alone may be a nested
 * one too: not known).
 */
static uint32_t written_witness(Solver *solver, uint32_t owner, uint32_t name) {
    Bind *bind = solver->bind;
    MsfSemaTy owner_sc, member;

    if (export_type(solver, owner, &owner_sc, 0) &&
        ty_is_resolved(member = member_type_named(bind, owner_sc, name))) {
        uint32_t type = instantiate_written(solver, member, NONE);

        return member.nargs ? type : written_as_member(solver, type, owner, name);
    }

    uint32_t nested = dotted_name(bind, solver->types[owner].name, name);
    return nested != MSF_SEMA_NO_NAME && nominal_named(bind, nested)
               ? make_type(solver, TYPE_NOMINAL, nested, NULL, 0)
               : solver->error_type;
}


StepResult associated_type_step(Solver *solver, const Constraint *associated, bool force) {
    assert(associated->kind == CONSTRAINT_ASSOCIATED_TYPE);
    Bind *bind = solver->bind;
    uint32_t owner = follow_bindings(solver, associated->as.assoc_type.owner);
    if (solver->types[owner].kind == TYPE_OPAQUE && solver->types[owner].nargs == 1) {
        owner = follow_bindings(solver, type_arg(solver, owner, 0));
    }
    if (solver->types[owner].kind == TYPE_EXISTENTIAL && solver->types[owner].nargs == 1) {
        owner = follow_bindings(solver, type_arg(solver, owner, 0));
    }
    const SolverType *owner_type = &solver->types[owner];

    if (owner_type->kind == TYPE_VARIABLE) {
        return wait_unless_forced(solver, associated->as.assoc_type.result, force);
    }

    if (type_is_param_like(owner_type)) {
        uint32_t member =
            parameter_member(solver, owner, associated->as.assoc_type.name, associated->node, 0);
        MatchResult unified = unify_checked(solver, associated->as.assoc_type.result, member, 0);
        if (unified == MATCH_LIMIT) {
            note_limit_at_node(solver->bind, associated->node);
            return step_done(OUTCOME_LIMIT);
        }
        if (member == solver->error_type) {
            return step_done(OUTCOME_UNKNOWN);
        }
        return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
    }

    if (owner_type->kind != TYPE_NOMINAL) {
        return finish_unknown(solver, associated->as.assoc_type.result);
    }

    uint32_t found = NONE; /* as the `witness` rule orders where it is found */
    WitnessOf witness;
    bool looked = false;
    uint8_t by = MSF_SEMA_NWITNESS;

    for (uint8_t k = 0; k < bind->rules->nwitness_by && found == NONE; k++) {
        found = witness_by_measure(
            solver, owner, associated->as.assoc_type.name, by = bind->rules->witness_by[k],
            &witness, &looked
        );
    }

    if (found != NONE && found != solver->error_type && by == MSF_SEMA_WITNESS_ALIAS) {
        found = written_as_member(
            solver, found, owner, associated->as.assoc_type.name
        ); /* `IntStyle<Int>.Input` */
    }

    /*
     * `[1, 2].indices`, an alias written of its owner's members (`(A.Element, B.Element)`,
     * `zip([1], [2])`): the owner's elements' types not known yet (forced: their literals'
     * defaults first), what its associated type is written as with them.
     */
    if (found == NONE && !fully_known(solver, owner, 0) &&
        (!force || awaits_literal_default(solver, owner))) {
        return step_wait();
    }

    uint32_t type =
        found != NONE ? found : written_witness(solver, owner, associated->as.assoc_type.name);
    MatchResult unified = unify_checked(solver, associated->as.assoc_type.result, type, 0);
    if (unified == MATCH_LIMIT) {
        note_limit_at_node(solver->bind, associated->node);
        return step_done(OUTCOME_LIMIT);
    }
    if (type == solver->error_type) {
        return step_done(OUTCOME_UNKNOWN);
    }
    return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}


/* ============================================================
 * CONSTRAINT_ELEMENT: A SEQUENCE'S ELEMENT
 * ============================================================ */

/*
 * Is the type known through and through: no variable and no error in it, down its arguments (up
 * to MAX_TYPE_DEPTH deep; deeper: not known)? export_type's question, with nothing written.
 */
bool fully_known(Solver *solver, uint32_t type, int depth) {
    type = follow_bindings(solver, type);
    const SolverType *of = &solver->types[type];

    if (of->kind == TYPE_VARIABLE || of->kind == TYPE_ERROR || depth > MAX_TYPE_DEPTH) {
        return false;
    }

    for (uint32_t i = 0; i < of->nargs; i++) {
        if (!fully_known(solver, type_arg(solver, type, i), depth + 1)) {
            return false;
        }
    }

    return true;
}


typedef struct {
    uint32_t scope;
    bool opened;
} OpenPack;

/* Each iteration opens a scalar parameter for every pack in its expansion pattern. An
 * expansion inside the pattern binds its own pack elements. */
static MsfSemaTy open_pack_pattern(Bind *bind, MsfSemaTy type, int depth, void *context) {
    OpenPack *pack = context;
    if (type.kind == MSF_SEMA_TY_PACK_EXPANSION) {
        return type;
    }
    if (type.kind == MSF_SEMA_TY_GENERIC_PARAM && type.pack) {
        type.pack = false;
        type.param_scope = pack->scope + 1;
        type.written = 0;
        pack->opened = true;
    }
    return ty_map_args(bind, type, depth, TY_MAP_FAIL_ON_NONE, open_pack_pattern, pack);
}

static uint32_t open_pack_element(Solver *solver, MsfSemaTy expansion, uint32_t scope) {
    Bind *bind = solver->bind;
    OpenPack pack = { .scope = scope };
    MsfSemaTy pattern = bind->out->tyargs[expansion.args];
    MsfSemaTy opened = open_pack_pattern(bind, pattern, 0, &pack);
    if (!pack.opened || !ty_is_resolved(opened)) {
        return solver->error_type;
    }

    /* The pattern already has resolved parameter identities. */
    TypeParamMap params = { 0 };
    uint32_t type = instantiate_type(solver, opened, &params, 0);
    type_param_map_free(&params);
    return type;
}

/* A pack expansion supplies its opened pattern. An ordinary sequence supplies the named
 * element type from the `typed` rule. Wait for the sequence type before resolving either. */
StepResult element_step(Solver *solver, const Constraint *element_of_sequence, bool force) {
    assert(element_of_sequence->kind == CONSTRAINT_ELEMENT);
    Bind *bind = solver->bind;
    uint32_t sequence = follow_bindings(solver, element_of_sequence->as.element.sequence);
    uint32_t result = element_of_sequence->as.element.result;

    if (solver->types[sequence].kind == TYPE_VARIABLE) {
        return wait_unless_forced(solver, result, force);
    }

    /*
     * `Array<T>`, T not known yet: a choice's (`Array(s.utf16)`), a literal's elements'
     * (`[(name, VT())]`), waited for.
     */
    if (!force && !fully_known(solver, sequence, 0)) {
        return step_wait();
    }

    const MsfSemaTyped *rule = &bind->rules->typeds[element_of_sequence->as.element.typed_rule];

    /*
     * `for u in h.unicodeScalars`, H a StringProtocol: its element as a member of it is
     * (parameter_member: the requirements, `UnicodeScalarView.Element == Unicode.Scalar`).
     */
    if (type_is_param_like(&solver->types[sequence])) {
        uint32_t name = typed_element_name(bind, rule);

        if (name == MSF_SEMA_NO_NAME) { /* (memory ran out) */
            return finish_unknown(solver, result);
        }

        uint32_t member = parameter_member(solver, sequence, name, element_of_sequence->node, 0);
        MatchResult unified = unify_checked(solver, result, member, 0);
        if (unified == MATCH_LIMIT) {
            note_limit_at_node(solver->bind, element_of_sequence->node);
            return step_done(OUTCOME_LIMIT);
        }
        if (member == solver->error_type) {
            return step_done(OUTCOME_UNKNOWN);
        }
        return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
    }

    MsfSemaTy sequence_ty;
    if (!export_type(solver, sequence, &sequence_ty, 0)) {
        return finish_unknown(solver, result);
    }

    uint32_t element;
    if (msf_sema_ty_is_pack_expansion(sequence_ty)) {
        element = open_pack_element(solver, sequence_ty, element_of_sequence->as.element.scope);
        if (element == solver->error_type) {
            return finish_unknown(solver, result);
        }
    } else {
        uint32_t elem_name = typed_element_name(bind, rule);
        MsfSemaTy member = elem_name == MSF_SEMA_NO_NAME
                               ? ty_none()
                               : member_type_named(bind, sequence_ty, elem_name);
        if (member.kind == MSF_SEMA_TY_NONE) {
            return finish_unknown(solver, result);
        }
        element = instantiate_written(solver, member, element_of_sequence->node);
    }

    MatchResult unified = unify_checked(solver, result, element, 0);
    if (unified == MATCH_LIMIT) {
        note_limit_at_node(solver->bind, element_of_sequence->node);
        return step_done(OUTCOME_LIMIT);
    }
    return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}


/* ============================================================
 * CONSTRAINT_IMPLICIT_MEMBER, CONSTRAINT_MEMBER: MEMBERS
 * ============================================================ */

/*
 * Is the member's name one of the optional type itself (`.some`, `.none`) that what it wraps
 * has not (and may not have: its members all known)?
 */
static bool
optional_alone_has(Solver *solver, const Constraint *member, uint32_t optional, uint32_t wrapped) {
    assert(member->kind == CONSTRAINT_IMPLICIT_MEMBER);
    U32Buf candidates = { 0 };
    bool open, on_type;
    uint32_t on_optional = make_type(solver, TYPE_METATYPE, 0, &optional, 1),
             on_wrapped = make_type(solver, TYPE_METATYPE, 0, &wrapped, 1);
    uint32_t on_wrapped_count = members_on(
        solver, on_wrapped, member->as.implicit_member.name, member->node, &candidates, &open,
        &on_type
    );

    if (on_wrapped_count) {
        u32_buf_free(&candidates);
        return false;
    }

    uint32_t on_optional_count = members_on(
        solver, on_optional, member->as.implicit_member.name, member->node, &candidates, &open,
        &on_type
    );
    u32_buf_free(&candidates);
    return on_optional_count != 0;
}


/*
 * The known type a value of the variable converts to (a conversion not done yet: an optional
 * place waits for what it unwraps, `case .a:` of an `E?`); NONE when there is none.
 */
static uint32_t converted_to(Solver *solver, uint32_t value) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];

        if (other->kind == CONSTRAINT_CONVERT && !other->done &&
            follow_bindings(solver, other->as.convert.have) == value &&
            solver->types[follow_bindings(solver, other->as.convert.want)].kind != TYPE_VARIABLE) {
            return follow_bindings(solver, other->as.convert.want);
        }
    }

    return NONE;
}


/*
 * `.red`: a member of the place's type (`implicit_member.place`), looked up on the type itself
 * (what an optional place wraps; a member only the optional has, `.some`, on the optional). A
 * place not known takes the type its value converts to, when forced or when that is an optional
 * (`let q: E? = .a(7)`: E's, before 7 is an Int by default). The constraint becomes a
 * CONSTRAINT_MEMBER on that type's metatype, stepped at once; it waits while the type is not
 * known.
 */
StepResult
implicit_member_step(Solver *solver, uint32_t constraint_index, const Constraint *implicit, bool force) {
    assert(implicit->kind == CONSTRAINT_IMPLICIT_MEMBER);
    uint32_t optional = follow_bindings(solver, implicit->as.implicit_member.place), place = optional;
    uint32_t converted =
        solver->types[optional].kind == TYPE_VARIABLE ? converted_to(solver, optional) : NONE;

    if (converted != NONE && (force || solver->types[converted].kind == TYPE_OPTIONAL)) {
        place = optional = converted;
    }

    place = without_optionals(solver, place);

    if (solver->types[place].kind == TYPE_VARIABLE) {
        return wait_unless_forced(solver, implicit->as.implicit_member.result, force);
    }

    if (place != optional && optional_alone_has(solver, implicit, optional, place)) {
        place = optional;
    }

    uint32_t on_type = make_type(solver, TYPE_METATYPE, 0, &place, 1);
    solver_replace_constraint(
        solver,
        constraint_index,
        (Constraint){ .kind = CONSTRAINT_MEMBER,
                      .node = implicit->node,
                      .as.member = { .base = on_type,
                                     .result = implicit->as.implicit_member.result,
                                     .name = implicit->as.implicit_member.name,
                                     .args = implicit->as.implicit_member.args,
                                     .nargs = implicit->as.implicit_member.nargs,
                                     .call = implicit->as.implicit_member.call } }
    );
    if (solver->out_of_memory) {
        return step_stopped();
    }
    return step_constraint(solver, constraint_index, force);
}


/*
 * The result of an initializer's call made by the type's own name (`C()`, not `Self()` nor
 * `type(of: x).init()`): a copy of the result type marked `own_init` (for `converts … dynamic`),
 * a guess's still a guess; else the result itself.
 */
uint32_t own_init_result(Solver *solver, const Constraint *call, uint32_t result) {
    Bind *bind = solver->bind;
    uint32_t made = follow_bindings(solver, result), callee;

    if (solver->types[made].kind != TYPE_NOMINAL || solver->types[made].nargs ||
        !init_name(bind, constraint_name(call)) || call->node == NONE ||
        node(bind, call->node)->kind != MSF_PARSER_LEAF || !name_of(bind, call->node, &callee) ||
        callee != solver->types[made].name) {
        return result;
    }

    uint32_t copy = make_type(solver, TYPE_NOMINAL, solver->types[made].name, NULL, 0);
    if (solver->types[copy].kind == TYPE_NOMINAL) {
        solver->types[copy].guessed = solver->types[made].guessed; /* (a guess's stays one) */
        solver->types[copy].as.nominal.own_init = true;
    }
    return copy;
}


/*
 * The file's one declaration of the type named `name` whose implicit initializer a call on the
 * type may take (`struct P`; implicit_init_target): the candidate that stands for that
 * initializer among others (target_type); NONE when there is none, or more than one. The
 * declarations of a type are chained by name once (Solver.type_declarations); memory running out
 * then is noted (Solver.out_of_memory) and gives NONE.
 */
static uint32_t type_declaration(Solver *solver, uint32_t name) {
    Bind *bind = solver->bind;
    const MsfSemaResult *out = bind->out;
    Chains *by_type = &solver->type_declarations;

    if (!by_type->keys) { /* (the declarations' types are summed up by now: made once) */
        if (!chains_init(by_type, out->ndecls, out->ndecls)) {
            solver->out_of_memory = true;
            return NONE;
        }

        for (uint32_t declaration = 0; declaration < out->ndecls; declaration++) {
            if (msf_sema_ty_is_metatype(out->decls[declaration].type)) {
                MsfSemaTy inner = msf_sema_ty_inner(out->tyargs, out->decls[declaration].type);
                if (inner.name != MSF_SEMA_NO_NAME) {
                    chains_push(by_type, inner.name, (int32_t)declaration);
                }
            }
        }
    }

    uint32_t found = NONE;
    uint32_t type = make_type(solver, TYPE_NOMINAL, name, NULL, 0);

    for (int32_t declaration = chain(by_type, name); declaration >= 0;
         declaration = by_type->next[declaration]) {
        if (implicit_init_target(solver, (uint32_t)declaration, type)) {
            if (found != NONE) {
                return NONE;
            }
            found = declaration;
        }
    }

    return found;
}


/*
 * A call of the implicit initializer (`memberwise`) of the class or struct named `owner`, on the
 * type the call's as.member.base is the metatype of (an inherited one's too: `D1()` of `class Base
 * {}`). `only`: the file's type (out->types) a written `T()` names, -1 any (implicit_init_of).
 *
 * When it takes the arguments, the call is made of it: a conversion per argument, the result of
 * the type (its parameters nothing tells kept for note_found), and the decision noted
 * (note_initializer); true. When it does not, and the type has no other initializer (`others`
 * 0), the call is reported. An implicit initializer too long to make is noted as a limit
 * (note_limit), not as none. False when the call is not made of it.
 */
static bool call_implicit_initializer(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *call,
    uint32_t owner,
    int32_t only,
    uint32_t others
) {
    assert(call->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    const ConstraintArg *args = solver->call_args + call->as.member.args;
    /* implicit_init_of: 1 one, 0 none, -1 not known */
    int found = owner == MSF_SEMA_NO_NAME ? 0 : implicit_init_of(bind, owner, only, &params);

    if (found != 1) {
        param_buf_free(&params);
        return false;
    }

    const MsfSemaParam *param_items = param_buf_cdata(&params);
    if (match_args(solver, param_items, params.count, args, call->as.member.nargs, &param_of, false)) {
        const uint32_t *param_of_items = u32_buf_cdata(&param_of);
        uint32_t type =
            follow_bindings(solver, type_arg(solver, follow_bindings(solver, call->as.member.base), 0));
        TypeParamMap own = written_at(call->node); /* `G(v: 1)` of `G<$0>`: T its argument */
        own.fresh = true;
        U32Buf names = { 0 };
        uint32_t count = params_of(bind, owner, &names);
        const uint32_t *name_items = u32_buf_cdata(&names);

        for (uint32_t i = 0; i < count && i < solver->types[type].nargs; i++) {
            type_param_map_add(solver, &own, name_items[i], type_arg(solver, type, i));
        }
        u32_buf_free(&names);

        for (uint32_t i = 0; i < call->as.member.nargs; i++) {
            add_constraint(
                solver,
                (Constraint){ .kind = CONSTRAINT_CONVERT,
                              .node = args[i].node,
                              .as.convert = {
                                  .have = args[i].t,
                                  .want = instantiate_type(
                                      solver, param_items[param_of_items[i]].type, &own, 0
                                  ),
                                  .rule = -1
                              } }
            );
        }

        unify(solver, call->as.member.result, own_init_result(solver, call, type), 0);
        keep_callee_parameters(solver, &own, own.count);

        uint32_t declaration = type_declaration(solver, owner);
        note_found(
            solver, constraint_index, declaration, call->node, type,
            !call->as.member.nargs &&
                implicit_init_alongside(bind, owner, only, param_items, params.count)
        );
        note_initializer(
            solver, constraint_index, call, declaration, type, &own, param_items, params.count,
            param_of_items
        );
        type_param_map_free(&own);
        u32_buf_free(&param_of);
        param_buf_free(&params);
        return true;
    }

    CallArgs written = { 0 }; /* `P(x: 1, y: 2)`: its implicit one alone, which does not take them */

    if (!others && call->node != NONE && call_of(solver, call->node, &written)) {
        report_call(
            bind, &written, param_items, params.count,
            takes(bind, param_items, params.count, &written), true
        );
        call_args_free(&written);
    }

    u32_buf_free(&param_of);
    param_buf_free(&params);
    return false;
}


/*
 * The file's type (an index of out->types) the called leaf names: its reference's one target's
 * (`T()`, the local `struct T` that hides the outer one), not an extension; -1 when it is not one.
 */
static int32_t called_type(Solver *solver, uint32_t leaf) {
    Bind *bind = solver->bind;
    MsfSemaRef ref;

    if (leaf == NONE || node(bind, leaf)->kind != MSF_PARSER_LEAF ||
        !ref_at(bind, node(bind, leaf)->first, &ref) || ref.count != 1) {
        return -1;
    }

    uint32_t target = bind->out->targets[ref.first];

    if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target)) {
        return -1;
    }

    for (size_t type_index = 0; type_index < bind->out->ntypes; type_index++) {
        if (bind->type_kept.v[type_index].node == bind->out->decls[target].typed_node &&
            !bind->out->types[type_index].extends) {
            return (int32_t)type_index;
        }
    }

    return -1;
}


/*
 * The candidates of `T(…)` (`initializers`, the call's as.member.base T's metatype): T's own
 * initializers (members_on) into candidates[] (`room` of them); how many.
 *
 * When T's one declaration (type_declaration) has an implicit initializer too, it stands beside
 * them (`extension P { init(x: String) }` beside `P(x: Int)`). Else T's implicit initializer is
 * tried (call_implicit_initializer) and, when T has none of its own, its superclass's, up the
 * chain (MAX_SUPERCLASS_DEPTH classes): an implicit one that takes the call makes it (*done set,
 * 0 returned). Nothing of that is tried while T's members are not all known (*open).
 */
static uint32_t gather_initializers(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *call,
    U32Buf *candidates,
    bool *open,
    bool *done
) {
    assert(call->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    uint32_t type =
        follow_bindings(solver, type_arg(solver, follow_bindings(solver, call->as.member.base), 0));
    uint32_t name =
        solver->types[type].kind == TYPE_NOMINAL ? solver->types[type].name : MSF_SEMA_NO_NAME;
    bool meta;
    uint32_t count = members_on(
        solver, call->as.member.base, call->as.member.name, call->node, candidates, open, &meta
    );
    *done = false;

    uint32_t own = count ? type_declaration(solver, name) : NONE;
    if (own != NONE) {
        ParamBuf params = { 0 };
        bool has_implicit = implicit_init(bind, name, &params) == 1;
        param_buf_free(&params);
        if (has_implicit) {
            u32_buf_push(candidates, own, &solver->out_of_memory); /* `extension P { init(x: String) }` beside `P(x: Int)` */
            return candidates->count;
        }
    }

    /* (its members not all known: nor is whether it has one) */
    int depth = 0;
    for (; depth < MAX_SUPERCLASS_DEPTH && name != MSF_SEMA_NO_NAME && !*open; depth++) {
        int32_t only = depth ? -1 : called_type(solver, call->node); /* `T()` of the T it names */

        if ((*done = call_implicit_initializer(solver, constraint_index, call, name, only, count))) {
            return 0;
        }

        if (count || (name = superclass_named(bind, name)) == MSF_SEMA_NO_NAME) {
            break;
        }

        uint32_t super = make_type(solver, TYPE_NOMINAL, name, NULL, 0);
        count = members_on(
            solver, make_type(solver, TYPE_METATYPE, 0, &super, 1), call->as.member.name, call->node,
            candidates, open, &meta
        );
    }
    if (depth == MAX_SUPERCLASS_DEPTH && !count && name != MSF_SEMA_NO_NAME && !*open) {
        *open = true;
        if (call->node != NONE) {
            note_limit_at_node(bind, call->node);
        }
    }

    return count;
}


/*
 * `Measurement<UnitTemperature>.FormatStyle(…)`: the nested type (`meta`, the metatype of one of
 * no arguments) with the arguments of the base it is a member of as its outer's
 * (context_params_of: those first), its own parameters new variables, as a metatype; NONE when
 * the base gives none.
 */
static uint32_t with_outer_arguments(Solver *solver, uint32_t meta, uint32_t base) {
    Bind *bind = solver->bind;
    uint32_t nested = follow_bindings(solver, type_arg(solver, meta, 0));
    base = follow_bindings(solver, base);

    if (solver->types[base].kind == TYPE_METATYPE) {
        base = follow_bindings(solver, type_arg(solver, base, 0));
    }

    const SolverType *owner = &solver->types[base];

    if (solver->types[nested].kind != TYPE_NOMINAL || solver->types[nested].nargs ||
        owner->kind != TYPE_NOMINAL || !owner->nargs) {
        return NONE;
    }

    uint32_t name = solver->types[nested].name;
    uint32_t nown = params_of(bind, name, NULL), total = owner->nargs + nown;

    if (context_params_of(bind, name, total, NULL) != total) {
        return NONE;
    }

    U32Buf args = { 0 };
    if (!u32_buf_reserve(&args, total, &solver->out_of_memory)) {
        return NONE;
    }
    uint32_t *arg_items = u32_buf_data(&args);
    uint32_t owner_nargs = solver->types[base].nargs;

    for (uint32_t i = 0; i < owner_nargs; i++) {
        arg_items[i] = type_arg(solver, base, i);
    }

    for (uint32_t i = owner_nargs; i < total; i++) {
        arg_items[i] = new_variable(solver);
    }

    uint32_t applied = make_type(solver, TYPE_NOMINAL, name, arg_items, total);
    u32_buf_free(&args);
    return make_type(solver, TYPE_METATYPE, 0, &applied, 1);
}


/*
 * A member found that is a type, called (`In` of `Comps.In(x: 0)`): its metatype, the arguments
 * of the base it is found on its outer's (with_outer_arguments), else new variables for a generic
 * one's (bare_generic); NONE when the member is no type.
 */
static uint32_t
member_type_called(Solver *solver, uint32_t target, uint32_t base, uint32_t member_name, uint32_t at) {
    MsfSemaTy type = ty_of_target(solver->bind, solver->chains, target, 1);

    if (!msf_sema_ty_is_metatype(type) || type.calls) {
        return NONE;
    }

    MsfSemaTy inner = solver->bind->out->tyargs[type.args];
    if (inner.kind == MSF_SEMA_TY_GENERIC_PARAM && member_name != MSF_SEMA_NO_NAME) {
        uint32_t base_fb = follow_bindings(solver, base);
        if (solver->types[base_fb].kind == TYPE_METATYPE) {
            uint32_t owner_ty = follow_bindings(solver, type_arg(solver, base_fb, 0));
            if (type_is_param_like(&solver->types[owner_ty])) {
                uint32_t dep = parameter_member(solver, owner_ty, member_name, at, 0);
                return dep == solver->error_type ? NONE
                                                 : make_metatype(solver, dep, MSF_SEMA_METATYPE_TYPE);
            }
        }
    }

    uint32_t meta = instantiate_written(solver, type, NONE);

    if (solver->types[meta].kind != TYPE_METATYPE) {
        return NONE;
    }

    uint32_t outer = with_outer_arguments(solver, meta, base);
    return outer != NONE ? outer : bare_generic(solver, meta);
}


/*
 * Is a literal's default (a CONSTRAINT_LITERAL_DEFAULT not done) still to tell the type's
 * variables (`[1, 2]`: its elements' place, where the literals go)?
 */
bool awaits_literal_default(Solver *solver, uint32_t type) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *literal_default = &solver->constraints[index];

        if (literal_default->done || literal_default->kind != CONSTRAINT_LITERAL_DEFAULT) {
            continue;
        }

        uint32_t literal = follow_bindings(solver, literal_default->as.literal_default.type);

        if (solver->types[literal].kind == TYPE_VARIABLE &&
            mentions(solver, type, literal_destination(solver, literal), 0)) {
            return true;
        }
    }

    return false;
}


/*
 * `t.0`, `u.y`: the element `index` of the tuple type `tuple` (NONE: the tuple has no element so
 * numbered or labeled, or the base is no tuple). Found: its reference is recorded
 * (record_element) and the result is of its type; else the result is not known. Always done.
 */
static StepResult tuple_element_step(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *member,
    uint32_t tuple,
    uint32_t index,
    bool force
) {
    assert(member->kind == CONSTRAINT_MEMBER);
    if (index == NONE) {
        StepOutcome outcome =
            solver->types[tuple].kind == TYPE_ERROR ? OUTCOME_UNKNOWN : OUTCOME_UNSATISFIED;
        return finish_outcome(solver, member->as.member.result, outcome);
    }

    if (!record_element(solver, member->node, member->as.member.name, index)) {
        solver->out_of_memory = true;
        return step_stopped();
    }
    uint32_t elem_type = type_arg(solver, tuple, index);
    if (member->as.member.call) {
        solver_replace_constraint(
            solver,
            constraint_index,
            (Constraint){ .kind = CONSTRAINT_APPLY,
                          .node = member->node,
                          .as.apply = { .callee = elem_type,
                                        .result = member->as.member.result,
                                        .args = member->as.member.args,
                                        .nargs = member->as.member.nargs } }
        );
        if (solver->out_of_memory) {
            return step_stopped();
        }
        return step_constraint(solver, constraint_index, force);
    }
    MatchResult unified = unify_checked(solver, member->as.member.result, elem_type, 0);
    if (unified == MATCH_LIMIT) {
        note_limit_at_node(solver->bind, member->node);
        return step_done(OUTCOME_LIMIT);
    }
    return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}


/*
 * A member of which no candidate is found (`open`: there may be some the lookup does not know).
 * It waits while the base's type is not known through and through (`[1, 2].nosuch`: its
 * elements' types; forced, while their literals have no default yet), so that the message names
 * them. A dynamic member (dynamics.c dynamic_member: `d.foo` of `@dynamicMemberLookup`) rewrites
 * the constraint as its subscript's, stepped at once. Else the member is reported (not when the
 * set is open) and is not known.
 */
static StepResult member_not_found_step(
    Solver *solver, uint32_t constraint_index, const Constraint *member, bool open, bool force
) {
    assert(member->kind == CONSTRAINT_MEMBER);
    if (!open && !fully_known(solver, member->as.member.base, 0) &&
        (!force || awaits_literal_default(solver, member->as.member.base))) {
        return step_wait();
    }

    if (!open && dynamic_member(solver, constraint_index, member)) {
        return step_constraint(solver, constraint_index, force);
    }

    if (!open) {
        report_member(solver, member);
    }

    return finish_outcome(solver, member->as.member.result, open ? OUTCOME_UNKNOWN : OUTCOME_UNSATISFIED);
}


/*
 * `a.b` (`member.base`: a's type; `member.result`: the member's). In order:
 *
 *   - a not known: it waits; forced, the member is not known (MSF_SEMA_UNKNOWN_MEMBER noted);
 *   - a tuple's element (tuple_element_step), by number (`t.0`: `member.name` MSF_SEMA_NO_NAME,
 *     `member.tuple_index` the number) or by label (`u.y`);
 *   - `self.init(x)`, `super.init(x)`: the initializers of the value's type (of a dynamic Self:
 *     its class's), as `T.init(x)` (`member.on_value`), stepped again;
 *   - a's members of the name (members_on): a static member on a value reported; none on an
 *     implicitly unwrapped optional: looked up on what it wraps; a type's initializers
 *     (gather_initializers, which may make the call itself);
 *   - none: member_not_found_step;
 *   - one member that is a type, called (`Comps.In(x: 0)`): that type's initializer, as `In(x:
 *     0)` (a lone literal argument of a `coerced` rule: the literal as the type);
 *   - else the members become a CONSTRAINT_CHOICE in place, stepped at once.
 *
 * Returns STEP_STOPPED when memory ran out storing the candidates: the constraint stays as it was.
 */
StepResult
member_step(Solver *solver, uint32_t constraint_index, const Constraint *member, bool force) {
    assert(member->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    uint32_t base = follow_bindings(solver, member->as.member.base);
    const SolverType *base_type = &solver->types[base];

    if (base_type->kind == TYPE_VARIABLE) {
        if (!force) {
            return step_wait();
        }

        /* not known what it is a member of */
        if (member->node != NONE && member->as.member.name != MSF_SEMA_NO_NAME) {
            note_unknown(
                bind->out, MSF_SEMA_UNKNOWN_MEMBER, node(bind, member->node)->first,
                member->as.member.name
            );
        }
        return finish_unknown(solver, member->as.member.result);
    }

    if (member->as.member.name == MSF_SEMA_NO_NAME) { /* `t.0`: by number (`member.tuple_index`) */
        bool has = base_type->kind == TYPE_TUPLE && member->as.member.tuple_index < base_type->nargs;
        return tuple_element_step(
            solver, constraint_index, member, base, has ? member->as.member.tuple_index : NONE, force
        );
    }

    if (base_type->kind == TYPE_TUPLE) { /* `u.y`: by label */
        return tuple_element_step(
            solver, constraint_index, member, base,
            tuple_label_index(bind, base_type, member->as.member.name), force
        );
    }

    /* (a class's: a convenience initializer's `self`) */
    bool of_dynamic_self = base_type->kind == TYPE_DYNAMIC_SELF &&
                           base_type->as.dyn_self.bound != MSF_SEMA_NO_NAME &&
                           dynamic_self(bind, base_type->as.dyn_self.bound);

    if (member->as.member.call && (base_type->kind == TYPE_NOMINAL || of_dynamic_self) &&
        init_name(bind, member->as.member.name)) {
        uint32_t own = of_dynamic_self ? around_type(solver, base_type->as.dyn_self.bound, member->node)
                                       : base;
        uint32_t on_own_type = make_metatype(solver, own, MSF_SEMA_METATYPE_TYPE);

        Constraint updated = solver->constraints[constraint_index];
        updated.as.member.base = on_own_type;
        updated.as.member.on_value = of_dynamic_self ? ON_DYNAMIC_SELF : ON_VALUE;
        solver_replace_constraint(solver, constraint_index, updated);
        if (solver->out_of_memory) {
            return step_stopped();
        }
        return step_constraint(solver, constraint_index, force);
    }

    U32Buf candidates = { 0 };
    bool open, on_type, done;
    uint32_t count = members_on(
        solver, member->as.member.base, member->as.member.name, member->node, &candidates, &open,
        &on_type
    );

    if (count && !on_type && !open && !member->as.member.dynamic) {
        report_on_value(solver, member, u32_buf_cdata(&candidates), count); /* `s.shared`: a static member on a value */
    }

    if (!count && !open && type_is_implicit_opt(base_type)) {
        /* `s.count`, s a `String!`: on String */
        u32_buf_free(&candidates);
        Constraint updated = solver->constraints[constraint_index];
        updated.as.member.base = type_arg(solver, base, 0);
        solver_replace_constraint(solver, constraint_index, updated);
        if (solver->out_of_memory) {
            return step_stopped();
        }
        return step_constraint(solver, constraint_index, force);
    }

    /* called, or a function's value (`map(String.init)`) */
    bool init = on_type && init_name(bind, member->as.member.name);

    if (init) {
        count = gather_initializers(solver, constraint_index, member, &candidates, &open, &done);

        if (done) {
            u32_buf_free(&candidates);
            return step_done(OUTCOME_OK);
        }

        if (!count) { /* none known (`open`), or none: not known what it makes */
            u32_buf_free(&candidates);
            return finish_unknown(solver, member->as.member.result);
        }
    }

    if (solver->out_of_memory) {
        u32_buf_free(&candidates);
        return step_stopped();
    }

    if (!count) {
        u32_buf_free(&candidates);
        return member_not_found_step(solver, constraint_index, member, open, force);
    }

    uint32_t nested =
        member->as.member.call && !init && count == 1
            ? member_type_called(
                  solver, u32_buf_cdata(&candidates)[0], member->as.member.base,
                  member->as.member.name, member->node
              )
            : NONE;

    if (nested != NONE) { /* `Comps.In(x: 0)`: the nested type's initializer (as `In(x: 0)`) */
        u32_buf_free(&candidates);
        if (member->node != NONE) {
            solver_set_names_type(solver, member->node, 1);
        }

        if (literal_coerced(
                solver, nested, member->as.member.args, member->as.member.nargs,
                member->as.member.result
            )) {
            return step_done(OUTCOME_OK); /* `Locale.Currency("xxx")`: the literal as the type */
        }

        solver_replace_constraint(
            solver,
            constraint_index,
            (Constraint){ .kind = CONSTRAINT_MEMBER,
                          .node = member->node,
                          .as.member = { .base = nested,
                                         .result = member->as.member.result,
                                         .name = initializer_name(bind),
                                         .args = member->as.member.args,
                                         .nargs = member->as.member.nargs,
                                         .call = true } }
        );
        if (solver->out_of_memory) {
            return step_stopped();
        }
        return step_constraint(solver, constraint_index, force);
    }

    uint32_t stored = store_candidates(solver, u32_buf_cdata(&candidates), NULL, count);
    u32_buf_free(&candidates);

    if (solver->out_of_memory) { /* not kept: the constraint stays as it was (add_constraint) */
        return step_stopped();
    }

    uint32_t choice_base = member->as.member.base;
    if (on_type && solver->types[follow_bindings(solver, choice_base)].kind == TYPE_METATYPE) {
        choice_base = bare_generic(solver, choice_base);
    }

    solver_replace_constraint(
        solver,
        constraint_index,
        (Constraint){ .kind = CONSTRAINT_CHOICE,
                      .node = member->node,
                      .as.choice = { .base = choice_base,
                                     .result = member->as.member.result,
                                     .name = member->as.member.name,
                                     .args = member->as.member.args,
                                     .nargs = member->as.member.nargs,
                                     .candidates = stored,
                                     .ncandidates = count,
                                     .on_value = member->as.member.on_value,
                                     .call = member->as.member.call,
                                     .open = open,
                                     .dynamic = member->as.member.dynamic,
                                     .advisory = member->as.member.advisory } }
    );
    if (solver->out_of_memory) {
        return step_stopped();
    }
    return step_constraint(solver, constraint_index, force);
}
