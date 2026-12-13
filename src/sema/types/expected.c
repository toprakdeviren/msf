/*
 * expected.c — Pre-solver syntax-directed expected type annotation lookup.
 *
 * Driven by `.scope` `expects` rules (`let x: T = e`, `return e`, `e as T`,
 * call argument parameter annotations), `expected_type_node` locates the AST
 * node of the written type annotation governing an expression site.
 *
 * Invariants:
 *   - Returns `UINT32_MAX` when an expression site is unannotated or ambiguous
 *     across overloads. Full bidirectional contextual type propagation runs in
 *     `solve/places.c` and `solve/step.c`; this fast structural query serves
 *     pre-solver fact passes such as `facts/effects.c`.
 */

#include "internal.h"

/* ============================================================================
 * WRITTEN FUNCTION TYPE UNWRAPPING
 * ============================================================================ */

/*
 * Unwraps parenthesized single-element tuple types and `first`/`last` wrapper
 * type rules to find the underlying spelled function type node (`@escaping
 * (Int) throws -> Void`, `(() -> Void)`). Returns `UINT32_MAX` if `type_node`
 * does not name a function type or wraps one in an optional/metatype suffix.
 */
uint32_t function_type_node(Bind *bind, uint32_t type_node) {
    for (int depth = 0; type_node != UINT32_MAX && depth < 8; depth++) {
        const MsfParserNode *cur_node = node(bind, type_node);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            return UINT32_MAX;
        }

        const MsfSemaTupleOf *tuple = tuple_rule(bind, cur_node->kind);
        if (tuple) {
            U32Buf values = {0};
            U32Buf labels = {0};
            uint32_t count = tuple_elements(bind, cur_node, tuple, &values, &labels);
            uint32_t first_elem = (count == 1) ? u32_buf_cdata(&values)[0] : UINT32_MAX;
            uint32_t first_label = (count == 1) ? u32_buf_cdata(&labels)[0] : UINT32_MAX;
            u32_buf_free(&values);
            u32_buf_free(&labels);

            if (count != 1 || first_label != UINT32_MAX) {
                return UINT32_MAX;
            }
            type_node = first_elem;
            continue;
        }

        const MsfSemaTypeOf *rule = type_rule(bind, type_node);
        if (!rule) {
            return UINT32_MAX;
        }
        if (rule->how == MSF_SEMA_TYPE_FUNCTION && rule->params < 0) {
            return type_node;
        }
        if (rule->how != MSF_SEMA_TYPE_FIRST && rule->how != MSF_SEMA_TYPE_LAST) {
            return UINT32_MAX;
        }

        TypeKids kids = type_kids(bind, cur_node, rule);
        if (type_kids_has_suffix(&kids)) {
            return UINT32_MAX;
        }
        type_node = (rule->how == MSF_SEMA_TYPE_FIRST) ? kids.first : kids.last;
    }
    return UINT32_MAX;
}

/* ============================================================================
 * CALL ARGUMENT PARAMETER ANNOTATION LOOKUP
 * ============================================================================ */

/*
 * Finds the written parameter type AST node for call argument expression
 * `value_node` (e.g., the closure in `run { ... }`) when the call resolves
 * unambiguously to a single non-generic declaration in the current file.
 */
static uint32_t arg_param_node(Bind *bind, uint32_t value_node) {
    uint32_t step_node = bind->parent[value_node];
    if (step_node == UINT32_MAX) {
        return UINT32_MAX;
    }
    if (!step_rule(bind, node(bind, step_node)->kind) && bind->parent[step_node] != UINT32_MAX) {
        step_node = bind->parent[step_node];
    }

    const MsfSemaStep *step = step_rule(bind, node(bind, step_node)->kind);
    uint32_t chain_id = bind->parent[step_node];
    bool is_call_step = step &&
                        (step->how == MSF_SEMA_STEP_CALL || step->how == MSF_SEMA_STEP_TRAILING);
    if (!is_call_step || chain_id == UINT32_MAX) {
        return UINT32_MAX;
    }

    const MsfParserNode *chain_node = node(bind, chain_id);
    uint32_t step_index = 0;
    while (step_index < chain_node->nkids && kid(bind, chain_node, step_index) != step_node) {
        step_index++;
    }
    if (step_index == chain_node->nkids) {
        return UINT32_MAX;
    }

    step_index = call_first_step(bind, chain_node, step_index);
    if (step_index == 0) {
        return UINT32_MAX;
    }

    uint32_t callee_step = kid(bind, chain_node, step_index - 1);
    uint32_t callee_leaf = UINT32_MAX;
    if (node(bind, callee_step)->kind == MSF_PARSER_LEAF) {
        if (step_index == 1) {
            callee_leaf = callee_step;
        }
    } else {
        const MsfSemaStep *member_step = step_rule(bind, node(bind, callee_step)->kind);
        if (member_step && member_step->how == MSF_SEMA_STEP_MEMBER) {
            callee_leaf = kid_in(bind, node(bind, callee_step), member_step->field);
        }
    }
    if (callee_leaf == UINT32_MAX) {
        return UINT32_MAX;
    }

    MsfSemaRef ref;
    CallArgs call = {0};
    ParamBuf params = {0};
    U32Buf param_of_arg = {0};

    uint32_t token_index = node(bind, callee_leaf)->first;
    bool found_ref = (callee_leaf == callee_step)
                         ? ref_at(bind, token_index, &ref)
                         : any_ref_at(bind, token_index, &ref);
    if (!found_ref || ref.count != 1 || !call_args(bind, chain_node, step_index, &call) ||
        call.unsure) {
        call_args_free(&call);
        return UINT32_MAX;
    }

    uint32_t target = bind->out->targets[ref.first];
    if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target) ||
        !target_signature(bind, target, &params) ||
        !call_args_to_params(bind, bind->out->tyargs, param_buf_cdata(&params), params.count,
                             &call, &param_of_arg)) {
        param_buf_free(&params);
        u32_buf_free(&param_of_arg);
        call_args_free(&call);
        return UINT32_MAX;
    }

    const CallArg *args = call_args_cdata(&call);
    uint32_t arg_count = call_args_count(&call);
    uint32_t arg_index = 0;
    while (arg_index < arg_count && args[arg_index].node != value_node) {
        arg_index++;
    }
    if (arg_index == arg_count) {
        param_buf_free(&params);
        u32_buf_free(&param_of_arg);
        call_args_free(&call);
        return UINT32_MAX;
    }

    uint32_t param_ordinal = u32_buf_cdata(&param_of_arg)[arg_index];
    param_buf_free(&params);
    u32_buf_free(&param_of_arg);
    call_args_free(&call);

    /*
     * Read the `param_ordinal`-th parameter declaration following `fn_decl`,
     * skipping generic functions whose uninstantiated type parameters cannot
     * serve directly as a concrete contextual type node.
     */
    const MsfDecl *fn_decl = &bind->out->decls[target];
    uint32_t fn_holder = bind->parent[fn_decl->node];
    int32_t fn_own_scope = (fn_holder == UINT32_MAX) ? -1 : bind->opened[fn_holder];
    for (size_t decl_id = 0; fn_own_scope >= 0 && decl_id < bind->out->ndecls; decl_id++) {
        if (bind->out->decls[decl_id].scope == (uint32_t)fn_own_scope &&
            bind->out->decls[decl_id].parameter) {
            return UINT32_MAX;
        }
    }

    uint32_t seen_params = 0;
    for (size_t decl_id = target + 1;
         decl_id < bind->out->ndecls && decl_id < target + 1 + 256;
         decl_id++) {
        const MsfDecl *param_decl = &bind->out->decls[decl_id];
        if (param_decl->implicit || param_decl->scope == fn_decl->scope) {
            continue;
        }
        const MsfSemaTyped *rule = typed_rule(bind, param_decl);
        uint32_t param_node = bind->parent[param_decl->node];
        if (!rule || rule->how != MSF_SEMA_TYPED_TYPE || param_node == UINT32_MAX ||
            bind->parent[param_node] == UINT32_MAX ||
            bind->parent[bind->parent[param_node]] != fn_holder) {
            continue;
        }
        if (seen_params++ == param_ordinal) {
            return param_decl->typed_node;
        }
    }
    return UINT32_MAX;
}

/* ============================================================================
 * EXPECTS RULE OWNER & NEAREST ENCLOSING RESOLUTION
 * ============================================================================ */

uint32_t expected_type_node(Bind *bind, uint32_t node_id) {
    return type_node_expected(bind, node_id, false);
}

/*
 * Finds the AST node from which an `expects` rule reads its governing type:
 * either the nearest ancestor matching `rule->around` (`return x` -> enclosing
 * function/getter) or `node_id` itself when `rule->around` is empty.
 */
uint32_t expects_owner(const Bind *bind, const MsfSemaExpects *rule, uint32_t node_id) {
    uint32_t owner = node_id;
    while (rule->around.n && owner != UINT32_MAX &&
           !selects(bind, rule->around, node(bind, owner)->kind)) {
        owner = bind->parent[owner];
    }
    return owner;
}

/*
 * Returns true when `rule` owns the nearest enclosing `around` ancestor among
 * all `expects` rules competing for the same AST kind and child field (e.g.,
 * `return x` inside a property getter binds to the property's type rather than
 * an outer function's result type).
 */
static bool parent_has_word(const Bind *bind, const MsfParserNode *parent_node, MsfSemaList words) {
    for (uint32_t i = 0; i < parent_node->nkids; i++) {
        uint32_t child_id = kid(bind, parent_node, i);
        const MsfParserNode *child = node(bind, child_id);
        if (child->kind == MSF_PARSER_LEAF &&
            spelled_as(bind, &bind->tokens[child->first], words)) {
            return true;
        }
    }
    return false;
}

bool expects_in_matches(const Bind *bind, const MsfSemaExpects *rule, uint32_t node_id) {
    if (!rule->in.n) {
        return true;
    }
    uint32_t parent = bind->parent[node_id];
    if (parent == UINT32_MAX) {
        return false;
    }
    const MsfParserNode *parent_node = node(bind, parent);
    return selects(bind, rule->in, parent_node->kind) &&
           (!rule->in_words.n || parent_has_word(bind, parent_node, rule->in_words));
}

bool expects_nearest(const Bind *bind, const MsfSemaExpects *rule, uint32_t node_id) {
    if (!rule->around.n) {
        return true;
    }

    uint32_t mine = expects_owner(bind, rule, node_id);
    for (int32_t idx = msf_sema_chain_first(&bind->rules->by_expects, rule->node);
         idx >= 0;
         idx = bind->rules->by_expects.next[idx]) {
        const MsfSemaExpects *other = &bind->rules->expects[idx];
        if (other == rule || other->where != rule->where || !other->around.n ||
            !expects_in_matches(bind, other, node_id)) {
            continue;
        }
        uint32_t theirs = expects_owner(bind, other, node_id);
        for (uint32_t anc = theirs;
             theirs != UINT32_MAX && anc != UINT32_MAX && anc != mine;
             anc = bind->parent[anc]) {
            if (bind->parent[anc] == mine ||
                (mine == UINT32_MAX && bind->parent[anc] == UINT32_MAX)) {
                return false;
            }
        }
    }
    return true;
}

uint32_t type_node_expected(Bind *bind, uint32_t node_id, bool allow_around) {
    uint32_t context_id = bind->parent[node_id];
    while (context_id != UINT32_MAX && through_kid(bind, context_id) == node_id) {
        node_id = context_id;
        context_id = bind->parent[node_id];
    }
    if (context_id == UINT32_MAX) {
        return UINT32_MAX;
    }

    uint32_t param_type_node = arg_param_node(bind, node_id);
    if (param_type_node != UINT32_MAX) {
        return param_type_node;
    }

    const MsfParserNode *context_node = node(bind, context_id);
    for (int32_t idx = msf_sema_chain_first(&bind->rules->by_expects, context_node->kind);
         idx >= 0;
         idx = bind->rules->by_expects.next[idx]) {
        const MsfSemaExpects *rule = &bind->rules->expects[idx];
        if (rule->outer || rule->operands || rule->expr ||
            (rule->around.n && !allow_around) ||
            !expects_in_matches(bind, rule, context_id) ||
            !expects_nearest(bind, rule, context_id) ||
            (!rule->kids && node(bind, node_id)->field != rule->where) ||
            (rule->with >= 0 && !has_kid_of_kind(bind, context_node, rule->with)) ||
            (rule->without >= 0 && has_kid_of_kind(bind, context_node, rule->without))) {
            continue;
        }
        uint32_t owner_id = expects_owner(bind, rule, context_id);
        return (owner_id == UINT32_MAX) ? UINT32_MAX
                                        : kid_in(bind, node(bind, owner_id), rule->from);
    }
    return UINT32_MAX;
}
