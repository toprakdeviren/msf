/*
 * tuples.c — Tuple decomposition, pattern projection, and `where` bound scanning.
 *
 * Unwraps single unlabeled parenthesized elements `(T)` to `T` while keeping
 * single labeled elements `(label: T)` and empty `()` as `MSF_SEMA_TY_TUPLE`,
 * encoding element labels into canonical shape names (`shape.c`). Also indexes
 * `.scope` `bound` AST nodes by lexical scope (`find_requirements`) for `where`
 * bound queries (`where_bounds`, `where_dependent_bounds`, `where_suppresses`).
 */

#include "internal.h"

/* ============================================================================
 * TUPLE ELEMENTS & PATTERN PROJECTION
 * ============================================================================ */

const MsfSemaTupleOf *tuple_rule(const Bind *bind, int32_t node_kind) {
    int32_t rule_idx = msf_sema_chain_first(&bind->rules->by_tuple, node_kind);
    return (rule_idx >= 0) ? &bind->rules->tuples[rule_idx] : NULL;
}

uint32_t tuple_elements(
    Bind *bind,
    const MsfParserNode *tuple_node,
    const MsfSemaTupleOf *rule,
    U32Buf *values,
    U32Buf *labels
) {
    u32_buf_clear(values);
    u32_buf_clear(labels);
    uint32_t cur_label = UINT32_MAX;

    for (uint32_t index = 0; index < tuple_node->nkids; index++) {
        uint32_t kid_id = kid(bind, tuple_node, index);
        const MsfParserNode *kid_node = node(bind, kid_id);
        if (rule->label && kid_node->field == rule->label) {
            cur_label = kid_id;
            continue;
        }
        if (word_leaf(bind, kid_id)) {
            continue;
        }

        uint32_t value_id = kid_id;
        if (rule->element >= 0 && kid_node->kind == rule->element) {
            cur_label = rule->label ? kid_in(bind, kid_node, rule->label) : UINT32_MAX;
            value_id = rule->value ? kid_in(bind, kid_node, rule->value) : UINT32_MAX;
            for (uint32_t inner = 0; !rule->value && inner < kid_node->nkids; inner++) {
                uint32_t sub_kid = kid(bind, kid_node, inner);
                if (!word_leaf(bind, sub_kid) && node(bind, sub_kid)->field != rule->label) {
                    value_id = sub_kid;
                }
            }
        }

        if (!u32_buf_push(values, value_id, &bind->out->out_of_memory) ||
            !u32_buf_push(labels, cur_label, &bind->out->out_of_memory)) {
            u32_buf_clear(values);
            u32_buf_clear(labels);
            return 0;
        }
        cur_label = UINT32_MAX;
    }
    return values->count;
}

MsfSemaTy pattern_element(Bind *bind, const MsfDecl *decl, MsfSemaTy value_type) {
    U32Buf indices = {0};
    U32Buf counts = {0};
    U32Buf values = {0};
    U32Buf labels = {0};

    for (uint32_t cur_node = decl->implicit ? UINT32_MAX : decl->node;
         cur_node != UINT32_MAX;) {
        uint32_t parent_id = bind->parent[cur_node];
        const MsfSemaTupleOf *rule =
            (parent_id == UINT32_MAX) ? NULL : tuple_rule(bind, node(bind, parent_id)->kind);
        if (!rule) {
            break;
        }

        uint32_t count = tuple_elements(bind, node(bind, parent_id), rule, &values, &labels);
        const uint32_t *val_items = u32_buf_cdata(&values);
        uint32_t elem_index = 0;
        while (elem_index < count && val_items[elem_index] != cur_node) {
            elem_index++;
        }

        if (elem_index == count ||
            !u32_buf_push(&indices, elem_index, &bind->out->out_of_memory) ||
            !u32_buf_push(&counts, count, &bind->out->out_of_memory)) {
            u32_buf_free(&values);
            u32_buf_free(&labels);
            u32_buf_free(&indices);
            u32_buf_free(&counts);
            return ty_none();
        }
        cur_node = parent_id;
    }

    u32_buf_free(&values);
    u32_buf_free(&labels);

    const uint32_t *idx_items = u32_buf_cdata(&indices);
    const uint32_t *cnt_items = u32_buf_cdata(&counts);
    uint32_t depth = indices.count;
    while (depth--) {
        uint32_t elem_index = idx_items[depth];
        uint32_t count = cnt_items[depth];
        if (value_type.kind != MSF_SEMA_TY_TUPLE || value_type.calls ||
            value_type.nargs != count) {
            value_type = ty_none();
            break;
        }
        bool was_guess = value_type.guess;
        value_type = bind->out->tyargs[value_type.args + elem_index];
        value_type.guess |= was_guess;
    }

    u32_buf_free(&indices);
    u32_buf_free(&counts);
    return value_type;
}

/* ============================================================================
 * COMPOSITION & WHERE-CLAUSE BOUND SCANNING
 * ============================================================================ */

bool find_requirements(Bind *bind) {
    if (bind->reqs_found) {
        return true;
    }
    bind->reqs_found = true;

    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        if (node_has_kind_flag(bind, node(bind, node_id)->kind, MSF_SEMA_NK_BOUND)) {
            uint32_t *grown = realloc(bind->reqs, (bind->nreqs + 1) * sizeof *grown);
            if (!grown) {
                bind->out->out_of_memory = true;
                return false;
            }
            bind->reqs = grown;
            bind->reqs[bind->nreqs++] = node_id;
        }
    }

    if (!chains_init(&bind->reqs_by_scope, bind->nreqs, bind->nreqs)) {
        bind->out->out_of_memory = true;
        return false;
    }
    for (uint32_t index = bind->nreqs; index-- > 0;) {
        uint32_t req_scope = scope_at(bind, bind->reqs[index], UINT32_MAX);
        chains_push(&bind->reqs_by_scope, req_scope, (int32_t)index);
    }
    return true;
}

bool names_no_type(Bind *bind, uint32_t node_id) {
    const MsfSemaTypeOf *rule =
        (node_id == UINT32_MAX || node(bind, node_id)->kind == MSF_PARSER_LEAF)
            ? NULL
            : type_rule(bind, node_id);
    return rule && rule->how == MSF_SEMA_TYPE_NONE;
}

uint32_t each_type_names_buf(Bind *bind, uint32_t node_id, U32Buf *names) {
    const MsfSemaTypeOf *rule =
        (node_id == UINT32_MAX || node(bind, node_id)->kind == MSF_PARSER_LEAF)
            ? NULL
            : type_rule(bind, node_id);
    if (!rule || rule->how != MSF_SEMA_TYPE_EACH) {
        return 0;
    }

    uint32_t before = names->count;
    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t index = 0; index < cur_node->nkids && !bind->out->out_of_memory; index++) {
        uint32_t kid_id = kid(bind, cur_node, index);
        uint32_t leaf = UINT32_MAX;
        bool qualified = false;
        if (names_no_type(bind, kid_id)) {
            continue;
        }
        uint32_t inner_count = each_type_names_buf(bind, kid_id, names);
        if (!inner_count) {
            uint32_t single = type_node_name(bind, kid_id, &leaf, &qualified);
            u32_buf_push(names, single, &bind->out->out_of_memory);
        }
    }
    return names->count - before;
}

uint32_t each_type_names(Bind *bind, uint32_t node_id, uint32_t *names, uint32_t room) {
    const MsfSemaTypeOf *rule =
        (node_id == UINT32_MAX || node(bind, node_id)->kind == MSF_PARSER_LEAF)
            ? NULL
            : type_rule(bind, node_id);
    if (!rule || rule->how != MSF_SEMA_TYPE_EACH) {
        return 0;
    }

    uint32_t count = 0;
    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t index = 0; index < cur_node->nkids && count < room; index++) {
        uint32_t kid_id = kid(bind, cur_node, index);
        uint32_t leaf = UINT32_MAX;
        bool qualified = false;
        if (names_no_type(bind, kid_id)) {
            continue;
        }
        uint32_t inner_count = each_type_names(bind, kid_id, names + count, room - count);
        count += inner_count;
        if (!inner_count) {
            names[count++] = type_node_name(bind, kid_id, &leaf, &qualified);
        }
    }
    return count;
}

bool names_composition(Bind *bind, uint32_t node_id, int depth) {
    if (node_id == UINT32_MAX || depth > 8 || node(bind, node_id)->kind == MSF_PARSER_LEAF) {
        return false;
    }

    uint32_t names[2];
    if (each_type_names(bind, node_id, names, 2) > 1) {
        return true;
    }

    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t index = 0; index < cur_node->nkids; index++) {
        if (names_composition(bind, kid(bind, cur_node, index), depth + 1)) {
            return true;
        }
    }
    return false;
}

/* Matches a plain parameter or a bare pack's element conformance requirement. */
static uint32_t requirement_bound(
    Bind *bind,
    uint32_t req_node_id,
    uint32_t scope_id,
    uint32_t subject_name
) {
    const MsfSemaTables *rules = bind->rules;
    const MsfParserNode *req_node = node(bind, req_node_id);
    if (req_node->nkids < 2 || scope_at(bind, req_node_id, UINT32_MAX) != scope_id) {
        return UINT32_MAX;
    }

    bool is_same_type = false;
    for (uint32_t tok_idx = req_node->first; tok_idx < req_node->end && !is_same_type; tok_idx++) {
        is_same_type = spelled_as(bind, &bind->tokens[tok_idx], rules->bounds_unless);
    }
    if (is_same_type) {
        return UINT32_MAX;
    }

    uint32_t subject = bound_subject_name(bind, kid(bind, req_node, 0));
    if (subject == MSF_SEMA_NO_NAME || subject != subject_name) {
        return UINT32_MAX;
    }
    return kid(bind, req_node, req_node->nkids - 1);
}

/*
 * Matches a structural dependent-member conformance requirement
 * (`where V.Scalar: P`, `where Self.Index: P`) by comparing the requirement
 * subject's leaf sequence against `subject`'s root and member chain.
 */
static uint32_t requirement_dependent_bound(
    Bind *bind,
    uint32_t req_node_id,
    uint32_t scope_id,
    MsfSemaTy subject
) {
    const MsfSemaTables *rules = bind->rules;
    const MsfParserNode *req_node = node(bind, req_node_id);
    if (req_node->nkids < 2 || scope_at(bind, req_node_id, UINT32_MAX) != scope_id) {
        return UINT32_MAX;
    }

    for (uint32_t tok_idx = req_node->first; tok_idx < req_node->end; tok_idx++) {
        if (spelled_as(bind, &bind->tokens[tok_idx], rules->bounds_unless)) {
            return UINT32_MAX;
        }
    }

    MsfSemaTy root = ty_none();
    uint32_t members[DEP_MAX_PARTS];
    uint32_t member_count =
        ty_dependent_parts(bind->out->tyargs, subject, &root, members, DEP_MAX_PARTS);
    if (!member_count || root.name == MSF_SEMA_NO_NAME) {
        return UINT32_MAX;
    }

    uint32_t leaves[DEP_MAX_PARTS + 1];
    uint32_t leaf_count = name_leaves(bind, kid(bind, req_node, 0), leaves, DEP_MAX_PARTS + 1);
    if (leaf_count != member_count + 1) {
        if (member_count == 1 && leaf_count == 1 && root.name == self_name(bind)) {
            const MsfLexerToken *token = &bind->tokens[node(bind, leaves[0])->first];
            uint32_t bare_name = msf_names_find(bind->names, bind->src + token->pos, token->len);
            return (bare_name == members[0]) ? kid(bind, req_node, req_node->nkids - 1)
                                             : UINT32_MAX;
        }
        return UINT32_MAX;
    }

    const MsfLexerToken *head_token = &bind->tokens[node(bind, leaves[0])->first];
    uint32_t head_name = msf_names_find(bind->names, bind->src + head_token->pos, head_token->len);
    if (head_name != root.name) {
        return UINT32_MAX;
    }

    for (uint32_t idx = 0; idx < member_count; idx++) {
        const MsfLexerToken *mem_token = &bind->tokens[node(bind, leaves[idx + 1])->first];
        uint32_t mem_name =
            msf_names_find(bind->names, bind->src + mem_token->pos, mem_token->len);
        if (mem_name != members[idx]) {
            return UINT32_MAX;
        }
    }
    return kid(bind, req_node, req_node->nkids - 1);
}

static void collect_bound_names_buf(Bind *bind, uint32_t bound_node, U32Buf *bounds) {
    if (bound_node == UINT32_MAX || names_no_type(bind, bound_node)) {
        return;
    }

    U32Buf named = {0};
    uint32_t named_count = each_type_names_buf(bind, bound_node, &named);
    if (!named_count) {
        uint32_t leaf = UINT32_MAX;
        bool qualified = false;
        uint32_t single = type_node_name(bind, bound_node, &leaf, &qualified);
        u32_buf_push(&named, single, &bind->out->out_of_memory);
        named_count = named.count;
    }

    const uint32_t *named_items = u32_buf_cdata(&named);
    for (uint32_t idx = 0; idx < named_count && !bind->out->out_of_memory; idx++) {
        uint32_t bound = named_items[idx];
        bool seen = false;
        const uint32_t *cur = u32_buf_cdata(bounds);
        for (uint32_t cur_idx = 0; cur_idx < bounds->count && !seen; cur_idx++) {
            seen = (cur[cur_idx] == bound);
        }
        if (!seen) {
            u32_buf_push(bounds, bound, &bind->out->out_of_memory);
        }
    }
    u32_buf_free(&named);
}

static void collect_bound_names(
    Bind *bind,
    uint32_t bound_node,
    uint32_t *bounds,
    uint32_t *count_io,
    uint32_t room
) {
    U32Buf tmp = {0};
    collect_bound_names_buf(bind, bound_node, &tmp);
    const uint32_t *items = u32_buf_cdata(&tmp);
    for (uint32_t idx = 0; idx < tmp.count && *count_io < room; idx++) {
        uint32_t bound = items[idx];
        bool seen = false;
        for (uint32_t cur_idx = 0; cur_idx < *count_io && !seen; cur_idx++) {
            seen = (bounds[cur_idx] == bound);
        }
        if (!seen) {
            bounds[(*count_io)++] = bound;
        }
    }
    u32_buf_free(&tmp);
}

uint32_t where_bounds_buf(Bind *bind, uint32_t scope_id, uint32_t name, U32Buf *bounds) {
    u32_buf_clear(bounds);
    if (!bind->rules->bounds.n || !find_requirements(bind)) {
        return 0;
    }
    for (int32_t idx = chain(&bind->reqs_by_scope, scope_id);
         idx >= 0 && !bind->out->out_of_memory;
         idx = bind->reqs_by_scope.next[idx]) {
        uint32_t bound_node = requirement_bound(bind, bind->reqs[idx], scope_id, name);
        collect_bound_names_buf(bind, bound_node, bounds);
    }
    return bounds->count;
}

uint32_t where_bounds(
    Bind *bind,
    uint32_t scope_id,
    uint32_t name,
    uint32_t *bounds,
    uint32_t room
) {
    if (!bind->rules->bounds.n || !find_requirements(bind)) {
        return 0;
    }
    uint32_t count = 0;
    for (int32_t idx = chain(&bind->reqs_by_scope, scope_id);
         idx >= 0 && count < room;
         idx = bind->reqs_by_scope.next[idx]) {
        uint32_t bound_node = requirement_bound(bind, bind->reqs[idx], scope_id, name);
        collect_bound_names(bind, bound_node, bounds, &count, room);
    }
    return count;
}

uint32_t where_dependent_bounds(
    Bind *bind,
    uint32_t scope_id,
    MsfSemaTy subject,
    uint32_t *bounds,
    uint32_t room
) {
    if (!bind->rules->bounds.n || !find_requirements(bind)) {
        return 0;
    }
    uint32_t count = 0;
    for (int32_t idx = chain(&bind->reqs_by_scope, scope_id);
         idx >= 0 && count < room;
         idx = bind->reqs_by_scope.next[idx]) {
        uint32_t bound_node = requirement_dependent_bound(bind, bind->reqs[idx], scope_id, subject);
        collect_bound_names(bind, bound_node, bounds, &count, room);
    }
    return count;
}

bool bound_suppresses(Bind *bind, uint32_t node_id, MsfSemaList word) {
    if (node_id == UINT32_MAX || node(bind, node_id)->kind == MSF_PARSER_LEAF) {
        return false;
    }

    const MsfParserNode *cur_node = node(bind, node_id);
    if (names_no_type(bind, node_id)) {
        uint32_t last_kid = kid(bind, cur_node, cur_node->nkids - 1);
        const MsfLexerToken *token = &bind->tokens[node(bind, last_kid)->first];
        return node(bind, last_kid)->kind == MSF_PARSER_LEAF &&
               text_spelled_in(bind, word, bind->src + token->pos, token->len);
    }

    const MsfSemaTypeOf *rule = type_rule(bind, node_id);
    for (uint32_t idx = 0; rule && rule->how == MSF_SEMA_TYPE_EACH && idx < cur_node->nkids; idx++) {
        if (bound_suppresses(bind, kid(bind, cur_node, idx), word)) {
            return true;
        }
    }
    return false;
}

bool where_suppresses(Bind *bind, uint32_t scope_id, uint32_t name, MsfSemaList word) {
    if (!bind->rules->bounds.n || !find_requirements(bind)) {
        return false;
    }
    for (uint32_t idx = 0; idx < bind->nreqs; idx++) {
        uint32_t bound_node = requirement_bound(bind, bind->reqs[idx], scope_id, name);
        if (bound_suppresses(bind, bound_node, word)) {
            return true;
        }
    }
    return false;
}

uint32_t where_bound(Bind *bind, uint32_t scope_id, uint32_t name) {
    uint32_t bounds[2];
    return (where_bounds(bind, scope_id, name, bounds, 2) == 1) ? bounds[0] : MSF_SEMA_NO_NAME;
}

/* ============================================================================
 * STRUCTURAL TUPLE TYPE CONSTRUCTION
 * ============================================================================ */

MsfSemaTy tuple_ty(
    Bind *bind,
    const Chains *chains,
    uint32_t node_id,
    const MsfSemaTupleOf *rule,
    bool elements_are_types,
    int depth
) {
    U32Buf values = {0};
    U32Buf labels = {0};
    uint32_t count = tuple_elements(bind, node(bind, node_id), rule, &values, &labels);
    if (bind->out->out_of_memory) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return ty_none();
    }
    if (count == 0) {
        MsfSemaTy empty = ty_plain(MSF_SEMA_TY_TUPLE, tuple_labels_name(bind, NULL, 0));
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return (empty.name == MSF_SEMA_NO_NAME) ? ty_none() : empty;
    }

    TyBuf args = {0};
    if (!ty_buf_reserve(&args, count, &bind->out->out_of_memory)) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return ty_none();
    }

    const uint32_t *val_items = u32_buf_cdata(&values);
    const uint32_t *lbl_items = u32_buf_cdata(&labels);
    MsfSemaTy *arg_items = ty_buf_data(&args);
    bool any_guess = false;
    uint32_t metatype_count = 0;

    for (uint32_t idx = 0; idx < count; idx++) {
        if (val_items[idx] == UINT32_MAX) {
            u32_buf_free(&values);
            u32_buf_free(&labels);
            ty_buf_free(&args);
            return ty_none();
        }
        arg_items[idx] = elements_are_types
                             ? type_node_ty(bind, chains, val_items[idx], depth + 1)
                             : solved_ty(bind, val_items[idx]);
        if (!ty_is_resolved(arg_items[idx])) {
            u32_buf_free(&values);
            u32_buf_free(&labels);
            ty_buf_free(&args);
            return ty_none();
        }
        any_guess |= arg_items[idx].guess;
        if (!elements_are_types && arg_items[idx].kind == MSF_SEMA_TY_METATYPE &&
            arg_items[idx].nargs == 1) {
            metatype_count++;
            arg_items[idx] = bind->out->tyargs[arg_items[idx].args];
        }
    }

    if (metatype_count && metatype_count != count) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        ty_buf_free(&args);
        return ty_none();
    }

    if (count == 1 &&
        arg_items[0].kind != MSF_SEMA_TY_PACK_EXPANSION &&
        !arg_items[0].pack &&
        (lbl_items[0] == UINT32_MAX || elements_are_types)) {
        MsfSemaTy single = arg_items[0];
        if (metatype_count) {
            single = ty_wrap_metatype(bind, single, MSF_SEMA_METATYPE_TYPE);
        }
        u32_buf_free(&values);
        u32_buf_free(&labels);
        ty_buf_free(&args);
        return single;
    }

    MsfSemaTy tuple = ty_plain(MSF_SEMA_TY_TUPLE, tuple_labels_name(bind, lbl_items, count));
    if (tuple.name == MSF_SEMA_NO_NAME) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        ty_buf_free(&args);
        return ty_none();
    }

    tuple.guess = any_guess;
    bool stored = set_args(bind, &tuple, arg_items, count);
    u32_buf_free(&values);
    u32_buf_free(&labels);
    ty_buf_free(&args);
    if (!stored) {
        return ty_none();
    }
    if (metatype_count) {
        tuple = ty_wrap_metatype(bind, tuple, MSF_SEMA_METATYPE_TYPE);
    }
    return tuple;
}
