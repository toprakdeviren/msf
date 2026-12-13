/*
 * walk.c
 *
 * Pass-1 syntax-tree walk (`walk_tree`): opens lexical and member scopes, synthesizes implicit
 * scope bindings (`self`, `super`, `newValue`, `$0`), binds pattern and field declarations
 * (`MsfDecl`), marks skipped non-reference subtrees, and collects raw identifier/operator
 * references (`MsfSemaRef`).
 *
 * Type/extension/alias records, `same` pattern consistency checks, `twins` synthesis, and
 * parameter signature reading live in `bind/signatures.c`; Pass-1/Pass-2 pipeline orchestration
 * lives in `sema.c`.
 *
 * Invariants:
 *   - Runs in a single top-down pass over `MsfParserResult` driven purely by `MsfSemaTables`
 *     (`scope`, `declare`, `pattern`, `skip`, `implicit`, `typed`).
 *   - Updates per-node `marks` (`DECLARED`, `SKIPPED`, `PATTERN_DONE`) and `opened` scope slots.
 *   - Performs no cross-file lookup and solves no expression types.
 */

#include "internal.h"


/* ============================================================
 * LEAF NAMES, SELECTORS, AND RESULT APPENDERS
 * ============================================================ */

static bool kid_spelled_as(
    const Bind *bind,
    const MsfParserNode *parent_node,
    MsfSemaList list
) {
    for (uint32_t i = 0; i < parent_node->nkids; i++) {
        const MsfParserNode *child = node(bind, kid(bind, parent_node, i));
        if (child->kind == MSF_PARSER_LEAF && spelled_as(bind, &bind->tokens[child->first], list)) {
            return true;
        }
    }
    return false;
}


/*
 * Checks whether a contextual-name leaf (`names_declared`, such as `self`) should also be
 * collected as an expression reference when not marked as a declaration.
 */
static bool leaf_refers_too(const Bind *bind, uint32_t node_id) {
    const MsfLexerToken *token = leaf_token_of_kind(bind, node_id, bind->rules->names_declared);
    if (token == NULL) {
        return false;
    }
    if (spelled_as(bind, token, bind->rules->names_refer)) {
        return true;
    }
    if (spelled_as(bind, token, bind->rules->names_except)) {
        return false;
    }

    uint32_t parent_id = bind->parent[node_id];
    if (parent_id != UINT32_MAX) {
        int32_t parent_kind = node(bind, parent_id)->kind;
        int32_t scope_rule = msf_sema_chain_first(&bind->rules->by_scope, parent_kind);

        if (type_rule(bind, parent_id) != NULL ||
            msf_sema_chain_first(&bind->rules->by_members, parent_kind) >= 0 ||
            scope_rule >= 0) {
            if (scope_rule < 0 || bind->rules->scopes[scope_rule].over.n != 0) {
                return false;
            }
        }
    }

    uint32_t found = msf_names_find(bind->names, bind->src + token->pos, token->len);
    if (found == UINT32_MAX) {
        return false;
    }

    uint32_t leaf_token = node(bind, node_id)->first;
    for (size_t d = bind->out->ndecls; d-- > 0;) {
        const MsfDecl *decl = &bind->out->decls[d];
        if (!decl->implicit && decl->name == found && decl->token < leaf_token) {
            return true;
        }
    }

    return false;
}


static bool is_declarable_leaf(const Bind *bind, uint32_t node_id) {
    const MsfLexerToken *word = leaf_token_of_kind(bind, node_id, bind->rules->names_declared);
    return is_name(bind, node_id) ||
           is_operator(bind, node_id) ||
           (word != NULL && !spelled_as(bind, word, bind->rules->names_except));
}


bool name_of(Bind *bind, uint32_t node_id, uint32_t *name) {
    const MsfParserNode *leaf = node(bind, node_id);
    const MsfLexerToken *token = &bind->tokens[leaf->first];

    if (leaf->kind == MSF_PARSER_LEAF && leaf->length != 0) {
        *name = msf_names_add(bind->names, bind->src + token->pos, leaf->length);
    } else {
        *name = msf_names_add_token(bind->names, bind->src, token, bind->rules->names_kind,
                                   bind->rules->names_quoted);
    }
    if (*name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return false;
    }
    return true;
}


uint32_t rules_name(Bind *bind, uint32_t offset, uint32_t length) {
    uint32_t name = msf_names_add(bind->names, (const uint8_t *)bind->rules->text + offset, length);
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
    }
    return name;
}


uint32_t optional_type_name(Bind *bind) {
    return vocab_name(bind, bind->rules->vocab_optional);
}


bool name_leaf(Bind *bind, uint32_t node_id, uint32_t *name) {
    return is_name(bind, node_id) && name_of(bind, node_id, name);
}


uint32_t bind_kid_in_optional(
    const Bind *bind,
    const MsfParserNode *parent_node,
    uint16_t field
) {
    return field != 0 ? kid_in(bind, parent_node, field) : UINT32_MAX;
}


static uint32_t first_leaf(const Bind *bind, uint32_t node_id) {
    while (node_id != UINT32_MAX &&
           node(bind, node_id)->kind != MSF_PARSER_LEAF &&
           node(bind, node_id)->nkids != 0) {
        node_id = kid(bind, node(bind, node_id), 0);
    }
    return node_id;
}


static bool selector_matches_kid(const MsfSemaSelector *selector, const MsfParserNode *child) {
    switch ((MsfSemaSelect)selector->what) {
    case MSF_SEMA_KIDS:
        return true;
    case MSF_SEMA_LEAVES:
        return child->kind == MSF_PARSER_LEAF;
    case MSF_SEMA_FIELD:
        return child->field == selector->id;
    case MSF_SEMA_KIND:
        return child->kind == (int32_t)selector->id;
    case MSF_SEMA_HAVING:
        return false;
    }
    return false;
}


static bool node_matches_any_selector(
    const Bind *bind,
    const MsfParserNode *parent_node,
    MsfSemaList list
) {
    if (list.n == 0) {
        return false;
    }

    const MsfSemaSelector *selectors = &bind->rules->selectors[list.at];
    for (uint32_t i = 0; i < parent_node->nkids; i++) {
        const MsfParserNode *child = node(bind, kid(bind, parent_node, i));

        for (uint32_t s = 0; s < list.n; s++) {
            if (!selector_matches_kid(&selectors[s], child)) {
                continue;
            }
            if (s + 1 >= list.n || selectors[s + 1].what != MSF_SEMA_HAVING) {
                return true;
            }
            for (uint32_t j = 0; j < child->nkids; j++) {
                if (node(bind, kid(bind, child, j))->kind == (int32_t)selectors[s + 1].id) {
                    return true;
                }
            }
        }
    }

    return false;
}


bool add_decl(Bind *bind, MsfDecl decl) {
    MsfSemaResult *out = bind->out;
    if (decl.implicit && !decl.twin) {
        decl.node_kind = -1;
    }
    decl.next = -1;
    decl.sig = MSF_SEMA_NO_NAME;
    APPEND(out, out->decls, out->ndecls, out->decls_cap, decl);
    return true;
}


bool add_ref(MsfSemaResult *out, MsfSemaRef ref) {
    APPEND(out, out->refs, out->nrefs, out->refs_cap, ref);
    return true;
}


int by_token(const void *left, const void *right) {
    uint32_t a = ((const MsfSemaRef *)left)->token;
    uint32_t b = ((const MsfSemaRef *)right)->token;
    return (a > b) - (a < b);
}


/* ============================================================
 * SCOPES, IMPLICIT DECLARATIONS, AND PATTERN BINDINGS
 * ============================================================ */

static bool declare_leaf(Bind *bind, uint32_t node_id, uint32_t scope, const Seen *seen) {
    if (!is_declarable_leaf(bind, node_id) || (bind->marks[node_id] & DECLARED) != 0) {
        return true;
    }

    bind->marks[node_id] |= DECLARED;

    uint32_t name = 0;
    if (!name_of(bind, node_id, &name)) {
        return false;
    }

    uint32_t token = node(bind, node_id)->first;
    MsfSemaResult *out = bind->out;

    /*
     * A `refers` binding (`[x]` capture or `guard let x` shorthand) also references the outer
     * (or pre-guard) binding of the same name.
     */
    bool visible_after_token = seen->from != UINT32_MAX && seen->from > token;
    if (seen->refers && (visible_after_token || out->scopes[scope].parent >= 0)) {
        uint32_t ref_scope = visible_after_token ? scope : (uint32_t)out->scopes[scope].parent;
        MsfSemaRef ref = {
            .token = token,
            .name = name,
            .scope = ref_scope,
            .leaf = node_id
        };
        if (!add_ref(out, ref)) {
            return false;
        }
    }

    int16_t parent_kind = bind->parent[node_id] != UINT32_MAX
        ? node(bind, bind->parent[node_id])->kind
        : -1;

    MsfDecl decl = {
        .name = name,
        .token = token,
        .node = node_id,
        .typed = -1,
        .own = -1,
        .node_kind = parent_kind,
        .scope = scope,
        .seen_from = seen->from == UINT32_MAX ? token : seen->from,
        .hidden_first = seen->hidden_first,
        .hidden_end = seen->hidden_end,
        .overloads = seen->overloads,
        .hides = seen->hides
    };
    return add_decl(bind, decl);
}


static bool is_in_skipped_field(
    const Bind *bind,
    const MsfParserNode *parent_node,
    const MsfParserNode *child
) {
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_skip, parent_node->kind);
         r >= 0;
         r = bind->rules->by_skip.next[r]) {
        const MsfSemaSkip *skip_rule = &bind->rules->skips[r];
        if (skip_rule->fields.n != 0 && selects(bind, skip_rule->fields, child->field)) {
            return true;
        }
    }
    return false;
}


static bool bind_pattern(Bind *bind, uint32_t node_id, uint32_t scope, const Seen *seen) {
    const MsfParserNode *current = node(bind, node_id);
    if (current->kind == MSF_PARSER_LEAF) {
        if (seen->through >= 0 && !seen->passed) {
            return true;
        }
        return declare_leaf(bind, node_id, scope, seen);
    }

    Seen passed_seen;
    if (seen->through >= 0 && current->kind == seen->through && !seen->passed) {
        passed_seen = *seen;
        passed_seen.passed = true;
        seen = &passed_seen;
    }

    bind->marks[node_id] |= PATTERN_DONE;

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_pattern, current->kind);
         r >= 0;
         r = bind->rules->by_pattern.next[r]) {
        const MsfSemaPattern *pattern = &bind->rules->patterns[r];
        if (node_matches_any_selector(bind, current, pattern->unless)) {
            continue;
        }

        for (uint32_t s = 0; s < pattern->select.n; s++) {
            const MsfSemaSelector *selector = &bind->rules->selectors[pattern->select.at + s];
            for (uint32_t i = 0; i < current->nkids; i++) {
                uint32_t child_id = kid(bind, current, i);
                const MsfParserNode *child = node(bind, child_id);
                if (selector_matches_kid(selector, child) &&
                    !is_in_skipped_field(bind, current, child) &&
                    !bind_pattern(bind, child_id, scope, seen)) {
                    return false;
                }
            }
        }
    }

    return true;
}


static uint32_t find_ancestor_of_kind(
    const Bind *bind,
    uint32_t start_node,
    uint32_t stop_node,
    int32_t kind
) {
    for (uint32_t cur = start_node; cur != UINT32_MAX && cur != stop_node; cur = bind->parent[cur]) {
        if (node(bind, cur)->kind == kind) {
            return cur;
        }
    }
    return UINT32_MAX;
}


static Seen compute_seen_window(
    const Bind *bind,
    const MsfDeclare *rule,
    uint32_t at_node,
    uint32_t scope
) {
    bool refers =
        rule->refers &&
        (rule->refers_without == 0 ||
         bind_kid_in_optional(bind, node(bind, at_node), rule->refers_without) == UINT32_MAX);

    Seen seen = {
        .from = rule->everywhere ? 0 : UINT32_MAX,
        .overloads = rule->overloads,
        .hides = rule->hides,
        .through = rule->through,
        .refers = refers
    };

    uint32_t stop_node = bind->out->scopes[scope].node;
    for (uint32_t a = 0; a < rule->after.n && seen.from == UINT32_MAX; a++) {
        int32_t after_kind = bind->rules->selectors[rule->after.at + a].id;
        uint32_t ancestor = find_ancestor_of_kind(bind, at_node, stop_node, after_kind);
        uint32_t past = (ancestor != UINT32_MAX && rule->after_past != 0)
            ? kid_in(bind, node(bind, ancestor), rule->after_past)
            : UINT32_MAX;

        if (ancestor != UINT32_MAX) {
            seen.from = node(bind, past != UINT32_MAX ? past : ancestor)->end;
        }
    }

    uint32_t except_ancestor = rule->except_node >= 0
        ? find_ancestor_of_kind(bind, at_node, stop_node, rule->except_node)
        : UINT32_MAX;
    uint32_t hidden = except_ancestor != UINT32_MAX
        ? kid_in(bind, node(bind, except_ancestor), rule->except_field)
        : UINT32_MAX;
    if (hidden != UINT32_MAX) {
        seen.hidden_first = node(bind, hidden)->first;
        seen.hidden_end = node(bind, hidden)->end;
    }

    return seen;
}


static uint32_t resolve_kid_scope(
    const Bind *bind,
    const MsfParserNode *parent_node,
    const MsfParserNode *child,
    uint32_t enclosing_scope,
    int32_t opened_scope
) {
    if (opened_scope < 0) {
        return enclosing_scope;
    }

    int32_t rule = msf_sema_chain_first(&bind->rules->by_scope, parent_node->kind);
    if (rule < 0) {
        return (uint32_t)opened_scope;
    }

    const MsfSemaScope *scope_rule = &bind->rules->scopes[rule];
    if (scope_rule->over.n == 0 || selects(bind, scope_rule->over, child->field)) {
        return (uint32_t)opened_scope;
    }
    return enclosing_scope;
}


static bool implicit_rule_applies(
    const Bind *bind,
    const MsfParserNode *scope_node,
    const MsfSemaImplicit *rule,
    uint32_t scope
) {
    if (node_matches_any_selector(bind, scope_node, rule->unless)) {
        return false;
    }
    if (rule->within >= 0) {
        int32_t parent_scope = bind->out->scopes[scope].parent;
        if (parent_scope < 0 ||
            node(bind, bind->out->scopes[parent_scope].node)->kind != rule->within) {
            return false;
        }
    }
    return rule->when.n == 0 || kid_spelled_as(bind, scope_node, rule->when);
}


static uint32_t implicit_anchor_token(
    const Bind *bind,
    const MsfParserNode *scope_node,
    const MsfSemaImplicit *rule
) {
    uint32_t at_node = bind_kid_in_optional(bind, scope_node, rule->at);
    uint32_t token = at_node != UINT32_MAX ? node(bind, at_node)->first : scope_node->first;

    for (uint32_t i = 0; rule->past.n != 0 && i < scope_node->nkids; i++) {
        const MsfParserNode *child = node(bind, kid(bind, scope_node, i));
        if (!selects(bind, rule->past, child->kind)) {
            break;
        }
        token = child->end;
    }

    return token;
}


static bool declare_implicit_names(Bind *bind, uint32_t node_id, uint32_t scope) {
    const MsfParserNode *scope_node = node(bind, node_id);

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_implicit, scope_node->kind);
         r >= 0;
         r = bind->rules->by_implicit.next[r]) {
        const MsfSemaImplicit *rule = &bind->rules->implicits[r];
        if (rule->numbered) {
            bind->scope_kept.v[scope].numbered_rule = (int16_t)r;
        }
        if (!implicit_rule_applies(bind, scope_node, rule, scope)) {
            continue;
        }

        uint32_t token = implicit_anchor_token(bind, scope_node, rule);
        if (rule->numbered) {
            bind->scope_kept.v[scope].numbered_allowed = true;
            bind->scope_kept.v[scope].numbered_token = token;
            continue;
        }

        uint32_t name = implicit_rule_name(bind, rule);
        if (name == MSF_SEMA_NO_NAME) {
            if (bind->out->out_of_memory) {
                return false;
            }
            continue;
        }

        bool from_typed = rule->from_field != 0 || rule->nfallback != 0;
        int32_t typed_mode = rule->enclosing
            ? TYPED_ENCLOSING_IMPLICIT
            : rule->superclass
                ? TYPED_SUPERCLASS_IMPLICIT
                : rule->declared
                    ? TYPED_DECLARED_IMPLICIT
                    : (from_typed ? TYPED_FROM_IMPLICIT : -1);

        MsfDecl implicit_decl = {
            .name = name,
            .token = token,
            .node = node_id,
            .typed = typed_mode,
            .typed_node = from_typed ? (uint32_t)r : UINT32_MAX,
            .scope = scope,
            .implicit = true,
            .own = -1
        };
        if (!add_decl(bind, implicit_decl)) {
            return false;
        }
    }

    return true;
}


static bool open_scope(Bind *bind, uint32_t node_id, int32_t parent_scope, uint32_t *scope_out) {
    MsfSemaResult *out = bind->out;
    int32_t rule = msf_sema_chain_first(&bind->rules->by_scope, node(bind, node_id)->kind);
    *scope_out = (uint32_t)out->nscopes;

    MsfSemaScopeOf scope_entry = {
        .node = node_id,
        .parent = parent_scope,
        .ordered = rule >= 0 && bind->rules->scopes[rule].ordered
    };
    APPEND(out, out->scopes, out->nscopes, out->scopes_cap, scope_entry);

    ScopeKept kept = {
        .numbered_rule = -1,
        .type_of = -1,
        .type_around = -1
    };
    VEC_APPEND(out, bind->scope_kept, kept);

    bind->opened[node_id] = (int32_t)*scope_out;
    return declare_implicit_names(bind, node_id, *scope_out);
}


/* ============================================================
 * EXPLICIT DECLARATIONS, TYPED RULES, AND SKIPPED NODES
 * ============================================================ */

static bool declare_node_names(
    Bind *bind,
    uint32_t node_id,
    uint32_t scope,
    int32_t opened_scope
) {
    const MsfParserNode *current = node(bind, node_id);

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_declare, current->kind);
         r >= 0;
         r = bind->rules->by_declare.next[r]) {
        const MsfDeclare *rule = &bind->rules->declares[r];
        if (node_matches_any_selector(bind, current, rule->unless)) {
            continue;
        }

        if (rule->fields.n == 0) {
            if ((bind->marks[node_id] & PATTERN_DONE) != 0) {
                continue;
            }
            Seen seen = compute_seen_window(bind, rule, node_id, scope);
            if (!bind_pattern(bind, node_id, scope, &seen)) {
                return false;
            }
            continue;
        }

        for (uint32_t f = 0; f < rule->fields.n; f++) {
            uint16_t field = bind->rules->selectors[rule->fields.at + f].id;
            bool matched_field = false;

            for (uint32_t i = 0; i < current->nkids; i++) {
                uint32_t child_id = kid(bind, current, i);
                const MsfParserNode *child = node(bind, child_id);
                if (child->field != field) {
                    continue;
                }

                matched_field = true;
                uint32_t target_scope = resolve_kid_scope(
                    bind,
                    current,
                    child,
                    scope,
                    opened_scope
                );
                Seen seen = compute_seen_window(bind, rule, node_id, target_scope);

                bool ok = rule->pattern
                    ? bind_pattern(bind, child_id, target_scope, &seen)
                    : (child->kind == MSF_PARSER_LEAF
                        ? declare_leaf(bind, child_id, target_scope, &seen)
                        : true);
                if (!ok) {
                    return false;
                }
            }

            if (matched_field) {
                break;
            }
        }
    }

    return true;
}


static inline bool is_tuple_kind(const Bind *bind, int32_t kind) {
    return msf_sema_chain_first(&bind->rules->by_tuple, kind) >= 0;
}


/* Finds a shared type annotation on a later sibling (`var x, y: Int`). */
static uint32_t find_shared_type_field(
    const Bind *bind,
    uint32_t node_id,
    const MsfSemaTyped *rule
) {
    if (!rule->share || rule->how != MSF_SEMA_TYPED_TYPE) {
        return UINT32_MAX;
    }

    const MsfParserNode *current = node(bind, node_id);
    if (rule->share_without != 0 && kid_in(bind, current, rule->share_without) != UINT32_MAX) {
        return UINT32_MAX;
    }

    uint32_t parent_id = bind->parent[node_id];
    if (parent_id == UINT32_MAX) {
        return UINT32_MAX;
    }

    const MsfParserNode *parent = node(bind, parent_id);
    bool passed_self = false;

    for (uint32_t i = 0; i < parent->nkids; i++) {
        uint32_t sibling_id = kid(bind, parent, i);
        if (sibling_id == node_id) {
            passed_self = true;
            continue;
        }
        if (!passed_self) {
            continue;
        }

        const MsfParserNode *sibling = node(bind, sibling_id);
        if (sibling->kind != current->kind) {
            continue;
        }
        if (rule->share_without != 0 &&
            kid_in(bind, sibling, rule->share_without) != UINT32_MAX) {
            return UINT32_MAX;
        }

        uint32_t type_node = kid_in(bind, sibling, rule->field);
        if (type_node != UINT32_MAX) {
            return type_node;
        }
    }

    return UINT32_MAX;
}


static void attach_typed_rules(Bind *bind, uint32_t node_id, size_t first_decl) {
    const MsfParserNode *current = node(bind, node_id);
    int32_t first_rule = msf_sema_chain_first(&bind->rules->by_typed, current->kind);
    if (first_rule < 0) {
        return;
    }

    bool deep_binding = node_has_kind_flag(bind, current->kind, MSF_SEMA_NK_BINDING_MATCHED);

    for (size_t d = first_decl; d < bind->out->ndecls; d++) {
        MsfDecl *decl = &bind->out->decls[d];
        if (decl->implicit) {
            continue;
        }

        uint32_t ancestor = bind->parent[decl->node];
        while (ancestor != UINT32_MAX &&
               ancestor != node_id &&
               (deep_binding || is_tuple_kind(bind, node(bind, ancestor)->kind))) {
            ancestor = bind->parent[ancestor];
        }
        if (ancestor != node_id) {
            continue;
        }

        for (int32_t r = first_rule; r >= 0 && decl->typed < 0; r = bind->rules->by_typed.next[r]) {
            const MsfSemaTyped *rule = &bind->rules->typeds[r];
            uint32_t target_node = rule->referred
                ? decl->node
                : (rule->how == MSF_SEMA_TYPED_TYPE || rule->how == MSF_SEMA_TYPED_EXPR
                    ? kid_in(bind, current, rule->field)
                    : node_id);

            if (target_node == UINT32_MAX && rule->share) {
                target_node = find_shared_type_field(bind, node_id, rule);
            }

            bool requires_payload_field =
                (rule->how == MSF_SEMA_TYPED_ENCLOSING || rule->how == MSF_SEMA_TYPED_SELF) &&
                rule->calls &&
                kid_in(bind, current, rule->field) == UINT32_MAX;

            if (target_node == UINT32_MAX || requires_payload_field) {
                continue;
            }

            decl->typed = r;
            decl->typed_node = target_node;
            decl->parameter = rule->parameter;
        }
    }
}


static void mark_skipped_subtree(Bind *bind, const MsfParserNode *parent_node) {
    for (uint32_t i = 0; i < parent_node->nkids; i++) {
        uint32_t child_id = kid(bind, parent_node, i);
        bind->marks[child_id] |= SKIPPED;
        if (node(bind, child_id)->kind != MSF_PARSER_LEAF) {
            mark_skipped_subtree(bind, node(bind, child_id));
        }
    }
}


static void mark_skipped_children(Bind *bind, const MsfParserNode *parent_node) {
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_skip, parent_node->kind);
         r >= 0;
         r = bind->rules->by_skip.next[r]) {
        const MsfSemaSkip *skip_rule = &bind->rules->skips[r];
        if (skip_rule->deep) {
            mark_skipped_subtree(bind, parent_node);
            continue;
        }

        for (uint32_t i = 0; i < parent_node->nkids; i++) {
            uint32_t child_id = kid(bind, parent_node, i);
            const MsfParserNode *child = node(bind, child_id);

            if (child->kind == MSF_PARSER_LEAF &&
                (skip_rule->fields.n == 0 || selects(bind, skip_rule->fields, child->field))) {
                bind->marks[child_id] |= SKIPPED;
            } else if (child->kind != MSF_PARSER_LEAF &&
                       skip_rule->fields.n != 0 &&
                       selects(bind, skip_rule->fields, child->field) &&
                       !selects(bind, skip_rule->except, child->kind) &&
                       child->nkids != 0 &&
                       node(bind, kid(bind, child, 0))->kind == MSF_PARSER_LEAF) {
                bind->marks[kid(bind, child, 0)] |= SKIPPED;
            }
        }
    }
}


/* ============================================================
 * RECURSIVE TREE WALK AND NUMBERED IMPLICIT PARAMETERS
 * ============================================================ */

static bool walk_subtree(Bind *bind, uint32_t node_id, uint32_t scope);


static bool walk_interior_node(
    Bind *bind,
    uint32_t node_id,
    uint32_t scope,
    int32_t opened_scope
) {
    const MsfParserNode *current = node(bind, node_id);

    if (opened_scope < 0 && msf_sema_chain_first(&bind->rules->by_scope, current->kind) >= 0) {
        uint32_t new_scope = 0;
        if (!open_scope(bind, node_id, (int32_t)scope, &new_scope)) {
            return false;
        }
        opened_scope = (int32_t)new_scope;
    }

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_members, current->kind);
         r >= 0;
         r = bind->rules->by_members.next[r]) {
        if (!bind_add_type(bind, current, &bind->rules->members[r], scope)) {
            return false;
        }
    }

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_alias, current->kind);
         r >= 0;
         r = bind->rules->by_alias.next[r]) {
        if (!bind_add_alias(bind, current, &bind->rules->aliases[r])) {
            return false;
        }
    }

    size_t same_start = bind->same_kept.n;
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_same, current->kind);
         r >= 0;
         r = bind->rules->by_same.next[r]) {
        SameKept entry = {
            .node = node_id,
            .rule = (uint32_t)r,
            .first = (uint32_t)bind->out->ndecls,
            .end = 0
        };
        VEC_APPEND(bind->out, bind->same_kept, entry);
    }

    size_t decls_before = bind->out->ndecls;
    if (!declare_node_names(bind, node_id, scope, opened_scope)) {
        return false;
    }
    attach_typed_rules(bind, node_id, decls_before);

    uint32_t lead_leaf = first_leaf(bind, node_id);
    if (is_chain_or_apply(bind, current->kind) &&
        (lead_leaf == UINT32_MAX || (bind->marks[lead_leaf] & SKIPPED) == 0)) {
        VEC_APPEND(bind->out, bind->chains, node_id);
    }

    mark_skipped_children(bind, current);

    for (uint32_t i = 0; i < current->nkids; i++) {
        uint32_t child_id = kid(bind, current, i);
        uint32_t child_scope = resolve_kid_scope(
            bind,
            current,
            node(bind, child_id),
            scope,
            opened_scope
        );
        if (!walk_subtree(bind, child_id, child_scope)) {
            return false;
        }
    }

    for (size_t i = same_start; i < bind->same_kept.n; i++) {
        if (bind->same_kept.v[i].node == node_id) {
            bind->same_kept.v[i].end = (uint32_t)bind->out->ndecls;
        }
    }

    return true;
}


static bool is_callee_keyword_leaf(const Bind *bind, uint32_t node_id) {
    const MsfLexerToken *token = leaf_token_of_kind(bind, node_id, bind->rules->names_declared);
    uint32_t parent_id = bind->parent[node_id];
    if (token == NULL ||
        parent_id == UINT32_MAX ||
        spelled_as(bind, token, bind->rules->names_except)) {
        return false;
    }

    const MsfParserNode *chain_node = node(bind, parent_id);
    if (chain_node->nkids < 2 ||
        kid(bind, chain_node, 0) != node_id ||
        !node_has_kind_flag(bind, chain_node->kind, MSF_SEMA_NK_CHAIN)) {
        return false;
    }

    const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, chain_node, 1))->kind);
    return step != NULL &&
           (step->how == MSF_SEMA_STEP_CALL || step->how == MSF_SEMA_STEP_TRAILING);
}


static bool is_declared_keyword_in_scope(Bind *bind, uint32_t node_id, uint32_t scope) {
    const MsfLexerToken *word = leaf_token_of_kind(bind, node_id, bind->rules->names_declared);
    if (word == NULL || spelled_as(bind, word, bind->rules->names_except)) {
        return false;
    }

    const MsfParserNode *leaf = node(bind, node_id);
    uint32_t text_len = (leaf->kind == MSF_PARSER_LEAF && leaf->length != 0)
        ? leaf->length
        : word->len;
    uint32_t name = msf_names_find(bind->names, bind->src + word->pos, text_len);
    if (name == UINT32_MAX) {
        return false;
    }

    uint32_t token = leaf->first;
    for (int32_t s = (int32_t)scope; s >= 0; s = bind->out->scopes[s].parent) {
        for (size_t d = 0; d < bind->out->ndecls; d++) {
            const MsfDecl *decl = &bind->out->decls[d];
            if (decl->scope == (uint32_t)s &&
                decl->name == name &&
                !decl->parameter &&
                decl->seen_from <= token &&
                !(token >= decl->hidden_first && token < decl->hidden_end)) {
                return true;
            }
        }
    }

    return false;
}


static bool walk_subtree(Bind *bind, uint32_t node_id, uint32_t scope) {
    if (node_is_dropped(bind, node_id)) {
        return true;
    }
    const MsfParserNode *current = node(bind, node_id);
    if (current->kind != MSF_PARSER_LEAF) {
        return walk_interior_node(bind, node_id, scope, -1);
    }

    if ((bind->marks[node_id] & (DECLARED | SKIPPED)) != 0) {
        return true;
    }

    if (is_operator(bind, node_id)) {
        int32_t parent_kind = bind->parent[node_id] != UINT32_MAX
            ? node(bind, bind->parent[node_id])->kind
            : -1;
        const MsfSemaStep *step = step_rule(bind, parent_kind);

        if (node_has_kind_flag(bind, parent_kind, MSF_SEMA_NK_APPLY) ||
            (step != NULL && step->how == MSF_SEMA_STEP_OPERATOR)) {
            return true;
        }

        VEC_APPEND(bind->out, bind->operators, node_id);
        return true;
    }

    if (!is_name(bind, node_id) &&
        !leaf_refers_too(bind, node_id) &&
        !is_callee_keyword_leaf(bind, node_id) &&
        !is_declared_keyword_in_scope(bind, node_id, scope)) {
        return true;
    }

    uint32_t name = 0;
    if (!name_of(bind, node_id, &name)) {
        return false;
    }

    MsfSemaRef ref = {
        .token = current->first,
        .name = name,
        .scope = scope,
        .leaf = node_id
    };
    return add_ref(bind->out, ref);
}


static void link_type_scopes(Bind *bind) {
    MsfSemaResult *out = bind->out;

    for (size_t t = 0; t < out->ntypes; t++) {
        const TypeKept *kept = &bind->type_kept.v[t];
        if (kept->members != UINT32_MAX && bind->opened[kept->members] >= 0) {
            out->types[t].scope = bind->opened[kept->members];
            bind->scope_kept.v[out->types[t].scope].type_of = (int32_t)t;
        }

        out->types[t].own = bind->opened[kept->node];
        if (kept->around && bind->opened[kept->node] >= 0) {
            bind->scope_kept.v[bind->opened[kept->node]].type_around = (int32_t)t;
        }
    }
}


typedef struct {
    uint32_t scope;
    uint32_t index;
    uint32_t name;
} NumberedUse;


static int compare_numbered_uses(const void *left, const void *right) {
    const NumberedUse *a = left;
    const NumberedUse *b = right;

    if (a->scope != b->scope) {
        return a->scope < b->scope ? -1 : 1;
    }
    if (a->index != b->index) {
        return a->index < b->index ? -1 : 1;
    }
    return a->name < b->name ? -1 : (a->name > b->name ? 1 : 0);
}


static bool declare_numbered_implicits(Bind *bind) {
    MsfSemaResult *out = bind->out;
    NumberedUse *uses = NULL;
    size_t count = 0;
    size_t cap = 0;

    for (size_t r = 0; r < out->nrefs; r++) {
        const MsfSemaRef *ref = &out->refs[r];
        uint32_t len = 0;
        const uint8_t *text = msf_names_text(bind->names, ref->name, &len);
        if (text == NULL) {
            continue;
        }

        for (int32_t s = (int32_t)ref->scope; s >= 0; s = out->scopes[s].parent) {
            int16_t rule_id = bind->scope_kept.v[s].numbered_rule;
            if (rule_id < 0) {
                continue;
            }

            uint32_t param_index = 0;
            if (!numbered_index(bind, &bind->rules->implicits[rule_id], text, len, &param_index)) {
                continue;
            }

            if (bind->scope_kept.v[s].numbered_allowed) {
                if (count == cap) {
                    size_t next_cap = cap != 0 ? cap * 2 : 16;
                    NumberedUse *grown = realloc(uses, next_cap * sizeof *grown);
                    if (grown == NULL) {
                        free(uses);
                        out->out_of_memory = true;
                        return false;
                    }
                    uses = grown;
                    cap = next_cap;
                }
                uses[count++] = (NumberedUse) {
                    .scope = (uint32_t)s,
                    .index = param_index,
                    .name = ref->name
                };
            }
            break;
        }
    }

    if (count == 0) {
        return true;
    }

    qsort(uses, count, sizeof *uses, compare_numbered_uses);

    bool ok = true;
    for (size_t i = 0; i < count && ok; i++) {
        if (i > 0 && uses[i].scope == uses[i - 1].scope && uses[i].name == uses[i - 1].name) {
            continue;
        }

        uint32_t scope = uses[i].scope;
        MsfDecl implicit_decl = {
            .name = uses[i].name,
            .token = bind->scope_kept.v[scope].numbered_token,
            .node = out->scopes[scope].node,
            .typed = -1,
            .scope = scope,
            .implicit = true,
            .own = -1
        };
        ok = add_decl(bind, implicit_decl);
    }

    free(uses);
    return ok;
}


bool walk_tree(Bind *bind) {
    uint32_t root = (uint32_t)bind->tree->root;
    uint32_t top_scope = 0;

    if (!open_scope(bind, root, -1, &top_scope) ||
        !walk_interior_node(bind, root, top_scope, (int32_t)top_scope) ||
        !declare_numbered_implicits(bind)) {
        return false;
    }

    link_type_scopes(bind);
    return true;
}
