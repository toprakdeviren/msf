/*
 * step_defaults.c
 *
 * Shared constraint-stepping outcome/name helpers (`finish_outcome`,
 * `finish_unknown`, `wait_unless_forced`, `dotted_name`, `without_optionals`,
 * `tuple_label_index`, `step_record_conversion`) and default/unwrap steps:
 * `closure_result_step`, `literal_default_step`, and `unwrap_step`.
 */

#include "step_internal.h"


/* Maximum byte length of a synthesized `Owner.member` dotted identifier. */
enum { DOTTED_NAME_ROOM = 256 };


/* ============================================================================
 * SHARED STEP OUTCOME AND TYPE HELPERS
 * ============================================================================ */

StepResult finish_outcome(Solver *solver, uint32_t result, StepOutcome outcome) {
    result_not_known(solver, result);
    return step_done(outcome);
}

StepResult finish_unknown(Solver *solver, uint32_t result) {
    return finish_outcome(solver, result, OUTCOME_UNKNOWN);
}

StepResult wait_unless_forced(Solver *solver, uint32_t result, bool force) {
    return force ? finish_unknown(solver, result) : step_wait();
}

uint32_t literal_own_type(Solver *solver, const MsfSemaLiteral *rule) {
    return make_type(solver, TYPE_NOMINAL, literal_type_name(solver->bind, rule), NULL, 0);
}

uint32_t dotted_name(Bind *bind, uint32_t owner, uint32_t member) {
    uint32_t owner_length, member_length;
    const uint8_t *owner_text = msf_names_text(bind->names, owner, &owner_length);
    const uint8_t *member_text = msf_names_text(bind->names, member, &member_length);
    char text[DOTTED_NAME_ROOM];

    if (!owner_text || !member_text || owner_length + member_length + 1 >= sizeof text) {
        return MSF_SEMA_NO_NAME;
    }

    memcpy(text, owner_text, owner_length);
    text[owner_length] = '.';
    memcpy(text + owner_length + 1, member_text, member_length);
    return name_add(bind, (const uint8_t *)text, owner_length + 1 + member_length);
}

uint32_t without_optionals(Solver *solver, uint32_t type) {
    while (type != NONE && solver->types[type].kind == TYPE_OPTIONAL) {
        type = follow_bindings(solver, type_arg(solver, type, 0));
    }
    return type;
}

uint32_t tuple_label_index(Bind *bind, const SolverType *tuple, uint32_t label) {
    uint32_t label_length;
    const uint8_t *wanted = msf_names_text(bind->names, label, &label_length);

    for (uint32_t k = 0; wanted && k < tuple->nargs; k++) {
        uint32_t length;
        const uint8_t *text = tuple_label(bind, tuple, k, &length);
        if (text && same_bytes(text, length, wanted, label_length)) {
            return k;
        }
    }

    return NONE;
}

void step_record_conversion(
    Solver *solver,
    uint32_t constraint_index,
    uint32_t node,
    uint32_t have,
    uint32_t want,
    int32_t rule,
    uint8_t kind,
    bool had_iuo,
    bool decomposed,
    int8_t pointer_fit
) {
    record_applied_conversion(
        solver, (AppliedConversion){ .constraint = constraint_index,
                                     .node = node,
                                     .have = have,
                                     .want = want,
                                     .rule = rule,
                                     .kind = kind,
                                     .pointer_fit = pointer_fit,
                                     .had_iuo = had_iuo,
                                     .decomposed = decomposed }
    );
}


/* ============================================================================
 * `CONSTRAINT_CLOSURE_RESULT`: DEFAULT UNWRITTEN CLOSURE RESULT
 * ============================================================================ */

StepResult closure_result_step(Solver *solver, const Constraint *closure_result, bool force) {
    assert(closure_result->kind == CONSTRAINT_CLOSURE_RESULT);
    Bind *bind = solver->bind;
    uint32_t result = follow_bindings(solver, closure_result->as.closure_result.result);

    if (solver->types[result].kind != TYPE_VARIABLE) {
        return step_done(OUTCOME_OK);
    }

    if (!force || !solver->head_rule || !solver->head_rule->nunwritten_result) {
        return step_wait();
    }

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        if (!solver->constraints[index].done &&
            solver->constraints[index].kind == CONSTRAINT_CONVERT &&
            follow_bindings(solver, solver->constraints[index].as.convert.want) == result &&
            follow_bindings(solver, solver->constraints[index].as.convert.have) != result) {
            return step_wait();
        }
    }

    uint32_t unw_name = vocab_name(bind, bind->rules->vocab_unwritten_result);
    MsfSemaTy type = unw_name != MSF_SEMA_NO_NAME ? named_ty(bind, MSF_SEMA_TY_NOMINAL, unw_name)
                                                  : ty_none();
    if (!ty_is_resolved(type)) {
        return step_wait();
    }

    bool unified = unify(solver, result, instantiate_written(solver, type, closure_result->node), 0);
    return step_done(unified ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}


/* ============================================================================
 * `CONSTRAINT_LITERAL_DEFAULT`: LITERAL DEFAULT RESOLUTION
 * ============================================================================ */

uint32_t literal_destination(Solver *solver, uint32_t literal) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *conversion = &solver->constraints[index];

        if (!solver->constraints[index].done && conversion->kind == CONSTRAINT_CONVERT &&
            follow_bindings(solver, conversion->as.convert.have) == literal &&
            solver->types[follow_bindings(solver, conversion->as.convert.want)].kind == TYPE_VARIABLE &&
            (!type_is_awaited(solver, &solver->types[literal]) ||
             own_literal(solver, conversion->node, literal))) {
            return follow_bindings(solver, conversion->as.convert.want);
        }
    }

    return literal;
}

static bool goes_into(Solver *solver, uint32_t other, uint32_t into) {
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *conversion = &solver->constraints[index];

        if (!solver->constraints[index].done && conversion->kind == CONSTRAINT_CONVERT &&
            follow_bindings(solver, conversion->as.convert.have) == other &&
            follow_bindings(solver, conversion->as.convert.want) == into) {
            return true;
        }
    }

    return false;
}

static void report_unjoined_literals(
    Solver *solver,
    uint32_t into,
    const MsfSemaLiteral *chosen,
    const uint32_t *vars,
    const uint32_t *rules,
    uint32_t count
) {
    Bind *bind = solver->bind;
    uint32_t name = literal_type_name(bind, chosen);

    for (uint32_t i = 0; i < count; i++) {
        const MsfSemaLiteral *other = &bind->rules->literals[rules[i]];
        bool open = false;

        if (solver->types[vars[i]].kind != TYPE_VARIABLE || type_reaches(bind, name, other->as, &open) ||
            open) {
            continue;
        }

        for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
            const Constraint *conversion = &solver->constraints[index];

            if (conversion->kind != CONSTRAINT_CONVERT || conversion->done ||
                conversion->as.convert.rule < 0 ||
                follow_bindings(solver, conversion->as.convert.have) != vars[i] ||
                follow_bindings(solver, conversion->as.convert.want) != into) {
                continue;
            }

            uint32_t own = literal_own_type(solver, other);
            unify(solver, vars[i], own, 0);
            report(
                solver, conversion->as.convert.rule, conversion->node, own,
                literal_own_type(solver, chosen)
            );
            break;
        }
    }
}

static uint32_t literals_going_together(
    Solver *solver, uint32_t literal, uint32_t into, U32Buf *vars, U32Buf *rules
) {
    u32_buf_clear(vars);
    u32_buf_clear(rules);

    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        if (solver->constraints[index].kind != CONSTRAINT_LITERAL_DEFAULT) {
            continue;
        }

        uint32_t other = follow_bindings(solver, solver->constraints[index].as.literal_default.type);
        if (other == literal || other == into || (into != literal && goes_into(solver, other, into))) {
            if (!u32_buf_push(vars, other, &solver->out_of_memory)) {
                return vars->count;
            }
            if (!u32_buf_push(
                    rules, (uint32_t)solver->constraints[index].as.literal_default.rule,
                    &solver->out_of_memory
                )) {
                vars->count--;
                return vars->count;
            }
        }
    }

    return vars->count;
}

static const MsfSemaLiteral *
literal_all_may_be(Bind *bind, const uint32_t *rules, uint32_t count, const MsfSemaLiteral *fallback) {
    for (uint32_t i = 0; i < count; i++) {
        const MsfSemaLiteral *candidate = &bind->rules->literals[rules[i]];
        uint32_t name = literal_type_name(bind, candidate);
        bool all = true, open = false;

        for (uint32_t j = 0; j < count && all; j++) {
            all = j == i || type_reaches(bind, name, bind->rules->literals[rules[j]].as, &open);
        }

        if (all) {
            return candidate;
        }
    }

    return fallback;
}

static uint32_t literal_fallback_for_member(
    Solver *solver, const MsfSemaLiteral *rule, uint32_t literal, uint32_t primary
) {
    Bind *bind = solver->bind;
    if (!rule->fallbacks.n) {
        return primary;
    }

    const Constraint *pending_member = NULL;
    for (uint32_t solving_at = 0, index; next_solving(solver, &solving_at, &index);) {
        const Constraint *other = &solver->constraints[index];
        if (!other->done && other->kind == CONSTRAINT_MEMBER &&
            other->as.member.name != MSF_SEMA_NO_NAME &&
            follow_bindings(solver, other->as.member.base) == literal) {
            pending_member = other;
            break;
        }
    }
    if (!pending_member) {
        return primary;
    }

    U32Buf candidates = { 0 };
    bool open = false, on_type = false;
    uint32_t count = members_on(
        solver, primary, pending_member->as.member.name, pending_member->node, &candidates, &open,
        &on_type
    );
    if (count > 0 || open) {
        u32_buf_free(&candidates);
        return primary;
    }

    for (uint32_t i = 0; i < rule->fallbacks.n; i++) {
        uint32_t fallback_name = spelling_name(bind, rule->fallbacks, i);
        if (fallback_name == MSF_SEMA_NO_NAME) {
            continue;
        }

        uint32_t candidate = make_type(solver, TYPE_NOMINAL, fallback_name, NULL, 0);
        if (members_on(
                solver, candidate, pending_member->as.member.name, pending_member->node, &candidates,
                &open, &on_type
            ) > 0) {
            u32_buf_free(&candidates);
            return candidate;
        }
    }

    u32_buf_free(&candidates);
    return primary;
}

StepResult literal_default_step(Solver *solver, const Constraint *literal_default, bool force) {
    assert(literal_default->kind == CONSTRAINT_LITERAL_DEFAULT);
    Bind *bind = solver->bind;
    uint32_t literal = follow_bindings(solver, literal_default->as.literal_default.type);

    if (solver->types[literal].kind != TYPE_VARIABLE) {
        return step_done(OUTCOME_OK);
    }

    if (!force) {
        return step_wait();
    }

    uint32_t into = literal_destination(solver, literal);
    if (type_placed(solver, &solver->types[into]) && step_join_alone(solver, into)) {
        into = literal_destination(solver, literal);
    }

    U32Buf vars = { 0 }, together = { 0 };
    uint32_t count = literals_going_together(solver, literal, into, &vars, &together);
    const uint32_t *var_items = u32_buf_cdata(&vars);
    const uint32_t *rule_items = u32_buf_cdata(&together);
    const MsfSemaLiteral *chosen = literal_all_may_be(
        bind, rule_items, count, &bind->rules->literals[literal_default->as.literal_default.rule]
    );

    if (into != literal && type_joined(solver, &solver->types[into])) {
        report_unjoined_literals(solver, into, chosen, var_items, rule_items, count);
    }

    u32_buf_free(&vars);
    u32_buf_free(&together);
    uint32_t chosen_type = literal_own_type(solver, chosen);
    chosen_type = literal_fallback_for_member(solver, chosen, literal, chosen_type);
    bool unified = unify(solver, literal, chosen_type, 0);
    return step_done(unified ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}


/* ============================================================================
 * `CONSTRAINT_UNWRAP`: OPTIONAL UNWRAPPING AND OPTIONAL-CHAIN WHOLES
 * ============================================================================ */

StepResult unwrap_step(
    Solver *solver, uint32_t constraint_index, const Constraint *unwrap, bool force
) {
    assert(unwrap->kind == CONSTRAINT_UNWRAP);
    uint32_t value = follow_bindings(solver, unwrap->as.unwrap.wrapped);

    if (unwrap->as.unwrap.mode) {
        uint32_t made = follow_bindings(solver, unwrap->as.unwrap.result);

        if (solver->types[made].kind == TYPE_VARIABLE && !force) {
            return step_wait();
        }

        MatchResult unified = unify_checked(
            solver, value,
            solver->types[made].kind == TYPE_OPTIONAL ? made : make_optional(solver, made), 0
        );
        if (unified == MATCH_LIMIT) {
            note_limit_at_node(solver->bind, unwrap->node);
            return step_done(OUTCOME_LIMIT);
        }
        if (unwrap->as.unwrap.mode == WHOLE_OF_VALUE && unified == MATCH_OK) {
            step_record_conversion(
                solver, constraint_index, unwrap->node, made, value, -1,
                APPLIED_CONV_WHOLE_UNWRAP, false, false, 0
            );
        }
        return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
    }

    if (unwrap->node != NONE && optional_pattern(solver->bind, unwrap->node)) {
        MatchResult unified =
            unify_checked(solver, unwrap->as.unwrap.result, make_optional(solver, value), 0);
        if (unified == MATCH_LIMIT) {
            note_limit_at_node(solver->bind, unwrap->node);
            return step_done(OUTCOME_LIMIT);
        }
        return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
    }

    if (solver->types[value].kind == TYPE_VARIABLE) {
        return wait_unless_forced(solver, unwrap->as.unwrap.result, force);
    }

    bool optional = solver->types[value].kind == TYPE_OPTIONAL ||
                    written_optional(solver, &solver->types[value]);

    if (!optional && solver->types[value].kind != TYPE_ERROR) {
        report_forced(solver, unwrap->node, value);
    }

    MatchResult unified = unify_checked(
        solver, unwrap->as.unwrap.result, optional ? type_arg(solver, value, 0) : value, 0
    );
    if (unified == MATCH_LIMIT) {
        note_limit_at_node(solver->bind, unwrap->node);
        return step_done(OUTCOME_LIMIT);
    }
    if (!optional) {
        return step_done(
            solver->types[value].kind == TYPE_ERROR ? OUTCOME_UNKNOWN : OUTCOME_UNSATISFIED
        );
    }
    return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}
