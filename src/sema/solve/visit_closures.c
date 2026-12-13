/*
 * visit_closures.c
 *
 * Closure literal constraint generation (`closure_type`): reading explicit
 * closure head parameters, numbered `$0`..`$15` parameters, written parameter
 * marks, inferred/explicit effects and thrown error types, and single-expression
 * vs. multi-statement closure body results.
 */

#include "internal.h"


/* Numbered closure parameters counted from token uses (`$0` up to `$15`). */
enum { NUMBERED_PARAMS_LIMIT = 16 };


/* ============================================================================
 * CLOSURE HEAD PARAMETERS, EFFECTS, AND THROWN ERRORS
 * ============================================================================ */

static uint32_t numbered_uses(Solver *solver, uint32_t closure) {
    Bind *bind = solver->bind;
    const MsfParserNode *closure_node = node(bind, closure);
    uint32_t uses = 0, index;
    MsfSemaRef ref;
    for (uint32_t token = closure_node->first; token < closure_node->end; token++) {
        if (numbered_token(solver, &bind->tokens[token], &index) && index + 1 > uses &&
            index < NUMBERED_PARAMS_LIMIT && ref_at(bind, token, &ref) && ref.count == 1 &&
            !msf_sema_is_place(bind->out->targets[ref.first]) &&
            bind->out->targets[ref.first] != MSF_SEMA_OUTSIDE &&
            bind->out->decls[bind->out->targets[ref.first]].node == closure) {
            uses = index + 1;
        }
    }
    return uses;
}

static uint32_t written_result(Bind *bind, uint32_t head, const MsfSemaTypeOf *rule) {
    uint32_t thrown = head == UINT32_MAX ? UINT32_MAX : thrown_kid(bind, node(bind, head));
    for (uint32_t i = 0; rule && head != UINT32_MAX && i < node(bind, head)->nkids; i++) {
        uint32_t part = kid(bind, node(bind, head), i);
        if (part != thrown && node(bind, part)->kind != MSF_PARSER_LEAF &&
            node(bind, part)->kind != rule->params && type_rule(bind, part)) {
            return part;
        }
    }
    return UINT32_MAX;
}

static void closure_thrown(Solver *solver, uint32_t fn, uint32_t closure, uint32_t head) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;
    if (solver->types[fn].kind != TYPE_FUNCTION) {
        return;
    }

    uint8_t effects = 0;
    for (uint32_t e = 0; e < rules->neffects; e++) {
        if (node_does_effect(bind, (uint8_t)e, closure, head)) {
            effects |= (uint8_t)(1u << e);
        }
    }

    uint32_t written = head == UINT32_MAX ? UINT32_MAX : thrown_kid(bind, node(bind, head));
    if (written != UINT32_MAX) {
        MsfSemaTy type = type_node_ty(bind, solver->chains, written, 0);
        if (ty_is_resolved(type)) {
            uint32_t made = instantiate_written(solver, type, written);
            solver->types[fn].as.fn.thrown = opt_some(made);
            effects |= rules->throwing_effects_mask;
        }
    } else if (rules->typedthrow.diag >= 0 && (effects & rules->throwing_effects_mask) != 0) {
        uint32_t err_name = vocab_name(bind, rules->vocab_typedthrow_any);
        if (err_name != MSF_SEMA_NO_NAME) {
            uint32_t any = instantiate_written(
                solver, upgrade_protocol_value(bind, ty_nominal(err_name)), closure
            );
            solver->types[fn].as.fn.thrown = opt_some(any);
            solver->types[fn].as.fn.thrown_inferred = true;
        }
        effects |= rules->throwing_effects_mask;
    }

    solver->types[fn].as.fn.effects = effects;
    solver->types[fn].as.fn.effects_known = true;
    solver->types[fn].as.fn.is_closure = true;
}

static int32_t alone_rule(Bind *bind, uint16_t kind) {
    return kind < bind->rules->nalone_converts_by_kind ? bind->rules->alone_converts_by_kind[kind]
                                                       : -1;
}

static uint32_t closure_head(Solver *solver, const MsfParserNode *closure_node) {
    Bind *bind = solver->bind;
    for (uint32_t i = 0; i < closure_node->nkids; i++) {
        if ((int32_t)node(bind, kid(bind, closure_node, i))->kind == solver->head_kind) {
            return kid(bind, closure_node, i);
        }
    }
    return UINT32_MAX;
}

static uint32_t head_parameter_types(
    Solver *solver, uint32_t head, const MsfSemaTypeOf *rule, U32Buf *parts, int depth
) {
    Bind *bind = solver->bind;
    U32Buf slots = { 0 };
    u32_buf_clear(parts);
    uint32_t thrown = head == UINT32_MAX ? UINT32_MAX : thrown_kid(bind, node(bind, head));
    for (uint32_t i = 0; rule && i < node(bind, head)->nkids; i++) {
        uint32_t part = kid(bind, node(bind, head), i);
        const MsfParserNode *part_node = node(bind, part);
        bool param = rule->params >= 0 && part_node->kind == rule->params;
        if (part != thrown &&
            (param || (part_node->kind == MSF_PARSER_LEAF && !word_leaf(bind, part)))) {
            if (!u32_buf_push(&slots, part, &solver->out_of_memory) ||
                !u32_buf_push(parts, NONE, &solver->out_of_memory)) {
                u32_buf_free(&slots);
                return parts->count;
            }
        }
    }

    const uint32_t *slot_items = u32_buf_cdata(&slots);
    uint32_t *part_items = u32_buf_data(parts);
    uint32_t nparams = parts->count;
    for (size_t decl_id = 0; nparams && decl_id < bind->out->ndecls; decl_id++) {
        const MsfDecl *decl = &bind->out->decls[decl_id];
        for (uint32_t p = 0; !decl->implicit && p < nparams; p++) {
            if (part_items[p] == NONE &&
                node(bind, decl->node)->first >= node(bind, slot_items[p])->first &&
                node(bind, decl->node)->first < node(bind, slot_items[p])->end) {
                part_items[p] = decl_type(solver, (uint32_t)decl_id, depth + 1);
            }
        }
    }

    for (uint32_t p = 0; p < nparams; p++) {
        if (part_items[p] == NONE) {
            part_items[p] = new_variable(solver);
        }
    }
    u32_buf_free(&slots);
    return nparams;
}

static void mark_written_parameters(Solver *solver, uint32_t fn, uint32_t head, uint32_t nparams) {
    Bind *bind = solver->bind;
    MsfSemaTy written = head == UINT32_MAX ? ty_none() : type_node_ty(bind, solver->chains, head, 0);
    if (solver->types[fn].kind == TYPE_FUNCTION && msf_sema_ty_is_function(written) &&
        written.nargs - written.thrown == nparams + 1) {
        set_fn_param_flags_from_ty(solver, fn, written);
    }
}

static void unify_written_result(Solver *solver, uint32_t fn, uint32_t result, uint32_t says) {
    Bind *bind = solver->bind;
    if (solver->types[fn].kind == TYPE_FUNCTION) {
        solver->types[fn].as.fn.result_written = true;
    }
    MsfSemaTy type = type_node_ty(bind, solver->chains, says, 0);
    if (ty_is_resolved(type)) {
        unify(solver, result, instantiate_written(solver, type, says), 0);
    }
}


/* ============================================================================
 * CLOSURE BODY RESULT AND `closure_type`
 * ============================================================================ */

static uint32_t lone_body_kid(Solver *solver, const MsfParserNode *closure_node) {
    Bind *bind = solver->bind;
    uint32_t lone = UINT32_MAX, count = 0;
    for (uint32_t i = 0; i < closure_node->nkids; i++) {
        uint32_t part = kid(bind, closure_node, i);
        if (word_leaf(bind, part) || (int32_t)node(bind, part)->kind == solver->head_kind) {
            continue;
        }
        lone = part;
        count++;
    }
    return count == 1 ? lone : UINT32_MAX;
}

static void closure_body_result(
    Solver *solver, uint32_t closure, uint32_t result, bool result_written, int depth
) {
    Bind *bind = solver->bind;
    const MsfParserNode *closure_node = node(bind, closure);
    uint32_t body = lone_body_kid(solver, closure_node);
    bool branch_stmt =
        body != UINT32_MAX && outer_branch_node(solver, body, 0) && result_written &&
        is_void_type(solver, result);
    if (body != UINT32_MAX && !branch_stmt && expression_node(solver, body) &&
        !built_closure(solver, closure)) {
        if (!result_written && solver->types[result].kind == TYPE_VARIABLE) {
            solver->vars[solver->types[result].as.var.info].placed = PLACED_CLOSURE;
        }
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                  .node = body,
                                  .as.convert = { .have = visit(solver, body, depth + 1),
                                                  .want = result,
                                                  .rule = alone_rule(bind, closure_node->kind) } }
        );
    } else if (!result_written) {
        if (solver->types[result].kind == TYPE_VARIABLE) {
            solver->vars[solver->types[result].as.var.info].placed = PLACED_CLOSURE;
            solver->vars[solver->types[result].as.var.info].of_statements = true;
        }
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_CLOSURE_RESULT,
                                  .node = closure,
                                  .as.closure_result = { .result = result } }
        );
    }
}

uint32_t closure_type(Solver *solver, uint32_t closure, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *closure_node = node(bind, closure);
    uint32_t head = closure_head(solver, closure_node);
    const MsfSemaTypeOf *rule = head == UINT32_MAX ? NULL : type_rule(bind, head);

    U32Buf parts = { 0 };
    uint32_t nparams = head_parameter_types(solver, head, rule, &parts, depth);
    for (uint32_t uses = numbered_uses(solver, closure); nparams < uses; nparams++) {
        if (!u32_buf_push(&parts, new_variable(solver), &solver->out_of_memory)) {
            u32_buf_free(&parts);
            return solver->error_type;
        }
    }
    uint32_t result = new_variable(solver);
    if (!u32_buf_push(&parts, result, &solver->out_of_memory)) {
        u32_buf_free(&parts);
        return solver->error_type;
    }
    uint32_t fn = make_type(solver, TYPE_FUNCTION, 0, u32_buf_cdata(&parts), parts.count);
    u32_buf_free(&parts);
    solver_set_closure_t(solver, closure, opt_some(fn));

    mark_written_parameters(solver, fn, head, nparams);
    closure_thrown(solver, fn, closure, head);
    uint32_t says = written_result(bind, head, rule);
    if (says != UINT32_MAX) {
        unify_written_result(solver, fn, result, says);
    }
    closure_body_result(solver, closure, result, says != UINT32_MAX, depth);
    return fn;
}
