/*
 * visit.c
 *
 * Expression constraint generation entry (`visit`) and primary expression
 * forms: scalar/collection/interpolated literals, `outer` and branch-joining
 * expressions (`c ? a : b`, `if`/`switch` expressions), tuples, `through`
 * wrappers (`(x)`, `try? x`, pack expansions), contextual leaves, and leaf
 * literals/operators/identifiers.
 *
 * Type syntax in value position lives in visit_types.c; closures live in
 * visit_closures.c; declaration and pattern bindings live in visit_decls.c.
 */

#include "internal.h"


enum {
    VISIT_DEPTH_LIMIT = 200,
    COLLECTION_ARGS = 2
};


/* ============================================================================
 * SCALAR, COLLECTION, AND INTERPOLATED LITERALS
 * ============================================================================ */

static int32_t mixed_rule(Bind *bind, uint32_t node_id, int16_t pair) {
    uint32_t parent = bind->parent[node_id];
    int32_t kind = node(bind, node_id)->kind;
    for (int32_t index = msf_sema_chain_first(&bind->rules->by_mixed_converts, kind); index >= 0;
         index = bind->rules->by_mixed_converts.next[index]) {
        const MsfSemaConverts *rule = &bind->rules->converts[index];
        if (rule->with == pair &&
            (!rule->in.n ||
             (parent != UINT32_MAX && selects(bind, rule->in, node(bind, parent)->kind)))) {
            return expected_type_node(bind, node_id) == UINT32_MAX ? index : -1;
        }
    }
    return -1;
}

static uint32_t pairs_keys_type(Bind *bind, uint32_t node_id, int16_t pair) {
    int32_t kind = node(bind, node_id)->kind;
    for (int32_t index = msf_sema_chain_first(&bind->rules->by_mixed_converts, kind); index >= 0;
         index = bind->rules->by_mixed_converts.next[index]) {
        const MsfSemaConverts *rule = &bind->rules->converts[index];
        if (rule->with == pair && rule->nkeys) {
            return converts_keys_name(bind, rule);
        }
    }
    return MSF_SEMA_NO_NAME;
}

static uint32_t pair_parts(Bind *bind, uint32_t pair, uint32_t parts[COLLECTION_ARGS]) {
    uint32_t nparts = 0;
    for (uint32_t j = 0; j < node(bind, pair)->nkids && nparts < COLLECTION_ARGS; j++) {
        if (!word_leaf(bind, kid(bind, node(bind, pair), j))) {
            parts[nparts++] = kid(bind, node(bind, pair), j);
        }
    }
    return nparts;
}

static void convert_element(Solver *solver, uint32_t element, uint32_t into, int32_t mixed, int depth) {
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                              .node = element,
                              .as.convert = { .have = visit(solver, element, depth + 1),
                                              .want = into,
                                              .rule = mixed } }
    );
}

static uint32_t collection_type(Solver *solver, uint32_t literal_node, int32_t literal, int depth) {
    Bind *bind = solver->bind;
    const MsfSemaLiteral *rule = &bind->rules->literals[literal];
    const MsfParserNode *collection = node(bind, literal_node);
    int32_t mixed = mixed_rule(bind, literal_node, rule->with);
    uint32_t args[COLLECTION_ARGS] = { new_variable(solver), new_variable(solver) };
    uint32_t nargs = rule->element_names.n == COLLECTION_ARGS ? COLLECTION_ARGS : 1;
    if (solver->types[args[0]].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[args[0]].as.var.info].placed = PLACED_ELEMENT;
    }
    if (solver->types[args[1]].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[args[1]].as.var.info].placed = PLACED_ELEMENT;
    }
    uint32_t keys_type =
        nargs == 2 && rule->with >= 0 ? pairs_keys_type(bind, literal_node, rule->with) : MSF_SEMA_NO_NAME;
    if (keys_type != MSF_SEMA_NO_NAME && solver->types[args[0]].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[args[0]].as.var.info].joins = opt_some(keys_type);
    }

    for (uint32_t i = 0; i < collection->nkids; i++) {
        uint32_t element = kid(bind, collection, i);
        if (word_leaf(bind, element)) {
            continue;
        }
        if (nargs == 2 && rule->with >= 0 && node(bind, element)->kind == rule->with) {
            uint32_t parts[COLLECTION_ARGS], nparts = pair_parts(bind, element, parts);
            for (uint32_t j = 0; j < nparts; j++) {
                convert_element(solver, parts[j], args[j], mixed, depth);
            }
        } else if (nargs == 1) {
            convert_element(solver, element, args[0], mixed, depth);
        }
    }

    uint32_t type =
        make_type(solver, TYPE_NOMINAL, literal_type_name(bind, rule), args, nargs);
    if (solver->types[type].kind == TYPE_NOMINAL) {
        solver->types[type].as.nominal.lit_of = opt_some((uint32_t)literal);
    }
    return type;
}

uint32_t literal_variable(Solver *solver, uint32_t literal_node, int32_t literal) {
    uint32_t type = new_variable(solver);
    if (solver->types[type].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[type].as.var.info].lit_of = opt_some((uint32_t)literal);
        solver->vars[solver->types[type].as.var.info].literal_node = opt_some(literal_node);
    }
    add_constraint(
        solver,
        (Constraint){ .kind = CONSTRAINT_LITERAL_DEFAULT,
                      .node = literal_node,
                      .as.literal_default = { .type = type, .rule = literal } }
    );
    return type;
}

static uint32_t interpolation_maker(Solver *solver, uint32_t literal_node, uint32_t text_type) {
    Bind *bind = solver->bind;
    uint32_t maker = new_variable(solver);
    add_constraint(
        solver,
        (Constraint){ .kind = CONSTRAINT_ASSOCIATED_TYPE,
                      .node = literal_node,
                      .as.assoc_type = { .owner = text_type,
                                         .result = maker,
                                         .name = vocab_name(bind, bind->rules->vocab_interp_via) } }
    );
    PUSH(solver, solver->interpolated, solver->ninterpolated, solver->interpolated_cap, literal_node);
    PUSH(solver, solver->interpolated, solver->ninterpolated, solver->interpolated_cap, maker);
    return maker;
}

static void interpolation_calls(Solver *solver, uint32_t literal_node, uint32_t text_type, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *literal = node(bind, literal_node);
    if (bind->rules->interpolation.literal < 0 || literal->kind != bind->rules->interpolation.literal) {
        return;
    }

    uint32_t maker = NONE;
    for (uint32_t i = 0; i < literal->nkids; i++) {
        uint32_t part = kid(bind, literal, i);
        CallArgs call = { 0 };
        if (node(bind, part)->kind != bind->rules->interpolation.part ||
            !call_args(bind, literal, i, &call)) {
            call_args_free(&call);
            continue;
        }
        if (maker == NONE) {
            maker = interpolation_maker(solver, literal_node, text_type);
        }

        uint32_t nargs, args = call_arguments(solver, &call, depth, &nargs);
        call_args_free(&call);
        add_constraint(
            solver,
            (Constraint){ .kind = CONSTRAINT_MEMBER,
                          .node = part,
                          .as.member = { .base = maker,
                                         .result = new_variable(solver),
                                         .name = vocab_name(bind, bind->rules->vocab_interp_append),
                                         .args = args,
                                         .nargs = nargs,
                                         .call = true,
                                         .advisory = true } }
        );
    }
}

static uint32_t literal_type(Solver *solver, uint32_t literal_node, int32_t literal, int depth) {
    Bind *bind = solver->bind;
    const MsfSemaLiteral *rule = &bind->rules->literals[literal];
    if (!rule->contextual && !rule->elements && rule->nof) {
        MsfSemaTy written = written_ty(bind, literal_node);
        if (ty_is_resolved(written)) {
            return instantiate_written(solver, written, NONE);
        }
        uint32_t output = new_variable(solver);
        return make_type(solver, TYPE_NOMINAL, literal_type_name(bind, rule), &output, 1);
    }
    if (!rule->contextual && !rule->elements) {
        return make_type(solver, TYPE_NOMINAL, literal_type_name(bind, rule), NULL, 0);
    }
    if (rule->elements) {
        uint32_t named = visit_type_expression(solver, literal_node, 0);
        if (named != NONE) {
            return make_metatype(solver, named, MSF_SEMA_METATYPE_TYPE);
        }
        return collection_type(solver, literal_node, literal, depth);
    }
    return literal_variable(solver, literal_node, literal);
}


/* ============================================================================
 * OUTER, BRANCH-JOINING, TUPLE, THROUGH, AND LEAF EXPRESSIONS
 * ============================================================================ */

bool outer_kind(Solver *solver, int32_t kind) {
    return node_has_kind_flag(solver->bind, kind, MSF_SEMA_NK_OUTER);
}

bool is_void_type(Solver *solver, uint32_t type) {
    type = follow_bindings(solver, type);
    const SolverType *t = &solver->types[type];
    if (t->kind == TYPE_TUPLE && !t->nargs) {
        return true;
    }
    if (t->kind == TYPE_NOMINAL && !t->nargs) {
        MsfSemaTy aliased = written_alias_named(solver->bind, t->name);
        if (aliased.kind == MSF_SEMA_TY_TUPLE && !aliased.nargs) {
            return true;
        }
    }
    return false;
}

uint32_t outer_alone_kid(Solver *solver, uint32_t id, int depth) {
    Bind *bind = solver->bind;
    if (id == UINT32_MAX || depth > VISIT_DEPTH_LIMIT) {
        if (id != UINT32_MAX) {
            note_limit_at_node(bind, id);
        }
        return UINT32_MAX;
    }
    const MsfParserNode *here = node(bind, id);
    if (here->kind == MSF_PARSER_LEAF ||
        !node_has_kind_flag(bind, here->kind, MSF_SEMA_NK_OUTER_ALONE)) {
        return UINT32_MAX;
    }
    uint32_t parent = bind->parent[id];
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_expects, here->kind); r >= 0;
         r = bind->rules->by_expects.next[r]) {
        const MsfSemaExpects *rule = &bind->rules->expects[r];
        if (!rule->outer || !rule->alone || rule->with >= 0) {
            continue;
        }
        if (rule->in.n &&
            (parent == UINT32_MAX || !selects(bind, rule->in, node(bind, parent)->kind))) {
            continue;
        }
        uint32_t one = UINT32_MAX, count = 0;
        for (uint32_t i = 0; i < here->nkids; i++) {
            uint32_t k = kid(bind, here, i);
            if (rule->kids) {
                if (!word_leaf(bind, k)) {
                    one = k;
                    count++;
                }
            } else if (node(bind, k)->field == rule->where) {
                one = k;
                count++;
            }
        }
        if (count == 1 && (outer_branch_node(solver, one, depth + 1) || expression_node(solver, one))) {
            return one;
        }
        return UINT32_MAX;
    }
    return UINT32_MAX;
}

bool outer_branch_node(Solver *solver, uint32_t id, int depth) {
    Bind *bind = solver->bind;
    if (id == UINT32_MAX || depth > VISIT_DEPTH_LIMIT) {
        if (id != UINT32_MAX) {
            note_limit_at_node(bind, id);
        }
        return false;
    }
    const MsfParserNode *here = node(bind, id);
    if (here->kind == MSF_PARSER_LEAF ||
        !node_has_kind_flag(bind, here->kind, MSF_SEMA_NK_OUTER_BRANCH) ||
        joined_rule(bind, here) < 0) {
        return false;
    }
    bool saw_rule = false;
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_expects, here->kind); r >= 0;
         r = bind->rules->by_expects.next[r]) {
        const MsfSemaExpects *rule = &bind->rules->expects[r];
        if (!rule->outer || rule->kids || rule->alone || rule->with >= 0) {
            continue;
        }
        saw_rule = true;
        uint32_t count = 0;
        for (uint32_t i = 0; i < here->nkids; i++) {
            uint32_t k = kid(bind, here, i);
            if (node(bind, k)->field != rule->where) {
                continue;
            }
            count++;
            if (outer_alone_kid(solver, k, depth + 1) == UINT32_MAX &&
                !outer_branch_node(solver, k, depth + 1) && !expression_node(solver, k)) {
                return false;
            }
        }
        if (!count) {
            return false;
        }
    }
    return saw_rule;
}

static bool in_statement_block(const Bind *bind, uint32_t node_id) {
    uint32_t parent = bind->parent[node_id];
    if (parent == UINT32_MAX) {
        return false;
    }
    int32_t sc = msf_sema_chain_first(&bind->rules->by_scope, node(bind, parent)->kind);
    return sc >= 0 && bind->rules->scopes[sc].ordered && bind->rules->scopes[sc].over.n == 0;
}

static uint32_t outer_branch_type(Solver *solver, uint32_t node_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *here = node(bind, node_id);
    uint32_t type = new_variable(solver);
    uint32_t parent = bind->parent[node_id];
    int32_t rule = parent != UINT32_MAX && is_closure_kind(bind, node(bind, parent)->kind)
                       ? -1
                       : joined_rule(bind, here);
    if (solver->types[type].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[type].as.var.info].joined = JOINED_PENDING;
    }
    bool branches_used = !solver->visiting_standalone || !in_statement_block(bind, node_id);
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_expects, here->kind); r >= 0;
         r = bind->rules->by_expects.next[r]) {
        const MsfSemaExpects *exp = &bind->rules->expects[r];
        if (!exp->outer || exp->kids || exp->alone || exp->with >= 0) {
            continue;
        }
        for (uint32_t i = 0; i < here->nkids; i++) {
            uint32_t k = kid(bind, here, i);
            if (node(bind, k)->field != exp->where) {
                continue;
            }
            uint32_t alone = outer_alone_kid(solver, k, depth + 1);
            uint32_t target = alone != UINT32_MAX ? alone : k;
            if (branches_used) {
                bind->marks[target] |= VALUE_USED;
            }
            uint32_t branch_type = visit(solver, target, depth + 1);
            if (alone != UINT32_MAX) {
                solver_set_of_node(solver, k, opt_some(branch_type));
            }
            add_constraint(
                solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                      .node = rule < 0 ? NONE : target,
                                      .as.convert = { .have = branch_type,
                                                      .want = type,
                                                      .rule = rule } }
            );
        }
    }
    return type;
}

int32_t joined_rule(Bind *bind, const MsfParserNode *apply) {
    for (int32_t index = msf_sema_chain_first(&bind->rules->by_joined_converts, apply->kind);
         index >= 0; index = bind->rules->by_joined_converts.next[index]) {
        const MsfSemaConverts *rule = &bind->rules->converts[index];
        if (rule->with < 0 || has_kid_of_kind(bind, apply, rule->with)) {
            return index;
        }
    }
    return -1;
}

static uint32_t binding_kid(Bind *bind, const MsfParserNode *pattern) {
    bool binds = pattern->kind != MSF_PARSER_LEAF &&
                 node_has_kind_flag(bind, pattern->kind, MSF_SEMA_NK_BINDING_MATCHED);
    uint32_t only = NONE, count = 0;
    for (uint32_t i = 0; binds && i < pattern->nkids; i++) {
        if (!word_leaf(bind, kid(bind, pattern, i))) {
            only = kid(bind, pattern, i);
            count++;
        }
    }
    return count == 1 ? only : NONE;
}

static uint32_t
tuple_value_type(Solver *solver, uint32_t node_id, const MsfSemaTupleOf *rule, int depth) {
    Bind *bind = solver->bind;
    U32Buf values = { 0 }, labels = { 0 };
    uint32_t count = tuple_elements(bind, node(bind, node_id), rule, &values, &labels);
    if (bind->out->out_of_memory) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return solver->error_type;
    }
    if (count == 0) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return make_type(solver, TYPE_TUPLE, tuple_labels_name(bind, NULL, 0), NULL, 0);
    }

    U32Buf elements = { 0 };
    if (!u32_buf_reserve(&elements, count, &solver->out_of_memory)) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return solver->error_type;
    }
    const uint32_t *val_items = u32_buf_cdata(&values);
    uint32_t *elem_items = u32_buf_data(&elements);
    for (uint32_t i = 0; i < count; i++) {
        elem_items[i] = visit(solver, val_items[i], depth + 1);
    }
    uint32_t made;
    uint32_t first_resolved = count == 1 ? follow_bindings(solver, elem_items[0]) : NONE;
    if (count == 1 && u32_buf_cdata(&labels)[0] == UINT32_MAX &&
        solver->types[first_resolved].kind != TYPE_PACK_EXPANSION) {
        made = elem_items[0];
    } else {
        made = make_type(
            solver, TYPE_TUPLE, tuple_labels_name(bind, u32_buf_cdata(&labels), count), elem_items,
            count
        );
    }
    u32_buf_free(&values);
    u32_buf_free(&labels);
    u32_buf_free(&elements);
    return made;
}

static uint32_t outer_node_type(Solver *solver, uint32_t node_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *outer = node(bind, node_id);
    uint32_t type = new_variable(solver);
    int32_t rule = bind->parent[node_id] == UINT32_MAX
                       ? -1
                       : joined_rule(bind, node(bind, bind->parent[node_id]));
    if (solver->types[type].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[type].as.var.info].joined = JOINED_PENDING;
    }
    for (uint32_t i = 0; i < outer->nkids; i++) {
        uint32_t value = kid(bind, outer, i);
        if (!word_leaf(bind, value) && !expected_by_rule(solver, node_id, value)) {
            add_constraint(
                solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                      .node = rule < 0 ? NONE : value,
                                      .as.convert = { .have = visit(solver, value, depth + 1),
                                                      .want = type,
                                                      .rule = rule } }
            );
        }
    }
    return type;
}

static uint32_t contextual_type(Solver *solver, uint32_t leaf) {
    uint32_t type = new_variable(solver), name;
    if (member_name_leaf(solver->bind, leaf, &name)) {
        add_constraint(
            solver,
            (Constraint){ .kind = CONSTRAINT_IMPLICIT_MEMBER,
                          .node = leaf,
                          .as.implicit_member = { .place = type, .result = type, .name = name } }
        );
    }
    return type;
}

static uint32_t operator_value_type(Solver *solver, uint32_t leaf) {
    uint32_t name;
    if (!name_of(solver->bind, leaf, &name)) {
        return solver->error_type;
    }
    uint32_t type = new_variable(solver);
    if (solver->types[type].kind == TYPE_VARIABLE) {
        solver->vars[solver->types[type].as.var.info].function = true;
    }
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_OPERATOR_VALUE,
                              .node = leaf,
                              .as.op_value = { .function = type, .name = name } }
    );
    return type;
}

static uint32_t leaf_type(Solver *solver, uint32_t leaf, int depth) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;
    const MsfLexerToken *word = &bind->tokens[node(bind, leaf)->first];
    if (rules->spelled.n && spelled_as(bind, word, rules->spelled)) {
        return make_type(
            solver, TYPE_NOMINAL, vocab_name(bind, rules->vocab_spelled_text), NULL, 0
        );
    }
    if (rules->nones.n && spelled_as(bind, word, rules->nones)) {
        uint32_t none = make_optional(solver, new_variable(solver));
        if (solver->types[none].kind == TYPE_OPTIONAL) {
            solver->types[none].as.optional.none = true;
        }
        return none;
    }
    if (rules->discards.n && spelled_as(bind, word, rules->discards)) {
        return new_variable(solver);
    }
    if (is_operator(bind, leaf)) {
        return operator_value_type(solver, leaf);
    }
    return name_type(solver, leaf, false, 0, 0, depth);
}

static uint32_t through_type(Solver *solver, uint32_t node_id, uint32_t through, int depth) {
    Bind *bind = solver->bind;
    int32_t kind = node(bind, node_id)->kind;
    uint32_t inner = visit(solver, through, depth + 1);
    if (node_has_kind_flag(bind, kind, MSF_SEMA_NK_THROUGH_PACK_ELEM)) {
        uint32_t resolved = follow_bindings(solver, inner);
        if (solver->types[resolved].kind == TYPE_TUPLE && !solver->types[resolved].as.tuple.pack &&
            solver->types[resolved].nargs == 1) {
            uint32_t elem = follow_bindings(solver, type_arg(solver, resolved, 0));
            if (solver->types[elem].kind == TYPE_PACK_EXPANSION) {
                resolved = elem;
            }
        }
        if (solver->types[resolved].kind == TYPE_PACK_EXPANSION && solver->types[resolved].nargs == 1) {
            uint32_t pat = follow_bindings(solver, type_arg(solver, resolved, 0));
            if (solver->types[pat].kind == TYPE_PARAMETER) {
                SOLVER_SET_TYPE_BOOL(solver, pat, as.param.pack, true);
            }
            return pat;
        }
        if (solver->types[resolved].kind == TYPE_TUPLE && solver->types[resolved].as.tuple.pack &&
            solver->types[resolved].nargs == 1) {
            return follow_bindings(solver, type_arg(solver, resolved, 0));
        }
        return inner;
    }
    if (node_has_kind_flag(bind, kind, MSF_SEMA_NK_THROUGH_PACK_EXP)) {
        uint32_t resolved = follow_bindings(solver, inner);
        if (resolved != solver->error_type) {
            return make_type(solver, TYPE_PACK_EXPANSION, MSF_SEMA_NO_NAME, &resolved, 1);
        }
        return inner;
    }
    if (!through_optional(bind, node_id)) {
        return inner;
    }
    if (!solver->bind->rules->through_flat) {
        return make_optional(solver, inner);
    }
    uint32_t whole = new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_UNWRAP,
                              .node = node_id,
                              .as.unwrap = { .wrapped = whole,
                                             .result = inner,
                                             .mode = WHOLE_OF_VALUE,
                                             .value_node = opt_some(through) } }
    );
    return whole;
}


/* ============================================================================
 * EXPRESSION DISPATCH AND MEMOIZED `visit` ENTRY
 * ============================================================================ */

static uint32_t make_expression_type(Solver *solver, uint32_t node_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *expression = node(bind, node_id);
    int32_t kind = expression->kind;
    bool leaf = kind == MSF_PARSER_LEAF;
    uint32_t kflags = !leaf && (uint32_t)kind < bind->rules->nnode_kind_flags
                          ? bind->rules->node_kind_flags[kind]
                          : 0;
    uint32_t binding = (kflags & MSF_SEMA_NK_BINDING_MATCHED) ? binding_kid(bind, expression) : NONE;

    if (binding != NONE) {
        return visit(solver, binding, depth + 1);
    }
    int32_t literal = (leaf || (kflags & MSF_SEMA_NK_LITERAL)) ? literal_of(bind, node_id) : -1;
    if (literal >= 0 && !(kflags & MSF_SEMA_NK_APPLY)) {
        uint32_t type = literal_type(solver, node_id, literal, depth);
        interpolation_calls(solver, node_id, type, depth);
        return type;
    }
    if (kflags & MSF_SEMA_NK_CLOSURE) {
        return closure_type(solver, node_id, depth);
    }
    const MsfSemaTupleOf *tuple = (kflags & MSF_SEMA_NK_TUPLE) ? tuple_rule(bind, kind) : NULL;
    uint32_t through = (kflags & MSF_SEMA_NK_THROUGH) ? through_kid(bind, node_id) : UINT32_MAX;
    if (tuple && through == UINT32_MAX) {
        uint32_t named = visit_type_expression(solver, node_id, 0);
        if (named != NONE) {
            return make_metatype(solver, named, MSF_SEMA_METATYPE_TYPE);
        }
        return tuple_value_type(solver, node_id, tuple, depth);
    }
    if (through != UINT32_MAX) {
        return through_type(solver, node_id, through, depth);
    }
    if (kflags & MSF_SEMA_NK_OUTER) {
        return outer_node_type(solver, node_id, depth);
    }
    if ((kflags & MSF_SEMA_NK_OUTER_BRANCH) && outer_branch_node(solver, node_id, depth)) {
        return outer_branch_type(solver, node_id, depth);
    }
    uint32_t alone_inner =
        (kflags & MSF_SEMA_NK_OUTER_ALONE) ? outer_alone_kid(solver, node_id, depth) : UINT32_MAX;
    if (alone_inner != UINT32_MAX) {
        return visit(solver, alone_inner, depth + 1);
    }

    uint32_t contextual =
        (kflags & MSF_SEMA_NK_CONTEXTUAL) ? contextual_leaf(bind, node_id) : UINT32_MAX;
    if (contextual != UINT32_MAX) {
        return contextual_type(solver, contextual);
    }
    if (kflags & MSF_SEMA_NK_APPLY) {
        return apply_type(solver, node_id, depth);
    }
    if (kflags & MSF_SEMA_NK_CHAIN) {
        return chain_type(solver, node_id, depth);
    }
    if (kflags & MSF_SEMA_NK_KEYPATH) {
        return keypath_type(solver, node_id, depth);
    }
    if (leaf) {
        return leaf_type(solver, node_id, depth);
    }
    return type_value_type(solver, node_id);
}

uint32_t visit(Solver *solver, uint32_t node_id, int depth) {
    if (node_id == UINT32_MAX || depth > VISIT_DEPTH_LIMIT) {
        if (node_id != UINT32_MAX) {
            note_limit_at_node(solver->bind, node_id);
        }
        return solver->error_type;
    }
    if (opt_has(solver->of_node[node_id])) {
        return opt_get(solver->of_node[node_id]);
    }
    if (solver->out_of_memory) {
        return solver->error_type;
    }

    solver_set_of_node(solver, node_id, opt_some(solver->error_type));
    if (solver->out_of_memory) {
        return solver->error_type;
    }
    uint32_t type = make_expression_type(solver, node_id, depth);
    solver_set_of_node(solver, node_id, opt_some(type));
    return type;
}
