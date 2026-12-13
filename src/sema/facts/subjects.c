/*
 * subjects.c
 *
 * Enumerates checkable AST and declaration sites (`Subject`) and dispatches each category
 * (`calls`, `refs`, `uses`, `decls`, `nodes`, `typevalue`) into `decide.c`, plus orchestrates
 * `check_calls` across all post-solve verification passes.
 *
 * Ownership and invariants:
 *   - Runs after `solve_types` and `forget_solver_facts` so solved expression types
 *     (`out->expr_tys`), chosen overload targets, write accesses, and closure placements are
 *     available to `lacks`, `conforms`, `changed`/`unchanged`, and concurrency checks.
 */

#include "internal.h"
#include "../typing.h"


/* ============================================================================
 * TARGET OWNERSHIP AND TOKEN LEAF INDEXING
 * ============================================================================ */

bool target_owned_by(Bind *bind, uint32_t target, uint32_t type_name) {
    MsfSemaRef single_ref = { .first = 0, .count = 1 };
    size_t saved_targets = bind->out->ntargets;
    APPEND(bind->out, bind->out->targets, bind->out->ntargets, bind->out->targets_cap, target);
    single_ref.first = (uint32_t)saved_targets;
    bool is_own = inits_of_type(bind, &single_ref, type_name);
    bind->out->ntargets = saved_targets;
    return is_own;
}

bool inits_of_type(Bind *bind, const MsfSemaRef *ref, uint32_t type_name) {
    const MsfSemaResult *out = bind->out;
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t owner = target_owner_name(bind, out->targets[ref->first + idx]);
        if (owner == MSF_SEMA_NO_NAME || owner != type_name) {
            return false;
        }
    }
    return true;
}

const uint32_t *leaves_by_token(Bind *bind, uint32_t *count_out) {
    if (bind->leaf_at_token != NULL) {
        *count_out = bind->leaf_at_token_count;
        return bind->leaf_at_token;
    }

    uint32_t token_count = 0;
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF && cur_node->first + 1 > token_count) {
            token_count = cur_node->first + 1;
        }
    }

    uint32_t *leaf_at = new_array(token_count != 0 ? token_count : 1, sizeof *leaf_at);
    if (leaf_at == NULL) {
        bind->out->out_of_memory = true;
        return NULL;
    }

    for (uint32_t tok_idx = 0; tok_idx < token_count; tok_idx++) {
        leaf_at[tok_idx] = UINT32_MAX;
    }
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            leaf_at[cur_node->first] = node_id;
        }
    }

    bind->leaf_at_token = leaf_at;
    bind->leaf_at_token_count = token_count;
    *count_out = token_count;
    return leaf_at;
}


/* ============================================================================
 * CALL, REFERENCE, USE, DECLARATION, AND NODE SUBJECT PASSES
 * ============================================================================ */

static bool ty_is_unit(Bind *bind, MsfSemaTy type) {
    if (type.kind == MSF_SEMA_TY_TUPLE && type.nargs == 0) {
        return true;
    }
    if (type.kind == MSF_SEMA_TY_NOMINAL && type.nargs == 0) {
        MsfSemaTy aliased = written_alias_named(bind, type.name);
        if (aliased.kind == MSF_SEMA_TY_TUPLE && aliased.nargs == 0) {
            return true;
        }
    }
    return false;
}

static bool target_is_foreign(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return true;
    }
    if (!msf_sema_is_place(target)) {
        return false;
    }
    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    return from->module < bind->nuniverse && bind->universe[from->module]->foreign;
}

static bool ty_is_unit_or_optional_unit(Bind *bind, MsfSemaTy type) {
    uint32_t optional_name = optional_type_name(bind);
    for (int depth = 0; depth < 8; depth++) {
        if (ty_is_unit(bind, type)) {
            return true;
        }
        if (type.kind == MSF_SEMA_TY_OPTIONAL && type.nargs == 1) {
            type = bind->out->tyargs[type.args];
            continue;
        }
        if (type.kind == MSF_SEMA_TY_NOMINAL && type.nargs == 1 && !type.outer &&
            type.name == optional_name) {
            type = bind->out->tyargs[type.args];
            continue;
        }
        break;
    }
    return false;
}

static bool call_is_nonunit(
    Bind *bind,
    uint32_t chain_id,
    const MsfSemaRef *ref,
    uint32_t resolved_target
) {
    if (resolved_target != MSF_SEMA_OUTSIDE) {
        if (target_is_foreign(bind, resolved_target)) {
            return false;
        }
    } else if (ref == NULL || ref->count == 0) {
        return false;
    } else {
        for (uint32_t idx = 0; idx < ref->count; idx++) {
            if (target_is_foreign(bind, bind->out->targets[ref->first + idx])) {
                return false;
            }
        }
    }

    MsfSemaTy ty = solved_ty(bind, chain_id);
    if (ty.kind == MSF_SEMA_TY_NONE ||
        ty.kind == MSF_SEMA_TY_UNRESOLVED_REF ||
        ty.kind == MSF_SEMA_TY_UNRESOLVED_CALL ||
        ty_is_unit_or_optional_unit(bind, ty)) {
        return false;
    }
    if (ty.kind == MSF_SEMA_TY_NOMINAL && ty.nargs == 0 && !ty.outer &&
        spelled_in(bind, bind->rules->bottoms, ty.name)) {
        return false;
    }
    return true;
}

static bool is_config_branch_node(const Bind *bind, int32_t kind) {
    const MsfSemaConditional *cfg = &bind->rules->conditional;
    return cfg->node >= 0 && (kind == cfg->node || selects(bind, cfg->branches, kind));
}

static bool is_statement_scope(const Bind *bind, uint32_t node_id) {
    int32_t sc = msf_sema_chain_first(&bind->rules->by_scope, node(bind, node_id)->kind);
    return sc >= 0 && bind->rules->scopes[sc].ordered && bind->rules->scopes[sc].over.n == 0;
}

static bool single_nonword_kid(const Bind *bind, uint32_t container_id, uint32_t target_id) {
    const MsfParserNode *cnode = node(bind, container_id);
    uint32_t count = 0;
    for (uint32_t i = 0; i < cnode->nkids; i++) {
        uint32_t k = kid(bind, cnode, i);
        if (word_leaf(bind, k)) {
            continue;
        }
        if (k != target_id) {
            return false;
        }
        count++;
    }
    return count == 1;
}

static bool call_is_unconsumed(Bind *bind, uint32_t chain_id) {
    uint32_t cur = chain_id;
    if ((bind->marks[cur] & VALUE_USED) != 0) {
        return false;
    }
    for (uint32_t parent_id = bind->parent[cur];
         parent_id != UINT32_MAX;
         parent_id = bind->parent[cur]) {
        if (through_kid(bind, parent_id) == cur) {
            if (through_optional(bind, parent_id)) {
                return false;
            }
            cur = parent_id;
            if ((bind->marks[cur] & VALUE_USED) != 0) {
                return false;
            }
            continue;
        }
        int32_t parent_kind = node(bind, parent_id)->kind;
        if (is_config_branch_node(bind, parent_kind) &&
            node(bind, cur)->kind != bind->rules->conditional.test) {
            cur = parent_id;
            continue;
        }
        break;
    }

    uint32_t container = bind->parent[cur];
    if (container == UINT32_MAX || !is_statement_scope(bind, container)) {
        return false;
    }
    if ((bind->marks[container] & BUILT_BODY) != 0) {
        return false;
    }

    /* Single-expression branch of an `if`/`switch` used in expression position (`let _ = if c { f() } else { g() }`). */
    uint32_t owner = bind->parent[container];
    if (owner != UINT32_MAX &&
        node_has_kind_flag(bind, node(bind, owner)->kind, MSF_SEMA_NK_OUTER_BRANCH) &&
        single_nonword_kid(bind, container, cur)) {
        uint32_t top = owner;
        while (bind->parent[top] != UINT32_MAX &&
               node_has_kind_flag(bind, node(bind, bind->parent[top])->kind, MSF_SEMA_NK_OUTER_BRANCH)) {
            top = bind->parent[top];
        }
        uint32_t above = bind->parent[top];
        if (above != UINT32_MAX && !is_statement_scope(bind, above)) {
            return false;
        }
    }

    int32_t container_kind = node(bind, container)->kind;

    if (is_closure_kind(bind, container_kind)) {
        int32_t head_kind = bind->rules->closure_head_type_of >= 0
            ? bind->rules->type_ofs[bind->rules->closure_head_type_of].node
            : -1;
        const MsfParserNode *cnode = node(bind, container);
        uint32_t body_count = 0;
        for (uint32_t i = 0; i < cnode->nkids; i++) {
            uint32_t part = kid(bind, cnode, i);
            if (word_leaf(bind, part) || (int32_t)node(bind, part)->kind == head_kind) {
                continue;
            }
            body_count++;
        }
        if (body_count == 1) {
            MsfSemaTy fn_ty = solved_ty(bind, container);
            uint32_t tail = fn_ty.thrown ? 2 : 1;
            if (fn_ty.kind != MSF_SEMA_TY_FUNCTION || fn_ty.nargs < tail) {
                return false;
            }
            MsfSemaTy ret_ty = bind->out->tyargs[fn_ty.args + fn_ty.nargs - tail];
            return ty_is_unit(bind, ret_ty);
        }
    }
    return true;
}

bool check_call_subjects(Bind *bind, const RefIndex *index) {
    if (!checks_of(bind, MSF_SEMA_CHECK_CALLS)) {
        return true;
    }

    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *chain_node = node(bind, node_id);
        if (node_is_dropped(bind, node_id) ||
            !node_has_kind_flag(bind, chain_node->kind, MSF_SEMA_NK_CHAIN)) {
            continue;
        }

        for (uint32_t step_idx = 1; step_idx < chain_node->nkids; step_idx++) {
            uint32_t step_id = kid(bind, chain_node, step_idx);
            const MsfSemaStep *step = step_rule(bind, node(bind, step_id)->kind);
            if (step == NULL ||
                (step->how != MSF_SEMA_STEP_CALL && step->how != MSF_SEMA_STEP_TRAILING) ||
                call_first_step(bind, chain_node, step_idx) != step_idx) {
                continue;
            }

            uint32_t leaf_id = callee_leaf(bind, node_id, step_idx);
            if (leaf_id == UINT32_MAX) {
                continue;
            }

            bool is_final = step_idx + 1 == chain_node->nkids;
            uint32_t resolved_target = MSF_SEMA_OUTSIDE;
            int32_t ci = chain(&bind->calls_by_node, leaf_id);
            if (ci >= 0 && bind->calls_by_node.next[ci] < 0) {
                resolved_target = bind->solved_calls[ci].target;
            }

            const MsfSemaRef *ref = ref_for(bind, index, node(bind, leaf_id)->first);
            Subject subject = {
                .place = node_id,
                .token = node(bind, leaf_id)->first,
                .target = UINT32_MAX,
                .has_resolved_target = resolved_target != MSF_SEMA_OUTSIDE,
                .resolved_target = resolved_target,
                .final = is_final,
                .unit = is_final && ty_is_unit(bind, solved_ty(bind, node_id)),
                .nonunit = is_final && call_is_nonunit(bind, node_id, ref, resolved_target),
                .unconsumed = is_final && call_is_unconsumed(bind, node_id),
                .call_step = step_id,
            };

            bool have_facts = false;
            if (resolved_target != MSF_SEMA_OUTSIDE &&
                facts_of_target(bind, resolved_target, &subject.all)) {
                subject.any = subject.all;
                have_facts = true;
            } else if (facts_of_ref(bind, ref, &subject.all, &subject.any)) {
                have_facts = true;
            }
            if (!have_facts) {
                continue;
            }

            subject.name = ref != NULL ? ref->name : MSF_SEMA_NO_NAME;
            subject.ref = ref;
            if (resolved_target != MSF_SEMA_OUTSIDE) {
                if (!msf_sema_is_place(resolved_target)) {
                    subject.target = resolved_target;
                }
            } else if (ref != NULL && !msf_sema_is_place(bind->out->targets[ref->first])) {
                subject.target = bind->out->targets[ref->first];
            }
            if (ref != NULL) {
                where_targets(bind, ref, &subject.elsewhere, &subject.member);
                subject.top = targets_at_top(bind, ref);
            }
            if (!decide(bind, MSF_SEMA_CHECK_CALLS, &subject)) {
                return false;
            }
        }
    }
    return true;
}

static uint8_t bind_check_mode(const Bind *bind) {
    return (uint8_t)((bind->strict ? 1u : 0u) |
                     (bind->enforced ? 2u : 0u) |
                     (bind->script ? 4u : 0u));
}

static bool subject_kind_asks_lacks(const Bind *bind, uint8_t subject_kind) {
    return subject_kind < MSF_SEMA_NCHECK_SUBJECTS &&
           ((bind->rules->subject_lacks_modes[subject_kind] >> bind_check_mode(bind)) & 1u) != 0;
}

static bool subject_kind_asks_conforms(const Bind *bind, uint8_t subject_kind) {
    return subject_kind < MSF_SEMA_NCHECK_SUBJECTS &&
           ((bind->rules->subject_conforms_modes[subject_kind] >> bind_check_mode(bind)) & 1u) != 0;
}

static void add_lacks_facts(Bind *bind, uint32_t decl_idx, Subject *subject) {
    if (decl_idx == UINT32_MAX || bind->rules->nlacks_fact_ids == 0) {
        return;
    }

    for (uint32_t idx = 0; idx < bind->rules->nlacks_fact_ids; idx++) {
        uint32_t fact_idx = bind->rules->lacks_fact_ids[idx];
        uint32_t matched_type = MSF_SEMA_NO_NAME;
        if (decl_lacks(bind, decl_idx, &bind->rules->facts[fact_idx], &matched_type)) {
            if (subject->lacks_type == MSF_SEMA_NO_NAME) {
                subject->lacks_type = matched_type;
            }
            MsfSemaFacts bit = msf_sema_fact(fact_idx);
            subject->all = msf_sema_facts_or(subject->all, bit);
            subject->any = msf_sema_facts_or(subject->any, bit);
        }
    }
}

static bool ref_checks_ask_changes(const Bind *bind) {
    return ((bind->rules->ref_changes_modes >> bind_check_mode(bind)) & 1u) != 0;
}

bool check_ref_subjects(Bind *bind) {
    if (!checks_of(bind, MSF_SEMA_CHECK_REFS)) {
        return true;
    }

    MsfSemaResult *out = bind->out;
    const uint8_t *claims = NULL;
    if (ref_checks_ask_changes(bind) && bind->ix != NULL) {
        claims = ref_claims(bind);
        if (claims == NULL) {
            return false;
        }
    }

    bool check_lacks = subject_kind_asks_lacks(bind, MSF_SEMA_CHECK_REFS);
    bool ok = true;

    for (size_t ref_idx = 0; ok && ref_idx < out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &out->refs[ref_idx];
        if (ref->leaf == UINT32_MAX || ref->count == 0) {
            continue;
        }

        uint32_t first_target = out->targets[ref->first];
        Subject subject = {
            .place = ref->leaf,
            .token = ref->token,
            .name = ref->name,
            .ref = ref,
            .target = local_decl(bind, first_target),
            .type = MSF_SEMA_NO_NAME,
            .lacks_type = MSF_SEMA_NO_NAME,
        };
        if (!facts_of_ref(bind, ref, &subject.all, &subject.any)) {
            continue;
        }

        if (check_lacks && ref->count == 1) {
            add_lacks_facts(bind, subject.target, &subject);
        }
        where_targets(bind, ref, &subject.elsewhere, &subject.member);
        subject.top = targets_at_top(bind, ref);
        subject.other_base = on_other_base(bind, ref->leaf);
        subject.changed = claims != NULL &&
                          (claims[ref_idx] == CLAIM_STORE || claims[ref_idx] == CLAIM_MODIFY);
        subject.unchanged = claims != NULL && claims[ref_idx] == CLAIM_READ;
        ok = decide(bind, MSF_SEMA_CHECK_REFS, &subject);
    }

    return ok;
}

bool check_use_subjects(Bind *bind) {
    if (!checks_of(bind, MSF_SEMA_CHECK_USES)) {
        return true;
    }

    MsfSemaResult *out = bind->out;
    uint32_t token_count = 0;
    const uint32_t *leaf_at = leaves_by_token(bind, &token_count);
    if (leaf_at == NULL) {
        return false;
    }

    bool ok = true;
    for (size_t ref_idx = 0; ok && ref_idx < out->nrefs; ref_idx++) {
        MsfSemaRef ref = out->refs[ref_idx];
        if (ref.count == 0 || ref.guess) {
            continue;
        }

        uint32_t first_target = out->targets[ref.first];
        Subject subject = {
            .place = ref.token < token_count ? leaf_at[ref.token] : UINT32_MAX,
            .token = ref.token,
            .name = ref.name,
            .ref = &ref,
            .target = local_decl(bind, first_target),
        };
        if (facts_of_ref(bind, &ref, &subject.all, &subject.any)) {
            where_targets(bind, &ref, &subject.elsewhere, &subject.member);
            subject.top = targets_at_top(bind, &ref);
            subject.other_base = on_other_base(bind, subject.place);
            ok = decide(bind, MSF_SEMA_CHECK_USES, &subject);
        }
    }

    return ok;
}

bool check_decl_subjects(Bind *bind) {
    if (!checks_of(bind, MSF_SEMA_CHECK_DECLS)) {
        return true;
    }

    MsfSemaResult *out = bind->out;
    bool asks_uses = bind->rules->clauses_ask_uses;
    bool check_lacks = subject_kind_asks_lacks(bind, MSF_SEMA_CHECK_DECLS);
    bool check_conforms = subject_kind_asks_conforms(bind, MSF_SEMA_CHECK_DECLS);
    uint8_t *use_masks = (asks_uses && bind->ix != NULL) ? decl_uses(bind) : NULL;
    if (asks_uses && bind->ix != NULL && use_masks == NULL) {
        return false;
    }

    /* Maps each maker node to `(min(decl_count, 2) << 8) | together_use_mask`. */
    NodeU32Map makers;
    if (!node_u32_map_init(&makers, out->ndecls)) {
        free(use_masks);
        return false;
    }

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        if (out->decls[decl_idx].implicit ||
            bind->parent[out->decls[decl_idx].node] == UINT32_MAX) {
            continue;
        }
        uint32_t maker_id = maker_of(bind, bind->parent[out->decls[decl_idx].node]);
        uint32_t *entry = node_u32_map_slot(&makers, maker_id);
        uint32_t count = *entry >> 8;
        uint8_t together = count == 0 ? 0xff : (uint8_t)(*entry & 0xff);
        if (count < 2) {
            count++;
        }
        if (use_masks != NULL) {
            uint8_t own_use = use_masks[decl_idx];
            if ((own_use & MSF_SEMA_USE_UNUSED) != 0) {
                own_use |= MSF_SEMA_USE_UNREAD | MSF_SEMA_USE_UNWRITTEN;
            }
            together &= own_use;
        }
        *entry = (count << 8) | together;
    }

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        const MsfDecl *decl = &out->decls[decl_idx];
        if (decl->implicit || bind->parent[decl->node] == UINT32_MAX) {
            continue;
        }

        uint32_t decl_parent = bind->parent[decl->node];
        uint32_t maker_id = maker_of(bind, decl_parent);
        uint32_t maker_info = node_u32_map_get(&makers, maker_id);
        Subject subject = {
            .place = decl_parent,
            .token = decl->token,
            .name = decl->name,
            .target = (uint32_t)decl_idx,
            .all = decl->facts,
            .any = decl->facts,
            .place_of_own = decl_parent,
            .use = use_masks != NULL ? use_masks[decl_idx] : 0,
            .use_together = use_masks != NULL ? (uint8_t)(maker_info & 0xff) : 0,
            .alone = (maker_info >> 8) == 1,
            .type = MSF_SEMA_NO_NAME,
            .lacks_type = MSF_SEMA_NO_NAME,
        };

        if (check_conforms) {
            for (uint32_t idx = 0; idx < bind->rules->nconforms_fact_ids; idx++) {
                uint32_t fact_idx = bind->rules->conforms_fact_ids[idx];
                uint32_t matched_type = MSF_SEMA_NO_NAME;
                if (decl_conforms(
                        bind,
                        (uint32_t)decl_idx,
                        &bind->rules->facts[fact_idx],
                        &matched_type
                    )) {
                    if (subject.type == MSF_SEMA_NO_NAME) {
                        subject.type = matched_type;
                    }
                    MsfSemaFacts bit = msf_sema_fact(fact_idx);
                    subject.all = msf_sema_facts_or(subject.all, bit);
                    subject.any = msf_sema_facts_or(subject.any, bit);
                }
            }
        }
        if (check_lacks) {
            add_lacks_facts(bind, (uint32_t)decl_idx, &subject);
        }
        if (!decide(bind, MSF_SEMA_CHECK_DECLS, &subject)) {
            free(use_masks);
            node_u32_map_free(&makers);
            return false;
        }
    }

    free(use_masks);
    node_u32_map_free(&makers);
    return true;
}

bool check_node_subjects(Bind *bind) {
    MsfSemaFacts wanted = bind->rules->check_nodes_facts;
    if (!checks_of(bind, MSF_SEMA_CHECK_NODES) || !msf_sema_facts_any(wanted)) {
        return true;
    }

    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (node_is_dropped(bind, node_id) || cur_node->kind == MSF_PARSER_LEAF ||
            cur_node->end <= cur_node->first) {
            continue;
        }
        MsfSemaFacts facts = facts_of_node_uncached(bind, node_id, wanted);
        if (!msf_sema_facts_some(facts, wanted)) {
            continue;
        }

        Subject subject = {
            .place = node_id,
            .token = cur_node->first,
            .name = MSF_SEMA_NO_NAME,
            .target = UINT32_MAX,
            .all = facts,
            .any = facts,
            .place_of_own = node_id,
        };
        if (!decide(bind, MSF_SEMA_CHECK_NODES, &subject)) {
            return false;
        }
    }
    return true;
}


/* ============================================================================
 * TYPE-NAME USED AS VALUE CHECKS (`typevalue`) AND PASS ORCHESTRATION
 * ============================================================================ */

static uint32_t find_type_value_place(
    const Bind *bind,
    const MsfSemaTypeValue *rule,
    uint32_t node_id
) {
    uint32_t top_id = node_id;
    for (;;) {
        uint32_t parent_id = bind->parent[top_id];
        uint32_t grand_id = parent_id == UINT32_MAX ? UINT32_MAX : bind->parent[parent_id];
        if (parent_id == UINT32_MAX ||
            node_has_kind_flag(bind, node(bind, parent_id)->kind, MSF_SEMA_NK_CHAIN)) {
            break;
        }
        if (selects(bind, rule->within, node(bind, parent_id)->kind)) {
            top_id = parent_id;
        } else if (grand_id != UINT32_MAX &&
                   selects(bind, rule->within, node(bind, grand_id)->kind) &&
                   kid(bind, node(bind, parent_id), node(bind, parent_id)->nkids - 1) == top_id) {
            top_id = grand_id;
        } else {
            break;
        }
    }

    uint32_t outer_id = bind->parent[top_id];
    if (outer_id == UINT32_MAX || !selects(bind, rule->unless, node(bind, outer_id)->kind)) {
        return UINT32_MAX;
    }
    return top_id;
}

static bool check_type_values(Bind *bind) {
    const MsfSemaTypeValue *rule = &bind->rules->typevalue;
    MsfSemaResult *out = bind->out;
    if (rule->fact < 0 || rule->diag < 0 || !bind->closed) {
        return true;
    }

    uint32_t last_reported = UINT32_MAX;
    for (size_t ref_idx = 0; ref_idx < out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &out->refs[ref_idx];
        if (ref->leaf == UINT32_MAX || ref->count == 0 || ref->guess) {
            continue;
        }

        MsfSemaFacts all;
        MsfSemaFacts any;
        if (!facts_of_ref(bind, ref, &all, &any) || !msf_sema_facts_has(all, rule->fact)) {
            continue;
        }

        uint32_t top_id = find_type_value_place(bind, rule, ref->leaf);
        if (top_id == UINT32_MAX || top_id == last_reported) {
            continue;
        }
        last_reported = top_id;
        APPEND(
            out,
            out->diags,
            out->ndiags,
            out->diags_cap,
            (MsfSemaDiag) {
                (uint32_t)rule->diag,
                node(bind, top_id)->first,
                ref->name,
                MSF_SEMA_NO_NAME,
                MSF_SEMA_NO_NAME,
            }
        );
    }

    for (uint32_t node_id = 0; bind->ix != NULL && node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        uint32_t top_id = cur_node->kind == MSF_PARSER_LEAF
            ? UINT32_MAX
            : find_type_value_place(bind, rule, node_id);
        if (top_id == UINT32_MAX ||
            cur_node->nkids != 2 ||
            !node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CHAIN)) {
            continue;
        }

        uint32_t base_id = kid(bind, cur_node, 0);
        uint32_t step_id = kid(bind, cur_node, 1);
        const MsfSemaStep *step = step_rule(bind, node(bind, step_id)->kind);
        if (node(bind, base_id)->kind != MSF_PARSER_LEAF ||
            step == NULL ||
            step->how != MSF_SEMA_STEP_MEMBER) {
            continue;
        }

        const MsfSemaRef *base_ref = ref_for(bind, bind->ix, node(bind, base_id)->first);
        if (base_ref == NULL ||
            base_ref->count != 1 ||
            !msf_sema_is_place(out->targets[base_ref->first]) ||
            bind->place_from.v[msf_sema_place_index(out->targets[base_ref->first])].from !=
                FROM_MODULE) {
            continue;
        }

        uint32_t leaf_id = kid_in(bind, node(bind, step_id), step->field);
        uint32_t member_name = MSF_SEMA_NO_NAME;
        if (leaf_id == UINT32_MAX || !name_of(bind, leaf_id, &member_name)) {
            continue;
        }

        const PlaceFrom *from =
            &bind->place_from.v[msf_sema_place_index(out->targets[base_ref->first])];
        size_t saved_targets = out->ntargets;
        MsfSemaRef found = {
            .token = node(bind, leaf_id)->first,
            .name = member_name,
            .first = (uint32_t)saved_targets,
            .leaf = UINT32_MAX,
        };
        bool overloads = false;
        MsfSemaFacts all;
        MsfSemaFacts any;
        bool is_type_name = look_in_tops(bind, from->module, &found, &overloads) &&
                            found.count != 0 &&
                            facts_of_ref(bind, &found, &all, &any) &&
                            msf_sema_facts_has(all, rule->fact);
        out->ntargets = saved_targets;

        if (is_type_name) {
            APPEND(
                out,
                out->diags,
                out->ndiags,
                out->diags_cap,
                (MsfSemaDiag) {
                    (uint32_t)rule->diag,
                    node(bind, top_id)->first,
                    member_name,
                    MSF_SEMA_NO_NAME,
                    MSF_SEMA_NO_NAME,
                }
            );
        }
    }
    return true;
}

bool check_calls(Bind *bind, const RefIndex *index) {
    if (!check_call_subjects(bind, index) ||
        !check_ref_subjects(bind) ||
        !check_use_subjects(bind) ||
        !check_decl_subjects(bind) ||
        !check_node_subjects(bind) ||
        !check_level_subjects(bind) ||
        !check_type_values(bind) ||
        !check_write_subjects(bind) ||
        !check_cycle_subjects(bind) ||
        !check_unused(bind) ||
        !check_typed_throws(bind) ||
        !check_exhaustive(bind)) {
        return false;
    }
    return true;
}
