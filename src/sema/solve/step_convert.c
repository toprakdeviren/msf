/*
 * step_convert.c
 *
 * `CONSTRAINT_CONVERT` dispatch (`convert_step`) and known-value-into-known-place
 * conversion (`known_into_place`): implicit optional unwrapping, collection
 * literal retargeting, function part-by-part decomposition, tuple element
 * decomposition, pointer conversions, and `when convert` rule execution.
 *
 * Collection/branch element joining lives in step_join.c; variable destinations
 * live in step_variable.c; literal defaults, closure results, and unwraps live
 * in step_defaults.c.
 */

#include "step_internal.h"


/* Maximum type-argument nesting depth inspected for pending associated types. */
enum { MAX_TYPE_DEPTH = 8 };


/* ============================================================================
 * CONVERSION RULE, ANCHOR, AND IMPLICIT UNWRAP QUERIES
 * ============================================================================ */

int32_t con_rule(Solver *solver, const Constraint *conversion) {
    assert(conversion->kind == CONSTRAINT_CONVERT);
    return conversion->as.convert.rule >= 0 ? conversion->as.convert.rule
           : conversion->node == NONE       ? -1
                                            : place_rule(solver->bind, conversion->node);
}

void note_none_type(Solver *solver, uint32_t node_id, uint32_t have, uint32_t want) {
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);

    if (node_id != NONE && type_is_none(&solver->types[have]) &&
        solver->types[want].kind == TYPE_NOMINAL && converts_to(solver, have, want, -1, 0) == 1) {
        solver_set_of_node(solver, node_id, opt_some(want));
    }
}

static bool overloaded_name(Solver *solver, uint32_t value) {
    return solver->recorded[value] == RECORDED_OF_SEVERAL;
}

static OptIndex tuple_element_node(Solver *solver, uint32_t at, uint32_t i, uint32_t count) {
    Bind *bind = solver->bind;
    const MsfSemaTupleOf *rule = at == NONE ? NULL : tuple_rule(bind, node(bind, at)->kind);
    if (!rule) {
        return OPT_NONE;
    }
    U32Buf values = { 0 }, labels = { 0 };
    uint32_t actual = tuple_elements(bind, node(bind, at), rule, &values, &labels);
    uint32_t found = (actual == count && i < count) ? u32_buf_cdata(&values)[i] : UINT32_MAX;
    u32_buf_free(&values);
    u32_buf_free(&labels);
    return found == UINT32_MAX ? OPT_NONE : opt_some(found);
}

uint32_t conversion_node(const Constraint *conversion) {
    assert(conversion->kind == CONSTRAINT_CONVERT);
    return conversion->node != NONE                ? conversion->node
           : !conversion->as.convert.value_at_only ? opt_or(conversion->as.convert.effects_at, NONE)
                                                   : NONE;
}

static void report_exceeding_effects(
    Solver *solver, const Constraint *conversion, uint32_t have, uint32_t want, uint8_t exceeding
) {
    MsfSemaTy have_ty, want_ty;
    if (export_type(solver, have, &have_ty, 0) && export_type(solver, want, &want_ty, 0)) {
        report_effects(
            solver, con_rule(solver, conversion), conversion_node(conversion), have, want, exceeding
        );
    } else {
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                  .node = conversion_node(conversion),
                                  .as.convert = { .have = have,
                                                  .want = want,
                                                  .rule = con_rule(solver, conversion),
                                                  .effects_only = true } }
        );
    }
}

bool alias_of(Solver *solver, uint32_t named, uint32_t other) {
    Bind *bind = solver->bind;
    const SolverType *type = &solver->types[follow_bindings(solver, named)];
    MsfSemaTy aliased, written;

    if (type->kind != TYPE_NOMINAL || type->nargs) {
        return false;
    }

    aliased = written_alias_named(bind, type->name);
    return ty_is_resolved(aliased) && export_type(solver, other, &written, 0) &&
           same_ty(bind, aliased, written) == SAME_YES;
}

static uint32_t closure_in_context(Solver *solver, uint32_t at, uint32_t have, uint32_t want) {
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);
    const SolverType *closure = &solver->types[have], *place = &solver->types[want];

    OptIndex at_closure = at != NONE ? node_opt_get(&solver->closure_t, at) : OPT_NONE;
    if (at == NONE || closure->kind != TYPE_FUNCTION || place->kind != TYPE_FUNCTION ||
        closure->nargs != place->nargs || closure->as.fn.result_written ||
        !opt_has(at_closure) ||
        follow_bindings(solver, opt_get(at_closure)) != have) {
        return have;
    }

    uint32_t last = closure->nargs - 1;
    uint32_t nargs = closure->nargs;
    if (!alias_of(solver, type_arg(solver, want, last), type_arg(solver, have, last))) {
        return have;
    }

    U32Buf parts = { 0 };
    if (!u32_buf_reserve(&parts, nargs, &solver->out_of_memory)) {
        return have;
    }
    uint32_t *part_items = u32_buf_data(&parts);
    for (uint32_t i = 0; i < last; i++) {
        part_items[i] = type_arg(solver, have, i);
    }
    part_items[last] = type_arg(solver, want, last);

    uint32_t function = make_type(solver, TYPE_FUNCTION, 0, part_items, nargs);
    u32_buf_free(&parts);
    if (function == solver->error_type) {
        return have;
    }

    uint32_t parts_at = solver->types[function].args;
    solver->types[function] = solver->types[have];
    solver->types[function].args = parts_at;
    return function;
}

bool implicitly_unwraps(Solver *solver, uint32_t have, uint32_t want) {
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);
    return type_is_implicit_opt(&solver->types[have]) && solver->types[want].kind != TYPE_OPTIONAL &&
           !((solver->types[want].kind == TYPE_NOMINAL ||
              (solver->types[want].kind == TYPE_EXISTENTIAL && !solver->types[want].nargs)) &&
             top_name(solver, solver->types[want].name));
}

uint32_t step_unwrapped_place(Solver *solver, uint32_t have, uint32_t want) {
    const SolverType *have_type = &solver->types[have];
    uint32_t place = want;

    while (solver->types[place].kind == TYPE_OPTIONAL && have_type->kind != TYPE_OPTIONAL &&
           convert_unwraps(solver, have, place)) {
        place = follow_bindings(solver, type_arg(solver, place, 0));
    }

    return place;
}


/* ============================================================================
 * COLLECTION RETARGETING AND STRUCTURAL DECOMPOSITION
 * ============================================================================ */

static bool literal_into_conforming(
    Solver *solver, uint32_t lit_node, uint32_t have, uint32_t place
) {
    Bind *bind = solver->bind;
    const SolverType *have_type = &solver->types[have], *place_type = &solver->types[place];

    if (have_type->kind != TYPE_NOMINAL || !opt_has(have_type->as.nominal.lit_of) ||
        place_type->kind != TYPE_NOMINAL || !have_type->nargs || have_type->name == place_type->name) {
        return false;
    }

    const MsfSemaLiteral *rule = &bind->rules->literals[opt_get(have_type->as.nominal.lit_of)];
    bool open = false;
    if (rule->element_names.n != have_type->nargs || top_name(solver, place_type->name) ||
        !type_reaches(bind, place_type->name, rule->as, &open)) {
        return false;
    }

    uint32_t count = have_type->nargs;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t associated = new_variable(solver);

        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_ASSOCIATED_TYPE,
                                  .node = lit_node,
                                  .as.assoc_type = { .owner = place,
                                                     .result = associated,
                                                     .name = spelling_name(
                                                         bind, rule->element_names, i
                                                     ) } }
        );
        unify(solver, type_arg(solver, have, i), associated, 0);
    }

    if (lit_node != NONE && literal_of(bind, lit_node) >= 0) {
        solver_set_of_node(solver, lit_node, opt_some(place));
    }
    return true;
}

static bool literal_into_collection(
    Solver *solver, uint32_t lit_node, uint32_t have, uint32_t place
) {
    const SolverType *have_type = &solver->types[have];
    if (solver->types[have].name == solver->types[place].name ||
        solver->types[place].nargs != have_type->nargs ||
        !collection_literal_of(solver, have, place)) {
        return false;
    }

    for (uint32_t i = 0; i < have_type->nargs; i++) {
        unify(solver, type_arg(solver, have, i), type_arg(solver, place, i), 0);
    }

    if (lit_node != NONE && literal_of(solver->bind, lit_node) >= 0) {
        solver_set_of_node(solver, lit_node, opt_some(place));
    }
    return true;
}

static OptIndex add_convert_whole(Solver *solver, ConversionWhole whole) {
    if (!opt_has(whole.have)) {
        return OPT_NONE;
    }
    uint32_t index = solver->nconvert_wholes;
    PUSH(solver, solver->convert_wholes, solver->nconvert_wholes, solver->convert_wholes_cap, whole);
    return solver->out_of_memory ? OPT_NONE : opt_some(index);
}

static void convert_function_parts(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t want,
    bool spread
) {
    const SolverType *have_type = &solver->types[have];
    assert(have_type->kind == TYPE_FUNCTION && solver->types[want].kind == TYPE_FUNCTION);
    uint32_t nparts = have_type->nargs;
    OptIndex thrown_from = have_type->as.fn.thrown, thrown_to = solver->types[want].as.fn.thrown;
    bool have_effects_known = have_type->as.fn.effects_known;
    uint8_t have_effects = have_type->as.fn.effects;
    bool want_effects_known = solver->types[want].as.fn.effects_known;
    uint8_t want_effects = solver->types[want].as.fn.effects;
    uint8_t throw_mask = solver->bind->rules->throwing_effects_mask;

    if (!opt_has(thrown_from) && have_effects_known && opt_has(thrown_to)) {
        uint32_t derived = (have_effects & throw_mask) ? make_untyped_throw_type(solver)
                                                       : make_bottom_type(solver);
        if (derived != NONE) {
            thrown_from = opt_some(derived);
        }
    }
    if (opt_has(thrown_from) && !opt_has(thrown_to) && want_effects_known &&
        !(want_effects & throw_mask) &&
        solver->types[follow_bindings(solver, opt_get(thrown_from))].kind == TYPE_VARIABLE) {
        uint32_t bottom = make_bottom_type(solver);
        if (bottom != NONE) {
            thrown_to = opt_some(bottom);
        }
    }

    if (opt_has(thrown_from) && opt_has(thrown_to)) {
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                  .node = conversion->node,
                                  .as.convert = { .have = opt_get(thrown_from),
                                                  .want = opt_get(thrown_to),
                                                  .rule = con_rule(solver, conversion),
                                                  .thrown = true } }
        );
    }

    uint8_t exceeding = effects_exceeding(solver, &solver->types[have], &solver->types[want]);
    if (exceeding) {
        report_exceeding_effects(solver, conversion, have, want, exceeding);
    }

    bool whole = conversion->node != NONE &&
                 !opt_has(node_opt_get(&solver->closure_t, conversion->node)) &&
                 !overloaded_name(solver, conversion->node);
    OptIndex whole_of_part = conversion->as.convert.whole;
    if (!opt_has(whole_of_part) && whole) {
        whole_of_part = add_convert_whole(
            solver, (ConversionWhole){
                        .have = opt_some(have),
                        .want = opt_some(want),
                        .node = conversion->node,
                        .rule = con_rule(solver, conversion),
                    }
        );
    }

    for (uint32_t i = 0; i < nparts; i++) {
        uint32_t from, to;
        bool result = function_part(solver, have, want, spread, i, &from, &to);

        MatchResult eq = !result ? alike_checked(solver, from, to, 0) : MATCH_FAIL;
        if (eq == MATCH_OK) {
            unify_checked(solver, from, to, 0);
        } else {
            uint32_t part = add_constraint(
                solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                      .node = NONE,
                                      .as.convert = { .have = from,
                                                      .want = to,
                                                      .rule = -1,
                                                      .whole = whole_of_part } }
            );
            note_conversion_part(solver, part, constraint_index, i);
        }
    }
}

static bool convert_pointer(
    Solver *solver,
    const Constraint *conversion,
    int32_t rule,
    uint32_t have,
    uint32_t want,
    int8_t *pointer_fit,
    StepOutcome *outcome
) {
    uint32_t pointee;
    int pointer = pointer_converts(solver, rule, conversion->node, have, want, &pointee);
    if (pointer == NOT_POINTER_ARGUMENT) {
        return false;
    }
    *pointer_fit = (int8_t)pointer;

    if (pointer == CONVERTS_LIMIT) {
        note_limit_at_node(solver->bind, conversion->node);
        *outcome = OUTCOME_LIMIT;
    } else if (pointer == 1 && pointee != NONE) {
        MatchResult mr = unify_checked(solver, have, pointee, 0);
        if (mr == MATCH_LIMIT) {
            note_limit_at_node(solver->bind, conversion->node);
            *outcome = OUTCOME_LIMIT;
        } else {
            *outcome = mr == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED;
        }
    } else if (pointer == 0) {
        const SolverType *place_type = &solver->types[follow_bindings(solver, want)];
        uint32_t of = place_type->kind == TYPE_NOMINAL && place_type->nargs == 1
                          ? make_type(solver, TYPE_NOMINAL, place_type->name, &have, 1)
                          : have;
        report(solver, rule, conversion->node, of, want);
        *outcome = OUTCOME_UNSATISFIED;
    } else {
        *outcome = pointer == 1 ? OUTCOME_OK : OUTCOME_UNKNOWN;
    }

    return true;
}

static void convert_tuple_elements(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t want,
    int converts
) {
    uint32_t count = solver->types[have].nargs;
    U32Buf order = { 0 };
    if (convert_reorders(solver, have, want) && !tuple_reorder(solver, have, want, &order)) {
        u32_buf_free(&order);
        return;
    }
    bool has_whole = conversion->node != NONE && !overloaded_name(solver, conversion->node);
    OptIndex whole_of_part = conversion->as.convert.whole;
    if (has_whole) {
        whole_of_part = add_convert_whole(
            solver, (ConversionWhole){
                        .have = opt_some(have),
                        .want = opt_some(want),
                        .node = conversion->node,
                        .rule = con_rule(solver, conversion),
                    }
        );
    }

    for (uint32_t i = 0; i < count; i++) {
        uint32_t source = order.count ? u32_buf_cdata(&order)[i] : i;
        OptIndex elem_node = tuple_element_node(solver, conversion->node, source, count);
        uint32_t elem_have = type_arg(solver, have, source);
        uint32_t elem_want = type_arg(solver, want, i);
        bool nested_tuple = opt_has(elem_node) &&
                            solver->types[follow_bindings(solver, elem_have)].kind == TYPE_TUPLE &&
                            solver->types[follow_bindings(solver, elem_want)].kind == TYPE_TUPLE;
        uint32_t element = add_constraint(
            solver,
            (Constraint){ .kind = CONSTRAINT_CONVERT,
                          .node = nested_tuple ? opt_get(elem_node) : NONE,
                          .as.convert = { .have = elem_have,
                                          .want = elem_want,
                                          .rule = nested_tuple ? con_rule(solver, conversion) : -1,
                                          .whole = whole_of_part,
                                          .effects_at = elem_node } }
        );
        if (opt_has(elem_node)) {
            if (!nested_tuple) {
                note_conversion_value(solver, element, opt_get(elem_node));
            }
        } else {
            note_conversion_part(solver, element, constraint_index, i);
        }
    }

    u32_buf_free(&order);
    if (converts == 1 && count && opt_has(tuple_element_node(solver, conversion->node, 0, count))) {
        solver_set_of_node(solver, conversion->node, opt_some(want));
    }
}


/* ============================================================================
 * KNOWN-INTO-KNOWN-PLACE AND `convert_step` DISPATCH
 * ============================================================================ */

static bool waits_for_function_param(Solver *solver, uint32_t have, uint32_t want) {
    while (solver->types[have].kind == TYPE_OPTIONAL && solver->types[want].kind == TYPE_OPTIONAL) {
        have = follow_bindings(solver, type_arg(solver, have, 0));
        want = follow_bindings(solver, type_arg(solver, want, 0));
    }
    const SolverType *have_type = &solver->types[have];
    const SolverType *want_type = &solver->types[want];
    if (have_type->kind != TYPE_NOMINAL || want_type->kind != TYPE_NOMINAL ||
        have_type->nargs != want_type->nargs || !have_type->nargs ||
        !spelled_in(solver->bind, solver->bind->rules->covariants, want_type->name)) {
        return false;
    }

    for (uint32_t i = 0; i < have_type->nargs; i++) {
        uint32_t a = follow_bindings(solver, type_arg(solver, have, i));
        uint32_t b = follow_bindings(solver, type_arg(solver, want, i));
        uint32_t var = solver->types[a].kind == TYPE_VARIABLE   ? a
                       : solver->types[b].kind == TYPE_VARIABLE ? b
                                                                : NONE;
        if (var == NONE || a == b) {
            continue;
        }
        for (uint32_t solving_at = 0, idx; next_solving(solver, &solving_at, &idx);) {
            const Constraint *other = &solver->constraints[idx];
            if (other->done || other->kind != CONSTRAINT_CONVERT) {
                continue;
            }
            uint32_t other_want = follow_bindings(solver, other->as.convert.want);
            const SolverType *fn = &solver->types[other_want];
            if (fn->kind != TYPE_FUNCTION || fn->nargs < 2) {
                continue;
            }
            for (uint32_t p = 0; p + 1 < fn->nargs; p++) {
                if (mentions(solver, type_arg(solver, other_want, p), var, 0)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool waits_for_pair_target(Solver *solver, int32_t rule, uint32_t have, uint32_t want) {
    if (rule < 0) {
        return false;
    }
    const MsfSemaConverts *conv = &solver->bind->rules->converts[rule];
    if (conv->pairs.n < 2) {
        return false;
    }
    while (solver->types[have].kind == TYPE_OPTIONAL && solver->types[want].kind == TYPE_OPTIONAL) {
        have = follow_bindings(solver, type_arg(solver, have, 0));
        want = follow_bindings(solver, type_arg(solver, want, 0));
    }
    if (solver->types[have].kind != TYPE_VARIABLE || solver->types[want].kind != TYPE_NOMINAL) {
        return false;
    }
    for (uint32_t p = 1; p < conv->pairs.n; p += 2) {
        if (vocab_slot_equals_name(solver->bind, conv->pairs.at + p, solver->types[want].name)) {
            return true;
        }
    }
    return false;
}

static StepResult convert_by_rules(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    int32_t rule,
    uint32_t orig_have,
    bool had_iuo,
    uint32_t have,
    uint32_t want,
    bool force
) {
    int converts = conversion->as.convert.thrown ? thrown_converts(solver, have, want)
                                                 : converts_to(solver, have, want, rule, 0);
    const SolverType *have_type = &solver->types[have];
    MsfSemaTy have_ty, want_ty;

    if (converts == CONVERTS_LIMIT) {
        if (conversion->node != NONE) {
            note_limit_at_node(solver->bind, conversion->node);
        }
        return step_done(OUTCOME_LIMIT);
    }

    if (converts == 0 && !force && conversion->node != NONE &&
        (!export_type(solver, have, &have_ty, 0) || !export_type(solver, want, &want_ty, 0))) {
        return step_wait();
    }
    const ConversionWhole *whole = opt_has(conversion->as.convert.whole)
                                       ? &solver->convert_wholes[opt_get(conversion->as.convert.whole)]
                                       : NULL;
    if (converts == 0 && !force && whole &&
        (!export_type(solver, opt_get(whole->have), &have_ty, 0) ||
         !export_type(solver, opt_get(whole->want), &want_ty, 0))) {
        return step_wait();
    }

    if (converts == 0 && conversion->as.convert.thrown) {
        report_thrown(solver, rule, conversion->node, have, want);
        return step_done(OUTCOME_UNSATISFIED);
    }
    if (converts == 0 && whole) {
        report_whole(
            solver, whole->rule, whole->node, opt_get(whole->have), opt_get(whole->want)
        );
        return step_done(OUTCOME_UNSATISFIED);
    }
    if (converts == 0) {
        report(
            solver, conversion->as.convert.rule, conversion->node,
            closure_in_context(solver, conversion->node, have, want), want
        );
        return step_done(OUTCOME_UNSATISFIED);
    }

    bool tuple_decomposed = false;
    if (have_type->kind == TYPE_TUPLE && solver->types[want].kind == TYPE_TUPLE &&
        have_type->nargs == solver->types[want].nargs) {
        convert_tuple_elements(solver, constraint_index, conversion, have, want, converts);
        tuple_decomposed = true;
    } else {
        MatchResult eq = alike_checked(solver, have, want, 0);
        if (eq == MATCH_LIMIT) {
            note_limit_at_node(solver->bind, conversion_node(conversion));
            return step_done(OUTCOME_LIMIT);
        }
        if (!force && eq == MATCH_OK &&
            (waits_for_function_param(solver, have, want) ||
             waits_for_pair_target(solver, rule, have, want))) {
            return step_wait();
        }
        if (eq == MATCH_OK) {
            MatchResult mr = unify_checked(solver, have, want, 0);
            if (mr == MATCH_LIMIT) {
                note_limit_at_node(solver->bind, conversion_node(conversion));
                return step_done(OUTCOME_LIMIT);
            }
            if (mr == MATCH_OK && !conversion->as.convert.thrown) {
                step_record_conversion(
                    solver, constraint_index, conversion->node, orig_have, want, rule,
                    APPLIED_CONV_RULES, had_iuo, false, 0
                );
            }
            return step_done(mr == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
        }
        if (converts == 1 && type_is_none(have_type)) {
            note_none_type(solver, conversion->node, have, want);
        } else if (converts == 1 && !conversion->as.convert.thrown) {
            report_coerced(solver, rule, conversion->node, have, want);
        }
    }

    if (!conversion->as.convert.thrown) {
        step_record_conversion(
            solver, constraint_index, conversion->node, orig_have, want, rule,
            APPLIED_CONV_RULES, had_iuo, tuple_decomposed, 0
        );
    }
    return step_done(converts == 1 ? OUTCOME_OK : OUTCOME_UNKNOWN);
}

static StepResult known_into_place(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t want,
    bool force
) {
    uint32_t orig_have = have;
    bool had_iuo = false;
    int32_t rule = con_rule(solver, conversion);
    if (implicitly_unwraps(solver, have, want)) {
        had_iuo = true;
        have = follow_bindings(solver, type_arg(solver, have, 0));
    }

    uint32_t place = step_unwrapped_place(solver, have, want);
    if (!step_join_into_top(solver, have, place, force) ||
        !step_join_nested(solver, conversion, have, place, force)) {
        return step_wait();
    }

    uint32_t lit_node =
        conversion->as.convert.value_at_only
            ? opt_or(conversion->as.convert.value_at, conversion->node)
            : (conversion->node != NONE ? conversion->node
                                        : solver->constraints[constraint_index].node);
    if (rule >= 0 && solver->bind->rules->converts[rule].alone && is_void_type(solver, want) &&
        solver->types[have].kind == TYPE_OPTIONAL &&
        is_void_type(solver, follow_bindings(solver, type_arg(solver, have, 0)))) {
        return step_done(OUTCOME_OK);
    }
    if (literal_into_conforming(solver, lit_node, have, place) ||
        literal_into_collection(solver, lit_node, have, place)) {
        step_record_conversion(
            solver, constraint_index, conversion->node, orig_have, want, rule,
            place != want ? APPLIED_CONV_UNWRAP_ALIKE : APPLIED_CONV_LITERAL_TYPED, had_iuo, false,
            0
        );
        return step_done(OUTCOME_OK);
    }

    const SolverType *have_type = &solver->types[have];
    bool spread = false;
    uint8_t exceeding = 0;

    if (place != want && have_type->kind == TYPE_FUNCTION &&
        solver->types[place].kind == TYPE_FUNCTION && convert_parts(solver, have, place, &spread)) {
        exceeding = effects_exceeding(solver, have_type, &solver->types[place]);
        if (exceeding) {
            report_effects(solver, rule, conversion_node(conversion), have, place, exceeding);
        }
    }

    if (place != want) {
        MatchResult place_eq = alike_checked(solver, have, place, 0);
        if (place_eq == MATCH_LIMIT) {
            note_limit_at_node(solver->bind, conversion_node(conversion));
            return step_done(OUTCOME_LIMIT);
        }
        if (place_eq == MATCH_OK && !(!force && waits_for_function_param(solver, have, place))) {
            MatchResult mr = unify_checked(solver, have, place, 0);
            if (mr == MATCH_LIMIT) {
                note_limit_at_node(solver->bind, conversion_node(conversion));
                return step_done(OUTCOME_LIMIT);
            }
            if (mr == MATCH_OK && !exceeding) {
                step_record_conversion(
                    solver, constraint_index, conversion->node, orig_have, want, rule,
                    APPLIED_CONV_UNWRAP_ALIKE, had_iuo, false, 0
                );
            }
            return step_done(mr == MATCH_OK && !exceeding ? OUTCOME_OK : OUTCOME_UNSATISFIED);
        }
    }

    if (have_type->kind == TYPE_FUNCTION && solver->types[want].kind == TYPE_FUNCTION &&
        convert_parts(solver, have, want, &spread)) {
        uint32_t parts_before = solver->nconversion_parts;
        convert_function_parts(solver, constraint_index, conversion, have, want, spread);
        step_record_conversion(
            solver, constraint_index, conversion->node, orig_have, want, rule,
            APPLIED_CONV_FUNCTION_PARTS, had_iuo, solver->nconversion_parts > parts_before, 0
        );
        return step_done(OUTCOME_OK);
    }

    if (keypath_into_function(solver, have, want, conversion->node)) {
        step_record_conversion(
            solver, constraint_index, conversion->node, orig_have, want, rule,
            APPLIED_CONV_KEYPATH_FN, had_iuo, false, 0
        );
        return step_done(OUTCOME_OK);
    }

    StepOutcome pointer_outcome = OUTCOME_OK;
    int8_t pointer_fit = 0;
    if (convert_pointer(solver, conversion, rule, have, want, &pointer_fit, &pointer_outcome)) {
        if (pointer_outcome != OUTCOME_UNSATISFIED && pointer_outcome != OUTCOME_LIMIT) {
            step_record_conversion(
                solver, constraint_index, conversion->node, orig_have, want, rule,
                APPLIED_CONV_POINTER, had_iuo, false, pointer_fit
            );
        }
        return step_done(pointer_outcome);
    }

    return convert_by_rules(
        solver, constraint_index, conversion, rule, orig_have, had_iuo, have, want, force
    );
}

static bool bound_may_be(Solver *solver, uint32_t bound, uint32_t want) {
    const SolverType *place = &solver->types[want];
    bool open = false;

    return bound == MSF_SEMA_NO_NAME || place->kind != TYPE_NOMINAL || place->name == bound ||
           type_reaches_name(solver->bind, place->name, bound, &open) || open;
}

static bool awaits_associated(Solver *solver, uint32_t variable) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *associated = &solver->constraints[index];
        if (associated->kind == CONSTRAINT_ASSOCIATED_TYPE && !associated->done &&
            follow_bindings(solver, associated->as.assoc_type.result) == variable) {
            return true;
        }
    }
    return false;
}

static bool holds_associated(Solver *solver, uint32_t type, int depth) {
    type = follow_bindings(solver, type);
    const SolverType *of = &solver->types[type];
    if (of->kind == TYPE_VARIABLE) {
        return depth > 0 && solver->vars[of->as.var.info].chosen && awaits_associated(solver, type);
    }

    for (uint32_t i = 0; i < of->nargs && depth < MAX_TYPE_DEPTH; i++) {
        if (holds_associated(solver, type_arg(solver, type, i), depth + 1)) {
            return true;
        }
    }
    return false;
}

static uint32_t place_as_converted(Solver *solver, uint32_t have, uint32_t want) {
    if (written_optional(solver, &solver->types[want])) {
        want = make_optional(solver, type_arg(solver, want, 0));
    }

    if (solver->types[have].kind == TYPE_FUNCTION && solver->types[want].kind == TYPE_NOMINAL) {
        uint32_t aliased = function_alias(solver, want);
        if (aliased != NONE) {
            want = aliased;
        }
    }

    return want;
}

StepResult
convert_step(Solver *solver, uint32_t constraint_index, const Constraint *conversion, bool force) {
    assert(conversion->kind == CONSTRAINT_CONVERT);
    uint32_t have = follow_bindings(solver, conversion->as.convert.have);
    uint32_t want =
        place_as_converted(solver, have, follow_bindings(solver, conversion->as.convert.want));

    if (conversion->as.convert.effects_only) {
        return step_effects_only(solver, conversion, have, want, force);
    }

    if ((type_is_own_init(&solver->types[have]) ||
         (solver->types[have].kind == TYPE_NOMINAL && conversion->node != NONE &&
          node(solver->bind, conversion->node)->kind == MSF_PARSER_LEAF)) &&
        solver->types[want].kind == TYPE_DYNAMIC_SELF &&
        dynamic_self(solver->bind, solver->types[have].name)) {
        report_dynamic(solver, con_rule(solver, conversion), conversion->node, have, want);
        return step_done(OUTCOME_UNSATISFIED);
    }

    bool have_unknown = solver->types[have].kind == TYPE_VARIABLE;
    bool want_unknown = solver->types[want].kind == TYPE_VARIABLE;

    if (!force && !have_unknown && !want_unknown && holds_associated(solver, have, 0)) {
        return step_wait();
    }

    if (want_unknown && opt_has(solver->vars[solver->types[want].as.var.info].given_to) && !force &&
        !solver->constraints[opt_get(solver->vars[solver->types[want].as.var.info].given_to)].done) {
        return step_wait();
    }

    if (want_unknown && solver->vars[solver->types[want].as.var.info].of_statements &&
        opt_has(solver->vars[solver->types[want].as.var.info].into) &&
        solver->types[follow_bindings(solver, opt_get(cvar_of(solver, want)->into))].kind !=
            TYPE_VARIABLE) {
        unify(solver, want, follow_bindings(solver, opt_get(solver->vars[solver->types[want].as.var.info].into)), 0);
        want = follow_bindings(solver, want);
        want_unknown = false;
    }
    if (want_unknown && solver->vars[solver->types[want].as.var.info].of_statements && !force) {
        return step_wait();
    }

    if (force && want_unknown && solver->vars[solver->types[want].as.var.info].placed == PLACED_ELEMENT &&
        step_join_alone(solver, want)) {
        want = follow_bindings(solver, want);
        want_unknown = false;
    }

    if (force && want_unknown &&
        (solver->vars[solver->types[want].as.var.info].placed == PLACED_ELEMENT ||
         solver->vars[solver->types[want].as.var.info].of_statements) &&
        !have_unknown && step_join_known_elements(solver, want)) {
        want = follow_bindings(solver, want);
        want_unknown = false;
    }

    if (have_unknown && solver->vars[solver->types[have].as.var.info].awaited && !force &&
        !declared_at(solver, conversion_node(conversion), have)) {
        return step_wait();
    }

    if (have_unknown && !want_unknown && solver->vars[solver->types[have].as.var.info].chosen &&
        !opt_has(solver->vars[solver->types[have].as.var.info].lit_of) && !force) {
        SOLVER_SET_VAR_OPT(solver, have, expect, opt_some(want));
        return step_wait();
    }

    if (have_unknown && want_unknown) {
        return step_unknown_into_variable(solver, conversion, have, want, force);
    }

    if (have_unknown && !opt_has(solver->vars[solver->types[have].as.var.info].lit_of) && !force &&
        !bound_may_be(solver, solver->vars[solver->types[have].as.var.info].bound, want)) {
        return step_wait();
    }
    if (have_unknown && !want_unknown && !opt_has(solver->vars[solver->types[have].as.var.info].lit_of) && !force &&
        conversion->as.convert.rule >= 0 &&
        solver->bind->rules->converts[conversion->as.convert.rule].with >= 0 &&
        solver->types[want].kind == TYPE_NOMINAL) {
        const MsfSemaList pairs = solver->bind->rules->bridges;
        for (uint32_t i = 0; i + 1 < pairs.n; i += 2) {
            if (vocab_slot_equals_name(solver->bind, pairs.at + i + 1, solver->types[want].name)) {
                return step_wait();
            }
        }
    }

    if (have_unknown) {
        return step_unknown_into_place(solver, constraint_index, conversion, have, want, force);
    }
    if (want_unknown) {
        return step_known_into_variable(solver, constraint_index, conversion, have, want, force);
    }

    return known_into_place(solver, constraint_index, conversion, have, want, force);
}
