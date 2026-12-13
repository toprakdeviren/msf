/*
 * step_join.c
 *
 * Collection-literal and `outer`/branch element joining (`shared_element_type`,
 * `placed_elements_fit`, `step_join_into_top`, `step_joined_values_type`,
 * `step_join_nested`, `step_join_alone`, `step_join_known_elements`) and
 * converting an unbound type variable into a known target place
 * (`step_unknown_into_place`).
 */

#include "step_internal.h"


/* Maximum superclass chain depth searched when computing `shared_element_type`. */
enum { MAX_SUPERCLASS_DEPTH = 64 };


/* ============================================================================
 * PLACED / JOINED ELEMENT FIT AND `step_unknown_into_place`
 * ============================================================================ */

bool placed_elements_fit(Solver *solver, uint32_t element, uint32_t place) {
    Bind *bind = solver->bind;
    for (uint32_t c = 0; c < solver->nconstraints; c++) {
        const Constraint *other = &solver->constraints[c];
        if (other->done || other->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, other->as.convert.want) != element) {
            continue;
        }
        uint32_t value = follow_bindings(solver, other->as.convert.have);
        OptIndex literal = type_lit_of(solver, &solver->types[value]);
        if (opt_has(literal)) {
            uint32_t lit_index = opt_get(literal);
            const MsfSemaLiteral *literal_rule = &bind->rules->literals[lit_index];
            MsfSemaList as = literal_protocols(solver, value, lit_index, other->node);
            uint32_t target = place;
            if (literal_place(solver, literal_rule, as, &target) == LITERAL_NO) {
                return false;
            }
        } else if (solver->types[value].kind != TYPE_VARIABLE &&
                   converts_to(solver, value, place, -1, 0) == 0) {
            return false;
        }
    }
    return true;
}

static bool join_has_conflict(Solver *solver, uint32_t joined) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];
        if (other->done || other->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, other->as.convert.want) != joined) {
            continue;
        }
        uint32_t value = follow_bindings(solver, other->as.convert.have);
        if (solver->types[value].kind != TYPE_VARIABLE &&
            solver->types[value].kind != TYPE_ERROR &&
            step_sibling_conflicts(solver, value, joined)) {
            return true;
        }
    }
    return false;
}

bool step_collection_literal_fits_nondefault(Solver *solver, uint32_t lit_type, uint32_t place) {
    Bind *bind = solver->bind;
    const SolverType *ht = &solver->types[lit_type];
    if (ht->kind != TYPE_NOMINAL || !opt_has(ht->as.nominal.lit_of)) {
        return false;
    }
    uint32_t target = step_unwrapped_place(solver, lit_type, place);
    const SolverType *pt = &solver->types[target];
    if (pt->kind != TYPE_NOMINAL || pt->name == ht->name || top_name(solver, pt->name)) {
        return false;
    }
    uint32_t lit_idx = opt_get(ht->as.nominal.lit_of);
    const MsfSemaLiteral *rule = &bind->rules->literals[lit_idx];
    MsfSemaList as = literal_protocols(solver, lit_type, lit_idx, NONE);
    uint32_t copy = target;
    return literal_place(solver, rule, as, &copy) != LITERAL_NO;
}

static bool join_has_nondefault_collection_branch(Solver *solver, uint32_t joined, uint32_t place) {
    bool saw_collection = false;
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];
        if (other->done || other->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, other->as.convert.want) != joined) {
            continue;
        }
        uint32_t value = follow_bindings(solver, other->as.convert.have);
        if (solver->types[value].kind == TYPE_NOMINAL &&
            opt_has(solver->types[value].as.nominal.lit_of) &&
            step_collection_literal_fits_nondefault(solver, value, place)) {
            saw_collection = true;
        } else if (!(solver->types[value].kind == TYPE_OPTIONAL &&
                     solver->types[value].as.optional.none) &&
                   !(solver->types[value].kind == TYPE_VARIABLE &&
                     opt_has(solver->vars[solver->types[value].as.var.info].lit_of))) {
            return false;
        }
    }
    return saw_collection;
}

static bool awaits_pending_link(Solver *solver, uint32_t variable) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];
        if (other->done) {
            continue;
        }
        if (other->kind == CONSTRAINT_UNWRAP &&
            follow_bindings(solver, other->as.unwrap.result) == variable) {
            return true;
        }
        if (other->kind == CONSTRAINT_EQUAL &&
            (mentions(solver, other->as.equal.lhs, variable, 0) ||
             mentions(solver, other->as.equal.rhs, variable, 0))) {
            return true;
        }
        if (other->kind == CONSTRAINT_ASSOCIATED_TYPE &&
            (mentions(solver, other->as.assoc_type.owner, variable, 0) ||
             mentions(solver, other->as.assoc_type.result, variable, 0))) {
            return true;
        }
    }
    return false;
}

static StepResult unify_and_record_unwrap(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t target,
    uint32_t want,
    int32_t rule
) {
    bool unified = unify(solver, have, target, 0);
    if (unified && target != want) {
        step_record_conversion(
            solver, constraint_index, conversion->node, have, want, rule,
            APPLIED_CONV_UNWRAP_ALIKE, false, false, 0
        );
    }
    return step_done(unified ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}

StepResult step_unknown_into_place(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t want,
    bool force
) {
    Bind *bind = solver->bind;
    assert(solver->types[have].kind == TYPE_VARIABLE);
    bool joined = solver->vars[solver->types[have].as.var.info].joined == JOINED_PENDING;
    if ((joined || (!force && solver->vars[solver->types[have].as.var.info].placed == PLACED_ELEMENT)) &&
        !placed_elements_fit(solver, have, want)) {
        if (joined && conversion->node != NONE && outer_branch_node(solver, conversion->node, 0)) {
            unify(solver, have, want, 0);
            return step_done(OUTCOME_UNSATISFIED);
        }
        if (!force) {
            return step_wait();
        }
    }
    if (!force && !opt_has(solver->vars[solver->types[have].as.var.info].lit_of) && awaits_pending_link(solver, have)) {
        return step_wait();
    }

    OptIndex literal = solver->vars[solver->types[have].as.var.info].lit_of;
    uint32_t place = want, pointee;
    int32_t rule = con_rule(solver, conversion);

    if (pointer_converts(solver, rule, conversion->node, have, want, &pointee) != NOT_POINTER_ARGUMENT) {
        StepOutcome out = OUTCOME_OK;
        if (pointee != NONE) {
            out = unify(solver, have, pointee, 0) ? OUTCOME_OK : OUTCOME_UNSATISFIED;
        }
        if (out == OUTCOME_OK) {
            step_record_conversion(
                solver, constraint_index, conversion->node, have, want, rule,
                APPLIED_CONV_POINTER, false, false, 1
            );
        }
        return step_done(out);
    }

    if (opt_has(literal)) {
        uint32_t lit_index = opt_get(literal);
        const MsfSemaLiteral *literal_rule = &bind->rules->literals[lit_index];
        MsfSemaList as = literal_protocols(solver, have, lit_index, conversion->node);
        LiteralFit fit = literal_place(solver, literal_rule, as, &place);

        if (void_place(solver, rule, place)) {
            fit = LITERAL_NO;
        }

        if ((solver->types[place].kind == TYPE_NOMINAL ||
             (solver->types[place].kind == TYPE_EXISTENTIAL && !solver->types[place].nargs)) &&
            top_name(solver, solver->types[place].name)) {
            if (!force) {
                return step_wait();
            }
            unify(solver, have, literal_own_type(solver, literal_rule), 0);
            step_record_conversion(
                solver, constraint_index, conversion->node, have, want, rule,
                APPLIED_CONV_RULES, false, false, 0
            );
            return step_done(OUTCOME_OK);
        }

        if (fit == LITERAL_NO) {
            unify(solver, have, literal_own_type(solver, literal_rule), 0);
            if (opt_has(conversion->as.convert.whole)) {
                ConversionWhole whole = solver->convert_wholes[opt_get(conversion->as.convert.whole)];
                MsfSemaTy have_ty, want_ty;
                if (!force &&
                    (!export_type(solver, opt_get(whole.have), &have_ty, 0) ||
                     !export_type(solver, opt_get(whole.want), &want_ty, 0))) {
                    return step_wait();
                }
                report_whole(
                    solver, whole.rule, whole.node, opt_get(whole.have), opt_get(whole.want)
                );
            } else {
                report(solver, conversion->as.convert.rule, conversion->node, have, want);
            }
            return step_done(OUTCOME_UNSATISFIED);
        }
    }

    bool joined_conflict = !opt_has(literal) &&
                           solver->vars[solver->types[have].as.var.info].joined == JOINED_PENDING &&
                           join_has_conflict(solver, have) && placed_elements_fit(solver, have, want);

    if (!opt_has(literal) && !force && place_unwraps(solver, want) &&
        !declared_at(solver, conversion_node(conversion), have)) {
        if (!joined_conflict &&
            !(solver->vars[solver->types[have].as.var.info].joined == JOINED_PENDING &&
              placed_elements_fit(solver, have, want) &&
              join_has_nondefault_collection_branch(solver, have, want))) {
            return step_wait();
        }
        uint32_t target = place;
        while (place_unwraps(solver, target)) {
            uint32_t inner = follow_bindings(solver, type_arg(solver, target, 0));
            if (placed_elements_fit(solver, have, inner)) {
                target = inner;
            } else {
                break;
            }
        }
        return unify_and_record_unwrap(
            solver, constraint_index, conversion, have, target, want, rule
        );
    }

    if ((solver->types[place].kind == TYPE_NOMINAL ||
         (solver->types[place].kind == TYPE_EXISTENTIAL && !solver->types[place].nargs)) &&
        top_name(solver, solver->types[place].name)) {
        if (joined_conflict) {
            return unify_and_record_unwrap(
                solver, constraint_index, conversion, have, place, want, rule
            );
        }
        if (!force) {
            return step_wait();
        }

        uint32_t resolved = follow_bindings(solver, have);
        if (solver->types[resolved].kind == TYPE_VARIABLE) {
            SOLVER_SET_TYPE_U32(solver, resolved, as.var.binding, solver->error_type);
        }
        return step_done(OUTCOME_UNKNOWN);
    }

    return unify_and_record_unwrap(solver, constraint_index, conversion, have, place, want, rule);
}


/* ============================================================================
 * ELEMENT GATHERING, SHARED ELEMENT TYPES, AND JOIN RESOLUTION
 * ============================================================================ */

static bool
elements_may_all_be(Solver *solver, const uint32_t *elements, uint32_t count, uint32_t type) {
    for (uint32_t i = 0; i < count; i++) {
        const SolverType *element = &solver->types[elements[i]];

        if (element->kind == TYPE_VARIABLE) {
            const MsfSemaLiteral *rule =
                &solver->bind->rules->literals[opt_get(solver->vars[element->as.var.info].lit_of)];
            uint32_t place = type;
            if (literal_place(solver, rule, rule->as, &place) == LITERAL_NO) {
                return false;
            }
        } else if (!alike(solver, elements[i], type, 0) &&
                   converts_to(solver, elements[i], type, -1, 0) == 0) {
            return false;
        }
    }

    return true;
}

static bool gather_elements(Solver *solver, uint32_t element, U32Buf *elements, bool force) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *conversion = &solver->constraints[index];

        if (conversion->kind != CONSTRAINT_CONVERT || conversion->done ||
            follow_bindings(solver, conversion->as.convert.want) != element) {
            continue;
        }

        uint32_t value = follow_bindings(solver, conversion->as.convert.have);
        if (solver->types[value].kind == TYPE_VARIABLE &&
            !opt_has(solver->vars[solver->types[value].as.var.info].lit_of)) {
            if (!force) {
                return false;
            }
            continue;
        }

        if (!u32_buf_push(elements, value, &solver->out_of_memory)) {
            return false;
        }
    }

    return true;
}

static uint32_t shared_superclass(Solver *solver, const uint32_t *elements, uint32_t count) {
    const SolverType *first = count ? &solver->types[elements[0]] : NULL;
    if (!first || first->kind != TYPE_NOMINAL || first->nargs) {
        return NONE;
    }

    uint32_t up = superclass_named(solver->bind, first->name);
    for (int depth = 0; up != MSF_SEMA_NO_NAME && depth < MAX_SUPERCLASS_DEPTH;
         depth++, up = superclass_named(solver->bind, up)) {
        uint32_t candidate = make_type(solver, TYPE_NOMINAL, up, NULL, 0);
        if (elements_may_all_be(solver, elements, count, candidate)) {
            return candidate;
        }
    }

    return NONE;
}

uint32_t shared_element_type(Solver *solver, const uint32_t *elements, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        uint32_t candidate = elements[i];

        if (solver->types[candidate].kind == TYPE_VARIABLE) {
            candidate = literal_own_type(
                solver,
                &solver->bind->rules->literals[opt_get(solver->vars[solver->types[candidate].as.var.info].lit_of)]
            );
        }

        if (elements_may_all_be(solver, elements, count, candidate)) {
            return candidate;
        }
    }

    return shared_superclass(solver, elements, count);
}

static bool elements_share_type(Solver *solver, const uint32_t *elements, uint32_t count) {
    return shared_element_type(solver, elements, count) != NONE;
}

static uint32_t placed_element(Solver *solver, uint32_t collection) {
    const SolverType *type = &solver->types[collection];
    if (type->kind != TYPE_NOMINAL || !opt_has(type->as.nominal.lit_of) || !type->nargs) {
        return NONE;
    }

    uint32_t element = follow_bindings(solver, type_arg(solver, collection, type->nargs - 1));
    return solver->types[element].kind == TYPE_VARIABLE ? element : NONE;
}

bool step_join_into_top(Solver *solver, uint32_t have, uint32_t place, bool force) {
    place = without_optionals(solver, place);

    uint32_t element = placed_element(solver, have);
    const SolverType *place_ty = &solver->types[place];
    bool place_is_nom_or_top_ex =
        place_ty->kind == TYPE_NOMINAL || (place_ty->kind == TYPE_EXISTENTIAL && !place_ty->nargs);
    if (element == NONE || !place_is_nom_or_top_ex || !top_name(solver, place_ty->name)) {
        return true;
    }

    U32Buf elements = { 0 };
    if (!gather_elements(solver, element, &elements, force)) {
        u32_buf_free(&elements);
        return false;
    }

    if (!elements_share_type(solver, u32_buf_cdata(&elements), elements.count) &&
        elements.count > 1) {
        unify(solver, element, place, 0);
    }

    u32_buf_free(&elements);
    return true;
}

uint32_t step_joined_values_type(Solver *solver, uint32_t place, uint32_t have) {
    U32Buf values = { 0 };

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *conversion = &solver->constraints[index];
        if (conversion->kind != CONSTRAINT_CONVERT || conversion->done ||
            follow_bindings(solver, conversion->as.convert.want) != place) {
            continue;
        }

        uint32_t value = follow_bindings(solver, conversion->as.convert.have);
        if (solver->types[value].kind == TYPE_VARIABLE &&
            !opt_has(solver->vars[solver->types[value].as.var.info].lit_of)) {
            u32_buf_free(&values);
            return have;
        }

        if (!u32_buf_push(&values, value, &solver->out_of_memory)) {
            u32_buf_free(&values);
            return have;
        }
    }

    const uint32_t *value_items = u32_buf_cdata(&values);
    uint32_t result = have;
    if (solver->types[have].kind != TYPE_OPTIONAL &&
        !elements_may_all_be(solver, value_items, values.count, have)) {
        uint32_t wrapped = make_optional(solver, have);
        if (elements_may_all_be(solver, value_items, values.count, wrapped)) {
            result = wrapped;
        }
    }
    u32_buf_free(&values);
    return result;
}

static uint32_t top_type(Solver *solver) {
    uint32_t top_id = spelling_name(solver->bind, solver->bind->rules->tops, 0);
    if (top_id == MSF_SEMA_NO_NAME) {
        return solver->error_type;
    }
    return builtin_existential_name(solver->bind, top_id)
               ? make_existential(solver, NULL, 0, top_id)
               : make_type(solver, TYPE_NOMINAL, top_id, NULL, 0);
}

static uint32_t joined_type(Solver *solver, uint32_t element) {
    OptIndex joins =
        solver->types[element].kind == TYPE_VARIABLE ? solver->vars[solver->types[element].as.var.info].joins : OPT_NONE;
    if (!opt_has(joins)) {
        return top_type(solver);
    }
    uint32_t j = opt_get(joins);
    return builtin_existential_name(solver->bind, j)
               ? make_existential(solver, NULL, 0, j)
               : make_type(solver, TYPE_NOMINAL, j, NULL, 0);
}

bool step_join_nested(
    Solver *solver, const Constraint *conversion, uint32_t have, uint32_t place, bool force
) {
    const SolverType *collection = &solver->types[have], *target = &solver->types[place];

    if (!type_placed(solver, &solver->types[conversion->as.convert.want]) || target->kind != TYPE_NOMINAL ||
        target->name != collection->name || !opt_has(target->as.nominal.lit_of)) {
        return true;
    }

    uint32_t mine = placed_element(solver, have), theirs = placed_element(solver, place);
    if (mine == NONE || theirs == NONE || mine == theirs || solver->bind->rules->tops.n == 0) {
        return true;
    }

    U32Buf elements = { 0 };
    if (!gather_elements(solver, mine, &elements, force) ||
        !gather_elements(solver, theirs, &elements, force)) {
        u32_buf_free(&elements);
        return false;
    }

    bool shared = elements_share_type(solver, u32_buf_cdata(&elements), elements.count);
    u32_buf_free(&elements);
    if (shared) {
        return true;
    }

    unify(solver, mine, top_type(solver), 0);
    unify(solver, theirs, mine, 0);
    return true;
}

bool step_join_alone(Solver *solver, uint32_t element) {
    if (solver->bind->rules->tops.n == 0 || solver->types[element].kind != TYPE_VARIABLE) {
        return false;
    }

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *conversion = &solver->constraints[index];
        if (conversion->kind == CONSTRAINT_CONVERT && !conversion->done &&
            follow_bindings(solver, conversion->as.convert.want) == element &&
            conversion->as.convert.rule >= 0) {
            return false;
        }
    }

    U32Buf elements = { 0 };
    if (!gather_elements(solver, element, &elements, true) || elements.count < 2 ||
        elements_share_type(solver, u32_buf_cdata(&elements), elements.count)) {
        u32_buf_free(&elements);
        return false;
    }

    u32_buf_free(&elements);
    unify(solver, element, joined_type(solver, element), 0);
    return true;
}

bool step_join_known_elements(Solver *solver, uint32_t element) {
    U32Buf elements = { 0 };
    if (!gather_elements(solver, element, &elements, false) || elements.count < 2) {
        u32_buf_free(&elements);
        return false;
    }

    const uint32_t *element_items = u32_buf_cdata(&elements);
    for (uint32_t i = 0; i < elements.count; i++) {
        if (solver->types[element_items[i]].kind == TYPE_VARIABLE) {
            u32_buf_free(&elements);
            return false;
        }
    }

    uint32_t shared = shared_element_type(solver, element_items, elements.count);
    u32_buf_free(&elements);
    if (shared == NONE) {
        return false;
    }

    unify(solver, element, shared, 0);
    return true;
}
