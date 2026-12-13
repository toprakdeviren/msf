/*
 * nodes.c
 *
 * Low-level AST token and child inspection helpers (`has_kid`, `maker_of`, `words_are`,
 * `version_after_word`, `meets_target`) shared across `facts.c`, `said.c`, and `flags.c`.
 *
 * Ownership and invariants:
 *   - `maker_of(bind, node_id)` memoizes in `bind->holds[node_id]` (`0` = unknown, `1` = no,
 *     `2` = yes) which enclosing declaration statement owns a pattern/binding leaf so modifiers
 *     before the binding (`let`, `var`, `static`, `@MainActor`) are found without rescanning.
 *   - `version_after_word` parses `@available` / `#available` platform version tuples directly
 *     into three integer components without string round-tripping.
 */

#include "internal.h"


/* ============================================================================
 * CHILD, TOKEN, AND VERSION INSPECTION
 * ============================================================================ */

bool has_kid(
    const Bind *bind,
    const MsfParserNode *parent_node,
    MsfSemaList spellings,
    MsfSemaList kinds
) {
    for (uint32_t idx = 0; idx < parent_node->nkids; idx++) {
        uint32_t child_id = kid(bind, parent_node, idx);
        const MsfParserNode *child = node(bind, child_id);
        if (child->kind != MSF_PARSER_LEAF && selects(bind, kinds, child->kind)) {
            return true;
        }
        if (child->end - child->first == 1 &&
            spelled_as(bind, &bind->tokens[child->first], spellings) &&
            ((bind->marks[child_id] & DECLARED) == 0 ||
             spelled_as(bind, &bind->tokens[child->first], bind->rules->names_refer))) {
            return true;
        }
    }
    return false;
}

uint32_t version_after_word(const Bind *bind, uint32_t node_id, uint32_t version_parts[3]) {
    const MsfParserNode *cur_node = node(bind, node_id);
    uint32_t parts = 0;
    bool in_digits = false;
    version_parts[0] = 0;
    version_parts[1] = 0;
    version_parts[2] = 0;

    for (uint32_t tok_idx = cur_node->first + 1; tok_idx < cur_node->end; tok_idx++) {
        const MsfLexerToken *token = &bind->tokens[tok_idx];
        for (uint32_t pos = 0; pos < token->len; pos++) {
            uint8_t byte = bind->src[token->pos + pos];
            if (byte >= '0' && byte <= '9') {
                if (!in_digits && parts < 3) {
                    parts++;
                }
                in_digits = true;
                if (parts != 0) {
                    version_parts[parts - 1] = version_parts[parts - 1] * 10 + (uint32_t)(byte - '0');
                }
            } else if (byte == '.') {
                in_digits = false;
            } else if (byte != ':' && byte != '_') {
                return parts;
            }
        }
    }
    return parts;
}

int version_compare(const uint32_t left[3], const uint32_t right[3]) {
    for (int part = 0; part < 3; part++) {
        if (left[part] != right[part]) {
            return left[part] < right[part] ? -1 : 1;
        }
    }
    return 0;
}

bool meets_target(const Bind *bind, uint32_t node_id, const MsfSemaFact *fact) {
    const MsfSemaTarget *target = bind->target;
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->end <= cur_node->first ||
        (!fact->against && (target == NULL || target->platform == NULL))) {
        return false;
    }
    if (fact->names_target && (target == NULL || target->platform == NULL)) {
        return false;
    }
    if (fact->names_target) {
        const MsfLexerToken *word = &bind->tokens[cur_node->first];
        if (!same_bytes(
                bind->src + word->pos,
                word->len,
                (const uint8_t *)target->platform,
                strlen(target->platform)
            )) {
            return false;
        }
    }
    if (!fact->newer && !fact->reached) {
        return true;
    }

    uint32_t version[3];
    if (version_after_word(bind, node_id, version) == 0) {
        return false;
    }
    const uint32_t *baseline = fact->against ? fact->against_version : target->version;
    int order = version_compare(version, baseline);
    return fact->newer ? order > 0 : order <= 0;
}

uint32_t type_with_params_name(Bind *bind, size_t type_idx) {
    const MsfSemaType *type = &bind->out->types[type_idx];
    if (type->nparams == 0 || type_is_protocol(bind, type->name)) {
        return type->name;
    }
    return format_type_with_params(
        bind,
        type->name,
        bind->out->params + type->params,
        type->nparams
    );
}

bool words_end_with(const Bind *bind, uint32_t first, uint32_t end, MsfSemaList list) {
    for (uint32_t tok_idx = first; tok_idx < end; tok_idx++) {
        const MsfLexerToken *token = &bind->tokens[tok_idx];
        for (uint32_t slot = 0; slot < list.n; slot++) {
            const uint32_t *sp = &bind->rules->spellings[2 * (list.at + slot)];
            if (token->len >= sp[1] &&
                memcmp(
                    bind->src + token->pos + token->len - sp[1],
                    bind->rules->text + sp[0],
                    sp[1]
                ) == 0) {
                return true;
            }
        }
    }
    return false;
}

uint32_t member_holders(
    Bind *bind,
    uint32_t declaration_node,
    uint16_t in_field,
    MsfSemaFacts facts,
    MsfSemaFacts excluded,
    U32Buf *holders
) {
    u32_buf_clear(holders);
    uint32_t members_id = kid_in(bind, node(bind, declaration_node), in_field);
    const MsfParserNode *members_node = members_id == UINT32_MAX ? NULL : node(bind, members_id);
    MsfSemaFacts wanted = msf_sema_facts_or(facts, excluded);

    for (uint32_t idx = 0; members_node != NULL && idx < members_node->nkids; idx++) {
        uint32_t member_id = kid(bind, members_node, idx);
        const MsfParserNode *member_node = node(bind, member_id);
        MsfSemaFacts own_facts = facts_of_node(bind, member_id, wanted);
        if (msf_sema_facts_all(own_facts, facts) && !msf_sema_facts_some(own_facts, excluded)) {
            if (!u32_buf_push(holders, member_id, &bind->out->out_of_memory)) {
                return holders->count;
            }
            continue;
        }

        for (uint32_t sub_idx = 0;
             member_node->kind != MSF_PARSER_LEAF && sub_idx < member_node->nkids;
             sub_idx++) {
            uint32_t inner_id = kid(bind, member_node, sub_idx);
            MsfSemaFacts inner_facts = facts_of_node(bind, inner_id, wanted);
            if (msf_sema_facts_all(inner_facts, facts) &&
                !msf_sema_facts_some(inner_facts, excluded)) {
                if (!u32_buf_push(holders, inner_id, &bind->out->out_of_memory)) {
                    return holders->count;
                }
            }
        }
    }
    return holders->count;
}

bool kid_has(Bind *bind, uint32_t node_id, MsfSemaFacts all, MsfSemaFacts none) {
    const MsfParserNode *cur_node = node(bind, node_id);
    MsfSemaFacts mask = msf_sema_facts_or(all, none);

    for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
        uint32_t child_id = kid(bind, cur_node, idx);
        MsfSemaFacts child_facts = facts_of_node(bind, child_id, mask);
        if (msf_sema_facts_all(child_facts, all) && !msf_sema_facts_some(child_facts, none)) {
            return true;
        }

        const MsfParserNode *child_node = node(bind, child_id);
        for (uint32_t sub_idx = 0;
             child_node->kind != MSF_PARSER_LEAF && sub_idx < child_node->nkids;
             sub_idx++) {
            MsfSemaFacts grand_facts = facts_of_node(bind, kid(bind, child_node, sub_idx), mask);
            if (msf_sema_facts_all(grand_facts, all) && !msf_sema_facts_some(grand_facts, none)) {
                return true;
            }
        }
    }
    return false;
}

bool words_are(const Bind *bind, uint32_t first, uint32_t end, MsfSemaList list) {
    for (uint32_t tok_idx = first; tok_idx < end; tok_idx++) {
        if (spelled_as(bind, &bind->tokens[tok_idx], list)) {
            return true;
        }
    }
    return false;
}


/* ============================================================================
 * ENCLOSING DECLARATION STATEMENT RESOLUTION
 * ============================================================================ */

static bool holds_declaration(Bind *bind, uint32_t node_id) {
    if (bind->holds[node_id] != 0) {
        return bind->holds[node_id] == 2;
    }

    const MsfParserNode *cur_node = node(bind, node_id);
    bool has_decl = cur_node->kind == MSF_PARSER_LEAF
        ? (bind->marks[node_id] & DECLARED) != 0
        : false;
    for (uint32_t idx = 0;
         cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids && !has_decl;
         idx++) {
        has_decl = holds_declaration(bind, kid(bind, cur_node, idx));
    }

    bind->holds[node_id] = has_decl ? 2 : 1;
    return has_decl;
}

uint32_t maker_of(Bind *bind, uint32_t node_id) {
    uint32_t cur_id = node_id;
    while (bind->parent[cur_id] != UINT32_MAX && bind->opened[bind->parent[cur_id]] < 0) {
        const MsfParserNode *parent_node = node(bind, bind->parent[cur_id]);
        bool sibling_declares = false;
        bool is_initial = cur_id == node_id && bind->opened[node_id] < 0;

        for (uint32_t idx = 0;
             idx < parent_node->nkids &&
             kid(bind, parent_node, idx) != cur_id &&
             !sibling_declares;
             idx++) {
            uint32_t sib_id = kid(bind, parent_node, idx);
            sibling_declares = (!is_initial || node(bind, sib_id)->kind != node(bind, cur_id)->kind) &&
                               holds_declaration(bind, sib_id);
        }
        if (sibling_declares) {
            break;
        }
        cur_id = bind->parent[cur_id];
    }
    return cur_id;
}
