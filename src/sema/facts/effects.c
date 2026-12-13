/*
 * effects.c
 *
 * Post-solve effect diagnostics on closures and function values (`effect` rules in
 * `09-closures-effects.scope`: unhandled `throws` / `async` inside a closure whose expected
 * written function type lacks that effect).
 *
 * Ownership and invariants:
 *   - Stops effect propagation at nested boundaries declared by `x->kinds` so inner closures or
 *     local functions are checked against their own expected types.
 *   - Uses `expected_type_node` (`types/expected.c`) when an explicit annotation exists; solver
 *     function-conversion effect mismatches are reported by `solve/step.c` (`effects_only_step`).
 */

#include "internal.h"


/* ============================================================================
 * CLOSURE EFFECT DETECTION AND DIAGNOSTICS
 * ============================================================================ */

static bool node_throws_value(const Bind *bind, uint16_t kind) {
    return node_has_kind_flag(bind, (int32_t)kind, MSF_SEMA_NK_THROWS_VALUE);
}

static bool has_effect_under(Bind *bind, const MsfSemaEffect *effect, uint32_t node_id) {
    MsfSemaFlags need = msf_sema_flags_or(effect->has, effect->but);
    uint32_t at_nodes[MSF_SEMA_MAX_FLAGS];
    const MsfParserNode *root_node = node(bind, node_id);
    uint8_t eff_idx = (uint8_t)(effect - bind->rules->effects);
    bool is_throwing_effect = ((bind->rules->throwing_effects_mask >> eff_idx) & 1) != 0;
    bool found_effect = false;

    if (root_node->kind == MSF_PARSER_LEAF) {
        return false;
    }

    SemaWalkFrame stack[MSF_SEMA_MAX_DEPTH + 16];
    uint32_t depth = 0;
    stack[depth++] = (SemaWalkFrame){.node = node_id, .next_child = 0, .flag = false};

    while (depth > 0 && !found_effect) {
        SemaWalkFrame *frame = &stack[depth - 1];
        const MsfParserNode *cur_node = node(bind, frame->node);
        if (frame->next_child >= cur_node->nkids) {
            depth--;
            continue;
        }

        uint32_t child_id = kid(bind, cur_node, frame->next_child++);
        const MsfParserNode *child_node = node(bind, child_id);
        if (child_node->kind != MSF_PARSER_LEAF &&
            selects(bind, effect->kinds, child_node->kind)) {
            continue;
        }

        MsfSemaFlags flags = flags_at(bind, child_id, need, at_nodes);
        found_effect = (msf_sema_flags_some(flags, effect->has) ||
                        (is_throwing_effect &&
                         child_node->kind != MSF_PARSER_LEAF &&
                         node_throws_value(bind, child_node->kind))) &&
                       !msf_sema_flags_some(flags, effect->but);

        if (!found_effect && child_node->kind != MSF_PARSER_LEAF && child_node->nkids > 0) {
            if (depth < sizeof(stack) / sizeof(stack[0])) {
                stack[depth++] = (SemaWalkFrame){.node = child_id, .next_child = 0, .flag = false};
            } else {
                note_limit_at_node(bind, child_id);
            }
        }
    }
    return found_effect;
}

static bool function_type_allows_effect(
    Bind *bind,
    uint32_t fn_node,
    const MsfSemaEffect *effect
) {
    const MsfParserNode *cur_node = node(bind, fn_node);
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t child_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, child_id) &&
            spelled_as(bind, &bind->tokens[node(bind, child_id)->first], effect->words)) {
            return true;
        }
    }
    return false;
}

bool node_does_effect(Bind *bind, uint8_t eff_idx, uint32_t node_id, uint32_t head) {
    if (eff_idx >= bind->rules->neffects) {
        return false;
    }
    const MsfSemaEffect *effect = &bind->rules->effects[eff_idx];
    return has_effect_under(bind, effect, node_id) ||
           (head != UINT32_MAX && function_type_allows_effect(bind, head, effect));
}

static bool format_effect_mismatch_types(
    Bind *bind,
    uint32_t fn_node,
    const MsfSemaEffect *effect,
    uint32_t *have_out,
    uint32_t *want_out
) {
    size_t saved_args = bind->out->ntyargs;
    MsfSemaTy written = type_node_ty(bind, NULL, fn_node, 0);
    if (!msf_sema_ty_is_function(written)) {
        bind->out->ntyargs = saved_args;
        return false;
    }

    MsfSemaTy effected = written;
    effected.effects |= (uint8_t)(1u << (effect - bind->rules->effects));
    *want_out = ty_spelled(bind, written, true);
    *have_out = ty_spelled(bind, effected, true);
    bind->out->ntyargs = saved_args;
    return *want_out != MSF_SEMA_NO_NAME && *have_out != MSF_SEMA_NO_NAME;
}

bool check_effects(Bind *bind) {
    const MsfSemaTables *rules = bind->rules;
    for (uint8_t eff_idx = 0; eff_idx < rules->neffects; eff_idx++) {
        const MsfSemaEffect *effect = &rules->effects[eff_idx];
        for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
            const MsfParserNode *cur_node = node(bind, node_id);
            if (node_is_dropped(bind, node_id) || cur_node->kind == MSF_PARSER_LEAF ||
                !selects(bind, effect->kinds, cur_node->kind)) {
                continue;
            }

            uint32_t fn_node = function_type_node(bind, expected_type_node(bind, node_id));
            if (fn_node == UINT32_MAX) {
                continue;
            }
            if (function_type_allows_effect(bind, fn_node, effect) ||
                !has_effect_under(bind, effect, node_id)) {
                continue;
            }

            uint32_t have_spelled = MSF_SEMA_NO_NAME;
            uint32_t want_spelled = MSF_SEMA_NO_NAME;
            if (!format_effect_mismatch_types(
                    bind,
                    fn_node,
                    effect,
                    &have_spelled,
                    &want_spelled
                )) {
                continue;
            }

            PUSH(
                bind->out,
                bind->out->diags,
                bind->out->ndiags,
                bind->out->diags_cap,
                ((MsfSemaDiag) {
                    (uint32_t)effect->diag,
                    cur_node->first,
                    have_spelled,
                    want_spelled,
                    MSF_SEMA_NO_NAME,
                })
            );
        }
    }
    return !bind->out->out_of_memory;
}
