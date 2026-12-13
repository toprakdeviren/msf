/*
 * visit_decls.c
 *
 * Declaration and pattern-binding constraint generation (`decl_type`):
 * resolving tuple destructuring patterns (`let (a, b) = t`), value-inferred
 * bindings (`let x = e`, `if let y = x`), `for x in xs` sequence elements,
 * property-wrapper twins (`$w`, `_w`), and explicitly typed or implicit
 * `self`/`Self` declarations while recording `[decl_first, decl_end)` for
 * statement component partitioning.
 */

#include "internal.h"


/* Maximum nested tuple-destructuring depth around a pattern binding. */
enum { PATTERN_PATH_LIMIT = 8 };


/* ============================================================================
 * TUPLE PATTERN DESTRUCTURING AND VALUE-INFERRED BINDINGS
 * ============================================================================ */

static uint32_t pattern_element_type(Solver *solver, const MsfDecl *decl, uint32_t type) {
    Bind *bind = solver->bind;
    uint32_t path[PATTERN_PATH_LIMIT], path_length = 0;
    for (uint32_t at = decl->node, up = bind->parent[at];
         up != UINT32_MAX && path_length < PATTERN_PATH_LIMIT; at = up, up = bind->parent[up]) {
        const MsfSemaTupleOf *rule =
            node(bind, up)->kind == MSF_PARSER_LEAF ? NULL : tuple_rule(bind, node(bind, up)->kind);
        if (!rule) {
            break;
        }
        U32Buf values = { 0 }, labels = { 0 };
        uint32_t count = tuple_elements(bind, node(bind, up), rule, &values, &labels);
        const uint32_t *val_items = u32_buf_cdata(&values);
        uint32_t index = 0;
        while (index < count && val_items[index] != at &&
               bind->parent[val_items[index]] != at && val_items[index] != bind->parent[at]) {
            index++;
        }
        u32_buf_free(&values);
        u32_buf_free(&labels);
        if (index >= count) {
            break;
        }
        path[path_length++] = index;
    }

    while (path_length) {
        uint32_t element = new_variable(solver);
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                                  .node = NONE,
                                  .as.member = { .base = type,
                                                 .result = element,
                                                 .name = MSF_SEMA_NO_NAME,
                                                 .tuple_index = path[--path_length] } }
        );
        type = element;
    }
    return type;
}

static uint32_t
value_decl_type(Solver *solver, const MsfDecl *decl, const MsfSemaTyped *rule, int depth) {
    uint32_t type = visit(solver, decl->typed_node, depth + 1);
    if (rule->optional >= 0 && msf_sema_facts_has(decl->facts, (unsigned)rule->optional)) {
        uint32_t optional = make_optional(solver, new_variable(solver));
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                  .node = decl->typed_node,
                                  .as.convert = { .have = type, .want = optional, .rule = -1 } }
        );
        return pattern_element_type(solver, decl, optional);
    }
    if (rule->unwraps) {
        uint32_t unwrapped = new_variable(solver);
        uint32_t around = decl->implicit ? UINT32_MAX : solver->bind->parent[decl->node];
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_UNWRAP,
                                  .node = around != UINT32_MAX ? around : decl->typed_node,
                                  .as.unwrap = { .wrapped = type, .result = unwrapped } }
        );
        type = unwrapped;
    }
    return pattern_element_type(solver, decl, type);
}


/* ============================================================================
 * EXPLICITLY TYPED, IMPLICIT `self`, AND WRAPPED DECLARATIONS
 * ============================================================================ */

static bool method_returns_self(Solver *solver, const MsfDecl *name_decl) {
    Bind *bind = solver->bind;
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_implicit, node(bind, name_decl->node)->kind);
         r >= 0; r = bind->rules->by_implicit.next[r]) {
        const MsfSemaImplicit *rule = &bind->rules->implicits[r];
        if (!rule->enclosing ||
            !vocab_equals_name(
                bind, bind->rules->implicit_text_vocab[rule - bind->rules->implicits],
                name_decl->name
            )) {
            continue;
        }
        if (rule->dynamic >= 0 &&
            !msf_sema_facts_has(node_facts_of(bind, name_decl->node), (unsigned)rule->dynamic)) {
            continue;
        }
        if (rule->dynamic < 0 && rule->metatype >= 0 &&
            msf_sema_facts_has(node_facts_of(bind, name_decl->node), (unsigned)rule->metatype)) {
            continue;
        }
        for (uint32_t decl_id = 0; decl_id < bind->out->ndecls; decl_id++) {
            const MsfDecl *method = &bind->out->decls[decl_id];
            if (method->implicit || method->node == UINT32_MAX) {
                continue;
            }
            bool matches = bind->parent[method->node] == name_decl->node;
            if (!matches && rule->dynamic < 0) {
                uint32_t up = bind->parent[name_decl->node];
                for (int step = 0; step < 2 && up != UINT32_MAX && !matches; step++) {
                    matches = method->node == up || bind->parent[method->node] == up;
                    up = bind->parent[up];
                }
            }
            if (!matches) {
                continue;
            }
            MsfSemaTy result = msf_sema_ty_peel_optionals(
                bind->out->tyargs, ty_of_decl(bind, solver->chains, decl_id, 1), NULL, NULL
            );
            return (result.kind == MSF_SEMA_TY_DYNAMIC_SELF ||
                    result.kind == MSF_SEMA_TY_GENERIC_PARAM ||
                    result.kind == MSF_SEMA_TY_NOMINAL) &&
                   result.name == self_name(bind) && !result.nargs;
        }
    }
    return false;
}

static bool typed_with_value(Bind *bind, const MsfDecl *decl) {
    const MsfSemaTyped *rule = typed_rule(bind, decl);
    if (!rule || rule->how != MSF_SEMA_TYPED_TYPE || decl->typed_node >= bind->tree->nnodes) {
        return false;
    }
    uint32_t declaring = bind->parent[decl->typed_node];
    if (declaring == UINT32_MAX) {
        return false;
    }
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_typed, rule->node); r >= 0;
         r = bind->rules->by_typed.next[r]) {
        const MsfSemaTyped *value = &bind->rules->typeds[r];
        if (value->how == MSF_SEMA_TYPED_EXPR &&
            kid_in(bind, node(bind, declaring), value->field) != UINT32_MAX) {
            return true;
        }
    }
    return false;
}

static TypeParamMap self_map_around(Solver *solver, const MsfDecl *decl, MsfSemaTy around) {
    Bind *bind = solver->bind;
    TypeParamMap self_map = written_at(decl->node);
    if (around.kind == MSF_SEMA_TY_NOMINAL && self_name(bind) != MSF_SEMA_NO_NAME &&
        concrete_name(bind, around.name)) {
        type_param_map_add(
            solver, &self_map, self_name(bind), around_type(solver, around.name, decl->node)
        );
    }
    return self_map;
}

static bool unsaid_implicit_self(Bind *bind, const MsfDecl *decl, MsfSemaTy said) {
    return said.kind == MSF_SEMA_TY_NONE && decl->implicit && decl->name == self_name(bind);
}

static uint32_t dynamic_self_metatype(Solver *solver, uint32_t class_name) {
    uint32_t dynamic = dynamic_self_parameter(solver, class_name);
    return make_metatype(solver, dynamic, MSF_SEMA_METATYPE_TYPE);
}

static uint32_t protocol_self_metatype(Solver *solver, const MsfDecl *decl, MsfSemaTy around) {
    uint32_t parameter =
        instantiate_written(solver, self_of_protocol(solver->bind, around), decl->node);
    return make_metatype(solver, parameter, MSF_SEMA_METATYPE_TYPE);
}

static uint32_t said_decl_type(Solver *solver, uint32_t decl_id, const MsfDecl *decl) {
    Bind *bind = solver->bind;
    MsfSemaTy said = ty_of_decl(bind, solver->chains, decl_id, 1);
    if (decl->type.kind == MSF_SEMA_TY_FUNCTION && decl->type.non_escaping &&
        said.kind == MSF_SEMA_TY_FUNCTION) {
        said.non_escaping = true;
    }
    MsfSemaTy around = enclosing_ty(bind, decl->scope);
    TypeParamMap self_map = self_map_around(solver, decl, around);

    if (decl->implicit && decl->typed == TYPED_ENCLOSING_IMPLICIT &&
        around.kind == MSF_SEMA_TY_NOMINAL && dynamic_self(bind, around.name) &&
        method_returns_self(solver, decl)) {
        type_param_map_free(&self_map);
        return dynamic_self_parameter(solver, around.name);
    }
    if (unsaid_implicit_self(bind, decl, said) && self_map.count && !dynamic_self(bind, around.name)) {
        said = ty_wrap_metatype(bind, ty_nominal(decl->name), MSF_SEMA_METATYPE_TYPE);
    }
    if (unsaid_implicit_self(bind, decl, said) && around.kind == MSF_SEMA_TY_NOMINAL &&
        dynamic_self(bind, around.name)) {
        type_param_map_free(&self_map);
        return dynamic_self_metatype(solver, around.name);
    }
    if (unsaid_implicit_self(bind, decl, said) && around.kind == MSF_SEMA_TY_NOMINAL &&
        !concrete_name(bind, around.name)) {
        type_param_map_free(&self_map);
        return protocol_self_metatype(solver, decl, around);
    }

    said = alias_named_type(bind, decl_id, said);
    const MsfSemaTyped *decl_typed_rule = typed_rule(bind, decl);
    if (said.kind == MSF_SEMA_TY_NONE &&
        (decl->typed == TYPED_DECLARED_IMPLICIT ||
         (decl_typed_rule && decl_typed_rule->how == MSF_SEMA_TYPED_DECLARED)) &&
        decl->node != UINT32_MAX) {
        const MsfSemaResult *out = bind->out;
        for (uint32_t up = bind->parent[decl->node]; up != UINT32_MAX; up = bind->parent[up]) {
            for (uint32_t d = 0; d < out->ndecls; d++) {
                const MsfDecl *enclosing = &out->decls[d];
                if (enclosing->implicit || enclosing->node == UINT32_MAX || d == decl_id ||
                    bind->parent[enclosing->node] != up) {
                    continue;
                }
                if (!enclosing->type.calls) {
                    type_param_map_free(&self_map);
                    return decl_type(solver, d, 1);
                }
                break;
            }
        }
    }
    if (said.kind == MSF_SEMA_TY_NONE && !decl->implicit &&
        names_composition(bind, decl->typed_node, 0)) {
        type_param_map_free(&self_map);
        return solver->error_type;
    }
    uint32_t type = said.kind == MSF_SEMA_TY_NONE ? new_variable(solver)
                                                  : instantiate_type(solver, said, &self_map, 0);
    type_param_map_free(&self_map);
    note_hidden_by(solver, type, decl_id);
    if (said.calls) {
        return solver->error_type;
    }
    if (said.kind == MSF_SEMA_TY_NOMINAL && !said.nargs && typed_with_value(bind, decl)) {
        type = open_bare_generic(solver, type);
    }
    return type;
}

static uint32_t wrapped_decl_type(
    Solver *solver, uint32_t decl_id, const MsfDecl *decl, const MsfSemaTyped *rule, int depth
) {
    Bind *bind = solver->bind;
    TypeParamMap plain = written_at(decl->node);
    uint32_t type = decl->twin ? twin_type(solver, decl_id, &plain) : NONE;
    if (type == NONE && !(rule && rule->how == MSF_SEMA_TYPED_TYPE)) {
        type = held_type(solver, decl_id, &plain);
        type_param_map_free(&plain);
        if (type != NONE && decl->node != UINT32_MAX && bind->parent[decl->node] != UINT32_MAX) {
            uint32_t declaring = bind->parent[decl->node];
            const MsfParserNode *declaring_node = node(bind, declaring);
            for (int32_t r = msf_sema_chain_first(&bind->rules->by_typed, declaring_node->kind);
                 r >= 0; r = bind->rules->by_typed.next[r]) {
                const MsfSemaTyped *value_rule = &bind->rules->typeds[r];
                if (value_rule->how != MSF_SEMA_TYPED_EXPR) {
                    continue;
                }
                uint32_t value = kid_in(bind, declaring_node, value_rule->field);
                if (value == UINT32_MAX) {
                    continue;
                }
                for (uint32_t inner = through_kid(bind, value);
                     inner != UINT32_MAX && !through_optional(bind, value);
                     inner = through_kid(bind, value)) {
                    value = inner;
                }
                uint32_t have = visit(solver, value, depth + 1);
                add_constraint(
                    solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                          .node = value,
                                          .as.convert = { .have = have, .want = type, .rule = -1 } }
                );
                break;
            }
        }
    } else {
        type_param_map_free(&plain);
    }
    return type;
}

static uint32_t element_decl_type(
    Solver *solver, const MsfDecl *decl, const MsfSemaTyped *rule, int depth
) {
    Bind *bind = solver->bind;
    uint32_t sequence = visit(solver, decl->typed_node, depth + 1);
    uint32_t type = new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_ELEMENT,
                              .node = decl->typed_node,
                              .as.element = { .sequence = sequence,
                                              .result = type,
                                              .scope = decl->scope,
                                              .typed_rule = (int32_t)(rule - bind->rules->typeds) } }
    );
    return pattern_element_type(solver, decl, type);
}

static uint32_t typed_decl_type(
    Solver *solver, uint32_t decl_id, const MsfDecl *decl, const MsfSemaTyped *rule, int depth
) {
    bool from_value = rule && rule->how == MSF_SEMA_TYPED_EXPR && decl->typed_node != UINT32_MAX;
    if (from_value && !rule->nelement) {
        return value_decl_type(solver, decl, rule, depth);
    }
    if (rule && rule->how == MSF_SEMA_TYPED_MATCHED) {
        uint32_t type = new_variable(solver);
        solver_set_of_node(solver, decl->node, opt_some(type));
        return type;
    }
    if (from_value) {
        return element_decl_type(solver, decl, rule, depth);
    }
    return said_decl_type(solver, decl_id, decl);
}


/* ============================================================================
 * PUBLIC ENTRY: `decl_type`
 * ============================================================================ */

uint32_t decl_type(Solver *solver, uint32_t decl_id, int depth) {
    Bind *bind = solver->bind;
    if (opt_has(solver->of_decl[decl_id])) {
        return opt_get(solver->of_decl[decl_id]);
    }
    if (solver->out_of_memory) {
        return solver->error_type;
    }

    solver_set_of_decl(solver, decl_id, opt_some(solver->error_type));
    solver_set_decl_first(solver, decl_id, solver->nconstraints);
    if (solver->out_of_memory) {
        return solver->error_type;
    }
    const MsfDecl *decl = &bind->out->decls[decl_id];
    const MsfSemaTyped *rule = typed_rule(bind, decl);
    uint32_t type = wrapped_decl_type(solver, decl_id, decl, rule, depth);
    if (type == NONE) {
        type = typed_decl_type(solver, decl_id, decl, rule, depth);
    }
    solver_set_of_decl(solver, decl_id, opt_some(type));
    solver_set_decl_end(solver, decl_id, solver->nconstraints);
    return type;
}
