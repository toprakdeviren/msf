/*
 * converts_special.c
 *
 * Specialized conversions outside the `when convert` matrix: typed-throws and
 * function effect/parameter-mark compatibility, literal protocol conformance
 * (`collection_literal_of`, `literal_place`), inout/readonly pointer conversions
 * (`pointer_converts`), and unconditional castbridging checks
 * (`value_always_casts_to`).
 */

#include "internal.h"


/* ============================================================================
 * THROWN ERROR TYPES, FUNCTION EFFECTS, AND PARAMETER MARKS
 * ============================================================================ */

bool is_bottom_type(Solver *solver, uint32_t type) {
    type = follow_bindings(solver, type);
    const SolverType *t = &solver->types[type];
    return t->kind == TYPE_NOMINAL && !t->nargs &&
           spelled_in(solver->bind, solver->bind->rules->bottoms, t->name);
}

uint32_t make_bottom_type(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaList bottoms = bind->rules->bottoms;
    if (!bottoms.n) {
        return NONE;
    }
    uint32_t name = spelling_name(bind, bottoms, 0);
    if (name == MSF_SEMA_NO_NAME) {
        return NONE;
    }
    return make_type(solver, TYPE_NOMINAL, name, NULL, 0);
}

uint32_t make_untyped_throw_type(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;
    if (rules->typedthrow.diag < 0 || rules->vocab_typedthrow_any == MSF_SEMA_VOCAB_NONE) {
        return NONE;
    }
    uint32_t err_name = vocab_name(bind, rules->vocab_typedthrow_any);
    if (err_name == MSF_SEMA_NO_NAME) {
        return NONE;
    }
    return instantiate_written(solver, upgrade_protocol_value(bind, ty_nominal(err_name)), NONE);
}

bool is_untyped_throw_error(Solver *solver, const SolverType *type) {
    Bind *bind = solver->bind;
    return ((type->kind == TYPE_EXISTENTIAL && type->nargs == 1) ||
            (type->kind == TYPE_NOMINAL && !type->nargs)) &&
           vocab_equals_name(bind, bind->rules->vocab_typedthrow_any, type->name);
}

int thrown_converts(Solver *solver, uint32_t have, uint32_t want) {
    const SolverType *want_type = &solver->types[follow_bindings(solver, want)];

    if (is_untyped_throw_error(solver, want_type)) {
        return CONVERTS_YES;
    }
    return converts_to(solver, have, want, -1, 0);
}

uint8_t effective_fn_effects(Solver *solver, const SolverType *fn) {
    uint8_t effects = fn->as.fn.effects;
    if (opt_has(fn->as.fn.thrown) && is_bottom_type(solver, opt_get(fn->as.fn.thrown))) {
        effects &= (uint8_t)~solver->bind->rules->throwing_effects_mask;
    }
    return effects;
}

uint8_t effects_exceeding(Solver *solver, const SolverType *have, const SolverType *want) {
    Bind *bind = solver->bind;
    if (have->kind != TYPE_FUNCTION || want->kind != TYPE_FUNCTION || !have->as.fn.effects_known ||
        !want->as.fn.effects_known) {
        return 0;
    }

    uint8_t have_eff = effective_fn_effects(solver, have);
    uint8_t want_eff = effective_fn_effects(solver, want);
    uint8_t exceeding = (uint8_t)(have_eff & ~want_eff);
    uint8_t throw_mask = bind->rules->throwing_effects_mask;
    if ((exceeding & throw_mask) && opt_has(have->as.fn.thrown)) {
        const SolverType *thrown =
            &solver->types[follow_bindings(solver, opt_get(have->as.fn.thrown))];
        if (thrown->kind == TYPE_VARIABLE) {
            exceeding &= (uint8_t)~throw_mask;
        }
    }
    return exceeding;
}

bool marks_differ(const Solver *solver, const SolverType *one, const SolverType *other) {
    if (one->kind != TYPE_FUNCTION || other->kind != TYPE_FUNCTION || one->nargs != other->nargs ||
        !one->as.fn.marks_known || !other->as.fn.marks_known) {
        return false;
    }
    bool one_has = opt_has(one->as.fn.param_flags);
    bool other_has = opt_has(other->as.fn.param_flags);
    if (!one_has && !other_has) {
        return false;
    }
    if (one_has != other_has) {
        return true;
    }
    uint32_t nparams = one->nargs > 0 ? one->nargs - 1 : 0;
    if (!nparams) {
        return false;
    }
    return memcmp(
               solver->fn_param_flags + opt_get(one->as.fn.param_flags),
               solver->fn_param_flags + opt_get(other->as.fn.param_flags), nparams
           ) != 0;
}


/* ============================================================================
 * LITERAL PROTOCOL CONFORMANCE FIT
 * ============================================================================ */

bool collection_literal_of(Solver *solver, uint32_t have, uint32_t place) {
    Bind *bind = solver->bind;
    const SolverType *have_type = &solver->types[have], *place_type = &solver->types[place];
    if (have_type->kind != TYPE_NOMINAL || !opt_has(have_type->as.nominal.lit_of) ||
        place_type->kind != TYPE_NOMINAL || !have_type->nargs) {
        return false;
    }
    if (have_type->name == place_type->name && place_type->nargs == have_type->nargs) {
        return true;
    }
    if (place_type->nargs != have_type->nargs &&
        !(have_type->nargs == 1 && place_type->nargs == 0)) {
        return false;
    }

    const MsfSemaLiteral *rule = &bind->rules->literals[opt_get(have_type->as.nominal.lit_of)];
    bool open = false;
    bool reaches = type_reaches(bind, place_type->name, rule->as, &open);
    if (place_type->nargs == 0) {
        return reaches;
    }
    return reaches || open;
}

static LiteralFit parameter_may_be(Solver *solver, MsfSemaList as, uint32_t type_id) {
    Bind *bind = solver->bind;
    const SolverType *type = &solver->types[type_id];
    assert(type_is_param_like(type));

    if (type->kind == TYPE_DEPENDENT_MEMBER) {
        bool open = !opt_has(type->as.dep.seen_at);
        if (type->as.dep.bound != MSF_SEMA_NO_NAME &&
            type_reaches(bind, type->as.dep.bound, as, &open)) {
            return LITERAL_YES;
        }
        if (opt_has(type->as.dep.seen_at)) {
            uint32_t wbounds[8];
            uint32_t nw = dependent_where_bounds(
                solver, type_id, opt_get(type->as.dep.seen_at), wbounds, 8, &open
            );
            for (uint32_t k = 0; k < nw; k++) {
                if (type_reaches(bind, wbounds[k], as, &open)) {
                    return LITERAL_YES;
                }
            }
        }
        return open ? LITERAL_MAY : LITERAL_NO;
    }

    uint32_t bounds[LITERAL_BOUNDS_ROOM];
    OptIndex seen = type_seen_at(type);
    bool open = !opt_has(seen);
    uint32_t count = parameter_bounds(
        solver, type->name, type_bound(solver, type), opt_or(seen, NONE), bounds, LITERAL_BOUNDS_ROOM, &open
    );

    for (uint32_t i = 0; i < count; i++) {
        if (type_reaches(bind, bounds[i], as, &open)) {
            return LITERAL_YES;
        }
    }
    return open ? LITERAL_MAY : LITERAL_NO;
}

static LiteralFit literal_may_be(Solver *solver, MsfSemaList as, uint32_t place) {
    Bind *bind = solver->bind;
    uint32_t resolved = follow_bindings(solver, place);
    const SolverType *type = &solver->types[resolved];
    uint32_t name = MSF_SEMA_NO_NAME;

    switch (type->kind) {
    case TYPE_NOMINAL:
        name = type->name;
        break;
    case TYPE_PARAMETER:
    case TYPE_DYNAMIC_SELF:
    case TYPE_DEPENDENT_MEMBER:
        return parameter_may_be(solver, as, resolved);
    case TYPE_OPTIONAL:
        name = optional_type_name(bind);
        break;
    case TYPE_TUPLE:
    case TYPE_FUNCTION:
    case TYPE_METATYPE:
    case TYPE_EXISTENTIAL:
    case TYPE_OPAQUE:
    case TYPE_PACK_EXPANSION:
        return LITERAL_NO;
    default:
        return LITERAL_MAY;
    }

    bool open = false;
    if (name != MSF_SEMA_NO_NAME && type_reaches(bind, name, as, &open)) {
        return LITERAL_YES;
    }
    return open ? LITERAL_MAY : LITERAL_NO;
}

LiteralFit literal_place(Solver *solver, const MsfSemaLiteral *rule, MsfSemaList as, uint32_t *place) {
    Bind *bind = solver->bind;
    uint32_t at = follow_bindings(solver, *place);
    LiteralFit fit = literal_may_be(solver, as, at);
    uint32_t own = NONE;

    while (fit == LITERAL_NO && solver->types[at].kind == TYPE_OPTIONAL) {
        if (own == NONE) {
            own = make_type(solver, TYPE_NOMINAL, literal_type_name(bind, rule), NULL, 0);
        }
        if (!convert_unwraps(solver, own, at)) {
            break;
        }
        at = follow_bindings(solver, type_arg(solver, at, 0));
        fit = literal_may_be(solver, as, at);
    }

    *place = at;
    return fit;
}


/* ============================================================================
 * POINTER ARGUMENT CONVERSIONS AND SURE-CAST BRIDGING
 * ============================================================================ */

static bool text_type_name(Bind *bind, const MsfSemaConverts *place, uint32_t name) {
    return vocab_slot_equals_name(bind, place->text.at, name);
}

static int readonly_pointer_converts(
    Solver *solver, const MsfSemaConverts *place, uint32_t pointer, uint32_t have, uint32_t *pointee
) {
    Bind *bind = solver->bind;
    const SolverType *pointer_type = &solver->types[pointer];
    const SolverType *value = &solver->types[follow_bindings(solver, have)];
    uint32_t value_name = value->kind == TYPE_NOMINAL && !value->nargs ? value->name : MSF_SEMA_NO_NAME;
    if (value->kind == TYPE_VARIABLE && opt_has(solver->vars[value->as.var.info].lit_of)) {
        const MsfSemaLiteral *literal = &bind->rules->literals[opt_get(solver->vars[value->as.var.info].lit_of)];
        value_name = literal_type_name(bind, literal);
    }

    if (place->text.n > 1 && value_name != MSF_SEMA_NO_NAME && text_type_name(bind, place, value_name)) {
        if (!pointer_type->nargs) {
            return CONVERTS_YES;
        }
        uint32_t element_type = follow_bindings(solver, type_arg(solver, pointer, 0));
        const SolverType *element = &solver->types[element_type];
        MsfSemaList elements = { place->text.at + 1, place->text.n - 1 };
        if (element->kind == TYPE_NOMINAL && spelled_in(bind, elements, element->name)) {
            return CONVERTS_YES;
        }
        return NOT_THIS_CONVERSION;
    }

    if (value->kind != TYPE_NOMINAL || value->nargs != 1 ||
        !spelled_in(bind, place->elements, value->name)) {
        return NOT_THIS_CONVERSION;
    }
    if (!pointer_type->nargs) {
        return CONVERTS_YES;
    }
    *pointee = type_arg(solver, pointer, 0);
    MatchResult elem_eq =
        alike_checked(solver, type_arg(solver, follow_bindings(solver, have), 0), *pointee, 0);
    if (elem_eq == MATCH_LIMIT) {
        return CONVERTS_LIMIT;
    }
    if (elem_eq != MATCH_OK) {
        return NOT_THIS_CONVERSION;
    }
    *pointee = NONE;
    return CONVERTS_YES;
}

static int inout_pointer_converts(
    Solver *solver, const MsfSemaConverts *place, uint32_t pointer, uint32_t have, uint32_t *pointee
) {
    Bind *bind = solver->bind;
    if (!solver->types[pointer].nargs) {
        return CONVERTS_YES;
    }

    *pointee = type_arg(solver, pointer, 0);
    uint32_t value = follow_bindings(solver, have);
    if (solver->types[value].kind == TYPE_VARIABLE) {
        return CONVERTS_UNKNOWN;
    }
    if (solver->types[value].kind == TYPE_NOMINAL && solver->types[value].nargs == 1 &&
        spelled_in(bind, place->elements, solver->types[value].name)) {
        MatchResult elem_eq = alike_checked(solver, type_arg(solver, value, 0), *pointee, 0);
        if (elem_eq == MATCH_LIMIT) {
            return CONVERTS_LIMIT;
        }
        if (elem_eq == MATCH_OK) {
            *pointee = NONE;
            return CONVERTS_YES;
        }
    }
    MatchResult direct_eq = alike_checked(solver, have, *pointee, 0);
    return direct_eq == MATCH_OK    ? CONVERTS_YES
           : direct_eq == MATCH_LIMIT ? CONVERTS_LIMIT
                                      : CONVERTS_NO;
}

int pointer_converts(
    Solver *solver, int32_t rule, uint32_t value_node, uint32_t have, uint32_t want, uint32_t *pointee
) {
    Bind *bind = solver->bind;
    *pointee = NONE;
    if (rule < 0 || value_node == NONE) {
        return NOT_THIS_CONVERSION;
    }
    const MsfSemaConverts *place = &bind->rules->converts[rule];
    if (place->pointer < 0) {
        return NOT_THIS_CONVERSION;
    }

    bool marked = node(bind, value_node)->kind == place->pointer;
    uint32_t pointer = follow_bindings(solver, want);
    while (solver->types[pointer].kind == TYPE_OPTIONAL) {
        pointer = follow_bindings(solver, type_arg(solver, pointer, 0));
    }
    const SolverType *pointer_type = &solver->types[pointer];
    if (pointer_type->kind != TYPE_NOMINAL || pointer_type->nargs > 1 ||
        !spelled_in(bind, marked ? place->pointers : place->readonly, pointer_type->name)) {
        return NOT_THIS_CONVERSION;
    }

    return marked ? inout_pointer_converts(solver, place, pointer, have, pointee)
                  : readonly_pointer_converts(solver, place, pointer, have, pointee);
}

static uint32_t cast_declared_name(Solver *solver, uint32_t type) {
    const SolverType *of = &solver->types[type];
    if (type_is_param_like(of)) {
        return type_bound(solver, of);
    }
    if (of->kind == TYPE_NOMINAL || (of->kind == TYPE_EXISTENTIAL && of->nargs <= 1)) {
        return of->name;
    }
    return MSF_SEMA_NO_NAME;
}

bool value_always_casts_to(Solver *solver, uint32_t have, uint32_t want) {
    if (converts_to(solver, have, want, -1, 0) == 1) {
        return true;
    }
    Bind *bind = solver->bind;
    const SolverType *ht = &solver->types[have];
    const MsfSemaList pairs = bind->rules->bridges;
    for (uint32_t i = 0; i + 1 < pairs.n; i += 2) {
        uint32_t first = spelling_name(bind, pairs, i);
        uint32_t second = spelling_name(bind, pairs, i + 1);
        bool reaches_first = false;
        if (ht->kind == TYPE_EXISTENTIAL && ht->nargs > 1) {
            for (uint32_t k = 0; k < ht->nargs && !reaches_first; k++) {
                uint32_t m =
                    cast_declared_name(solver, follow_bindings(solver, type_arg(solver, have, k)));
                bool open = false;
                reaches_first =
                    m != MSF_SEMA_NO_NAME && (m == first || type_reaches_name(bind, m, first, &open));
            }
        } else {
            uint32_t from = cast_declared_name(solver, have);
            bool open = false;
            reaches_first = from != MSF_SEMA_NO_NAME &&
                            (from == first || type_reaches_name(bind, from, first, &open));
        }
        if (reaches_first &&
            converts_to(solver, make_type(solver, TYPE_NOMINAL, second, NULL, 0), want, -1, 0) == 1) {
            return true;
        }
    }
    return false;
}
