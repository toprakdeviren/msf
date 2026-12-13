/*
 * written.c — `MsfSemaTy` arena constructors, literal defaults, leaf & qualified types.
 *
 * Owns core `MsfSemaTy` arena construction (`set_args`, `ty_wrap_*`,
 * `ty_make_*`), generic parameter identity (`populate_param_identity`), literal
 * default types (`literal_of`, `written_ty`), leaf type resolution
 * (`type_leaf_ty`), and left-to-right qualified type resolution (`qualified_ty`).
 *
 * Invariants:
 *   - Distinguishes module-qualified nominals (`Swift.Range`), nested nominals
 *     (`Outer.Inner`), and dependent associated-type chains
 *     (`Base.Element.Index` -> `MSF_SEMA_TY_DEPENDENT_MEMBER`) structurally
 *     left-to-right.
 */

#include "internal.h"

/* ============================================================================
 * ARENA & STRUCTURAL TYPE CONSTRUCTORS
 * ============================================================================ */

bool set_args(Bind *bind, MsfSemaTy *type, const MsfSemaTy *args, uint32_t count) {
    MsfSemaResult *out = bind->out;
    uint32_t start = (uint32_t)out->ntyargs;
    type->nargs = 0;
    for (uint32_t idx = 0; idx < count; idx++) {
        PUSH(out, out->tyargs, out->ntyargs, out->tyargs_cap, args[idx]);
        if (out->out_of_memory) {
            return false;
        }
    }
    type->args = start;
    type->nargs = count;
    return true;
}

MsfSemaTy ty_wrap_optional(Bind *bind, MsfSemaTy inner, bool iuo, bool explicit_opt) {
    if (inner.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }
    bool calls = inner.calls;
    inner.calls = false;
    inner.param_flags = 0;

    MsfSemaTy wrapped = ty_plain(MSF_SEMA_TY_OPTIONAL, MSF_SEMA_NO_NAME);
    wrapped.iuo = iuo;
    wrapped.explicit_optional = explicit_opt;
    wrapped.guess = inner.guess;
    wrapped.calls = calls;
    return set_args(bind, &wrapped, &inner, 1) ? wrapped : ty_none();
}

MsfSemaTy ty_wrap_optionals(Bind *bind, MsfSemaTy inner, uint32_t count, bool outer_iuo) {
    for (uint32_t idx = 0; idx < count && inner.kind != MSF_SEMA_TY_NONE; idx++) {
        inner = ty_wrap_optional(bind, inner, idx + 1 == count && outer_iuo, false);
    }
    return inner;
}

MsfSemaTy ty_unwrap_optional_once(const Bind *bind, MsfSemaTy type) {
    if (type.kind != MSF_SEMA_TY_OPTIONAL || type.nargs != 1) {
        return type;
    }
    MsfSemaTy inner = bind->out->tyargs[type.args];
    inner.calls |= type.calls;
    inner.guess |= type.guess;
    return inner;
}

MsfSemaTy ty_wrap_metatype(Bind *bind, MsfSemaTy inner, uint8_t metatype_kind) {
    if (!ty_is_resolved(inner) || inner.calls) {
        return ty_none();
    }
    inner.param_flags = 0;

    MsfSemaTy wrapped = ty_plain(MSF_SEMA_TY_METATYPE, MSF_SEMA_NO_NAME);
    wrapped.metatype_kind = metatype_kind;
    wrapped.guess = inner.guess;
    return set_args(bind, &wrapped, &inner, 1) ? wrapped : ty_none();
}

MsfSemaTy ty_wrap_opaque(Bind *bind, MsfSemaTy constraint, uint32_t hidden_by) {
    if (!ty_is_resolved(constraint) || constraint.calls) {
        return ty_none();
    }
    constraint.param_flags = 0;

    MsfSemaTy wrapped = ty_plain(MSF_SEMA_TY_OPAQUE, MSF_SEMA_NO_NAME);
    wrapped.hidden_by = hidden_by;
    wrapped.guess = constraint.guess;
    return set_args(bind, &wrapped, &constraint, 1) ? wrapped : ty_none();
}

MsfSemaTy ty_wrap_pack_expansion(Bind *bind, MsfSemaTy pattern) {
    if (!ty_is_resolved(pattern) || pattern.calls) {
        return ty_none();
    }
    pattern.param_flags = 0;

    MsfSemaTy wrapped = ty_plain(MSF_SEMA_TY_PACK_EXPANSION, MSF_SEMA_NO_NAME);
    wrapped.pack = true;
    wrapped.guess = pattern.guess;
    return set_args(bind, &wrapped, &pattern, 1) ? wrapped : ty_none();
}

MsfSemaTy ty_make_existential(
    Bind *bind,
    const MsfSemaTy *members,
    uint32_t member_count,
    uint32_t builtin_name
) {
    if (member_count == 0) {
        return (builtin_name == MSF_SEMA_NO_NAME)
                   ? ty_none()
                   : ty_plain(MSF_SEMA_TY_EXISTENTIAL, builtin_name);
    }

    TyBuf flat = {0};
    bool any_guess = false;
    for (uint32_t idx = 0; idx < member_count; idx++) {
        MsfSemaTy member = members[idx];
        if (!ty_is_resolved(member) || member.calls) {
            ty_buf_free(&flat);
            return ty_none();
        }
        any_guess |= member.guess;
        if (member.kind == MSF_SEMA_TY_EXISTENTIAL && member.nargs > 0) {
            for (uint32_t sub_idx = 0; sub_idx < member.nargs; sub_idx++) {
                MsfSemaTy sub = bind->out->tyargs[member.args + sub_idx];
                sub.param_flags = 0;
                if (!ty_buf_push(&flat, sub, &bind->out->out_of_memory)) {
                    ty_buf_free(&flat);
                    return ty_none();
                }
            }
        } else {
            member.param_flags = 0;
            if (!ty_buf_push(&flat, member, &bind->out->out_of_memory)) {
                ty_buf_free(&flat);
                return ty_none();
            }
        }
    }

    uint32_t count = flat.count;
    const MsfSemaTy *items = ty_buf_cdata(&flat);
    uint32_t ex_name = (count == 1) ? items[0].name : MSF_SEMA_NO_NAME;
    MsfSemaTy ex = ty_plain(MSF_SEMA_TY_EXISTENTIAL, ex_name);
    ex.guess = any_guess;
    bool stored = set_args(bind, &ex, items, count);
    ty_buf_free(&flat);
    return stored ? ex : ty_none();
}

MsfSemaTy ty_make_dependent(
    Bind *bind,
    MsfSemaTy base,
    uint32_t member,
    uint32_t bound,
    uint32_t assoc_protocol,
    uint32_t assoc_decl
) {
    if (!ty_is_resolved(base) || member == MSF_SEMA_NO_NAME || member == UINT32_MAX) {
        return ty_none();
    }
    base.param_flags = 0;
    base.calls = false;

    MsfSemaTy dep = ty_plain(MSF_SEMA_TY_DEPENDENT_MEMBER, member);
    dep.bound = bound;
    dep.assoc_protocol = assoc_protocol;
    dep.assoc_decl = assoc_decl;
    dep.guess = base.guess;
    return set_args(bind, &dep, &base, 1) ? dep : ty_none();
}

MsfSemaTy ty_dependent_chain(
    Bind *bind,
    MsfSemaTy root,
    const uint32_t *members,
    uint32_t member_count
) {
    MsfSemaTy cur = root;
    for (uint32_t idx = 0; idx < member_count && cur.kind != MSF_SEMA_TY_NONE; idx++) {
        cur = ty_make_dependent(bind, cur, members[idx], MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME, 0);
    }
    return cur;
}

uint32_t ty_dependent_parts(
    const MsfSemaTy *tyargs,
    MsfSemaTy type,
    MsfSemaTy *root_out,
    uint32_t *members,
    uint32_t room
) {
    if (!tyargs || type.kind != MSF_SEMA_TY_DEPENDENT_MEMBER || type.nargs != 1) {
        if (root_out) {
            *root_out = type;
        }
        return 0;
    }

    uint32_t reversed[DEP_MAX_PARTS];
    uint32_t count = 0;
    MsfSemaTy cur = type;
    while (cur.kind == MSF_SEMA_TY_DEPENDENT_MEMBER && cur.nargs == 1 && count < DEP_MAX_PARTS) {
        reversed[count++] = cur.name;
        cur = tyargs[cur.args];
    }
    if (cur.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        if (root_out) {
            *root_out = ty_none();
        }
        return 0;
    }
    if (root_out) {
        *root_out = cur;
    }

    uint32_t copy_count = (count < room) ? count : room;
    for (uint32_t idx = 0; members && idx < copy_count; idx++) {
        members[idx] = reversed[count - 1 - idx];
    }
    return count;
}

bool ty_same_dependent_path(
    const MsfSemaTy *left_args,
    MsfSemaTy left,
    const MsfSemaTy *right_args,
    MsfSemaTy right
) {
    MsfSemaTy left_root = ty_none();
    MsfSemaTy right_root = ty_none();
    uint32_t left_members[DEP_MAX_PARTS];
    uint32_t right_members[DEP_MAX_PARTS];
    uint32_t left_count =
        ty_dependent_parts(left_args, left, &left_root, left_members, DEP_MAX_PARTS);
    uint32_t right_count =
        ty_dependent_parts(right_args, right, &right_root, right_members, DEP_MAX_PARTS);

    if (left_count == 0 || left_count != right_count ||
        left_root.kind != right_root.kind || left_root.name != right_root.name) {
        return false;
    }
    if (left_root.kind == MSF_SEMA_TY_GENERIC_PARAM &&
        left_root.param_scope && right_root.param_scope &&
        left_root.param_scope != right_root.param_scope) {
        return false;
    }
    for (uint32_t idx = 0; idx < left_count; idx++) {
        if (left_members[idx] != right_members[idx]) {
            return false;
        }
    }
    return true;
}

void populate_param_identity(const Bind *bind, uint32_t param_decl, MsfSemaTy *type) {
    const MsfSemaResult *out = bind->out;
    if (param_decl >= out->ndecls || !out->decls[param_decl].parameter) {
        return;
    }

    const MsfDecl *decl = &out->decls[param_decl];
    type->param_scope = decl->scope + 1;
    type->implicit_some = (decl->implicit && decl->typed_node != UINT32_MAX);

    if (!decl->implicit && decl->node < bind->tree->nnodes) {
        uint32_t parent_id = bind->parent[decl->node];
        if (parent_id != UINT32_MAX) {
            const MsfSemaTypeOf *rule = type_rule((Bind *)bind, parent_id);
            const MsfParserNode *parent_node = node(bind, parent_id);
            for (uint32_t idx = 0; rule && rule->pack.n && idx < parent_node->nkids; idx++) {
                uint32_t kid_id = kid(bind, parent_node, idx);
                if (word_leaf(bind, kid_id) &&
                    spelled_as(bind, &bind->tokens[node(bind, kid_id)->first], rule->pack)) {
                    type->pack = true;
                }
            }
        }
    }

    const FileDecls *decls_by_scope = file_decls((Bind *)bind);
    uint16_t ordinal = 0;
    for (int32_t decl_id = decls_by_scope ? chain(&decls_by_scope->by_scope, decl->scope) : -1;
         decl_id >= 0;
         decl_id = decls_by_scope->by_scope.next[decl_id]) {
        if ((uint32_t)decl_id < param_decl && out->decls[decl_id].parameter) {
            ordinal++;
        }
    }
    type->param_index = ordinal;

    uint16_t generic_scopes = 0;
    for (int32_t scope = out->scopes[decl->scope].parent;
         scope >= 0 && (size_t)scope < out->nscopes;
         scope = out->scopes[scope].parent) {
        bool has_param = false;
        const ScopeKept *kept =
            (scope < (int32_t)bind->scope_kept.n) ? &bind->scope_kept.v[scope] : NULL;
        if (kept && kept->type_around >= 0 && out->types[kept->type_around].nparams > 0) {
            has_param = true;
        }
        for (int32_t decl_id = (!has_param && decls_by_scope)
                                   ? chain(&decls_by_scope->by_scope, (uint32_t)scope)
                                   : -1;
             !has_param && decl_id >= 0;
             decl_id = decls_by_scope->by_scope.next[decl_id]) {
            if (out->decls[decl_id].parameter) {
                has_param = true;
            }
        }
        if (has_param) {
            generic_scopes++;
        }
    }
    type->param_depth = generic_scopes;
}

/* ============================================================================
 * LITERAL DEFAULTS & WRITTEN HELPERS
 * ============================================================================ */

static bool has_token_kid(const Bind *bind, const MsfParserNode *parent_node, int32_t token_kind) {
    for (uint32_t idx = 0; idx < parent_node->nkids; idx++) {
        const MsfParserNode *kid_node = node(bind, kid(bind, parent_node, idx));
        if (kid_node->kind == MSF_PARSER_LEAF &&
            bind->tokens[kid_node->first].kind == (uint16_t)token_kind) {
            return true;
        }
    }
    return false;
}

static bool has_spelled_kid(const Bind *bind, const MsfParserNode *parent_node, MsfSemaList list) {
    for (uint32_t idx = 0; idx < parent_node->nkids; idx++) {
        const MsfParserNode *kid_node = node(bind, kid(bind, parent_node, idx));
        if (kid_node->kind == MSF_PARSER_LEAF &&
            spelled_as(bind, &bind->tokens[kid_node->first], list)) {
            return true;
        }
    }
    return false;
}

int32_t literal_of(const Bind *bind, uint32_t node_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind == MSF_PARSER_LEAF) {
        uint16_t tok_kind = bind->tokens[cur_node->first].kind;
        for (int32_t idx = msf_sema_chain_first(&bind->rules->by_literal_token, tok_kind);
             idx >= 0;
             idx = bind->rules->by_literal_token.next[idx]) {
            const MsfSemaLiteral *lit = &bind->rules->literals[idx];
            if (!lit->spelled.n || spelled_as(bind, &bind->tokens[cur_node->first], lit->spelled)) {
                return idx;
            }
        }
        return -1;
    }

    for (int32_t idx = msf_sema_chain_first(&bind->rules->by_literal_node, cur_node->kind);
         idx >= 0;
         idx = bind->rules->by_literal_node.next[idx]) {
        const MsfSemaLiteral *lit = &bind->rules->literals[idx];
        if ((lit->with < 0 || has_kid_of_kind(bind, cur_node, lit->with)) &&
            (lit->with_token < 0 || has_token_kid(bind, cur_node, lit->with_token)) &&
            (!lit->spelled.n || has_spelled_kid(bind, cur_node, lit->spelled))) {
            return idx;
        }
    }
    return -1;
}

MsfSemaTy value_named_id(Bind *bind, uint32_t name) {
    if (name == MSF_SEMA_NO_NAME) {
        return ty_none();
    }
    return named_ty(bind, MSF_SEMA_TY_NOMINAL, name);
}

typedef struct {
    U32Buf labels;
    U32Buf maybe;
    bool failed;
} Captured;

enum {
    CAPTURE_DEPTH = 64
};

static void collect_captures(
    Bind *bind,
    const MsfSemaLiteral *rule,
    uint32_t node_id,
    bool maybe,
    int depth,
    Captured *found
) {
    if (found->failed || bind->out->out_of_memory) {
        return;
    }
    const MsfParserNode *cur_node = node(bind, node_id);
    if (depth > CAPTURE_DEPTH) {
        found->failed = true;
        return;
    }
    if (cur_node->kind == MSF_PARSER_LEAF) {
        return;
    }

    maybe = maybe || selects(bind, rule->capture_maybe, cur_node->kind);
    if (cur_node->kind == rule->capture) {
        if (rule->capture_closed && kid_in(bind, cur_node, rule->capture_closed) == UINT32_MAX) {
            found->failed = true;
            return;
        }
        uint32_t label = rule->capture_label ? kid_in(bind, cur_node, rule->capture_label)
                                             : UINT32_MAX;
        if (!u32_buf_push(&found->labels, label, &bind->out->out_of_memory) ||
            !u32_buf_push(&found->maybe, maybe ? 1u : 0u, &bind->out->out_of_memory)) {
            found->failed = true;
            return;
        }
    }

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        collect_captures(bind, rule, kid(bind, cur_node, idx), maybe, depth + 1, found);
    }
}

static MsfSemaTy literal_argument(Bind *bind, int32_t lit_idx, uint32_t node_id) {
    const MsfSemaLiteral *rule = &bind->rules->literals[lit_idx];
    MsfSemaTy plain = value_named_vocab(bind, bind->rules->literal_of_vocab[lit_idx]);
    if (rule->capture < 0 || plain.kind == MSF_SEMA_TY_NONE) {
        return plain;
    }

    Captured found = {0};
    collect_captures(bind, rule, node_id, false, 0, &found);
    uint32_t count = found.labels.count;
    if (found.failed || bind->out->out_of_memory) {
        u32_buf_free(&found.labels);
        u32_buf_free(&found.maybe);
        return ty_none();
    }
    if (count == 0) {
        u32_buf_free(&found.labels);
        u32_buf_free(&found.maybe);
        return plain;
    }

    U32Buf labels = {0};
    TyBuf elements = {0};
    if (!u32_buf_reserve(&labels, count + 1, &bind->out->out_of_memory) ||
        !ty_buf_reserve(&elements, count + 1, &bind->out->out_of_memory)) {
        u32_buf_free(&found.labels);
        u32_buf_free(&found.maybe);
        u32_buf_free(&labels);
        ty_buf_free(&elements);
        return ty_none();
    }

    uint32_t *lbl_items = u32_buf_data(&labels);
    MsfSemaTy *elem_items = ty_buf_data(&elements);
    const uint32_t *found_labels = u32_buf_cdata(&found.labels);
    const uint32_t *found_maybe = u32_buf_cdata(&found.maybe);
    lbl_items[0] = UINT32_MAX;
    elem_items[0] = plain;
    for (uint32_t idx = 0; idx < count; idx++) {
        lbl_items[idx + 1] = found_labels[idx];
        elem_items[idx + 1] = found_maybe[idx]
                                  ? ty_wrap_optional(bind, plain, false, false)
                                  : plain;
    }

    MsfSemaTy tuple = ty_plain(MSF_SEMA_TY_TUPLE, tuple_labels_name(bind, lbl_items, count + 1));
    bool stored = tuple.name != UINT32_MAX &&
                  !bind->out->out_of_memory &&
                  set_args(bind, &tuple, elem_items, count + 1);
    if (tuple.name == UINT32_MAX) {
        bind->out->out_of_memory = true;
    }

    u32_buf_free(&found.labels);
    u32_buf_free(&found.maybe);
    u32_buf_free(&labels);
    ty_buf_free(&elements);
    return stored ? tuple : ty_none();
}

MsfSemaTy written_ty(Bind *bind, uint32_t node_id) {
    int32_t lit_idx = literal_of(bind, node_id);
    const MsfSemaLiteral *lit = (lit_idx >= 0) ? &bind->rules->literals[lit_idx] : NULL;
    if (lit && lit->nof) {
        MsfSemaTy head = value_named_vocab(bind, bind->rules->literal_text_vocab[lit_idx]);
        MsfSemaTy arg = literal_argument(bind, lit_idx, node_id);
        if (head.kind == MSF_SEMA_TY_NONE || arg.kind == MSF_SEMA_TY_NONE ||
            !set_args(bind, &head, &arg, 1)) {
            return ty_none();
        }
        return head;
    }
    if (lit_idx >= 0) {
        return value_named_vocab(bind, bind->rules->literal_text_vocab[lit_idx]);
    }

    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind != MSF_PARSER_LEAF || !bind->rules->spelled.n ||
        !spelled_as(bind, &bind->tokens[cur_node->first], bind->rules->spelled)) {
        return ty_none();
    }
    return value_named_vocab(bind, bind->rules->vocab_spelled_text);
}

MsfSemaTy as_typed(Bind *bind, const MsfSemaTyped *rule, MsfSemaTy type) {
    if (type.kind == MSF_SEMA_TY_NONE) {
        return type;
    }
    if (rule->unwraps) {
        type = ty_unwrap_optional_once(bind, type);
    }
    type.calls |= rule->calls;
    return type;
}

bool through_optional(const Bind *bind, uint32_t node_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (!bind->rules->through_optional.n ||
        !node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_THROUGH_OPT)) {
        return false;
    }
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, kid_id) &&
            spelled_as(
                bind,
                &bind->tokens[node(bind, kid_id)->first],
                bind->rules->through_optional
            )) {
            return true;
        }
    }
    return false;
}

uint32_t through_kid(const Bind *bind, uint32_t node_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (!node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_THROUGH)) {
        return UINT32_MAX;
    }

    uint32_t found = UINT32_MAX;
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, kid_id)) {
            continue;
        }
        if (found != UINT32_MAX) {
            return UINT32_MAX;
        }
        found = kid_id;
    }

    const MsfSemaTupleOf *tuple = (found == UINT32_MAX) ? NULL : tuple_rule(bind, cur_node->kind);
    if (tuple) {
        U32Buf values = {0};
        U32Buf labels = {0};
        uint32_t count = tuple_elements((Bind *)bind, cur_node, tuple, &values, &labels);
        bool labeled_single = (count == 1 && u32_buf_cdata(&labels)[0] != UINT32_MAX);
        u32_buf_free(&values);
        u32_buf_free(&labels);
        if (labeled_single ||
            node_has_kind_flag(bind, node(bind, found)->kind, MSF_SEMA_NK_THROUGH_PACK_EXP)) {
            return UINT32_MAX;
        }
    }
    return found;
}

/* ============================================================================
 * CONTEXTUAL SELF & LEAF TYPE RESOLUTION
 * ============================================================================ */

MsfSemaTy contextual_self_ty(Bind *bind, uint32_t scope_id) {
    MsfSemaTy around = enclosing_ty(bind, scope_id);
    if (around.kind != MSF_SEMA_TY_NOMINAL) {
        return ty_none();
    }

    uint32_t self_id = self_name(bind);
    if (type_is_protocol(bind, around.name)) {
        return (self_id == MSF_SEMA_NO_NAME) ? around : ty_protocol_self(self_id, around.name);
    }
    if (bind->nuniverse && dynamic_self(bind, around.name) && self_id != MSF_SEMA_NO_NAME) {
        return ty_dynamic_self(self_id, around.name);
    }
    if (!bind->nuniverse && self_id != MSF_SEMA_NO_NAME) {
        for (size_t idx = 0; idx < bind->out->ntypes; idx++) {
            const MsfSemaType *type = &bind->out->types[idx];
            if (!type->extends && type->name == around.name &&
                type->kind != MSF_SEMA_NO_NAME && dynamic_self_kind(bind, type->kind)) {
                return ty_dynamic_self(self_id, around.name);
            }
        }
    }
    return self_of_protocol(bind, around);
}

static Protocols protocols_of_owner(
    Bind *bind,
    const Chains *chains,
    int32_t from_scope,
    MsfSemaTy owner_type
) {
    Protocols found = {.n = 0};
    if (owner_type.bound != MSF_SEMA_NO_NAME) {
        found.names[found.n++] = owner_type.bound;
    }
    if (from_scope >= 0 && found.n < 8) {
        uint32_t bounds[8];
        uint32_t count =
            generic_env_bounds_for_ty(bind, chains, from_scope, owner_type, bounds, 8, NULL);
        for (uint32_t idx = 0; idx < count && found.n < 8; idx++) {
            if (bounds[idx] != MSF_SEMA_NO_NAME) {
                bool seen = false;
                for (uint32_t cur = 0; cur < found.n && !seen; cur++) {
                    seen = (found.names[cur] == bounds[idx]);
                }
                if (!seen) {
                    found.names[found.n++] = bounds[idx];
                }
            }
        }
    }
    return found;
}

bool has_parameter(const Bind *bind, MsfSemaTy type, int depth) {
    if (ty_is_parameter_like(type) || depth > 12) {
        return true;
    }
    for (uint32_t idx = 0; idx < type.nargs; idx++) {
        if (has_parameter(bind, bind->out->tyargs[type.args + idx], depth + 1)) {
            return true;
        }
    }
    return false;
}

MsfSemaTy alias_function_ty(Bind *bind, const Chains *chains, uint32_t name) {
    for (size_t idx = 0; idx < bind->out->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &bind->out->aliases[idx];
        if (alias->name != name || alias->nested || alias->node == UINT32_MAX) {
            continue;
        }
        MsfSemaTy written = type_node_ty(bind, chains, alias->node, 1);
        if (written.kind == MSF_SEMA_TY_FUNCTION && !written.guess &&
            !has_parameter(bind, written, 0)) {
            return written;
        }
        return ty_none();
    }
    return ty_none();
}

static uint32_t alias_named(Bind *bind, const Chains *chains, uint32_t target, int depth) {
    if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target)) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfSemaTypeAlias *alias = file_decl_alias(bind->out, target, false);
    if (!alias || alias->node == UINT32_MAX) {
        return MSF_SEMA_NO_NAME;
    }
    MsfSemaTy written = type_node_ty(bind, chains, alias->node, depth + 1);
    return (written.kind == MSF_SEMA_TY_NOMINAL && !written.nargs) ? written.name
                                                                   : MSF_SEMA_NO_NAME;
}

static MsfSemaTy alias_structured(Bind *bind, const Chains *chains, uint32_t target, int depth) {
    if (target == MSF_SEMA_OUTSIDE || target_has_own_params(bind, target)) {
        return ty_none();
    }
    const MsfSemaTypeAlias *alias =
        msf_sema_is_place(target) ? NULL : file_decl_alias(bind->out, target, true);
    MsfSemaTy written =
        msf_sema_is_place(target)
            ? alias_written_of(bind, target)
            : ((alias && alias->node != UINT32_MAX)
                   ? type_node_ty(bind, chains, alias->node, depth + 1)
                   : ty_none());

    bool structured = (written.kind == MSF_SEMA_TY_TUPLE && written.nargs > 0) ||
                      (written.kind == MSF_SEMA_TY_NOMINAL && written.nargs > 0) ||
                      (written.kind == MSF_SEMA_TY_EXISTENTIAL && written.nargs > 1) ||
                      written.kind == MSF_SEMA_TY_DEPENDENT_MEMBER;
    return structured ? written : ty_none();
}

static MsfSemaTy unwrap_declared_type_summary(const Bind *bind, MsfSemaTy summary) {
    if (summary.kind == MSF_SEMA_TY_METATYPE && summary.nargs == 1 && !summary.calls) {
        return bind->out->tyargs[summary.args];
    }
    return summary;
}

MsfSemaTy type_leaf_ty(Bind *bind, const Chains *chains, uint32_t node_id, int depth) {
    uint32_t name = MSF_SEMA_NO_NAME;
    if (!name_leaf(bind, node_id, &name)) {
        return ty_none();
    }

    MsfSemaTy type = named_ty(bind, MSF_SEMA_TY_NOMINAL, name);
    MsfSemaRef ref;
    if (!chains || !ref_at(bind, node(bind, node_id)->first, &ref)) {
        return type;
    }

    if (name == self_name(bind)) {
        MsfSemaTy self_ty = contextual_self_ty(bind, ref.scope);
        if (self_ty.kind == MSF_SEMA_TY_GENERIC_PARAM ||
            self_ty.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
            return self_ty;
        }
    }

    uint32_t chosen_idx = UINT32_MAX;
    for (uint32_t idx = 0; idx < ref.count; idx++) {
        uint32_t target = bind->out->targets[ref.first + idx];
        if (target == MSF_SEMA_OUTSIDE) {
            continue;
        }
        bool is_param = msf_sema_is_place(target)
                            ? generic_target(bind, target)
                            : bind->out->decls[target].parameter;
        if (is_param) {
            chosen_idx = idx;
            break;
        }
        if (chosen_idx == UINT32_MAX) {
            chosen_idx = idx;
        }
    }

    if (chosen_idx != UINT32_MAX) {
        uint32_t target = bind->out->targets[ref.first + chosen_idx];
        MsfSemaTy raw = ty_of_target(bind, chains, target, depth + 1);
        MsfSemaTy named = unwrap_declared_type_summary(bind, raw);
        bool is_param = msf_sema_is_place(target)
                            ? generic_target(bind, target)
                            : bind->out->decls[target].parameter;

        if (is_param) {
            uint32_t bound = MSF_SEMA_NO_NAME;
            if (named.kind == MSF_SEMA_TY_GENERIC_PARAM) {
                bound = named.bound;
            } else if ((named.kind == MSF_SEMA_TY_NOMINAL ||
                        named.kind == MSF_SEMA_TY_EXISTENTIAL) &&
                       !raw.calls && named.name != name) {
                bound = named.name;
            }
            if (bound == MSF_SEMA_NO_NAME && !msf_sema_is_place(target)) {
                bound = where_bound(bind, bind->out->decls[target].scope, name);
            }
            type = ty_generic_param(name, bound);
            if (!msf_sema_is_place(target)) {
                populate_param_identity(bind, target, &type);
            }
        } else if (!raw.calls && ty_is_resolved(named)) {
            uint32_t aliased = aliased_of(bind, target);
            if (aliased == MSF_SEMA_NO_NAME) {
                aliased = alias_named(bind, chains, target, depth);
            }
            if (aliased == MSF_SEMA_NO_NAME) {
                MsfSemaTy structured = alias_structured(bind, chains, target, depth);
                if (structured.kind != MSF_SEMA_TY_NONE) {
                    uint32_t shown = alias_written_name(bind, target, named.name);
                    if (shown != MSF_SEMA_NO_NAME) {
                        structured.written = shown + 1;
                    }
                    return upgrade_protocol_value(bind, structured);
                }
            }

            if (aliased != MSF_SEMA_NO_NAME) {
                uint32_t shown = alias_written_name(bind, target, named.name);
                type = named_ty(bind, MSF_SEMA_TY_NOMINAL, aliased);
                if (shown != MSF_SEMA_NO_NAME && shown != aliased) {
                    type.written = shown + 1;
                }
            } else if (named.kind == MSF_SEMA_TY_NOMINAL ||
                       named.kind == MSF_SEMA_TY_EXISTENTIAL) {
                type = named;
                if (type.kind == MSF_SEMA_TY_NOMINAL && !type.nargs &&
                    !type_is_protocol(bind, type.name)) {
                    bool explicit_args = false;
                    for (uint32_t anc = bind->parent[node_id], step = 0;
                         anc != UINT32_MAX && step < 2;
                         anc = bind->parent[anc], step++) {
                        const MsfSemaTypeOf *anc_rule = type_rule(bind, anc);
                        if (!anc_rule) {
                            break;
                        }
                        if (type_kids(bind, node(bind, anc), anc_rule).arguments != UINT32_MAX) {
                            explicit_args = true;
                            break;
                        }
                    }
                    if (!explicit_args) {
                        for (int32_t scope = (int32_t)ref.scope;
                             scope >= 0;
                             scope = bind->out->scopes[scope].parent) {
                            MsfSemaTy enc = enclosing_ty(bind, (uint32_t)scope);
                            if (enc.kind == MSF_SEMA_TY_NOMINAL && enc.name == type.name) {
                                type = self_of_protocol(bind, type);
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    bool all_members = ref.count > 0;
    for (uint32_t idx = 0; idx < ref.count && all_members; idx++) {
        uint32_t target = bind->out->targets[ref.first + idx];
        all_members = member_target(bind, target) || target == MSF_SEMA_OUTSIDE;
    }
    if (all_members &&
        (type.kind == MSF_SEMA_TY_NOMINAL || type.kind == MSF_SEMA_TY_GENERIC_PARAM)) {
        MsfSemaTy self_ty = self_of_protocol(bind, enclosing_ty(bind, ref.scope));
        if (self_ty.kind == MSF_SEMA_TY_GENERIC_PARAM) {
            Protocols protocols = protocols_of_owner(bind, chains, (int32_t)ref.scope, self_ty);
            type = dependent(bind, chains, self_ty, &protocols, type, 0);
        }
    }
    return upgrade_protocol_value(bind, type);
}

/* ============================================================================
 * POSTFIX TYPE SUFFIXES & QUALIFIED TYPE RESOLUTION
 * ============================================================================ */

static bool metatype_kid_is_protocol(const Bind *bind, uint32_t meta_kid) {
    if (bind->rules->metatype_words.n < 2) {
        return false;
    }
    const MsfParserNode *meta_node = node(bind, meta_kid);
    for (uint32_t idx = 0; idx < meta_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, meta_node, idx);
        if (node(bind, kid_id)->kind == MSF_PARSER_LEAF &&
            token_is_protocol_metatype(bind, &bind->tokens[node(bind, kid_id)->first])) {
            return true;
        }
    }
    return false;
}

static void push_suffix(TypeKids *kids, uint8_t suffix) {
    if (kids->nsuffixes < TYPE_SUFFIX_CAP) {
        kids->suffixes[kids->nsuffixes++] = suffix;
    } else {
        kids->suffix_overflow = true;
    }
}

TypeKids type_kids(const Bind *bind, const MsfParserNode *type_node, const MsfSemaTypeOf *rule) {
    TypeKids kids = {
        .first = UINT32_MAX,
        .last = UINT32_MAX,
        .arguments = UINT32_MAX,
    };
    for (uint32_t idx = 0; idx < type_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, type_node, idx);
        int16_t kid_kind = node(bind, kid_id)->kind;
        if (node_has_kind_flag(bind, kid_kind, MSF_SEMA_NK_METATYPE)) {
            uint8_t meta_sfx = metatype_kid_is_protocol(bind, kid_id)
                                   ? TYPE_SUFFIX_META_PROTOCOL
                                   : TYPE_SUFFIX_META_TYPE;
            push_suffix(&kids, meta_sfx);
            continue;
        }
        if (word_leaf(bind, kid_id)) {
            if (spelled_as(bind, &bind->tokens[node(bind, kid_id)->first], rule->optional)) {
                push_suffix(&kids, TYPE_SUFFIX_OPT);
            }
            continue;
        }
        if (node_has_kind_flag(bind, kid_kind, MSF_SEMA_NK_OPTIONAL)) {
            bool is_iuo = node_has_kind_flag(bind, kid_kind, MSF_SEMA_NK_IMPLICIT_OPT);
            push_suffix(&kids, is_iuo ? TYPE_SUFFIX_IUO : TYPE_SUFFIX_OPT);
            continue;
        }
        if (node_has_kind_flag(bind, kid_kind, MSF_SEMA_NK_ARGUMENTS)) {
            kids.arguments = kid_id;
            continue;
        }
        kids.count++;
        if (kids.first == UINT32_MAX) {
            kids.first = kid_id;
        }
        kids.last = kid_id;
    }
    return kids;
}

MsfSemaTy apply_type_suffixes(Bind *bind, MsfSemaTy type, const TypeKids *kids) {
    if (kids->suffix_overflow || type.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }
    for (uint32_t idx = 0; idx < kids->nsuffixes && type.kind != MSF_SEMA_TY_NONE; idx++) {
        switch (kids->suffixes[idx]) {
        case TYPE_SUFFIX_OPT:
            type = ty_wrap_optional(bind, type, false, false);
            break;
        case TYPE_SUFFIX_IUO:
            type = ty_wrap_optional(bind, type, true, false);
            break;
        case TYPE_SUFFIX_META_PROTOCOL:
            if (type.kind == MSF_SEMA_TY_NOMINAL) {
                type = upgrade_protocol_value(bind, type);
            }
            type = ty_wrap_metatype(bind, type, MSF_SEMA_METATYPE_PROTOCOL);
            break;
        case TYPE_SUFFIX_META_TYPE:
            type = ty_wrap_metatype(bind, type, MSF_SEMA_METATYPE_TYPE);
            break;
        }
    }
    return type;
}

const MsfSemaTypeOf *type_rule(const Bind *bind, uint32_t node_id) {
    int32_t rule_idx = msf_sema_chain_first(&bind->rules->by_type_of, node(bind, node_id)->kind);
    return (rule_idx < 0) ? NULL : &bind->rules->type_ofs[rule_idx];
}

static uint32_t nested_named(Bind *bind, uint32_t outer_name, uint32_t inner_name) {
    uint32_t outer_len = 0;
    uint32_t inner_len = 0;
    const uint8_t *outer_text = msf_names_text(bind->names, outer_name, &outer_len);
    const uint8_t *inner_text = msf_names_text(bind->names, inner_name, &inner_len);
    char buf[512];
    if (!outer_text || !inner_text || outer_len + inner_len + 1 >= sizeof buf) {
        return MSF_SEMA_NO_NAME;
    }

    memcpy(buf, outer_text, outer_len);
    buf[outer_len] = '.';
    memcpy(buf + outer_len + 1, inner_text, inner_len);
    uint32_t qualified = msf_names_add(bind->names, (const uint8_t *)buf, outer_len + 1 + inner_len);
    if (qualified != UINT32_MAX && type_named(bind, qualified)) {
        return qualified;
    }

    uint32_t target = MSF_SEMA_NO_NAME;
    uint32_t match_count = 0;
    for (size_t idx = 0; idx < bind->out->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &bind->out->aliases[idx];
        if (!alias->nested && alias->name == outer_name && alias->type != MSF_SEMA_NO_NAME) {
            match_count++;
            target = alias->type;
        }
    }

    bool in_file = match_count > 0;
    for (size_t mod_idx = 0;
         !in_file && mod_idx < bind->nuniverse && !(mod_idx == 1 && match_count);
         mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_outer = in_module(bind, mod_idx, outer_name);
        for (int32_t idx = (mod_outer == UINT32_MAX) ? -1 : chain(&module->aliases_by_name, mod_outer);
             idx >= 0;
             idx = module->aliases_by_name.next[idx]) {
            const MsfSemaTypeAlias *alias = &module->aliases.v[idx];
            if (!alias->nested && alias->type != MSF_SEMA_NO_NAME) {
                match_count++;
                target = msf_names_add_from(bind->names, &module->names, alias->type);
            }
        }
    }

    if (match_count != 1 || target == outer_name || target == UINT32_MAX) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t resolved = nested_named_once(bind, target, inner_name);
    if (resolved == MSF_SEMA_NO_NAME) {
        return MSF_SEMA_NO_NAME;
    }

    MsfSemaTy written = written_alias_named(bind, outer_name);
    if (written.kind == MSF_SEMA_TY_NOMINAL && written.nargs > 0) {
        return dotted_name(bind, outer_name, inner_name);
    }
    return resolved;
}

static bool module_named_leaf(const Bind *bind, uint32_t leaf_id) {
    const MsfLexerToken *token = &bind->tokens[node(bind, leaf_id)->first];
    const char *text = (const char *)bind->src + token->pos;
    if (bind->module && bind->module->name && strlen(bind->module->name) == token->len &&
        memcmp(bind->module->name, text, token->len) == 0) {
        return true;
    }
    for (size_t idx = 0; idx < bind->noutside; idx++) {
        const char *name = bind->outside[idx]->name;
        if (name && strlen(name) == token->len && memcmp(name, text, token->len) == 0) {
            return true;
        }
    }
    for (size_t idx = 0; idx < bind->nspelled_modules; idx++) {
        const char *name = bind->spelled_modules[idx];
        if (strlen(name) == token->len && memcmp(name, text, token->len) == 0) {
            return true;
        }
    }
    return false;
}

static uint32_t module_qualified(Bind *bind, uint32_t module_leaf, uint32_t last_name) {
    const MsfLexerToken *token = &bind->tokens[node(bind, module_leaf)->first];
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, last_name, &length);
    uint8_t copy[256];
    if (!text || length > sizeof copy) {
        return last_name;
    }
    memcpy(copy, text, length);
    uint32_t named = identity_named(bind, bind->src + token->pos, token->len, copy, length);
    return (named == UINT32_MAX) ? last_name : named;
}

uint32_t summary_nested(Bind *bind, uint32_t node_id, uint32_t last_name, bool *is_top_out) {
    uint32_t leaves[8];
    uint32_t leaf_count = 0;
    uint32_t stack[64];
    uint32_t stack_len = 0;
    uint32_t whole_name = UINT32_MAX;
    *is_top_out = false;
    stack[stack_len++] = node_id;

    while (stack_len && leaf_count < 8) {
        uint32_t cur_id = stack[--stack_len];
        const MsfParserNode *cur_node = node(bind, cur_id);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            if (is_name(bind, cur_id)) {
                leaves[leaf_count++] = cur_id;
            }
            continue;
        }
        unsigned skip_flags =
            MSF_SEMA_NK_ARGUMENTS | MSF_SEMA_NK_OPTIONAL | MSF_SEMA_NK_METATYPE;
        if (node_has_kind_flag(bind, cur_node->kind, skip_flags) ||
            (cur_id != node_id && !type_rule(bind, cur_id))) {
            continue;
        }
        for (uint32_t idx = cur_node->nkids; idx-- > 0 && stack_len < 64;) {
            stack[stack_len++] = kid(bind, cur_node, idx);
        }
    }

    for (uint32_t from = 0; from + 1 < leaf_count; from++) {
        char buf[512];
        size_t len = 0;
        for (uint32_t idx = from; idx < leaf_count; idx++) {
            const MsfLexerToken *token = &bind->tokens[node(bind, leaves[idx])->first];
            if (len + token->len + 1 >= sizeof buf) {
                return last_name;
            }
            if (idx > from) {
                buf[len++] = '.';
            }
            memcpy(buf + len, bind->src + token->pos, token->len);
            len += token->len;
        }

        uint32_t qualified = msf_names_add(bind->names, (const uint8_t *)buf, (uint32_t)len);
        if (qualified != UINT32_MAX && type_named(bind, qualified)) {
            return qualified;
        }
        if (from + 2 == leaf_count) {
            const MsfLexerToken *tok0 = &bind->tokens[node(bind, leaves[from])->first];
            const MsfLexerToken *tok1 = &bind->tokens[node(bind, leaves[from + 1])->first];
            uint32_t outer0 = msf_names_add(bind->names, bind->src + tok0->pos, tok0->len);
            uint32_t inner0 = msf_names_add(bind->names, bind->src + tok1->pos, tok1->len);
            uint32_t aliased = (outer0 != UINT32_MAX && inner0 != UINT32_MAX)
                                   ? nested_named(bind, outer0, inner0)
                                   : MSF_SEMA_NO_NAME;
            if (aliased != MSF_SEMA_NO_NAME) {
                return aliased;
            }
        }

        const MsfLexerToken *head_tok = &bind->tokens[node(bind, leaves[0])->first];
        bool head_is_self =
            msf_names_find(bind->names, bind->src + head_tok->pos, head_tok->len) ==
            self_name(bind);
        if (from == 0 && qualified != UINT32_MAX &&
            ((leaf_count == 2 && written_parameter_head(bind, node_id, leaves[0])) ||
             head_is_self)) {
            return qualified;
        }
        if (from == 0) {
            whole_name = qualified;
        }
    }

    if (leaf_count > 1 && whole_name != UINT32_MAX && !bind->nuniverse &&
        (bind->module || bind->spelled_modules) && !module_named_leaf(bind, leaves[0])) {
        return whole_name;
    }

    *is_top_out = (leaf_count == 2 && module_named_leaf(bind, leaves[0]));
    return *is_top_out ? module_qualified(bind, leaves[0], last_name) : last_name;
}

uint32_t nested_named_once(Bind *bind, uint32_t outer_name, uint32_t inner_name) {
    uint32_t outer_len = 0;
    uint32_t inner_len = 0;
    const uint8_t *outer_text = msf_names_text(bind->names, outer_name, &outer_len);
    const uint8_t *inner_text = msf_names_text(bind->names, inner_name, &inner_len);
    char buf[512];
    if (!outer_text || !inner_text || outer_len + inner_len + 1 >= sizeof buf) {
        return MSF_SEMA_NO_NAME;
    }
    memcpy(buf, outer_text, outer_len);
    buf[outer_len] = '.';
    memcpy(buf + outer_len + 1, inner_text, inner_len);
    uint32_t qualified = msf_names_add(bind->names, (const uint8_t *)buf, outer_len + 1 + inner_len);
    return (qualified != UINT32_MAX && type_named(bind, qualified)) ? qualified : MSF_SEMA_NO_NAME;
}

static uint32_t component_member_name(Bind *bind, uint32_t comp_id) {
    uint32_t name = MSF_SEMA_NO_NAME;
    if (node(bind, comp_id)->kind == MSF_PARSER_LEAF) {
        return name_leaf(bind, comp_id, &name) ? name : MSF_SEMA_NO_NAME;
    }
    uint32_t leaves[2];
    if (name_leaves(bind, comp_id, leaves, 2) == 1 && name_leaf(bind, leaves[0], &name)) {
        return name;
    }
    return MSF_SEMA_NO_NAME;
}

MsfSemaTy qualified_ty(
    Bind *bind,
    const Chains *chains,
    const MsfParserNode *type_node,
    const MsfSemaTypeOf *rule,
    MsfSemaTy tail_type,
    int depth
) {
    MsfSemaTy owner_ty = ty_none();
    MsfSemaTy outer_part = ty_none();
    uint32_t outer_name = MSF_SEMA_NO_NAME;
    uint32_t module_leaf = UINT32_MAX;
    TypeKids top_kids = type_kids(bind, type_node, rule);

    for (uint32_t idx = 0, part_ord = 0; idx < type_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, type_node, idx);
        unsigned skip_flags =
            MSF_SEMA_NK_OPTIONAL | MSF_SEMA_NK_METATYPE | MSF_SEMA_NK_ARGUMENTS;
        if (word_leaf(bind, kid_id) ||
            node_has_kind_flag(bind, node(bind, kid_id)->kind, skip_flags)) {
            continue;
        }

        bool is_last = (idx + 1 == type_node->nkids || kid_id == top_kids.last);
        uint32_t leaf_name = MSF_SEMA_NO_NAME;
        if (part_ord++ == 0 && !is_last && node(bind, kid_id)->kind == MSF_PARSER_LEAF &&
            module_named_leaf(bind, kid_id) && name_leaf(bind, kid_id, &leaf_name) &&
            !type_named(bind, leaf_name)) {
            module_leaf = kid_id;
            continue;
        }

        if (ty_is_parameter_like(owner_ty)) {
            const MsfSemaTypeOf *kid_rule = is_last ? type_rule(bind, kid_id) : NULL;
            TypeKids kid_kids = {0};
            uint32_t target_kid = kid_id;
            if (kid_rule && kid_rule->how == MSF_SEMA_TYPE_FIRST) {
                kid_kids = type_kids(bind, node(bind, kid_id), kid_rule);
                if (kid_kids.first != UINT32_MAX && kid_kids.count == 1 && !kid_kids.arguments) {
                    target_kid = kid_kids.first;
                } else {
                    kid_kids.nsuffixes = 0;
                }
            }

            uint32_t mem_name = component_member_name(bind, target_kid);
            if (mem_name == MSF_SEMA_NO_NAME && is_last && !kid_kids.nsuffixes &&
                (tail_type.kind == MSF_SEMA_TY_NOMINAL ||
                 tail_type.kind == MSF_SEMA_TY_GENERIC_PARAM)) {
                mem_name = tail_type.name;
            }
            if (mem_name == MSF_SEMA_NO_NAME) {
                return ty_none();
            }

            Protocols protocols = protocols_of_owner(
                bind,
                chains,
                (int32_t)scope_at(bind, kid_id, UINT32_MAX),
                owner_ty
            );
            MsfSemaTy step_ty =
                dependent(bind, chains, owner_ty, &protocols, ty_nominal(mem_name), 0);
            if (step_ty.kind != MSF_SEMA_TY_DEPENDENT_MEMBER) {
                step_ty = ty_make_dependent(
                    bind,
                    owner_ty,
                    mem_name,
                    MSF_SEMA_NO_NAME,
                    MSF_SEMA_NO_NAME,
                    0
                );
            }
            if (is_last) {
                return kid_kids.nsuffixes ? apply_type_suffixes(bind, step_ty, &kid_kids)
                                          : step_ty;
            }
            owner_ty = step_ty;
            continue;
        }

        MsfSemaTy part = is_last ? tail_type : type_node_ty(bind, chains, kid_id, depth + 1);
        if (!is_last && part_ord == 1 && part.kind == MSF_SEMA_TY_NOMINAL) {
            uint32_t comp_scope = scope_at(bind, kid_id, UINT32_MAX);
            if (comp_scope != UINT32_MAX) {
                part = nested_in_scope(bind, comp_scope, part);
            }
        }
        if (is_last && module_leaf != UINT32_MAX && part_ord == 2 &&
            (part.kind == MSF_SEMA_TY_NOMINAL ||
             (part.kind == MSF_SEMA_TY_EXISTENTIAL && part.nargs == 1))) {
            if (part.kind == MSF_SEMA_TY_EXISTENTIAL) {
                MsfSemaTy inner = bind->out->tyargs[part.args];
                inner.name = module_qualified(bind, module_leaf, inner.name);
                part = ty_make_existential(bind, &inner, 1, MSF_SEMA_NO_NAME);
            } else {
                part.name = module_qualified(bind, module_leaf, part.name);
                part = upgrade_protocol_value(bind, part);
            }
        }

        if (outer_name != MSF_SEMA_NO_NAME) {
            uint32_t mem_name = component_member_name(bind, kid_id);
            if (mem_name == MSF_SEMA_NO_NAME && part.kind == MSF_SEMA_TY_NOMINAL) {
                mem_name = part.name;
            }
            if (mem_name != MSF_SEMA_NO_NAME) {
                uint32_t nested = nested_named(bind, outer_name, mem_name);
                if (nested != MSF_SEMA_NO_NAME) {
                    MsfSemaTy next = named_ty(bind, MSF_SEMA_TY_NOMINAL, nested);
                    if (part.kind == MSF_SEMA_TY_NOMINAL && part.nargs > 0) {
                        next.args = part.args;
                        next.nargs = part.nargs;
                    }
                    part = upgrade_protocol_value(bind, next);
                } else if (chains && outer_part.kind == MSF_SEMA_TY_NOMINAL &&
                           outer_part.nargs > 0 &&
                           !(part.kind == MSF_SEMA_TY_NOMINAL && part.nargs > 0)) {
                    MsfSemaTy mem_ty = member_type_named(bind, outer_part, mem_name);
                    if (ty_is_resolved(mem_ty)) {
                        part = upgrade_protocol_value(bind, mem_ty);
                    }
                }
            }
        }

        if (is_last) {
            return part;
        }
        if (ty_is_parameter_like(part)) {
            owner_ty = part;
            outer_name = MSF_SEMA_NO_NAME;
            outer_part = ty_none();
        } else if (part.kind == MSF_SEMA_TY_NOMINAL) {
            outer_name = part.name;
            outer_part = part;
        } else if (part.kind == MSF_SEMA_TY_EXISTENTIAL && part.nargs == 1) {
            outer_name = bind->out->tyargs[part.args].name;
            outer_part = bind->out->tyargs[part.args];
        } else {
            outer_name = MSF_SEMA_NO_NAME;
            outer_part = ty_none();
        }
    }
    return tail_type;
}
