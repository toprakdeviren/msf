/*
 * uses.c
 *
 * Reference mutation claims (`ref_claims`) and file-local declaration usage masks (`decl_uses`
 * for `check decls ... unused unread unwritten`).
 *
 * Every reference reads its target unless claimed by a write (`writes.c`): an assignment stores
 * into its l-value (`CLAIM_STORE`), while `inout`, mutating bases, value-type member writes, and
 * unresolved mutating member/operator calls modify or may modify in place (`CLAIM_MODIFY`,
 * `CLAIM_MAYBE`).
 */

#include "internal.h"


enum {
    SEEN_READ   = 1,
    SEEN_STORE  = 2,
    SEEN_MODIFY = 4
};


/* ============================================================================
 * REFERENCE MUTATION CLAIMS
 * ============================================================================ */

static void claim_leaf_ref(Bind *bind, uint8_t *claims, uint32_t leaf_id, uint8_t claim) {
    const MsfSemaRef *ref = ref_for(bind, bind->ix, node(bind, leaf_id)->first);
    if (ref == NULL) {
        return;
    }
    uint8_t *slot = &claims[ref - bind->out->refs];
    if (claim > *slot) {
        *slot = claim;
    }
}

static void claim_all_leaves_under(Bind *bind, uint8_t *claims, uint32_t node_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind == MSF_PARSER_LEAF) {
        claim_leaf_ref(bind, claims, node_id, CLAIM_MAYBE);
        return;
    }
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        claim_all_leaves_under(bind, claims, kid(bind, cur_node, idx));
    }
}

static bool has_protocol_requirement_owner(Bind *bind, const MsfSemaRef *ref) {
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t kind = MSF_SEMA_NO_NAME;
        if (owner_kind(bind, bind->out->targets[ref->first + idx], &kind) &&
            name_is_protocol_kind(bind, kind)) {
            return true;
        }
    }
    return false;
}

static void claim_written_lvalue(Bind *bind, uint8_t *claims, Written value, uint8_t claim) {
    uint32_t cur_id = value.node;
    uint32_t upto = value.upto;

    for (;;) {
        const MsfParserNode *cur_node = node(bind, cur_id);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            claim_leaf_ref(bind, claims, cur_id, claim);
            return;
        }
        if (node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_THROUGH) &&
            cur_node->nkids == 1) {
            cur_id = kid(bind, cur_node, 0);
            upto = UINT32_MAX;
            continue;
        }
        if (!node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CHAIN) ||
            cur_node->nkids == 0) {
            claim_all_leaves_under(bind, claims, cur_id);
            return;
        }

        uint32_t count = (upto == UINT32_MAX || upto > cur_node->nkids) ? cur_node->nkids : upto;
        if (count <= 1) {
            cur_id = kid(bind, cur_node, 0);
            upto = UINT32_MAX;
            continue;
        }

        const MsfParserNode *last_step = node(bind, kid(bind, cur_node, count - 1));
        const MsfSemaStep *step = step_rule(bind, last_step->kind);
        if (step == NULL || step->how != MSF_SEMA_STEP_MEMBER) {
            claim_all_leaves_under(bind, claims, kid(bind, cur_node, 0));
            return;
        }

        uint32_t member_id = kid_in(bind, last_step, step->field);
        const MsfSemaRef *ref = member_id == UINT32_MAX
            ? NULL
            : ref_for(bind, bind->ix, node(bind, member_id)->first);
        if (ref != NULL && ref->element) {
            upto = count - 1;
            continue;
        }
        if (member_id != UINT32_MAX) {
            claim_leaf_ref(bind, claims, member_id, claim);
        }

        bool is_known = ref != NULL &&
                        ref->count != 0 &&
                        !ref->guess &&
                        !ref->open &&
                        !has_protocol_requirement_owner(bind, ref);
        int through = is_known ? writes_through(bind, ref) : THROUGH_UNKNOWN;
        if (through == THROUGH_NO) {
            return;
        }
        claim = (through == THROUGH_YES && claim != CLAIM_MAYBE) ? CLAIM_MODIFY : CLAIM_MAYBE;
        upto = count - 1;
    }
}

static bool claim_write_visitor(Bind *bind, void *ctx, const Write *write) {
    uint8_t *claims = ctx;
    if (write->value.node != UINT32_MAX) {
        uint8_t claim = write->rule->how == MSF_SEMA_WRITES_FIRST ? CLAIM_STORE : CLAIM_MODIFY;
        claim_written_lvalue(bind, claims, write->value, claim);
    }
    return true;
}

static uint32_t find_member_step_leaf(const Bind *bind, uint32_t step_id) {
    const MsfParserNode *step_node = node(bind, step_id);
    for (uint32_t idx = 0; idx < step_node->nkids; idx++) {
        uint32_t child_id = kid(bind, step_node, idx);
        if (node(bind, child_id)->kind == MSF_PARSER_LEAF && !word_leaf(bind, child_id)) {
            return child_id;
        }
    }
    return UINT32_MAX;
}

static bool member_step_may_mutate(Bind *bind, uint32_t step_id, int32_t mutating_fact) {
    uint32_t leaf_id = find_member_step_leaf(bind, step_id);
    if (leaf_id == UINT32_MAX) {
        return false;
    }
    const MsfSemaRef *ref = ref_for(bind, bind->ix, node(bind, leaf_id)->first);
    if (ref != NULL && ref->element) {
        return false;
    }

    MsfSemaFacts all;
    MsfSemaFacts any;
    if (ref == NULL || ref->count == 0 || !facts_of_ref(bind, ref, &all, &any)) {
        return true;
    }
    return !msf_sema_facts_has(all, (unsigned)mutating_fact) &&
           msf_sema_facts_has(any, (unsigned)mutating_fact);
}

static void claim_unknown_member_bases(Bind *bind, uint8_t *claims) {
    int32_t mut_fact = bind->rules->mutating_base_fact;
    for (size_t chain_idx = 0; mut_fact >= 0 && chain_idx < bind->chains.n; chain_idx++) {
        uint32_t chain_id = bind->chains.v[chain_idx];
        const MsfParserNode *chain_node = node(bind, chain_id);
        if (!node_has_kind_flag(bind, chain_node->kind, MSF_SEMA_NK_CHAIN)) {
            continue;
        }
        for (uint32_t step_idx = 1; step_idx < chain_node->nkids; step_idx++) {
            uint32_t step_id = kid(bind, chain_node, step_idx);
            const MsfSemaStep *step = step_rule(bind, node(bind, step_id)->kind);
            if (step != NULL &&
                step->how == MSF_SEMA_STEP_MEMBER &&
                member_step_may_mutate(bind, step_id, mut_fact)) {
                claim_written_lvalue(
                    bind,
                    claims,
                    (Written) { chain_id, step_idx, UINT32_MAX, UINT32_MAX },
                    CLAIM_MAYBE
                );
            }
        }
    }
}

static bool operator_may_mutate_lhs(Bind *bind, uint32_t leaf_id) {
    const MsfSemaRef *ref = ref_for(bind, bind->ix, node(bind, leaf_id)->first);
    if (ref == NULL || ref->count == 0 || ref->guess) {
        return true;
    }

    uint32_t inout_count = 0;
    ParamBuf params = { 0 };
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        if (!target_signature(bind, bind->out->targets[ref->first + idx], &params)) {
            param_buf_free(&params);
            return true;
        }
        if (params.count != 0 && (param_buf_cdata(&params)[0].flags & MSF_SEMA_PARAM_INOUT) != 0) {
            inout_count++;
        }
    }
    param_buf_free(&params);
    return inout_count != 0 && inout_count < ref->count;
}

static void claim_unknown_operator_operands(Bind *bind, uint8_t *claims) {
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        if (!is_operator(bind, node_id) || bind->parent[node_id] == UINT32_MAX) {
            continue;
        }
        const MsfParserNode *apply_node = node(bind, bind->parent[node_id]);
        for (uint32_t idx = 1; idx < apply_node->nkids; idx++) {
            if (kid(bind, apply_node, idx) == node_id) {
                if (operator_may_mutate_lhs(bind, node_id)) {
                    uint32_t lhs_id = kid(bind, apply_node, idx - 1);
                    claim_written_lvalue(
                        bind,
                        claims,
                        (Written) { lhs_id, UINT32_MAX, UINT32_MAX, UINT32_MAX },
                        CLAIM_MAYBE
                    );
                }
                break;
            }
        }
    }
}

const uint8_t *ref_claims(Bind *bind) {
    if (bind->claims_cache != NULL && bind->claims_cache_nrefs == bind->out->nrefs) {
        return bind->claims_cache;
    }

    uint8_t *claims = new_zeroed_array(bind->out->nrefs + 1, 1);
    if (claims == NULL) {
        bind->out->out_of_memory = true;
        return NULL;
    }
    if (!each_write(bind, claim_write_visitor, claims)) {
        free(claims);
        return NULL;
    }
    claim_unknown_member_bases(bind, claims);
    claim_unknown_operator_operands(bind, claims);
    free(bind->claims_cache);
    bind->claims_cache = claims;
    bind->claims_cache_nrefs = bind->out->nrefs;
    return claims;
}


/* ============================================================================
 * DECLARATION USE MASKS (`MSF_SEMA_USE_*`)
 * ============================================================================ */

static void propagate_same_pattern_uses(const Bind *bind, uint8_t *seen) {
    const MsfSemaResult *out = bind->out;
    for (size_t same_idx = 0; same_idx < bind->same_kept.n; same_idx++) {
        const SameKept *same = &bind->same_kept.v[same_idx];
        for (int pass = 0; pass < 2; pass++) {
            for (size_t first = same->first; first < same->end; first++) {
                for (size_t second = first + 1; second < same->end; second++) {
                    if (out->decls[second].name == out->decls[first].name) {
                        if (pass == 0) {
                            seen[first] |= seen[second];
                        } else {
                            seen[second] |= seen[first];
                        }
                    }
                }
            }
        }
    }
}

static uint8_t use_mask_from_seen(uint8_t seen) {
    if (seen == 0) {
        return MSF_SEMA_USE_UNUSED;
    }
    if (seen == SEEN_STORE) {
        return MSF_SEMA_USE_UNREAD;
    }
    if (seen == SEEN_READ) {
        return MSF_SEMA_USE_UNWRITTEN;
    }
    return 0;
}

uint8_t *decl_uses(Bind *bind) {
    MsfSemaResult *out = bind->out;
    const uint8_t *claims = ref_claims(bind);
    uint8_t *seen = new_zeroed_array(out->ndecls + 1, 1);
    uint8_t *uses = new_zeroed_array(out->ndecls + 1, 1);
    bool ok = claims != NULL && seen != NULL && uses != NULL;

    for (size_t ref_idx = 0; ok && ref_idx < out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &out->refs[ref_idx];
        uint8_t how = SEEN_READ;
        if (ref->count > 1 || ref->leaf == UINT32_MAX) {
            how = SEEN_MODIFY;
        } else if (claims[ref_idx] == CLAIM_STORE) {
            how = SEEN_STORE;
        } else if (claims[ref_idx] != CLAIM_READ) {
            how = SEEN_MODIFY;
        }

        for (uint32_t idx = 0; idx < ref->count; idx++) {
            uint32_t target = out->targets[ref->first + idx];
            if (target != MSF_SEMA_OUTSIDE && !msf_sema_is_place(target)) {
                seen[target] |= how;
            }
        }
    }

    if (ok) {
        propagate_same_pattern_uses(bind, seen);
    }

    for (size_t decl_idx = 0; ok && decl_idx < out->ndecls; decl_idx++) {
        bool is_word_decl = leaf_token_of_kind(
            bind,
            out->decls[decl_idx].node,
            bind->rules->names_declared
        ) != NULL;
        uses[decl_idx] = is_word_decl ? 0 : use_mask_from_seen(seen[decl_idx]);
    }

    free(seen);
    if (!ok) {
        free(uses);
        return NULL;
    }
    return uses;
}
