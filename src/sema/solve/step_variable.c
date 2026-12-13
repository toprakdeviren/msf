/*
 * step_variable.c
 *
 * Conversions into unbound type variables (`step_unknown_into_variable`,
 * `step_known_into_variable`), deferred function-effects checks
 * (`step_effects_only`), and statement/pattern/join variable predicates
 * (`declared_at`, `own_literal`, `joined_by_values`, `assigned_to_awaited`).
 */

#include "step_internal.h"


/* ============================================================================
 * STATEMENT, PATTERN, AND SIBLING-JOIN PREDICATES
 * ============================================================================ */

bool declared_at(Solver *solver, uint32_t node_id, uint32_t variable) {
    Bind *bind = solver->bind;
    const MsfParserNode *pattern = node_id == NONE ? NULL : node(bind, node_id);
    uint32_t name = UINT32_MAX, count = 0;

    if (pattern && pattern->kind == MSF_PARSER_LEAF) {
        name = node_id;
        count = 1;
    }

    for (uint32_t i = 0; pattern && pattern->kind != MSF_PARSER_LEAF && i < pattern->nkids; i++) {
        if (!word_leaf(bind, kid(bind, pattern, i))) {
            name = kid(bind, pattern, i);
            count++;
        }
    }

    MsfSemaRef ref;
    return count == 1 && node(bind, name)->kind == MSF_PARSER_LEAF && opt_has(solver->of_node[name]) &&
           follow_bindings(solver, opt_get(solver->of_node[name])) == variable &&
           !ref_at(bind, node(bind, name)->first, &ref);
}

bool own_literal(Solver *solver, uint32_t at, uint32_t want) {
    const SolverType *place = &solver->types[want];
    if (place->kind != TYPE_VARIABLE || !solver->vars[place->as.var.info].awaited) {
        return false;
    }
    if (at == NONE || !opt_has(solver->vars[place->as.var.info].value)) {
        return true;
    }

    uint32_t value_node = opt_get(solver->vars[place->as.var.info].value);
    for (uint32_t up = at; up != UINT32_MAX; up = solver->bind->parent[up]) {
        if (up == value_node) {
            return true;
        }
    }

    return false;
}

static bool optional_sibling_joins(Solver *solver, uint32_t have, uint32_t joined) {
    if (!type_joined(solver, &solver->types[joined]) || solver->types[have].kind == TYPE_OPTIONAL) {
        return false;
    }

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];
        if (other->done || other->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, other->as.convert.want) != joined) {
            continue;
        }

        uint32_t value = follow_bindings(solver, other->as.convert.have);
        if (solver->types[value].kind == TYPE_VARIABLE &&
            !opt_has(solver->vars[solver->types[value].as.var.info].lit_of)) {
            return true;
        }
        if (solver->types[value].kind == TYPE_OPTIONAL &&
            alike(solver, type_arg(solver, value, 0), have, 0)) {
            return true;
        }
    }

    return false;
}

bool step_sibling_conflicts(Solver *solver, uint32_t have, uint32_t joined) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];
        if (other->done || other->kind != CONSTRAINT_CONVERT ||
            follow_bindings(solver, other->as.convert.want) != joined) {
            continue;
        }

        uint32_t value = follow_bindings(solver, other->as.convert.have);
        uint8_t kind = solver->types[value].kind;

        if (kind == TYPE_VARIABLE && opt_has(solver->vars[solver->types[value].as.var.info].lit_of)) {
            if (!literal_may_take(solver, value, have)) {
                return true;
            }
            continue;
        }

        if (kind == TYPE_VARIABLE || kind == TYPE_ERROR || alike(solver, value, have, 0)) {
            continue;
        }

        if (converts_to(solver, value, have, -1, 0) != 1) {
            return true;
        }
    }

    return false;
}

bool joined_by_values(Solver *solver, uint32_t type) {
    for (; type != NONE && solver->types[type].kind == TYPE_VARIABLE;
         type = solver->types[type].as.var.binding) {
        if (solver->vars[solver->types[type].as.var.info].joined == JOINED_BY_VALUES) {
            return true;
        }
    }
    return false;
}

static bool place_waits_for(Solver *solver, uint32_t type) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];
        if (other->kind == CONSTRAINT_CONVERT && !other->done &&
            follow_bindings(solver, other->as.convert.have) == type) {
            return true;
        }
    }
    return false;
}

static bool collection_literal_place_waits(Solver *solver, uint32_t have, uint32_t want) {
    if (solver->types[have].kind != TYPE_NOMINAL ||
        !opt_has(solver->types[have].as.nominal.lit_of)) {
        return false;
    }
    uint32_t cur = want;
    for (int depth = 0; depth < 4; depth++) {
        if (solver->vars[solver->types[cur].as.var.info].argument || solver->vars[solver->types[cur].as.var.info].chosen) {
            return true;
        }
        uint32_t next = NONE;
        for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
            const Constraint *other = &solver->constraints[index];
            if (!other->done && other->kind == CONSTRAINT_CONVERT &&
                follow_bindings(solver, other->as.convert.have) == cur) {
                next = follow_bindings(solver, other->as.convert.want);
                break;
            }
        }
        if (next == NONE) {
            return false;
        }
        if (solver->types[next].kind == TYPE_VARIABLE) {
            if (solver->vars[solver->types[next].as.var.info].joined == JOINED_PENDING) {
                cur = next;
                continue;
            }
            return !solver->vars[solver->types[next].as.var.info].awaited;
        }
        return step_collection_literal_fits_nondefault(solver, have, next);
    }
    return false;
}

bool assigned_to_awaited(Solver *solver, const Constraint *conversion, uint32_t want) {
    assert(conversion->kind == CONSTRAINT_CONVERT);
    const SolverType *place = &solver->types[want];

    return conversion->as.convert.rule >= 0 && place->kind == TYPE_VARIABLE &&
           solver->vars[place->as.var.info].awaited && !opt_has(solver->vars[place->as.var.info].lit_of) && !solver->vars[place->as.var.info].placed &&
           !own_literal(solver, conversion->node, want) &&
           !declared_at(solver, conversion->node, want);
}


/* ============================================================================
 * EFFECTS-ONLY AND VARIABLE DESTINATION CONVERSION STEPS
 * ============================================================================ */

StepResult step_effects_only(
    Solver *solver, const Constraint *conversion, uint32_t have, uint32_t want, bool force
) {
    MsfSemaTy have_ty, want_ty;
    if (!force &&
        (!export_type(solver, have, &have_ty, 0) || !export_type(solver, want, &want_ty, 0))) {
        return step_wait();
    }

    uint8_t exceeding = effects_exceeding(solver, &solver->types[have], &solver->types[want]);
    if (exceeding) {
        report_effects(solver, conversion->as.convert.rule, conversion->node, have, want, exceeding);
        return step_done(OUTCOME_UNSATISFIED);
    }

    return step_done(OUTCOME_OK);
}

StepResult step_unknown_into_variable(
    Solver *solver, const Constraint *conversion, uint32_t have, uint32_t want, bool force
) {
    assert(solver->types[have].kind == TYPE_VARIABLE && solver->types[want].kind == TYPE_VARIABLE);
    if (solver->vars[solver->types[have].as.var.info].chosen && !opt_has(solver->vars[solver->types[have].as.var.info].lit_of) &&
        (opt_has(solver->vars[solver->types[want].as.var.info].into) || solver->vars[solver->types[want].as.var.info].chosen ||
         solver->vars[solver->types[want].as.var.info].placed == PLACED_ELEMENT) &&
        !solver->vars[solver->types[want].as.var.info].awaited && !force) {
        return step_wait();
    }

    if (opt_has(solver->vars[solver->types[have].as.var.info].lit_of) && !force) {
        bool early = solver->vars[solver->types[have].as.var.info].early || own_literal(solver, conversion->node, want) ||
                     solver->vars[solver->types[want].as.var.info].early;
        SOLVER_SET_VAR_BOOL(solver, have, early, early);
        return step_wait();
    }

    if (!force && ((solver->vars[solver->types[want].as.var.info].placed == PLACED_CLOSURE &&
                    !solver->vars[solver->types[have].as.var.info].chosen) ||
                   (solver->vars[solver->types[want].as.var.info].placed && keypath_pending(solver, have)))) {
        return step_wait();
    }

    if (!force && solver->vars[solver->types[want].as.var.info].joined == JOINED_PENDING &&
        !solver->vars[solver->types[have].as.var.info].joined) {
        return step_wait();
    }

    bool unified = unify(solver, have, want, 0);
    if (opt_has(solver->vars[solver->types[have].as.var.info].lit_of) && !opt_has(solver->vars[solver->types[want].as.var.info].lit_of)) {
        SOLVER_SET_VAR_OPT(solver, want, lit_of, solver->vars[solver->types[have].as.var.info].lit_of);
        SOLVER_SET_VAR_OPT(solver, want, literal_node, solver->vars[solver->types[have].as.var.info].literal_node
        );
    }

    return step_done(unified ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}

StepResult step_known_into_variable(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t want,
    bool force
) {
    assert(solver->types[want].kind == TYPE_VARIABLE);
    if (conversion->as.convert.thrown && !force && is_bottom_type(solver, have)) {
        return step_wait();
    }
    if (solver->vars[solver->types[want].as.var.info].placed && !force) {
        return step_wait();
    }
    if (force && solver->vars[solver->types[want].as.var.info].of_statements && type_is_none(&solver->types[have])) {
        for (uint32_t solving_at = 0, idx; next_solving(solver, &solving_at, &idx);) {
            const Constraint *other = &solver->constraints[idx];
            if (other->done || other->kind != CONSTRAINT_CONVERT ||
                follow_bindings(solver, other->as.convert.want) != want) {
                continue;
            }
            uint32_t other_have = follow_bindings(solver, other->as.convert.have);
            if (!type_is_none(&solver->types[other_have])) {
                return step_wait();
            }
        }
    }

    if (solver->vars[solver->types[want].as.var.info].chosen && !force) {
        if (!opt_has(solver->vars[solver->types[want].as.var.info].expect)) {
            SOLVER_SET_VAR_OPT(solver, want, expect, opt_some(have));
            SOLVER_SET_VAR_BOOL(solver, want, assigned, true);
        }
        return step_wait();
    }

    if (!force && assigned_to_awaited(solver, conversion, want)) {
        return step_wait();
    }

    if (!force && optional_sibling_joins(solver, have, want)) {
        return step_wait();
    }

    if (!force && solver->vars[solver->types[want].as.var.info].joined == JOINED_PENDING &&
        (solver->vars[solver->types[want].as.var.info].argument || place_waits_for(solver, want)) &&
        !solver->vars[solver->types[want].as.var.info].awaited &&
        (step_sibling_conflicts(solver, have, want) ||
         collection_literal_place_waits(solver, have, want))) {
        return step_wait();
    }

    if (solver->types[conversion->as.convert.want].kind == TYPE_VARIABLE &&
        solver->vars[solver->types[conversion->as.convert.want].as.var.info].joined == JOINED_PENDING &&
        !place_waits_for(solver, want)) {
        SOLVER_SET_VAR_U8(solver, conversion->as.convert.want, joined, JOINED_BY_VALUES);
    }

    uint32_t target =
        (solver->vars[solver->types[want].as.var.info].joined || solver->vars[solver->types[want].as.var.info].of_statements)
            ? step_joined_values_type(solver, want, have)
            : have;
    bool unified = unify(solver, want, target, 0);
    if (unified && target != have) {
        step_record_conversion(
            solver, constraint_index, conversion->node, have, target, con_rule(solver, conversion),
            APPLIED_CONV_RULES, false, false, 0
        );
    }
    return step_done(unified ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}
