/*
 * tree.c
 *
 * The tree a parse makes, and the queries on a finished one.
 *
 * A leaf (kind MSF_PARSER_LEAF) is one token. Any other node is a rule's match, its children in
 * MsfParserResult.kids. While a parse runs, the nodes made wait for their parent on
 * parse->waiting; the rule that matches around them takes them as its children.
 *
 * This file owns parse->out->nodes and parse->out->kids (the waiting list's helpers are in
 * internal.h).
 */

#include "internal.h"


/* ============================================================
 * MAKING NODES
 * ============================================================ */

uint32_t make_node(
    Parse *parse,
    int32_t kind,
    uint32_t first,
    uint32_t end,
    const uint32_t *children,
    size_t count
) {
    MsfParserResult *out = parse->out;

    if (parse_stopped(parse)) {
        return UINT32_MAX;
    }
    if (out->nnodes >= MSF_PARSER_MAX_NODES || count > MSF_PARSER_MAX_KIDS - out->nkids) {
        out->too_large = true;
        return UINT32_MAX;
    }

    MsfParserNode node = {
        .kind = kind,
        .first = first,
        .end = end,
        .kids = (uint32_t)out->nkids,
        .nkids = (uint32_t)count
    };

    MAKE_ROOM(parse, out->nodes, out->nnodes, out->nodes_cap);
    if (parse->out_of_memory) {
        return UINT32_MAX;
    }
    MAKE_ROOM_FOR(parse, out->kids, out->nkids, out->kids_cap, count);
    if (parse->out_of_memory) {
        return UINT32_MAX;
    }

    if (count != 0) {
        memcpy(out->kids + out->nkids, children, count * sizeof *children);
    }
    out->nkids += count;
    uint32_t id = (uint32_t)out->nnodes;
    out->nodes[out->nnodes++] = node;
    return id;
}


uint32_t make_node_over(Parse *parse, int32_t kind, const uint32_t *children, size_t count) {
    const MsfParserNode *nodes = parse->out->nodes;

    uint32_t first = nodes[children[0]].first;
    uint32_t end = nodes[children[count - 1]].end;

    return make_node(parse, kind, first, end, children, count);
}


void parser_push_waiting_slow(Parse *parse, uint32_t node) {
    PUSH(parse, parse->waiting, parse->waiting_count, parse->waiting_cap, node);
}


void make_leaf_slow(Parse *parse, uint32_t token, uint32_t length, bool word) {
    uint32_t leaf = make_node(parse, MSF_PARSER_LEAF, token, token + 1, NULL, 0);

    if (leaf == UINT32_MAX) {
        return;
    }

    parse->out->nodes[leaf].length = length;
    parse->out->nodes[leaf].word = word;

    wait_for_parent(parse, leaf);
}


/* ============================================================
 * QUERIES
 * ============================================================ */

uint16_t msf_parser_field_named(const MsfParserTables *syntax, const char *name) {
    for (uint32_t index = 0; index < syntax->nfields; index++) {
        if (strcmp(syntax->fields[index], name) == 0) {
            return (uint16_t)(index + 1);
        }
    }

    return 0;
}


int32_t msf_parser_field(const MsfParserResult *result, uint32_t node, uint16_t field) {
    if (field == 0) {
        return -1;
    }

    const MsfParserNode *parent = &result->nodes[node];

    for (uint32_t index = 0; index < parent->nkids; index++) {
        uint32_t kid = result->kids[parent->kids + index];

        if (result->nodes[kid].field == field) {
            return (int32_t)kid;
        }
    }

    return -1;
}


void msf_parser_parents(const MsfParserResult *result, uint32_t *parents) {
    for (size_t node = 0; node < result->nnodes; node++) {
        parents[node] = UINT32_MAX;
    }

    for (size_t node = 0; node < result->nnodes; node++) {
        const MsfParserNode *parent = &result->nodes[node];

        for (uint32_t index = 0; index < parent->nkids; index++) {
            parents[result->kids[parent->kids + index]] = (uint32_t)node;
        }
    }
}


MsfParserSpan msf_parser_span(const MsfParserResult *result, const MsfLexerToken *tokens, uint32_t node) {
    const MsfParserNode *spanned = &result->nodes[node];

    if (spanned->first >= result->ntokens) {
        MsfParserSpan empty = {
            .first_token = spanned->first,
            .end_token = spanned->end,
            .line = 1,
            .column = 1,
        };

        if (result->ntokens > 0) {
            const MsfLexerToken *last = &tokens[result->ntokens - 1];
            empty.start = last->pos + last->len;
            empty.end = empty.start;
            empty.line = last->line;
            empty.column = last->col + last->len;
        }

        return empty;
    }

    const MsfLexerToken *first = &tokens[spanned->first];

    /* A node with no token (an empty one) is where its next token starts. */
    MsfParserSpan span = {
        .first_token = spanned->first,
        .end_token = spanned->end,
        .start = first->pos,
        .end = first->pos,
        .line = first->line,
        .column = first->col
    };

    bool is_head_leaf = spanned->kind == MSF_PARSER_LEAF && spanned->length != 0;

    if (spanned->kind != MSF_PARSER_LEAF && spanned->first == spanned->end && !spanned->unordered_precedence) {
        span.start += spanned->empty_offset;
        span.end = span.start;
        span.column += spanned->empty_offset;
    } else if (is_head_leaf) {
        /* A leaf that is the head of its token (the `~=` of `~=<`). */
        span.end = first->pos + spanned->length;
    } else if (spanned->end > spanned->first) {
        const MsfLexerToken *last = &tokens[spanned->end - 1];

        span.end = last->pos + last->len;
    }

    return span;
}


/* ============================================================
 * PRUNING
 * ============================================================ */

/*
 * A node's kids are made before it (make_node), so a parent comes after its kids in the array,
 * and so does its run of MsfParserResult.kids. The tree can then be compacted in place: what is
 * written never passes what is still to be read.
 */
void msf_parser_prune(MsfParserResult *result, const bool *dropped, uint32_t *new_ids) {
    size_t count = result->nnodes;

    for (size_t node = 0; node < count; node++) {
        new_ids[node] = dropped[node] ? UINT32_MAX : 0;
    }

    /* From the last node back: a parent before its kids, so what a removed node holds goes too. */
    for (size_t node = count; node-- > 0;) {
        if (new_ids[node] != UINT32_MAX) {
            continue;
        }

        const MsfParserNode *removed = &result->nodes[node];

        for (uint32_t index = 0; index < removed->nkids; index++) {
            new_ids[result->kids[removed->kids + index]] = UINT32_MAX;
        }
    }

    uint32_t kept_count = 0;

    for (size_t node = 0; node < count; node++) {
        if (new_ids[node] != UINT32_MAX) {
            new_ids[node] = kept_count;
            kept_count++;
        }
    }

    size_t kid_count = 0;

    for (size_t node = 0; node < count; node++) {
        if (new_ids[node] == UINT32_MAX) {
            continue;
        }

        MsfParserNode kept = result->nodes[node];
        uint32_t first_kid = (uint32_t)kid_count;

        for (uint32_t index = 0; index < kept.nkids; index++) {
            uint32_t kid = new_ids[result->kids[kept.kids + index]];

            if (kid != UINT32_MAX) {
                result->kids[kid_count] = kid;
                kid_count++;
            }
        }

        kept.kids = first_kid;
        kept.nkids = (uint32_t)kid_count - first_kid;

        result->nodes[new_ids[node]] = kept;
    }

    result->nnodes = kept_count;
    result->nkids = kid_count;

    if (result->root >= 0) {
        uint32_t root = new_ids[result->root];

        result->root = root == UINT32_MAX ? -1 : (int32_t)root;
    }
}
