/*
 * visit_types.c
 *
 * Type syntax written in expression value position (`[Int]`, `[K: V]`,
 * `(Int, x: Int)`, `String.Index`, `Swift.Range<Int>`, `Int?`, `Int.Type`,
 * `T.Element`): resolving AST expression subtrees that unambiguously name
 * types into solver types or metatypes (`visit_type_expression`,
 * `type_value_type`).
 */

#include "internal.h"


enum {
    TYPE_EXPRESSION_DEPTH_LIMIT = 8,
    COLLECTION_TYPE_ARGS = 2
};


/* ============================================================================
 * AST SHAPE AND METATYPE TARGET HELPERS
 * ============================================================================ */

static bool skipped_whole_node(Bind *bind, int32_t kind) {
    return node_has_kind_flag(bind, kind, MSF_SEMA_NK_SKIP_WHOLE);
}

static bool has_skipped_or_arguments_kid(
    Bind *bind, const MsfParserNode *parent, bool *has_arguments
) {
    bool args = false;
    for (uint32_t i = 0; i < parent->nkids; i++) {
        const MsfParserNode *child = node(bind, kid(bind, parent, i));
        if (node_has_kind_flag(bind, child->kind, MSF_SEMA_NK_ARGUMENTS)) {
            args = true;
        } else if (child->kind != MSF_PARSER_LEAF && skipped_whole_node(bind, child->kind)) {
            if (has_arguments) {
                *has_arguments = args;
            }
            return true;
        }
    }
    if (has_arguments) {
        *has_arguments = args;
    }
    return false;
}

static bool all_member_targets_are_types(
    Solver *solver, uint32_t owner_type, uint32_t member_name, uint32_t leaf, uint32_t *out_count
) {
    Bind *bind = solver->bind;
    U32Buf targets = { 0 };
    bool open = false, meta = false;
    uint32_t meta_base = make_metatype(solver, owner_type, MSF_SEMA_METATYPE_TYPE);
    uint32_t count = members_on(solver, meta_base, member_name, leaf, &targets, &open, &meta);
    bool all_types = true;

    for (uint32_t i = 0; all_types && i < count; i++) {
        uint32_t target = u32_buf_cdata(&targets)[i];
        if (target == MSF_SEMA_OUTSIDE) {
            all_types = false;
            break;
        }
        MsfSemaTy tt = ty_of_target(bind, solver->chains, target, 1);
        if (!msf_sema_ty_is_metatype(tt) || tt.calls) {
            all_types = false;
        }
    }
    u32_buf_free(&targets);
    if (out_count) {
        *out_count = count;
    }
    return all_types;
}

static bool resolve_metatype_targets(
    Solver *solver, const MsfSemaRef *ref, uint32_t *out_target, MsfSemaTy *out_inner
) {
    MsfSemaTy type = ty_none();
    if (!targets_name_one_metatype(solver, ref, out_target, &type)) {
        return false;
    }
    type = alias_named_type(solver->bind, *out_target, type);
    if (!msf_sema_ty_is_metatype(type)) {
        return false;
    }
    *out_inner = msf_sema_ty_inner(solver->bind->out->tyargs, type);
    return true;
}


/* ============================================================================
 * TUPLE, CHAIN, NAMED LEAF, AND COLLECTION TYPE EXPRESSIONS
 * ============================================================================ */

static uint32_t
tuple_type_expression(Solver *solver, uint32_t node_id, const MsfSemaTupleOf *rule, int depth) {
    Bind *bind = solver->bind;
    U32Buf values = { 0 }, labels = { 0 }, elements = { 0 };
    uint32_t made = NONE;
    uint32_t count = tuple_elements(bind, node(bind, node_id), rule, &values, &labels);
    if (count == 0 || (count == 1 && u32_buf_cdata(&labels)[0] == UINT32_MAX) ||
        !u32_buf_reserve(&elements, count, &solver->out_of_memory)) {
        goto done;
    }
    const uint32_t *val_items = u32_buf_cdata(&values);
    uint32_t *elem_items = u32_buf_data(&elements);
    for (uint32_t i = 0; i < count; i++) {
        elem_items[i] = visit_type_expression(solver, val_items[i], depth + 1);
        if (elem_items[i] == NONE) {
            goto done;
        }
    }
    made = make_type(
        solver, TYPE_TUPLE, tuple_labels_name(bind, u32_buf_cdata(&labels), count), elem_items, count
    );
done:
    u32_buf_free(&values);
    u32_buf_free(&labels);
    u32_buf_free(&elements);
    return made;
}

static uint32_t chain_type_expression(Solver *solver, uint32_t node_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *chain = node(bind, node_id);
    if (!node_has_kind_flag(bind, chain->kind, MSF_SEMA_NK_CHAIN) || chain->nkids < 2) {
        return NONE;
    }

    uint32_t cur = NONE;
    uint32_t at = 1;
    uint32_t module = module_named(bind, kid(bind, chain, 0));

    if (module != NONE) {
        uint32_t step1_id = kid(bind, chain, 1);
        const MsfParserNode *step1 = node(bind, step1_id);
        uint32_t leaf = UINT32_MAX;
        size_t mark = 0;
        MsfSemaRef found = { 0 };
        if (has_skipped_or_arguments_kid(bind, step1, NULL) ||
            !lookup_module_top_member(bind, module, step1_id, true, &leaf, &found, &mark)) {
            return NONE;
        }
        uint32_t single = 0;
        MsfSemaTy inner = ty_none();
        bool ok = resolve_metatype_targets(solver, &found, &single, &inner);
        bind->out->ntargets = mark;
        if (!ok) {
            return NONE;
        }
        if (inner.kind == MSF_SEMA_TY_NOMINAL) {
            inner = upgrade_protocol_value(bind, inner);
        }
        cur = instantiate_written(solver, inner, step1_id);
        bool has_args = false;
        uint32_t applied = apply_written_type_args(solver, cur, step1, &has_args);
        if (has_args && applied == NONE) {
            return NONE;
        }
        if (has_args) {
            cur = applied;
        }
        at = 2;
    } else {
        cur = visit_type_expression(solver, kid(bind, chain, 0), depth + 1);
        if (cur == NONE) {
            return NONE;
        }
    }

    for (; at < chain->nkids; at++) {
        uint32_t step_id = kid(bind, chain, at);
        const MsfParserNode *step_node = node(bind, step_id);
        const MsfSemaStep *step = step_rule(bind, step_node->kind);
        if (!step) {
            return NONE;
        }
        if (step->how == MSF_SEMA_STEP_CHAIN) {
            cur = make_optional(solver, cur);
            continue;
        }
        if (step->how != MSF_SEMA_STEP_MEMBER) {
            return NONE;
        }

        bool has_args = false;
        if (has_skipped_or_arguments_kid(bind, step_node, &has_args)) {
            return NONE;
        }
        uint32_t leaf = kid_in(bind, step_node, step->field);
        if (leaf == UINT32_MAX ||
            (step->itself.n && spelled_as(bind, &bind->tokens[node(bind, leaf)->first], step->itself))) {
            return NONE;
        }

        if (bind->rules->metatype_words.n &&
            spelled_as(bind, &bind->tokens[node(bind, leaf)->first], bind->rules->metatype_words)) {
            if (has_args) {
                return NONE;
            }
            uint8_t mk = token_is_protocol_metatype(bind, &bind->tokens[node(bind, leaf)->first])
                             ? MSF_SEMA_METATYPE_PROTOCOL
                             : MSF_SEMA_METATYPE_TYPE;
            cur = wrap_metatype_target(solver, cur, mk);
            continue;
        }

        uint32_t member_name;
        if (!name_leaf(bind, leaf, &member_name)) {
            return NONE;
        }
        if (has_args) {
            cur = member_type_written(solver, step_node, cur, member_name);
            if (cur == NONE) {
                return NONE;
            }
            continue;
        }

        cur = follow_bindings(solver, cur);
        if (type_is_param_like(&solver->types[cur])) {
            uint32_t mcount = 0;
            if (!all_member_targets_are_types(solver, cur, member_name, leaf, &mcount) ||
                mcount == 0) {
                return NONE;
            }
            cur = parameter_member(solver, cur, member_name, leaf, 0);
            if (cur == NONE || cur == solver->error_type) {
                return NONE;
            }
            continue;
        }

        if ((solver->types[cur].kind != TYPE_NOMINAL && solver->types[cur].kind != TYPE_OPTIONAL) ||
            !all_member_targets_are_types(solver, cur, member_name, leaf, NULL)) {
            return NONE;
        }

        uint32_t nested = nested_member_nominal(solver, cur, member_name, NULL, 0);
        if (nested != NONE || solver->out_of_memory) {
            if (nested == NONE) {
                return NONE;
            }
            cur = nested;
            continue;
        }

        MsfSemaTy owner_sc, member_sc;
        if (export_type(solver, cur, &owner_sc, 0) &&
            ty_is_resolved(member_sc = member_type_named(bind, owner_sc, member_name))) {
            cur = instantiate_written(solver, member_sc, step_id);
            continue;
        }
        return NONE;
    }
    return cur;
}

static void set_protocol_self(Solver *solver, uint32_t leaf, uint32_t target, TypeParamMap *map) {
    Bind *bind = solver->bind;
    uint32_t owner = target == MSF_SEMA_OUTSIDE || !msf_sema_is_place(target)
                         ? MSF_SEMA_NO_NAME
                         : target_owner_name(bind, target);
    uint32_t implicit = owner == MSF_SEMA_NO_NAME || !type_is_protocol(bind, owner)
                            ? UINT32_MAX
                            : enclosing_implicit(bind, solver->chains, leaf);
    if (implicit == UINT32_MAX) {
        return;
    }
    map->owner = owner;
    map->self = opt_some(decl_type(solver, implicit, 1));
}

static uint32_t named_type_expression(Solver *solver, uint32_t leaf) {
    Bind *bind = solver->bind;
    MsfSemaRef ref;
    uint32_t name;
    if (!ref_at(bind, node(bind, leaf)->first, &ref) || ref.count < 1 ||
        bind->out->targets[ref.first] == MSF_SEMA_OUTSIDE) {
        if (!name_leaf(bind, leaf, &name) || !top_name(solver, name)) {
            return NONE;
        }
        return builtin_existential_name(bind, name)
                   ? make_existential(solver, NULL, 0, name)
                   : make_type(solver, TYPE_NOMINAL, name, NULL, 0);
    }

    uint32_t target = 0;
    MsfSemaTy inner = ty_none();
    if (!resolve_metatype_targets(solver, &ref, &target, &inner)) {
        return NONE;
    }
    bool parameter = false;
    if (msf_sema_is_place(target)) {
        const PlaceFrom *pf = &bind->place_from.v[msf_sema_place_index(target)];
        parameter = pf->from != FROM_MODULE &&
                    module_decl_at(bind->universe[pf->module], pf->from, pf->index)->parameter;
    } else {
        parameter = bind->out->decls[target].parameter;
    }
    if (parameter && inner.kind == MSF_SEMA_TY_NOMINAL) {
        inner = ty_generic_param(inner.name, inner.bound);
        if (!msf_sema_is_place(target)) {
            populate_param_identity(bind, target, &inner);
        }
    } else if (!parameter && inner.kind == MSF_SEMA_TY_NOMINAL) {
        inner = upgrade_protocol_value(bind, inner);
    }
    TypeParamMap rigid = parameter ? written_at(leaf) : (TypeParamMap){ .count = 0, .fresh = false };
    set_protocol_self(solver, leaf, target, &rigid);
    uint32_t result = instantiate_type(solver, inner, &rigid, 0);
    type_param_map_free(&rigid);
    return result;
}

static uint32_t collection_type_expression(
    Solver *solver, uint32_t node_id, const MsfSemaLiteral *rule, int depth
) {
    Bind *bind = solver->bind;
    const MsfParserNode *collection = node(bind, node_id);
    uint32_t args[COLLECTION_TYPE_ARGS], nargs = 0, elements = 0;
    for (uint32_t i = 0; i < collection->nkids; i++) {
        uint32_t element_id = kid(bind, collection, i);
        if (word_leaf(bind, element_id)) {
            continue;
        }

        const MsfParserNode *element = node(bind, element_id);
        if (rule->with >= 0 && element->kind == rule->with) {
            for (uint32_t j = 0; j < element->nkids; j++) {
                uint32_t part = kid(bind, element, j);
                if (word_leaf(bind, part)) {
                    continue;
                }
                uint32_t type = visit_type_expression(solver, part, depth + 1);
                if (type == NONE) {
                    return NONE;
                }
                if (nargs < COLLECTION_TYPE_ARGS) {
                    args[nargs++] = type;
                }
            }
        } else {
            uint32_t type = visit_type_expression(solver, element_id, depth + 1);
            if (type == NONE) {
                return NONE;
            }
            if (nargs < COLLECTION_TYPE_ARGS) {
                args[nargs++] = type;
            }
        }
        elements++;
    }

    if (elements != 1) {
        return NONE;
    }
    return make_type(solver, TYPE_NOMINAL, literal_type_name(bind, rule), args, nargs);
}


/* ============================================================================
 * PUBLIC ENTRIES: `visit_type_expression` AND `type_value_type`
 * ============================================================================ */

uint32_t visit_type_expression(Solver *solver, uint32_t node_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *expression = node(bind, node_id);
    if (depth > TYPE_EXPRESSION_DEPTH_LIMIT) {
        return NONE;
    }
    if (expression->kind == MSF_PARSER_LEAF) {
        return named_type_expression(solver, node_id);
    }

    const MsfSemaTupleOf *tuple = tuple_rule(bind, expression->kind);
    if (tuple) {
        uint32_t inner = through_kid(bind, node_id);
        return inner == UINT32_MAX ? tuple_type_expression(solver, node_id, tuple, depth)
                                   : visit_type_expression(solver, inner, depth + 1);
    }

    int32_t literal = literal_of(bind, node_id);
    if (literal >= 0 && bind->rules->literals[literal].elements) {
        return collection_type_expression(solver, node_id, &bind->rules->literals[literal], depth);
    }
    if (node_has_kind_flag(bind, expression->kind, MSF_SEMA_NK_CHAIN)) {
        return chain_type_expression(solver, node_id, depth);
    }

    const MsfSemaTypeOf *tr = type_rule(bind, node_id);
    if (tr && tr->how != MSF_SEMA_TYPE_NONE && !tr->coerces.n && !tr->test.n && tr->params < 0) {
        if (tr->how == MSF_SEMA_TYPE_FIRST) {
            if (has_skipped_or_arguments_kid(bind, expression, NULL)) {
                return NONE;
            }
            uint32_t first_kid = UINT32_MAX;
            for (uint32_t i = 0; i < expression->nkids; i++) {
                uint32_t k = kid(bind, expression, i);
                if (!word_leaf(bind, k)) {
                    first_kid = k;
                    break;
                }
            }
            if (first_kid == UINT32_MAX ||
                (node(bind, first_kid)->kind == MSF_PARSER_LEAF &&
                 named_type_expression(solver, first_kid) == NONE)) {
                return NONE;
            }
        }
        MsfSemaTy sc = type_node_ty(bind, solver->chains, node_id, 0);
        return ty_is_resolved(sc) ? instantiate_written(solver, sc, node_id) : NONE;
    }
    return NONE;
}

uint32_t type_value_type(Solver *solver, uint32_t node_id) {
    MsfSemaTy type = type_node_ty(solver->bind, solver->chains, node_id, 0);
    if (!ty_is_resolved(type)) {
        return solver->error_type;
    }
    uint32_t named = instantiate_written(solver, type, node_id);
    return make_metatype(solver, named, MSF_SEMA_METATYPE_TYPE);
}
