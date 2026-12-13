/*
 * closures.c
 *
 * Token-indexed reference lookup (`RefIndex`), closure escaping classification (`closure_kept`),
 * and main entry point for post-solve fact/context checks (`check_closures_and_effects`).
 *
 * Ownership and invariants:
 *   - Builds a temporary token-to-`MsfSemaRef` table (`bind->ix`) valid for the duration of the
 *     `facts/` diagnostic pass and frees it before returning.
 *   - Classifies a closure argument as escaping (`KEPT_YES`), non-escaping (`KEPT_NO`), or
 *     unknown (`KEPT_UNKNOWN`) only when all candidate signatures agree on the parameter's
 *     `MSF_SEMA_PARAM_ESCAPING` flag.
 */

#include "internal.h"


/* ============================================================================
 * TOKEN-SORTED REFERENCE INDEX
 * ============================================================================ */

const MsfSemaRef *ref_for(const Bind *bind, const RefIndex *index, uint32_t token) {
    int32_t found = ref_search(bind->out->refs, index->n, index->by_token, token);
    return found >= 0 ? &bind->out->refs[found] : NULL;
}

static _Thread_local const MsfSemaRef *sorting_refs;

static int compare_refs_by_token(const void *left_ptr, const void *right_ptr) {
    uint32_t left_idx = *(const uint32_t *)left_ptr;
    uint32_t right_idx = *(const uint32_t *)right_ptr;
    uint32_t left_tok = sorting_refs[left_idx].token;
    uint32_t right_tok = sorting_refs[right_idx].token;
    if (left_tok != right_tok) {
        return left_tok < right_tok ? -1 : 1;
    }
    return left_idx < right_idx ? -1 : (left_idx > right_idx ? 1 : 0);
}

bool ref_index(Bind *bind, RefIndex *index) {
    MsfSemaResult *out = bind->out;
    *index = (RefIndex) { new_array(out->nrefs, sizeof(uint32_t)), out->nrefs };
    if (index->by_token == NULL) {
        return false;
    }

    for (size_t idx = 0; idx < out->nrefs; idx++) {
        index->by_token[idx] = (uint32_t)idx;
    }
    sorting_refs = out->refs;
    qsort(index->by_token, index->n, sizeof *index->by_token, compare_refs_by_token);
    return true;
}


/* ============================================================================
 * CALLEE LEAF RESOLUTION AND CLOSURE ESCAPING CLASSIFICATION
 * ============================================================================ */

uint32_t callee_leaf(const Bind *bind, uint32_t chain_node, uint32_t step_index) {
    const MsfParserNode *cur_chain = node(bind, chain_node);
    while (step_index > 1) {
        uint32_t prev_id = kid(bind, cur_chain, step_index - 1);
        const MsfSemaStep *prev_step = step_rule(bind, node(bind, prev_id)->kind);
        if (prev_step != NULL &&
            (prev_step->how == MSF_SEMA_STEP_CALL ||
             prev_step->how == MSF_SEMA_STEP_TRAILING ||
             prev_step->how == MSF_SEMA_STEP_CHAIN ||
             prev_step->how == MSF_SEMA_STEP_UNWRAP)) {
            step_index--;
            continue;
        }
        if (prev_step == NULL || prev_step->how != MSF_SEMA_STEP_MEMBER) {
            return UINT32_MAX;
        }
        return kid_in(bind, node(bind, prev_id), prev_step->field);
    }

    uint32_t base_id = kid(bind, cur_chain, 0);
    return node(bind, base_id)->kind == MSF_PARSER_LEAF ? base_id : UINT32_MAX;
}

int closure_kept(Bind *bind, const RefIndex *index, uint32_t closure_node) {
    uint32_t expr_id = closure_node;
    uint32_t parent_id = bind->parent[expr_id];
    while (parent_id != UINT32_MAX &&
           node_has_kind_flag(bind, node(bind, parent_id)->kind, MSF_SEMA_NK_THROUGH)) {
        expr_id = parent_id;
        parent_id = bind->parent[expr_id];
    }
    if (parent_id == UINT32_MAX) {
        return KEPT_YES;
    }

    const MsfParserNode *parent_node = node(bind, parent_id);
    if (node_has_kind_flag(bind, parent_node->kind, MSF_SEMA_NK_CHAIN)) {
        const MsfSemaStep *next_step =
            (parent_node->nkids > 1 && kid(bind, parent_node, 0) == expr_id)
            ? step_rule(bind, node(bind, kid(bind, parent_node, 1))->kind)
            : NULL;
        return (next_step != NULL && next_step->how == MSF_SEMA_STEP_CALL) ? KEPT_NO : KEPT_YES;
    }

    uint32_t step_id = UINT32_MAX;
    if (msf_sema_chain_first(&bind->rules->by_call_arg, parent_node->kind) >= 0 &&
        bind->parent[parent_id] != UINT32_MAX) {
        step_id = bind->parent[parent_id];
    } else if (msf_sema_chain_first(&bind->rules->by_call, parent_node->kind) >= 0) {
        step_id = parent_id;
    } else if (msf_sema_chain_first(&bind->rules->by_trailing, parent_node->kind) >= 0) {
        step_id = parent_id;
    } else if (msf_sema_chain_first(&bind->rules->by_trailing_labeled, parent_node->kind) >= 0 &&
               bind->parent[parent_id] != UINT32_MAX) {
        step_id = bind->parent[parent_id];
    }
    if (step_id == UINT32_MAX) {
        return KEPT_YES;
    }

    uint32_t chain_id = bind->parent[step_id];
    if (chain_id == UINT32_MAX ||
        !node_has_kind_flag(bind, node(bind, chain_id)->kind, MSF_SEMA_NK_CHAIN)) {
        return KEPT_UNKNOWN;
    }

    const MsfParserNode *chain_node = node(bind, chain_id);
    uint32_t step_pos = 0;
    while (step_pos < chain_node->nkids && kid(bind, chain_node, step_pos) != step_id) {
        step_pos++;
    }
    step_pos = call_first_step(bind, chain_node, step_pos);

    uint32_t leaf_id = step_pos != 0 ? callee_leaf(bind, chain_id, step_pos) : UINT32_MAX;

    /* Prefer the solver's authoritative SolvedCall decision when available (D-2). */
    if (leaf_id != UINT32_MAX && bind->solved_calls != NULL) {
        for (int32_t ci = chain(&bind->calls_by_node, leaf_id);
             ci >= 0;
             ci = bind->calls_by_node.next[ci]) {
            const SolvedCall *sc = &bind->solved_calls[ci];
            for (uint32_t k = 0; k < sc->nargs; k++) {
                const SolvedCallArg *arg = &bind->solved_call_args[sc->args_first + k];
                if (arg->arg_node != expr_id && arg->arg_node != closure_node) {
                    continue;
                }
                if ((arg->param_flags & MSF_SEMA_PARAM_FUNCTION) == 0 ||
                    (arg->param_flags & MSF_SEMA_PARAM_SELF_UNKNOWN) != 0) {
                    return KEPT_UNKNOWN;
                }
                return (arg->param_flags & MSF_SEMA_PARAM_ESCAPING) != 0 ? KEPT_YES : KEPT_NO;
            }
        }
    }

    const MsfSemaRef *ref = leaf_id == UINT32_MAX
        ? NULL
        : ref_for(bind, index, node(bind, leaf_id)->first);
    CallArgs call = { 0 };
    if (ref == NULL ||
        ref->count == 0 ||
        !call_args(bind, chain_node, step_pos, &call) ||
        call.unsure) {
        call_args_free(&call);
        return KEPT_UNKNOWN;
    }

    const CallArg *args = call_args_cdata(&call);
    uint32_t arg_count = call_args_count(&call);
    uint32_t arg_idx = 0;
    while (arg_idx < arg_count && args[arg_idx].node != expr_id) {
        arg_idx++;
    }
    if (arg_idx == arg_count) {
        call_args_free(&call);
        return KEPT_UNKNOWN;
    }

    int kept = -1;
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t target = bind->out->targets[ref->first + idx];
        if (target == MSF_SEMA_OUTSIDE ||
            !target_signature(bind, target, &params) ||
            !call_args_to_params(
                bind,
                bind->out->tyargs,
                param_buf_cdata(&params),
                params.count,
                &call,
                &param_of
            )) {
            kept = KEPT_UNKNOWN;
            break;
        }

        const MsfSemaParam *param = &param_buf_cdata(&params)[u32_buf_cdata(&param_of)[arg_idx]];
        if ((param->flags & MSF_SEMA_PARAM_FUNCTION) == 0 ||
            (param->flags & MSF_SEMA_PARAM_SELF_UNKNOWN) != 0) {
            kept = KEPT_UNKNOWN;
            break;
        }

        int cur_kept = (param->flags & MSF_SEMA_PARAM_ESCAPING) != 0 ? KEPT_YES : KEPT_NO;
        if (kept >= 0 && kept != cur_kept) {
            kept = KEPT_UNKNOWN;
            break;
        }
        kept = cur_kept;
    }

    param_buf_free(&params);
    u32_buf_free(&param_of);
    call_args_free(&call);
    return kept < 0 ? KEPT_UNKNOWN : kept;
}

bool check_closures_and_effects(Bind *bind) {
    RefIndex index;
    if (!ref_index(bind, &index)) {
        return false;
    }
    bind->ix = &index;
    bool ok = check_calls(bind, &index);
    bind->ix = NULL;
    free(index.by_token);
    return ok;
}
