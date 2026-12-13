/*
 * bodies.c
 *
 * Suppresses body-scoped warnings (`diag d warning body f`) inside any function/closure body that
 * already produced at least one semantic error, matching Swift's error-tainted body suppression.
 */

#include "internal.h"


static uint32_t outermost_body_around(Bind *bind, uint32_t node_id, uint8_t flag) {
    uint32_t at_nodes[MSF_SEMA_MAX_FLAGS];
    uint32_t body_id = UINT32_MAX;

    for (uint32_t cur_id = node_id; cur_id != UINT32_MAX;) {
        if (!msf_sema_flags_has(flags_at(bind, cur_id, msf_sema_flag(flag), at_nodes), (int)flag)) {
            break;
        }
        body_id = at_nodes[flag];
        cur_id = body_id;
    }
    return body_id;
}

static uint32_t tightest_node_around_token(const Bind *bind, uint32_t token) {
    uint32_t found_id = UINT32_MAX;
    uint32_t found_span = UINT32_MAX;

    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        uint32_t span = cur_node->end - cur_node->first;
        if (token >= cur_node->first && token < cur_node->end && span <= found_span) {
            found_id = node_id;
            found_span = span;
        }
    }
    return found_id;
}

static uint32_t *locate_diagnostic_nodes(
    const Bind *bind,
    const uint32_t *leaf_at,
    uint32_t token_count
) {
    const MsfSemaResult *out = bind->out;
    uint32_t *places = new_array(out->ndiags != 0 ? out->ndiags : 1, sizeof *places);
    if (places == NULL) {
        return NULL;
    }

    for (size_t idx = 0; idx < out->ndiags; idx++) {
        uint32_t token = out->diags[idx].token;
        places[idx] = token < token_count ? leaf_at[token] : UINT32_MAX;
        if (places[idx] == UINT32_MAX && !bind->rules->diags[out->diags[idx].diag].warning) {
            places[idx] = tightest_node_around_token(bind, token);
        }
    }
    return places;
}

static bool has_error_in_body(
    Bind *bind,
    const uint32_t *places,
    uint8_t flag,
    uint32_t body_id
) {
    const MsfSemaResult *out = bind->out;
    for (size_t idx = 0; idx < out->ndiags; idx++) {
        const MsfSemaDiagDef *def = &bind->rules->diags[out->diags[idx].diag];
        if (def->warning || def->sil || places[idx] == UINT32_MAX) {
            continue;
        }
        if (outermost_body_around(bind, places[idx], flag) == body_id) {
            return true;
        }
    }
    return false;
}

bool drop_body_warnings(Bind *bind) {
    MsfSemaResult *out = bind->out;
    bool has_body_warning = false;
    for (size_t idx = 0; idx < out->ndiags && !has_body_warning; idx++) {
        has_body_warning = bind->rules->diags[out->diags[idx].diag].body >= 0;
    }
    if (!has_body_warning) {
        return true;
    }

    uint32_t token_count = 0;
    const uint32_t *leaf_at = leaves_by_token(bind, &token_count);
    uint32_t *places = leaf_at != NULL
        ? locate_diagnostic_nodes(bind, leaf_at, token_count)
        : NULL;
    if (places == NULL) {
        return false;
    }

    size_t kept = 0;
    for (size_t idx = 0; idx < out->ndiags; idx++) {
        int body_flag = bind->rules->diags[out->diags[idx].diag].body;
        uint32_t body_id = (body_flag < 0 || places[idx] == UINT32_MAX)
            ? UINT32_MAX
            : outermost_body_around(bind, places[idx], (uint8_t)body_flag);
        if (body_id == UINT32_MAX || !has_error_in_body(bind, places, (uint8_t)body_flag, body_id)) {
            out->diags[kept] = out->diags[idx];
            places[kept++] = places[idx];
        }
    }

    out->ndiags = kept;
    free(places);
    return true;
}
