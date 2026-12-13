/*
 * applies.c
 *
 * Constraint generation for prefix/infix/cast/assignment apply expressions
 * (`a + b`, `-x`, `a = b`, `c ? a : b`, `x as T`, `x as? T`, `x is T`).
 */

#include "internal.h"


/* An apply has at most two operands (`a + b`; prefix/postfix/cast has one). */
enum { MAX_APPLY_OPERANDS = 2 };


/* ============================================================================
 * OUTER (JOINED), CAST, AND ASSIGNMENT APPLIES
 * ============================================================================ */

static uint32_t outer_apply_type(
    Solver *solver, uint32_t apply_id, uint32_t op, const uint32_t *operands, uint32_t count, int depth
) {
    uint32_t type = new_variable(solver);
    int32_t rule = joined_rule(solver->bind, node(solver->bind, apply_id));

    if (solver->types[type].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[type].as.var.info].joined = JOINED_PENDING;
    }
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                              .node = rule < 0 ? NONE : op,
                              .as.convert = { .have = visit(solver, op, depth + 1),
                                              .want = type,
                                              .rule = rule } }
    );

    for (uint32_t i = 0; i < count; i++) {
        if (!expected_by_rule(solver, apply_id, operands[i])) {
            add_constraint(
                solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                      .node = rule < 0 ? NONE : operands[i],
                                      .as.convert = { .have = visit(solver, operands[i], depth + 1),
                                                      .want = type,
                                                      .rule = rule } }
            );
        }
    }

    return type;
}

bool words_only(Bind *bind, const MsfParserNode *cast, MsfSemaList list) {
    uint32_t words = 0;

    for (uint32_t i = 0; i < cast->nkids; i++) {
        uint32_t kid_id = kid(bind, cast, i);
        if (!word_leaf(bind, kid_id)) {
            continue;
        }
        if (!spelled_as(bind, &bind->tokens[node(bind, kid_id)->first], list)) {
            return false;
        }
        words++;
    }

    return words > 0;
}

static bool optional_word(Bind *bind, const MsfParserNode *cast, MsfSemaList list) {
    for (uint32_t i = 0; i < cast->nkids; i++) {
        uint32_t kid_id = kid(bind, cast, i);
        if (word_leaf(bind, kid_id) &&
            spelled_as(bind, &bind->tokens[node(bind, kid_id)->first], list)) {
            return true;
        }
    }

    return false;
}

static int32_t operand_rule(Bind *bind, const MsfParserNode *apply, bool last) {
    for (int32_t k = msf_sema_chain_first(&bind->rules->by_converts, apply->kind); k >= 0;
         k = bind->rules->by_converts.next[k]) {
        const MsfSemaConverts *rule = &bind->rules->converts[k];
        if ((last ? rule->last : rule->first) &&
            (rule->with < 0 || has_kid_of_kind(bind, apply, rule->with))) {
            return k;
        }
    }

    return -1;
}

static uint32_t
cast_type(Solver *solver, uint32_t cast_id, const uint32_t *operands, uint32_t count, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *cast = node(bind, cast_id);

    for (uint32_t i = 0; i < count; i++) {
        visit(solver, operands[i], depth + 1);
    }

    MsfSemaTy written = type_node_ty(bind, solver->chains, cast_id, 0);
    uint32_t type = written.kind == MSF_SEMA_TY_NONE ? solver->error_type
                                                     : instantiate_written(solver, written, cast_id);
    const MsfSemaTypeOf *rule = type_rule(bind, cast_id);

    if (rule && count == 1 && type != solver->error_type && words_only(bind, cast, rule->coerces)) {
        add_constraint(
            solver,
            (Constraint){ .kind = CONSTRAINT_CONVERT,
                          .node = operands[0],
                          .as.convert = { .have = visit(solver, operands[0], depth + 1),
                                          .want = type,
                                          .rule = operand_rule(
                                              bind, node(bind, bind->parent[cast_id]), false
                                          ) } }
        );
    } else if (count == 1 && type != solver->error_type) {
        bool tested_unwrapped = rule && optional_word(bind, cast, rule->optional) &&
                                solver->types[type].kind == TYPE_OPTIONAL;

        note_cast(
            solver, cast_id, visit(solver, operands[0], depth + 1),
            tested_unwrapped ? type_arg(solver, type, 0) : type
        );
    }

    return type;
}

static uint32_t chain_whole(Solver *solver, uint32_t chain_id, uint32_t since) {
    for (uint32_t i = solver->nconstraints; i-- > since;) {
        if (solver->constraints[i].kind == CONSTRAINT_UNWRAP &&
            solver->constraints[i].as.unwrap.mode == WHOLE_OF_VALUE &&
            solver->constraints[i].node == chain_id) {
            return i;
        }
    }

    return NONE;
}

static uint32_t literal_apply_type(
    Solver *solver, uint32_t apply_id, int32_t literal, const uint32_t *operands, int depth
) {
    Bind *bind = solver->bind;
    const MsfParserNode *apply = node(bind, apply_id);
    const MsfSemaLiteral *rule = &bind->rules->literals[literal];
    uint32_t since = solver->nconstraints;
    uint32_t first = visit(solver, operands[0], depth + 1);
    uint32_t whole = chain_whole(solver, operands[0], since);

    if (whole != NONE) {
        Constraint updated = solver->constraints[whole];
        updated.as.unwrap.mode = WHOLE_NOT_VALUE;
        solver_replace_constraint(solver, whole, updated);
        first = solver->constraints[whole].as.unwrap.result;
    }

    uint32_t last = visit(solver, operands[1], depth + 1);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                              .node = operands[1],
                              .as.convert = { .have = last,
                                              .want = first,
                                              .rule = operand_rule(bind, apply, true) } }
    );

    uint32_t type = instantiate_written(
        solver, named_ty(bind, MSF_SEMA_TY_NOMINAL, literal_type_name(bind, rule)), NONE
    );

    if (whole == NONE) {
        return type;
    }

    return chain_optional_whole(solver, type, apply_id);
}


/* ============================================================================
 * OPERATOR APPLIES AND `apply_type` DISPATCH
 * ============================================================================ */

static uint32_t apply_operator(Solver *solver, const MsfParserNode *apply) {
    Bind *bind = solver->bind;
    uint32_t op = operator_kid(bind, apply);

    for (uint32_t i = 0; op == UINT32_MAX && i < apply->nkids; i++) {
        const MsfParserNode *candidate = node(bind, kid(bind, apply, i));

        if (candidate->kind != MSF_PARSER_LEAF &&
            (outer_kind(solver, candidate->kind) ||
             msf_sema_chain_first(&bind->rules->by_type_of, candidate->kind) >= 0)) {
            op = kid(bind, apply, i);
        }
    }

    return op;
}

static uint32_t apply_operands(
    Bind *bind, const MsfParserNode *apply, uint32_t op, int32_t literal, uint32_t *operands
) {
    int16_t with = literal >= 0 ? bind->rules->literals[literal].with : -1;
    uint32_t count = 0;

    for (uint32_t i = 0; i < apply->nkids; i++) {
        uint32_t kid_id = kid(bind, apply, i);
        bool assign_word = with >= 0 && node(bind, kid_id)->kind == with;

        if (kid_id != op && !word_leaf(bind, kid_id) && count < MAX_APPLY_OPERANDS && !assign_word) {
            operands[count++] = kid_id;
        }
    }

    return count;
}

static uint32_t
operator_apply_type(Solver *solver, uint32_t op, const uint32_t *operands, uint32_t count, int depth) {
    Bind *bind = solver->bind;
    ConstraintArg args[MAX_APPLY_OPERANDS];

    for (uint32_t i = 0; i < count; i++) {
        args[i] = (ConstraintArg){
            .t = visit(solver, operands[i], depth + 1),
            .label = MSF_SEMA_NO_NAME,
            .node = operands[i],
        };
    }

    uint32_t name;
    if (!name_of(bind, op, &name)) {
        return solver->error_type;
    }

    uint32_t result = new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_OPERATOR,
                              .node = op,
                              .as.op = { .result = result,
                                         .name = name,
                                         .args = store_arguments(solver, args, count),
                                         .nargs = count } }
    );
    return result;
}

uint32_t apply_type(Solver *solver, uint32_t apply_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *apply = node(bind, apply_id);
    uint32_t op = apply_operator(solver, apply);
    int32_t literal = literal_of(bind, apply_id);
    uint32_t operands[MAX_APPLY_OPERANDS];
    uint32_t count = apply_operands(bind, apply, op, literal, operands);

    if (literal >= 0 && count == 2) {
        return literal_apply_type(solver, apply_id, literal, operands, depth);
    }

    if (op == UINT32_MAX) {
        return solver->error_type;
    }

    const MsfParserNode *op_node = node(bind, op);
    if (op_node->kind != MSF_PARSER_LEAF && outer_kind(solver, op_node->kind)) {
        return outer_apply_type(solver, apply_id, op, operands, count, depth);
    }
    if (op_node->kind != MSF_PARSER_LEAF) {
        return cast_type(solver, op, operands, count, depth);
    }

    return operator_apply_type(solver, op, operands, count, depth);
}
