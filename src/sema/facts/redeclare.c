/*
 * redeclare.c
 *
 * Same-scope duplicate declaration checks (`check_redeclares` for `.scope` `redeclare` rules):
 * groups explicit declarations by `(scope, name)` and reports duplicates that are not separated
 * into mutually exclusive `#if` branches (`apart`) and share the same modifier words and
 * parameter/field signature key.
 */

#include "internal.h"


static uint32_t find_redeclaring_node(
    const Bind *bind,
    const MsfDecl *decl,
    const MsfSemaRedeclare **rule_out
) {
    for (uint32_t anc = bind->parent[decl->node]; anc != UINT32_MAX; anc = bind->parent[anc]) {
        int32_t rule_idx = msf_sema_chain_first(&bind->rules->by_redeclare, node(bind, anc)->kind);
        if (rule_idx >= 0) {
            *rule_out = &bind->rules->redeclares[rule_idx];
            return anc;
        }
        if (bind->opened[anc] >= 0) {
            return UINT32_MAX;
        }
    }
    return UINT32_MAX;
}

static uint32_t collect_conditional_branches(
    const Bind *bind,
    const MsfSemaRedeclare *rule,
    uint32_t node_id,
    uint32_t branches_out[16]
) {
    uint32_t count = 0;
    for (uint32_t child = node_id, parent = bind->parent[node_id];
         parent != UINT32_MAX && count < 16;
         child = parent, parent = bind->parent[parent]) {
        if (node(bind, parent)->kind == rule->apart) {
            branches_out[count++] = selects(bind, rule->branches, node(bind, child)->kind)
                ? child
                : parent;
        }
    }
    return count;
}

static bool are_nodes_apart_in_conditionals(
    const Bind *bind,
    const MsfSemaRedeclare *rule,
    uint32_t first_node,
    uint32_t second_node
) {
    if (rule->apart < 0) {
        return false;
    }
    uint32_t first_branches[16];
    uint32_t second_branches[16];
    uint32_t first_count = collect_conditional_branches(bind, rule, first_node, first_branches);
    uint32_t second_count = collect_conditional_branches(bind, rule, second_node, second_branches);
    return first_count != second_count ||
           memcmp(first_branches, second_branches, first_count * sizeof *first_branches) != 0;
}

static uint32_t redeclare_modifier_mask(
    const Bind *bind,
    const MsfSemaRedeclare *rule,
    const MsfParserNode *decl_node,
    uint32_t name_token
) {
    uint32_t bits = 0;
    uint32_t top_id = (uint32_t)(decl_node - bind->tree->nodes);
    while (bind->parent[top_id] != UINT32_MAX && bind->opened[bind->parent[top_id]] < 0) {
        top_id = bind->parent[top_id];
    }

    for (uint32_t word_idx = 0; word_idx < rule->words.n && word_idx < 32; word_idx++) {
        MsfSemaList single_word = { rule->words.at + word_idx, 1 };
        for (uint32_t tok_idx = node(bind, top_id)->first;
             tok_idx < name_token && ((bits >> word_idx) & 1) == 0;
             tok_idx++) {
            if (spelled_as(bind, &bind->tokens[tok_idx], single_word)) {
                bits |= 1u << word_idx;
            }
        }
        for (uint32_t idx = 0; idx < decl_node->nkids && ((bits >> word_idx) & 1) == 0; idx++) {
            uint32_t child_id = kid(bind, decl_node, idx);
            if (word_leaf(bind, child_id) &&
                spelled_as(bind, &bind->tokens[node(bind, child_id)->first], single_word)) {
                bits |= 1u << word_idx;
            }
        }
    }
    return bits;
}

static bool nodes_same_tokens(const Bind *bind, uint32_t first_id, uint32_t second_id) {
    if (first_id == UINT32_MAX || second_id == UINT32_MAX) {
        return first_id == second_id;
    }
    const MsfParserNode *first_node = node(bind, first_id);
    const MsfParserNode *second_node = node(bind, second_id);
    uint32_t first_count = first_node->end > first_node->first
        ? first_node->end - first_node->first
        : 0;
    uint32_t second_count = second_node->end > second_node->first
        ? second_node->end - second_node->first
        : 0;
    if (first_count != second_count) {
        return false;
    }
    for (uint32_t i = 0; i < first_count; i++) {
        const MsfLexerToken *a = &bind->tokens[first_node->first + i];
        const MsfLexerToken *b = &bind->tokens[second_node->first + i];
        if (!same_bytes(bind->src + a->pos, a->len, bind->src + b->pos, b->len)) {
            return false;
        }
    }
    return true;
}

/* Expands plain and structured non-generic typealiases so `Int` and `MyInt` compare equal. */
static MsfSemaTy canonical_redeclare_ty(Bind *bind, MsfSemaTy ty, int depth) {
    for (int step = 0; step < 8 && depth < 16; step++) {
        if (ty.kind != MSF_SEMA_TY_NOMINAL || ty.nargs != 0 || ty.name == MSF_SEMA_NO_NAME) {
            break;
        }
        MsfSemaTy expanded = written_alias_named(bind, ty.name);
        if (expanded.kind != MSF_SEMA_TY_NONE &&
            !(expanded.kind == MSF_SEMA_TY_NOMINAL && expanded.nargs == 0 &&
              expanded.name == ty.name)) {
            ty = expanded;
            continue;
        }
        uint32_t plain = plain_alias_named(bind, ty.name);
        if (plain != MSF_SEMA_NO_NAME && plain != ty.name) {
            ty.name = plain;
            continue;
        }
        break;
    }
    /* Normalize `Optional<T>` nominal spelling to `MSF_SEMA_TY_OPTIONAL`. */
    uint32_t opt_name = vocab_name(bind, bind->rules->vocab_optional);
    if (ty.kind == MSF_SEMA_TY_NOMINAL && ty.nargs == 1 &&
        opt_name != MSF_SEMA_NO_NAME && ty.name == opt_name) {
        ty.kind = MSF_SEMA_TY_OPTIONAL;
        ty.name = MSF_SEMA_NO_NAME;
    }
    return ty;
}

static bool same_redeclare_ty(Bind *bind, MsfSemaTy left, MsfSemaTy right, int depth) {
    if (depth > 16) {
        return false;
    }
    left = canonical_redeclare_ty(bind, left, depth);
    right = canonical_redeclare_ty(bind, right, depth);

    if (left.kind != right.kind || left.nargs != right.nargs ||
        left.name != right.name || left.effects != right.effects) {
        return false;
    }
    for (uint32_t i = 0; i < left.nargs; i++) {
        if (!same_redeclare_ty(
                bind,
                bind->out->tyargs[left.args + i],
                bind->out->tyargs[right.args + i],
                depth + 1
            )) {
            return false;
        }
    }
    return true;
}

static uint32_t nth_param_type_node(
    const Bind *bind,
    const MsfSemaRedeclare *rule,
    const MsfParserNode *decl_node,
    uint32_t target_idx
) {
    const MsfSemaSignature *sig = signature_rule_of(bind, decl_node->kind);
    uint32_t params_id = sig != NULL ? kid_in(bind, decl_node, sig->params) : UINT32_MAX;
    uint32_t seen = 0;
    for (uint32_t idx = 0;
         params_id != UINT32_MAX && idx < node(bind, params_id)->nkids;
         idx++) {
        const MsfParserNode *param_node = node(bind, kid(bind, node(bind, params_id), idx));
        if (param_node->kind != sig->param) {
            continue;
        }
        if (seen == target_idx) {
            return kid_in(bind, param_node, rule->param_type);
        }
        seen++;
    }
    return UINT32_MAX;
}

static bool same_redeclare_signature(
    Bind *bind,
    const MsfSemaRedeclare *rule,
    const MsfDecl *prev_decl,
    const MsfDecl *cur_decl,
    const MsfParserNode *prev_node,
    const MsfParserNode *cur_node
) {
    bool prev_has_sig = prev_decl->sig != MSF_SEMA_NO_NAME;
    bool cur_has_sig = cur_decl->sig != MSF_SEMA_NO_NAME;
    if (prev_has_sig != cur_has_sig) {
        return false;
    }
    if (prev_has_sig) {
        if (prev_decl->nsig != cur_decl->nsig) {
            return false;
        }
        for (uint32_t i = 0; i < prev_decl->nsig; i++) {
            const MsfSemaParam *p1 = &bind->out->sigs[prev_decl->sig + i];
            const MsfSemaParam *p2 = &bind->out->sigs[cur_decl->sig + i];
            if (p1->label != p2->label) {
                return false;
            }
            if (((p1->flags ^ p2->flags) & (MSF_SEMA_PARAM_VARIADIC | MSF_SEMA_PARAM_INOUT)) != 0) {
                return false;
            }
            if (p1->type.kind != MSF_SEMA_TY_NONE && p2->type.kind != MSF_SEMA_TY_NONE) {
                if (!same_redeclare_ty(bind, p1->type, p2->type, 0)) {
                    return false;
                }
            } else {
                uint32_t t1 = nth_param_type_node(bind, rule, prev_node, i);
                uint32_t t2 = nth_param_type_node(bind, rule, cur_node, i);
                if (!nodes_same_tokens(bind, t1, t2)) {
                    return false;
                }
            }
        }
    }

    for (uint32_t idx = 0; idx < rule->fields.n; idx++) {
        uint16_t field_id = bind->rules->selectors[rule->fields.at + idx].id;
        uint32_t prev_kid = kid_in(bind, prev_node, field_id);
        uint32_t cur_kid = kid_in(bind, cur_node, field_id);
        if (!nodes_same_tokens(bind, prev_kid, cur_kid)) {
            return false;
        }
    }
    return true;
}

typedef struct {
    uint32_t scope;
    uint32_t name;
    uint32_t decl;
} ScopedDeclEntry;

static int compare_scoped_decl_entries(const void *left_ptr, const void *right_ptr) {
    const ScopedDeclEntry *left = left_ptr;
    const ScopedDeclEntry *right = right_ptr;
    if (left->scope != right->scope) {
        return left->scope < right->scope ? -1 : 1;
    }
    if (left->name != right->name) {
        return left->name < right->name ? -1 : 1;
    }
    return left->decl < right->decl ? -1 : (left->decl > right->decl ? 1 : 0);
}

bool check_redeclares(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (bind->rules->nredeclares == 0) {
        return true;
    }

    ScopedDeclEntry *entries = new_array(out->ndecls != 0 ? out->ndecls : 1, sizeof *entries);
    if (entries == NULL) {
        out->out_of_memory = true;
        return false;
    }

    size_t count = 0;
    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        const MsfSemaRedeclare *rule = NULL;
        if (!out->decls[decl_idx].implicit &&
            out->decls[decl_idx].scope != UINT32_MAX &&
            find_redeclaring_node(bind, &out->decls[decl_idx], &rule) != UINT32_MAX) {
            entries[count++] = (ScopedDeclEntry) {
                out->decls[decl_idx].scope,
                out->decls[decl_idx].name,
                (uint32_t)decl_idx,
            };
        }
    }

    qsort(entries, count, sizeof *entries, compare_scoped_decl_entries);

    bool ok = true;

    for (size_t cur_idx = 0; ok && cur_idx < count; cur_idx++) {
        for (size_t prev_idx = cur_idx;
             prev_idx-- > 0 &&
             entries[prev_idx].scope == entries[cur_idx].scope &&
             entries[prev_idx].name == entries[cur_idx].name;) {
            const MsfDecl *prev_decl = &out->decls[entries[prev_idx].decl];
            const MsfDecl *cur_decl = &out->decls[entries[cur_idx].decl];
            const MsfSemaRedeclare *prev_rule = NULL;
            const MsfSemaRedeclare *cur_rule = NULL;
            uint32_t prev_node = find_redeclaring_node(bind, prev_decl, &prev_rule);
            uint32_t cur_node = find_redeclaring_node(bind, cur_decl, &cur_rule);

            if (prev_rule != cur_rule ||
                are_nodes_apart_in_conditionals(bind, prev_rule, prev_node, cur_node) ||
                redeclare_modifier_mask(bind, prev_rule, node(bind, prev_node), prev_decl->token) !=
                    redeclare_modifier_mask(bind, cur_rule, node(bind, cur_node), cur_decl->token)) {
                continue;
            }

            if (!same_redeclare_signature(
                    bind,
                    cur_rule,
                    prev_decl,
                    cur_decl,
                    node(bind, prev_node),
                    node(bind, cur_node)
                )) {
                continue;
            }

            MsfSemaDiag diag = {
                cur_rule->diag,
                cur_decl->token,
                cur_rule->labels ? name_with_labels(bind, cur_decl) : cur_decl->name,
                MSF_SEMA_NO_NAME,
                MSF_SEMA_NO_NAME,
            };
            PUSH(out, out->diags, out->ndiags, out->diags_cap, diag);
            ok = !out->out_of_memory;
            break;
        }
    }

    free(entries);
    return ok;
}
