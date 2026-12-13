/*
 * signatures.c
 *
 * Pass-1 nominal type, extension, and type-alias recording (`bind_add_type`, `bind_add_alias`),
 * `same` pattern-binding consistency checks (`check_same_rules`), implicit `twins` synthesis
 * (`add_twins`), and parameter signature construction (`read_signatures`).
 *
 * Separated from `bind/walk.c` so the top-down syntax-tree walk stays focused on lexical scopes,
 * pattern bindings, and raw reference collection.
 */

#include "internal.h"


/* ============================================================
 * QUALIFIED TYPE NAMES, NOMINAL TYPES, EXTENSIONS, AND ALIASES
 * ============================================================ */

static bool starts_as_required(
    const Bind *bind,
    const MsfParserNode *target_node,
    const MsfSemaMembers *rule
) {
    const MsfLexerToken *token = &bind->tokens[target_node->first];
    return same_bytes(
        bind->src + token->pos,
        token->len,
        bind->rules->text + rule->requires_text,
        rule->requires_ntext
    );
}


/* Extracts `P` from `where Self: P` requirements on extensions (`UINT32_MAX` when inapplicable). */
static uint32_t extract_required_type_node(
    const Bind *bind,
    uint32_t req_id,
    const MsfSemaMembers *rule
) {
    const MsfParserNode *req_node = node(bind, req_id);
    if (req_node->kind != rule->requires_kind || req_node->nkids < 2) {
        return UINT32_MAX;
    }

    const MsfParserNode *subject = node(bind, kid(bind, req_node, 0));
    uint32_t required = kid(bind, req_node, req_node->nkids - 1);
    if (subject->kind != MSF_PARSER_LEAF ||
        !starts_as_required(bind, subject, rule) ||
        starts_as_required(bind, node(bind, required), rule)) {
        return UINT32_MAX;
    }

    return required;
}


static bool node_names_each_kid(const Bind *bind, uint32_t node_id) {
    if (node_id == UINT32_MAX || node(bind, node_id)->kind == MSF_PARSER_LEAF) {
        return false;
    }
    const MsfSemaTypeOf *rule = type_rule(bind, node_id);
    return rule != NULL && rule->how == MSF_SEMA_TYPE_EACH;
}


static bool append_inherited_type(Bind *bind, uint32_t node_id, MsfSemaType *type) {
    if (node_names_each_kid(bind, node_id)) {
        const MsfParserNode *comp = node(bind, node_id);
        for (uint32_t i = 0; i < comp->nkids; i++) {
            if (!append_inherited_type(bind, kid(bind, comp, i), type)) {
                return false;
            }
        }
        return true;
    }

    uint32_t leaf = UINT32_MAX;
    bool qualified = false;
    uint32_t name = type_node_name(bind, node_id, &leaf, &qualified);
    MsfSemaResult *out = bind->out;

    if (name == MSF_SEMA_NO_NAME) {
        return !out->out_of_memory;
    }
    if (qualified) {
        uint32_t full_name = qualified_name(bind, node_id);
        if (full_name != MSF_SEMA_NO_NAME) {
            name = full_name;
        }
    }

    APPEND(out, out->inherits, out->ninherits, out->inherits_cap, name);
    VEC_APPEND(out, bind->inherit_qualified, qualified);
    VEC_APPEND(out, bind->inherit_node, node_id);
    type->ninherits++;
    return true;
}


static bool is_known_module_prefix(const Bind *bind, const uint8_t *text, uint32_t length) {
    if (bind->rules->names_modules) {
        for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
            const char *mod_name = bind->universe[mod_idx]->name;
            if (mod_name != NULL &&
                strlen(mod_name) == length &&
                memcmp(mod_name, text, length) == 0) {
                return true;
            }
        }
    }
    return spelled_bytes(bind->rules, text, length, bind->rules->requirements.modules);
}


uint32_t name_leaves(const Bind *bind, uint32_t node_id, uint32_t *leaves, uint32_t room) {
    if (node_id == UINT32_MAX || room == 0) {
        return 0;
    }

    U32Buf stack = { 0 };
    bool stack_oom = false;
    if (!u32_buf_push(&stack, node_id, &stack_oom)) {
        u32_buf_free(&stack);
        return 0;
    }

    uint32_t count = 0;
    while (stack.count != 0 && count < room) {
        uint32_t current_id = u32_buf_data(&stack)[--stack.count];
        const MsfParserNode *current = node(bind, current_id);

        if (current->kind == MSF_PARSER_LEAF) {
            if (is_name(bind, current_id)) {
                leaves[count++] = current_id;
            }
            continue;
        }
        if (node_has_kind_flag(bind, current->kind, MSF_SEMA_NK_ARGUMENTS)) {
            continue;
        }

        for (uint32_t i = current->nkids; i-- > 0;) {
            if (!u32_buf_push(&stack, kid(bind, current, i), &stack_oom)) {
                u32_buf_free(&stack);
                return count;
            }
        }
    }

    u32_buf_free(&stack);
    return count;
}


static bool name_leaves_all(Bind *bind, uint32_t node_id, U32Buf *leaves) {
    if (node_id == UINT32_MAX) {
        return true;
    }

    U32Buf stack = { 0 };
    if (!u32_buf_push(&stack, node_id, &bind->out->out_of_memory)) {
        u32_buf_free(&stack);
        return false;
    }

    while (stack.count != 0) {
        uint32_t current_id = u32_buf_data(&stack)[--stack.count];
        const MsfParserNode *current = node(bind, current_id);

        if (current->kind == MSF_PARSER_LEAF) {
            if (is_name(bind, current_id) &&
                !u32_buf_push(leaves, current_id, &bind->out->out_of_memory)) {
                u32_buf_free(&stack);
                return false;
            }
            continue;
        }
        if (node_has_kind_flag(bind, current->kind, MSF_SEMA_NK_ARGUMENTS)) {
            continue;
        }

        for (uint32_t i = current->nkids; i-- > 0;) {
            if (!u32_buf_push(&stack, kid(bind, current, i), &bind->out->out_of_memory)) {
                u32_buf_free(&stack);
                return false;
            }
        }
    }

    u32_buf_free(&stack);
    return true;
}


uint32_t qualified_name(Bind *bind, uint32_t node_id) {
    U32Buf leaves = { 0 };
    if (!name_leaves_all(bind, node_id, &leaves) || leaves.count == 0) {
        u32_buf_free(&leaves);
        return MSF_SEMA_NO_NAME;
    }

    const uint32_t *leaf_items = u32_buf_cdata(&leaves);
    uint32_t count = leaves.count;
    uint32_t first = 0;
    while (first + 1 < count) {
        const MsfLexerToken *tok = &bind->tokens[node(bind, leaf_items[first])->first];
        if (!is_known_module_prefix(bind, bind->src + tok->pos, tok->len)) {
            break;
        }
        first++;
    }
    if (count - first < 2) {
        u32_buf_free(&leaves);
        return MSF_SEMA_NO_NAME;
    }

    size_t total_len = 0;
    for (uint32_t i = first; i < count; i++) {
        const MsfLexerToken *tok = &bind->tokens[node(bind, leaf_items[i])->first];
        if (i > first) {
            total_len++;
        }
        if (tok->len > SIZE_MAX - total_len) {
            bind->out->out_of_memory = true;
            u32_buf_free(&leaves);
            return MSF_SEMA_NO_NAME;
        }
        total_len += tok->len;
    }
    if (total_len > UINT32_MAX) {
        bind->out->out_of_memory = true;
        u32_buf_free(&leaves);
        return MSF_SEMA_NO_NAME;
    }

    char joined_inline[512];
    char *joined_heap = NULL;
    char *joined = joined_inline;
    if (total_len > sizeof joined_inline) {
        joined_heap = malloc(total_len);
        if (joined_heap == NULL) {
            bind->out->out_of_memory = true;
            u32_buf_free(&leaves);
            return MSF_SEMA_NO_NAME;
        }
        joined = joined_heap;
    }

    size_t length = 0;
    for (uint32_t i = first; i < count; i++) {
        const MsfLexerToken *tok = &bind->tokens[node(bind, leaf_items[i])->first];
        if (i > first) {
            joined[length++] = '.';
        }
        memcpy(joined + length, bind->src + tok->pos, tok->len);
        length += tok->len;
    }

    uint32_t name = msf_names_add(bind->names, (const uint8_t *)joined, (uint32_t)length);
    free(joined_heap);
    u32_buf_free(&leaves);
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return name;
}


/* Finds the enclosing `out->types` index when `target_node` is declared directly as a type member. */
static int32_t find_enclosing_type_index(const Bind *bind, const MsfParserNode *target_node) {
    uint32_t node_id = (uint32_t)(target_node - bind->tree->nodes);

    for (uint32_t cur = bind->parent[node_id]; cur != UINT32_MAX; cur = bind->parent[cur]) {
        int32_t kind = node(bind, cur)->kind;
        if (kind == MSF_PARSER_LEAF) {
            continue;
        }

        if (msf_sema_chain_first(&bind->rules->by_members, kind) >= 0) {
            for (size_t t = bind->type_kept.n; t-- > 0;) {
                if (bind->type_kept.v[t].node == cur) {
                    return (int32_t)t;
                }
            }
            return -1;
        }

        if (msf_sema_chain_first(&bind->rules->by_scope, kind) >= 0) {
            uint32_t parent_id = bind->parent[cur];
            if (parent_id == UINT32_MAX ||
                node(bind, parent_id)->kind == MSF_PARSER_LEAF ||
                msf_sema_chain_first(&bind->rules->by_members, node(bind, parent_id)->kind) < 0) {
                return -1;
            }
        }
    }

    return -1;
}


bool bind_add_type(
    Bind *bind,
    const MsfParserNode *type_node,
    const MsfSemaMembers *rule,
    uint32_t scope
) {
    uint32_t name_node = kid_in(bind, type_node, rule->name);
    uint32_t leaf = UINT32_MAX;
    bool qualified = false;
    MsfSemaResult *out = bind->out;

    uint32_t local_scope = UINT32_MAX;
    uint32_t written_name = MSF_SEMA_NO_NAME;
    MsfSemaType type = {
        .extends = rule->extends,
        .scope = -1,
        .own = -1,
        .inherits = (uint32_t)out->ninherits,
        .decl = UINT32_MAX,
        .node_kind = (int16_t)type_node->kind
    };

    type.name = type_node_name(bind, name_node, &leaf, &qualified);
    if (type.name == MSF_SEMA_NO_NAME) {
        return !out->out_of_memory;
    }

    if (qualified) {
        uint32_t full_name = qualified_name(bind, name_node);
        if (full_name != MSF_SEMA_NO_NAME) {
            type.name = full_name;
        }
    } else {
        int32_t outer_type = find_enclosing_type_index(bind, type_node);
        if (outer_type < 0 && scope != 0 && !rule->extends) {
            written_name = type.name;
            type.name = local_identity(bind, written_name, type_node->first);
            if (type.name == MSF_SEMA_NO_NAME) {
                return false;
            }
            local_scope = scope;
            bind->local_types++;
        }

        if (outer_type >= 0) {
            uint32_t outer_len = 0;
            uint32_t inner_len = 0;
            const uint8_t *outer_text = msf_names_text(
                bind->names,
                out->types[outer_type].name,
                &outer_len
            );
            const uint8_t *inner_text = msf_names_text(bind->names, type.name, &inner_len);

            if ((uint64_t)outer_len + (uint64_t)inner_len + 1u > UINT32_MAX) {
                out->out_of_memory = true;
                return false;
            }
            uint32_t nested_len = outer_len + 1u + inner_len;
            char nested_inline[512];
            char *nested_heap = NULL;
            char *nested_buf = nested_inline;
            if (nested_len > sizeof nested_inline) {
                nested_heap = malloc(nested_len);
                if (nested_heap == NULL) {
                    out->out_of_memory = true;
                    return false;
                }
                nested_buf = nested_heap;
            }

            memcpy(nested_buf, outer_text, outer_len);
            nested_buf[outer_len] = '.';
            memcpy(nested_buf + outer_len + 1, inner_text, inner_len);
            uint32_t nested_name = msf_names_add(
                bind->names,
                (const uint8_t *)nested_buf,
                nested_len
            );
            free(nested_heap);
            if (nested_name == UINT32_MAX) {
                out->out_of_memory = true;
                return false;
            }
            type.name = nested_name;
        }
    }

    uint32_t inherits_node = bind_kid_in_optional(bind, type_node, rule->inherits);
    uint32_t requires_node = bind_kid_in_optional(bind, type_node, rule->requires);
    uint32_t ninherits = inherits_node != UINT32_MAX ? node(bind, inherits_node)->nkids : 0;
    uint32_t nrequires = requires_node != UINT32_MAX ? node(bind, requires_node)->nkids : 0;

    for (uint32_t i = 0; i < ninherits; i++) {
        if (!append_inherited_type(bind, kid(bind, node(bind, inherits_node), i), &type)) {
            return false;
        }
    }

    type.required_first = (uint16_t)type.ninherits;
    for (uint32_t i = 0; i < nrequires; i++) {
        uint32_t req_type = extract_required_type_node(
            bind,
            kid(bind, node(bind, requires_node), i),
            rule
        );
        if (req_type != UINT32_MAX && !append_inherited_type(bind, req_type, &type)) {
            return false;
        }
    }
    type.nrequired = (uint16_t)(type.ninherits - type.required_first);

    int32_t first_conforms = type.ninherits != 0
        ? msf_sema_chain_first(&bind->rules->by_conforms_rule, type_node->kind)
        : -1;
    for (int32_t r = first_conforms; r >= 0; r = bind->rules->by_conforms_rule.next[r]) {
        const MsfSemaConforms *cf = &bind->rules->conforms[r];
        bool has_word = false;

        for (uint32_t i = 0; i < type_node->nkids && !has_word; i++) {
            uint32_t child_id = kid(bind, type_node, i);
            const MsfLexerToken *tok = &bind->tokens[node(bind, child_id)->first];
            has_word =
                word_leaf(bind, child_id) &&
                same_bytes(bind->src + tok->pos, tok->len, bind->rules->text + cf->word, cf->nword);
        }
        if (!has_word) {
            continue;
        }

        uint32_t implied_proto = vocab_name(
            bind, bind->rules->conforms_name_vocab[cf - bind->rules->conforms]
        );
        if (implied_proto == UINT32_MAX) {
            return false;
        }

        APPEND(out, out->inherits, out->ninherits, out->inherits_cap, implied_proto);
        VEC_APPEND(out, bind->inherit_qualified, true);
        VEC_APPEND(out, bind->inherit_node, UINT32_MAX);
        type.ninherits++;
    }

    type.kind = MSF_SEMA_NO_NAME;
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_kind_rule, type_node->kind);
         r >= 0 && type.kind == MSF_SEMA_NO_NAME;
         r = bind->rules->by_kind_rule.next[r]) {
        const MsfSemaKind *kind_rule = &bind->rules->kinds[r];

        for (uint32_t i = 0; i < type_node->nkids; i++) {
            uint32_t child_id = kid(bind, type_node, i);
            const MsfLexerToken *tok = &bind->tokens[node(bind, child_id)->first];
            if (!word_leaf(bind, child_id) || !spelled_as(bind, tok, kind_rule->words)) {
                continue;
            }

            type.kind = msf_names_add(bind->names, bind->src + tok->pos, tok->len);
            if (type.kind == UINT32_MAX) {
                out->out_of_memory = true;
                return false;
            }
            type.is_protocol = name_is_protocol_kind(bind, type.kind);

            for (uint32_t tok_idx = type_node->first;
                 tok_idx < node(bind, child_id)->first;
                 tok_idx++) {
                type.final |= spelled_as(bind, &bind->tokens[tok_idx], kind_rule->final);
            }
            break;
        }
    }

    type.implied = 0;
    if (!type.extends && type.kind != MSF_SEMA_NO_NAME) {
        uint32_t node_id = (uint32_t)(type_node - bind->tree->nodes);
        for (uint32_t idx = 0; idx < bind->rules->nplain_implied_synthesizes; idx++) {
            uint32_t r = (uint32_t)bind->rules->plain_implied_synthesizes[idx];
            const MsfSemaSynthesizes *syn = &bind->rules->synthesizes[r];
            if (!spelled_name(bind, type.kind, syn->kinds)) {
                continue;
            }
            if (syn->when == MSF_SEMA_SYNTH_ALWAYS ||
                (syn->when == MSF_SEMA_SYNTH_NOT_HAS &&
                 !has_under(bind, node_id, syn->has, syn->has_kid))) {
                type.implied |= (uint32_t)1 << r;
            }
        }
    }

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_declare, type_node->kind);
         r >= 0;
         r = bind->rules->by_declare.next[r]) {
        type.overloads |= bind->rules->declares[r].overloads;
    }

    APPEND(out, out->types, out->ntypes, out->types_cap, type);

    TypeKept kept = {
        .node = (uint32_t)(type_node - bind->tree->nodes),
        .members = kid_in(bind, type_node, rule->members),
        .name_token = node(bind, leaf != UINT32_MAX ? leaf : name_node)->first,
        .around = rule->around,
        .local = local_scope,
        .written = written_name
    };
    VEC_APPEND(out, bind->type_kept, kept);
    if (local_scope != UINT32_MAX) {
        uint32_t type_id = (uint32_t)(out->ntypes - 1);
        VEC_APPEND(out, bind->local_type_ids, type_id);
    }
    return true;
}


static bool add_single_alias(
    Bind *bind,
    const MsfParserNode *alias_node,
    const MsfSemaAlias *rule,
    uint32_t rhs_node
) {
    MsfSemaResult *out = bind->out;
    uint32_t name_node = kid_in(bind, alias_node, rule->name);
    if (name_node == UINT32_MAX || !is_name(bind, name_node)) {
        return true;
    }

    uint32_t leaf = UINT32_MAX;
    bool qualified = false;
    MsfSemaTypeAlias alias = {
        .name = MSF_SEMA_NO_NAME,
        .type = type_node_name(bind, rhs_node, &leaf, &qualified),
        .token = node(bind, name_node)->first,
        .plain = false,
        .node = rhs_node,
        .written = { 0 },
        .nested = false,
        .owner = MSF_SEMA_NO_NAME
    };

    int32_t outer_type = find_enclosing_type_index(bind, alias_node);
    alias.nested = outer_type >= 0;
    alias.owner = outer_type >= 0 ? out->types[outer_type].name : MSF_SEMA_NO_NAME;

    if (alias.type == MSF_SEMA_NO_NAME) {
        size_t saved_args = out->ntyargs;
        MsfSemaTy rhs_ty = rhs_node != UINT32_MAX
            ? type_node_ty(bind, NULL, rhs_node, 0)
            : ty_none();
        out->ntyargs = saved_args;
        if (!ty_is_resolved(rhs_ty) || out->out_of_memory) {
            return !out->out_of_memory;
        }
    } else {
        alias.plain = !qualified && node(bind, rhs_node)->kind == MSF_PARSER_LEAF;
        if (qualified) {
            uint32_t full_name = qualified_name(bind, rhs_node);
            if (full_name != MSF_SEMA_NO_NAME) {
                alias.type = full_name;
            }
        }
    }

    if (!name_of(bind, name_node, &alias.name)) {
        return false;
    }

    APPEND(out, out->aliases, out->naliases, out->aliases_cap, alias);
    return true;
}


bool bind_add_alias(
    Bind *bind,
    const MsfParserNode *alias_node,
    const MsfSemaAlias *rule
) {
    uint32_t rhs_node = kid_in(bind, alias_node, rule->type);
    if (node_names_each_kid(bind, rhs_node)) {
        const MsfParserNode *comp = node(bind, rhs_node);
        for (uint32_t i = 0; i < comp->nkids; i++) {
            if (!add_single_alias(bind, alias_node, rule, kid(bind, comp, i))) {
                return false;
            }
        }
        return true;
    }

    return add_single_alias(bind, alias_node, rule, rhs_node);
}


/* ============================================================
 * `same` PATTERN-BINDING CONSISTENCY CHECKS
 * ============================================================ */

static bool is_explicit_decl_within(const MsfDecl *decl, const MsfParserNode *span_node) {
    return !decl->implicit && decl->token >= span_node->first && decl->token < span_node->end;
}


static bool kid_participates_in_same(const MsfSemaSame *rule, const MsfParserNode *child) {
    return rule->field == 0 || child->field == rule->field;
}


static bool every_branch_declares_name(
    const Bind *bind,
    const MsfSemaSame *rule,
    const MsfParserNode *same_node,
    uint32_t name,
    size_t first_decl,
    size_t end_decl
) {
    for (uint32_t k = 0; k < same_node->nkids; k++) {
        const MsfParserNode *branch = node(bind, kid(bind, same_node, k));
        if (!kid_participates_in_same(rule, branch)) {
            continue;
        }

        bool declared_in_branch = false;
        for (size_t d = first_decl; d < end_decl && !declared_in_branch; d++) {
            const MsfDecl *decl = &bind->out->decls[d];
            declared_in_branch = decl->name == name && is_explicit_decl_within(decl, branch);
        }
        if (!declared_in_branch) {
            return false;
        }
    }
    return true;
}


static uint32_t find_branch_holding_token(
    const Bind *bind,
    const MsfSemaSame *rule,
    const MsfParserNode *same_node,
    uint32_t token
) {
    for (uint32_t k = 0; k < same_node->nkids; k++) {
        const MsfParserNode *branch = node(bind, kid(bind, same_node, k));
        if (kid_participates_in_same(rule, branch) &&
            token >= branch->first &&
            token < branch->end) {
            return k;
        }
    }
    return UINT32_MAX;
}


static void link_same_branch_bindings(
    Bind *bind,
    const MsfSemaSame *rule,
    const MsfParserNode *same_node,
    size_t first_decl,
    size_t end_decl
) {
    MsfSemaResult *out = bind->out;

    for (size_t d = first_decl; d < end_decl; d++) {
        MsfDecl *decl = &out->decls[d];
        uint32_t branch_idx = is_explicit_decl_within(decl, same_node)
            ? find_branch_holding_token(bind, rule, same_node, decl->token)
            : UINT32_MAX;
        if (branch_idx == UINT32_MAX) {
            continue;
        }

        for (size_t e = first_decl; e < d && decl->same_as == 0; e++) {
            const MsfDecl *earlier = &out->decls[e];
            uint32_t earlier_branch = is_explicit_decl_within(earlier, same_node)
                ? find_branch_holding_token(bind, rule, same_node, earlier->token)
                : UINT32_MAX;

            if (earlier->name == decl->name &&
                earlier_branch != UINT32_MAX &&
                earlier_branch != branch_idx) {
                decl->same_as = earlier->same_as != 0 ? earlier->same_as : (uint32_t)e + 1;
            }
        }

        if (decl->same_as != 0 &&
            decl->hidden_first == decl->hidden_end &&
            decl->scope < out->nscopes) {
            decl->hidden_first = node(bind, kid(bind, same_node, branch_idx))->end;
            decl->hidden_end = node(bind, out->scopes[decl->scope].node)->end;
        }
    }
}


static bool has_diagnostic_at_token(const MsfSemaResult *out, uint32_t token) {
    for (size_t i = 0; i < out->ndiags; i++) {
        if (out->diags[i].token == token) {
            return true;
        }
    }
    return false;
}


static bool evaluate_same_entry(Bind *bind, const SameKept *entry) {
    const MsfParserNode *same_node = node(bind, entry->node);
    if (same_node->nkids < 2) {
        return true;
    }

    const MsfSemaSame *rule = &bind->rules->sames[entry->rule];
    size_t first_decl = entry->first;
    size_t end_decl = entry->end;
    MsfSemaResult *out = bind->out;

    link_same_branch_bindings(bind, rule, same_node, first_decl, end_decl);

    for (size_t d = first_decl; d < end_decl; d++) {
        const MsfDecl *decl = &out->decls[d];
        if (is_explicit_decl_within(decl, same_node) &&
            find_branch_holding_token(bind, rule, same_node, decl->token) != UINT32_MAX &&
            !every_branch_declares_name(bind, rule, same_node, decl->name, first_decl, end_decl) &&
            !has_diagnostic_at_token(out, decl->token)) {
            MsfSemaDiag diag = {
                rule->diag,
                decl->token,
                decl->name,
                MSF_SEMA_NO_NAME,
                MSF_SEMA_NO_NAME
            };
            APPEND(out, out->diags, out->ndiags, out->diags_cap, diag);
        }
    }

    return true;
}


bool check_same_rules(Bind *bind) {
    for (size_t i = 0; i < bind->same_kept.n; i++) {
        if (!evaluate_same_entry(bind, &bind->same_kept.v[i])) {
            return false;
        }
    }
    return true;
}


/* ============================================================
 * IMPLICIT `twins` SYNTHESIS (`$x`, `_x`)
 * ============================================================ */

static bool synthesize_twins_for_rule(
    Bind *bind,
    size_t decl_index,
    const MsfSemaTwins *rule,
    MsfSemaTy attributes
) {
    MsfSemaResult *out = bind->out;
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, out->decls[decl_index].name, &len);

    for (uint32_t p = 0; p < rule->prefixes.n; p++) {
        const uint32_t *spelling = &bind->rules->spellings[2 * (rule->prefixes.at + p)];
        if ((uint64_t)spelling[1] + (uint64_t)len > UINT32_MAX) {
            out->out_of_memory = true;
            return false;
        }
        uint32_t twin_len = spelling[1] + len;
        uint8_t buf_inline[256];
        uint8_t *buf_heap = NULL;
        uint8_t *buf = buf_inline;
        if (twin_len > sizeof buf_inline) {
            buf_heap = malloc(twin_len);
            if (buf_heap == NULL) {
                out->out_of_memory = true;
                return false;
            }
            buf = buf_heap;
        }

        memcpy(buf, bind->rules->text + spelling[0], spelling[1]);
        memcpy(buf + spelling[1], text, len);

        MsfDecl twin = out->decls[decl_index];
        twin.name = msf_names_add(bind->names, buf, twin_len);
        free(buf_heap);
        if (twin.name == UINT32_MAX) {
            out->out_of_memory = true;
            return false;
        }

        twin.implicit = true;
        twin.twin = true;
        twin.twin_rule = (uint32_t)(rule - bind->rules->twins) + 1;
        twin.twin_of = (uint32_t)decl_index;
        twin.held_rule = 0;
        twin.attributes = attributes;
        twin.same_as = 0;
        twin.own = -1;
        twin.typed = -1;
        twin.type = ty_none();
        twin.facts = (MsfSemaFacts) { { 0 } };

        text = msf_names_text(bind->names, out->decls[decl_index].name, &len);
        if (!add_decl(bind, twin)) {
            return false;
        }
    }

    return true;
}


bool add_twins(Bind *bind) {
    MsfSemaResult *out = bind->out;
    size_t initial_count = out->ndecls;
    if (bind->rules->ntwins == 0) {
        return true;
    }

    for (size_t d = 0; d < initial_count; d++) {
        if (out->decls[d].implicit || out->decls[d].scope == UINT32_MAX) {
            continue;
        }

        uint32_t ancestor = bind->parent[out->decls[d].node];
        int32_t first_twin = -1;
        for (; ancestor != UINT32_MAX; ancestor = bind->parent[ancestor]) {
            first_twin = msf_sema_chain_first(&bind->rules->by_twins, node(bind, ancestor)->kind);
            if (first_twin >= 0 || bind->opened[ancestor] >= 0) {
                break;
            }
        }

        for (int32_t r = first_twin; r >= 0; r = bind->rules->by_twins.next[r]) {
            const MsfSemaTwins *rule = &bind->rules->twins[r];
            if (rule->when >= 0 && !has_kid_of_kind(bind, node(bind, ancestor), rule->when)) {
                continue;
            }

            MsfSemaTy attributes = ty_none();
            if (rule->when >= 0 && !generic_around(bind, out->decls[d].scope)) {
                attributes = twin_attributes(bind, ancestor, rule->when, out->decls[d].name);
            }

            if (rule->value.n != 0 && out->decls[d].held_rule == 0) {
                out->decls[d].held_rule = (uint32_t)r + 1;
                out->decls[d].attributes = attributes;
            }

            if (!synthesize_twins_for_rule(bind, d, rule, attributes)) {
                return false;
            }
        }
    }

    return true;
}


/* ============================================================
 * DECLARATION SIGNATURES (`read_signatures`)
 * ============================================================ */


uint32_t written_type_of(
    Bind *bind,
    const MsfSemaSignature *rule,
    const MsfParserNode *param
) {
    for (uint32_t q = 0; q < param->nkids; q++) {
        uint32_t child_id = kid(bind, param, q);
        if (!word_leaf(bind, child_id) && node(bind, child_id)->field != rule->label) {
            return child_id;
        }
    }
    return UINT32_MAX;
}


static MsfSemaTy resolve_unnamed_param_ty(Bind *bind, uint32_t written_node) {
    for (size_t i = 0; i < bind->unnamed_params.n; i++) {
        if (bind->unnamed_params.v[i].node == written_node) {
            return bind->unnamed_params.v[i].type;
        }
    }
    return type_node_ty(bind, NULL, written_node, 0);
}


static uint32_t extract_param_builder_attribute(Bind *bind, const MsfParserNode *param) {
    int16_t attr_kind = bind->rules->builder.attribute;
    if (attr_kind < 0) {
        return 0;
    }

    for (uint32_t i = 0; i < param->nkids; i++) {
        const MsfParserNode *attribute = node(bind, kid(bind, param, i));
        if (attribute->kind != attr_kind || attribute->nkids == 0) {
            continue;
        }

        uint32_t last = kid(bind, attribute, attribute->nkids - 1);
        while (node(bind, last)->kind != MSF_PARSER_LEAF && node(bind, last)->nkids != 0) {
            last = kid(bind, node(bind, last), node(bind, last)->nkids - 1);
        }

        uint32_t name = 0;
        if (name_leaf(bind, last, &name)) {
            return name + 1;
        }
    }

    return 0;
}


static uint8_t extract_param_word_index(Bind *bind, const MsfParserNode *param) {
    int32_t fn_idx = bind->rules->param_words_type_of;
    const MsfSemaTypeOf *fn_rule = fn_idx >= 0 ? &bind->rules->type_ofs[fn_idx] : NULL;
    if (fn_rule == NULL) {
        return 0;
    }

    uint32_t type_node = UINT32_MAX;
    for (uint32_t q = 0; q < param->nkids; q++) {
        uint32_t child_id = kid(bind, param, q);
        if (node(bind, child_id)->kind != MSF_PARSER_LEAF && type_rule(bind, child_id) != NULL) {
            type_node = child_id;
            break;
        }
    }
    if (type_node == UINT32_MAX) {
        return 0;
    }

    uint32_t start_tok = type_start(bind, type_node);
    for (uint32_t t = node(bind, type_node)->first; t < start_tok; t++) {
        for (uint32_t m = 0; m < fn_rule->marks.n; m++) {
            MsfSemaList one = { fn_rule->marks.at + m, 1 };
            if (spelled_as(bind, &bind->tokens[t], one)) {
                return (uint8_t)(1 + m);
            }
        }
        for (uint32_t w = 0; w < fn_rule->words.n; w++) {
            MsfSemaList one = { fn_rule->words.at + w, 1 };
            if (spelled_as(bind, &bind->tokens[t], one)) {
                return (uint8_t)(1 + fn_rule->marks.n + w);
            }
        }
    }

    return 0;
}


static bool read_signatures_with_index(Bind *bind, const Chains *decls_by_parent) {
    MsfSemaResult *out = bind->out;

    static const uint8_t param_flags[MSF_SEMA_NSIG_FACTS] = {
        MSF_SEMA_PARAM_DEFAULT,
        MSF_SEMA_PARAM_VARIADIC,
        MSF_SEMA_PARAM_INOUT,
        MSF_SEMA_PARAM_FUNCTION,
        MSF_SEMA_PARAM_ESCAPING,
        MSF_SEMA_PARAM_SELF_UNKNOWN,
        MSF_SEMA_PARAM_BYNAME,
        MSF_SEMA_PARAM_COLLECTED
    };

    for (size_t d = 0; d < out->ndecls; d++) {
        MsfDecl *decl = &out->decls[d];
        if (decl->implicit || bind->parent[decl->node] == UINT32_MAX) {
            continue;
        }

        const MsfParserNode *decl_parent = node(bind, bind->parent[decl->node]);
        const MsfSemaSignature *rule = signature_rule_of(bind, decl_parent->kind);
        if (rule == NULL) {
            continue;
        }

        uint32_t params_id = kid_in(bind, decl_parent, rule->params);
        if (params_id == UINT32_MAX && rule->any) {
            continue;
        }

        decl->sig = (uint32_t)out->nsigs;
        decl->nsig = 0;
        if (params_id == UINT32_MAX) {
            continue;
        }

        const MsfParserNode *params_node = node(bind, params_id);
        for (uint32_t i = 0; i < params_node->nkids; i++) {
            uint32_t param_id = kid(bind, params_node, i);
            const MsfParserNode *param_node = node(bind, param_id);

            if (param_node->kind != rule->param) {
                if (!rule->any || word_leaf(bind, param_id)) {
                    continue;
                }
                MsfSemaParam unlabeled = {
                    .label = MSF_SEMA_NO_NAME,
                    .type = resolve_unnamed_param_ty(bind, param_id)
                };
                APPEND(out, out->sigs, out->nsigs, out->sigs_cap, unlabeled);
                decl->nsig++;
                continue;
            }

            uint32_t label = (rule->twice != 0 && kid_in(bind, param_node, rule->twice) == UINT32_MAX)
                ? MSF_SEMA_NO_NAME
                : label_in(bind, param_node, rule->label);
            MsfSemaParam param = { .label = label };

            bool found_param_decl = false;
            size_t param_decl_idx = 0;
            for (int32_t e = chain(decls_by_parent, param_id);
                 e >= 0;
                 e = decls_by_parent->next[e]) {
                if ((size_t)e > d) {
                    param.type = out->decls[e].type;
                    param_decl_idx = (size_t)e;
                    found_param_decl = true;
                    break;
                }
            }

            uint32_t written_type = written_type_of(bind, rule, param_node);
            if (!found_param_decl && written_type != UINT32_MAX) {
                param.type = resolve_unnamed_param_ty(bind, written_type);
            }

            param.word = extract_param_word_index(bind, param_node);

            MsfSemaFacts facts = node_facts_of(bind, param_id);
            for (int k = 0; k < MSF_SEMA_NSIG_FACTS; k++) {
                if (rule->facts[k] >= 0 && msf_sema_facts_has(facts, rule->facts[k])) {
                    param.flags |= param_flags[k];
                }
            }

            if (param.type.kind == MSF_SEMA_TY_FUNCTION &&
                (param.flags & MSF_SEMA_PARAM_ESCAPING) == 0 &&
                param.type.convention != MSF_SEMA_CONVENTION_C &&
                param.type.convention != MSF_SEMA_CONVENTION_THIN) {
                param.type.non_escaping = true;
                if (found_param_decl) {
                    out->decls[param_decl_idx].type.non_escaping = true;
                }
            }

            param.attribute = extract_param_builder_attribute(bind, param_node);
            APPEND(out, out->sigs, out->nsigs, out->sigs_cap, param);
            decl->nsig++;
        }
    }

    return true;
}


bool read_signatures(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (bind->rules->nsignatures == 0) {
        return true;
    }

    Chains decls_by_parent = { 0 };
    if (!chains_init(&decls_by_parent, out->ndecls, out->ndecls)) {
        out->out_of_memory = true;
        return false;
    }
    for (size_t e = out->ndecls; e-- > 0;) {
        if (!out->decls[e].implicit && bind->parent[out->decls[e].node] != UINT32_MAX) {
            chains_push(&decls_by_parent, bind->parent[out->decls[e].node], (int32_t)e);
        }
    }

    bool ok = read_signatures_with_index(bind, &decls_by_parent);
    chains_free(&decls_by_parent);
    return ok;
}
