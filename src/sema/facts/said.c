/*
 * said.c
 *
 * Extraction of custom diagnostic message strings and platform availability versions from
 * declaration attributes (`said` rules in `11-availability.scope`, e.g.
 * `@available(*, unavailable, message: "...", renamed: "...")`).
 *
 * Ownership and invariants:
 *   - Stores extracted message/renamed text in `bind->names` as `MsfDecl.said` (`name_id + 1`,
 *     `0` when absent) and availability version text in `MsfDecl.version` (`name_id + 1`, `0`
 *     when absent) so `ModuleDecl` can persist them across files and `.lxmodule` archives.
 */

#include "internal.h"


/* ============================================================================
 * ATTRIBUTE MESSAGE AND RENAMED TEXT EXTRACTION
 * ============================================================================ */

static uint32_t find_said_node_under(
    const Bind *bind,
    uint32_t node_id,
    int depth,
    uint32_t word_offset,
    uint32_t word_length
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind == bind->rules->said_node && cur_node->end > cur_node->first) {
        const MsfLexerToken *first_word = &bind->tokens[cur_node->first];
        if (same_bytes(
                bind->src + first_word->pos,
                first_word->len,
                bind->rules->text + word_offset,
                word_length
            )) {
            return node_id;
        }
    }

    for (uint32_t idx = 0;
         depth < 3 && cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids;
         idx++) {
        uint32_t found = find_said_node_under(
            bind,
            kid(bind, cur_node, idx),
            depth + 1,
            word_offset,
            word_length
        );
        if (found != UINT32_MAX) {
            return found;
        }
    }
    return UINT32_MAX;
}

static uint32_t extract_said_text(
    Bind *bind,
    uint32_t node_id,
    uint32_t word_offset,
    uint32_t word_length,
    uint32_t prefix_offset,
    uint32_t prefix_length,
    uint32_t suffix_offset,
    uint32_t suffix_length
) {
    uint32_t makers[2] = { node_id, maker_of(bind, node_id) };

    for (int maker_idx = 0; maker_idx < 2; maker_idx++) {
        const MsfParserNode *maker_node = node(bind, makers[maker_idx]);
        for (uint32_t idx = 0;
             maker_node->kind != MSF_PARSER_LEAF && idx < maker_node->nkids;
             idx++) {
            uint32_t child_id = kid(bind, maker_node, idx);
            if (node(bind, child_id)->kind == MSF_PARSER_LEAF) {
                continue;
            }

            uint32_t said_id = find_said_node_under(
                bind,
                child_id,
                0,
                word_offset,
                word_length
            );
            if (said_id == UINT32_MAX) {
                continue;
            }

            const MsfParserNode *said_node = node(bind, said_id);
            uint32_t open_tok = UINT32_MAX;
            uint32_t close_tok = UINT32_MAX;
            for (uint32_t tok_idx = said_node->first; tok_idx < said_node->end; tok_idx++) {
                if (bind->tokens[tok_idx].len >= 1 &&
                    bind->src[bind->tokens[tok_idx].pos] == '"') {
                    if (open_tok == UINT32_MAX) {
                        open_tok = tok_idx;
                    }
                    close_tok = tok_idx;
                }
            }
            if (open_tok == UINT32_MAX || close_tok <= open_tok) {
                return 0;
            }

            const MsfLexerToken *first_quote = &bind->tokens[open_tok];
            const MsfLexerToken *last_quote = &bind->tokens[close_tok];
            uint32_t from_pos = first_quote->pos + first_quote->len;
            uint32_t to_pos = last_quote->pos;
            uint32_t inner_len = to_pos > from_pos ? to_pos - from_pos : 0;

            uint64_t total_len = (uint64_t)prefix_length + (uint64_t)inner_len + (uint64_t)suffix_length;
            if (total_len > UINT32_MAX) {
                bind->out->out_of_memory = true;
                return 0;
            }

            uint8_t buffer_inline[512];
            uint8_t *buffer_heap = NULL;
            uint8_t *buffer = buffer_inline;
            if (total_len > sizeof buffer_inline) {
                buffer_heap = malloc((size_t)total_len);
                if (buffer_heap == NULL) {
                    bind->out->out_of_memory = true;
                    return 0;
                }
                buffer = buffer_heap;
            }

            memcpy(buffer, bind->rules->text + prefix_offset, prefix_length);
            memcpy(buffer + prefix_length, bind->src + from_pos, inner_len);
            memcpy(
                buffer + prefix_length + inner_len,
                bind->rules->text + suffix_offset,
                suffix_length
            );

            uint32_t interned = msf_names_add(bind->names, buffer, (uint32_t)total_len);
            free(buffer_heap);
            if (interned == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return 0;
            }
            return interned + 1;
        }
    }
    return 0;
}

uint32_t said_text(Bind *bind, uint32_t node_id) {
    const MsfSemaTables *rules = bind->rules;
    uint32_t said = extract_said_text(
        bind,
        node_id,
        rules->said_word,
        rules->nsaid_word,
        0,
        0,
        0,
        0
    );
    if (said == 0 && rules->nrenamed_word != 0) {
        said = extract_said_text(
            bind,
            node_id,
            rules->renamed_word,
            rules->nrenamed_word,
            rules->renamed_before,
            rules->nrenamed_before,
            rules->renamed_after,
            rules->nrenamed_after
        );
    }
    return said;
}


/* ============================================================================
 * PLATFORM AVAILABILITY VERSION EXTRACTION
 * ============================================================================ */

static uint32_t find_versioned_arg_in(Bind *bind, uint32_t node_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
        const MsfParserNode *child = node(bind, kid(bind, cur_node, idx));
        for (uint32_t sub_idx = 0; child->kind != MSF_PARSER_LEAF && sub_idx < child->nkids; sub_idx++) {
            uint32_t arg_id = kid(bind, child, sub_idx);
            if (node(bind, arg_id)->kind == bind->rules->said_node &&
                msf_sema_facts_some(
                    facts_of_node(bind, arg_id, bind->rules->said_version),
                    bind->rules->said_version
                )) {
                return arg_id;
            }
        }
    }
    return UINT32_MAX;
}

static uint32_t find_versioned_arg(Bind *bind, uint32_t node_id) {
    const MsfSemaTarget *target = bind->target;
    if (bind->rules->said_node < 0 ||
        target == NULL ||
        target->platform == NULL ||
        !msf_sema_facts_any(bind->rules->said_version)) {
        return UINT32_MAX;
    }

    uint32_t arg_id = find_versioned_arg_in(bind, node_id);
    uint32_t maker_id = maker_of(bind, node_id);
    if (arg_id == UINT32_MAX && maker_id != node_id) {
        arg_id = find_versioned_arg_in(bind, maker_id);
    }

    for (uint32_t anc = bind->parent[maker_id];
         arg_id == UINT32_MAX && anc != UINT32_MAX;
         anc = bind->parent[anc]) {
        int32_t scope = bind->opened[anc];
        if (scope >= 0 &&
            (bind->scope_kept.v[scope].type_of >= 0 ||
             bind->scope_kept.v[scope].type_around >= 0)) {
            arg_id = find_versioned_arg_in(bind, anc);
        }
    }
    return arg_id;
}

bool version_requirement(Bind *bind, uint32_t node_id, MsfSemaVersion *out_version) {
    *out_version = (MsfSemaVersion) { .platform = MSF_SEMA_NO_NAME };
    uint32_t arg_id = find_versioned_arg(bind, node_id);
    if (arg_id == UINT32_MAX) {
        return false;
    }

    uint32_t parts = version_after_word(bind, arg_id, out_version->parts);
    if (parts == 0) {
        return false;
    }

    uint32_t platform = target_name(bind);
    if (platform == MSF_SEMA_NO_NAME) {
        return false;
    }

    out_version->platform = platform;
    out_version->nparts = (uint8_t)parts;
    return true;
}

uint32_t version_text(Bind *bind, uint32_t node_id) {
    MsfSemaVersion req;
    if (!version_requirement(bind, node_id, &req)) {
        return 0;
    }

    char buffer[96];
    int used = snprintf(buffer, sizeof buffer, "%s", bind->target->platform);
    for (uint32_t idx = 0; idx < req.nparts && used > 0 && (size_t)used < sizeof buffer; idx++) {
        used += snprintf(
            buffer + used,
            sizeof buffer - (size_t)used,
            idx != 0 ? ".%u" : " %u",
            req.parts[idx]
        );
    }

    uint32_t interned = (used > 0 && (size_t)used < sizeof buffer)
        ? msf_names_add(bind->names, (const uint8_t *)buffer, (uint32_t)used)
        : UINT32_MAX;
    return interned == UINT32_MAX ? 0 : interned + 1;
}
