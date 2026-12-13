/*
 * writes.c
 *
 * Mutation l-value traversal (`each_write`, `check_write_subjects`, `writes_through`) for `.scope`
 * `writes` and `check writes` rules, plus access-path decision recording (`keep_accesses` for
 * `MsfSemaResult.accesses`).
 *
 * Ownership and invariants:
 *   - Discovers every assignment left-hand side, `inout` operator operand, mutating member base,
 *     `inout` call argument (`&x`), and in-place operand across the syntax tree.
 *   - Walks from the innermost written member/subscript outward through value-type bases while
 *     `decide_said` returns `SAID_NONE` and `writes_through` returns `THROUGH_YES`.
 */

#include "internal.h"


static Written make_written_node(uint32_t node_id, uint32_t upto) {
    return (Written) { node_id, upto, UINT32_MAX, UINT32_MAX };
}

static const MsfSemaWrites *find_writes_rule(const Bind *bind, uint8_t how) {
    int32_t rule_idx = msf_sema_chain_first(&bind->rules->by_writes_how, how);
    return rule_idx >= 0 ? &bind->rules->writes[rule_idx] : NULL;
}

static uint32_t enclosing_receiver_of(Bind *bind, const MsfSemaRef *ref, uint32_t leaf_node) {
    if (find_writes_rule(bind, MSF_SEMA_WRITES_ENCLOSING) == NULL || ref->count == 0) {
        return UINT32_MAX;
    }
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        if (!member_target(bind, bind->out->targets[ref->first + idx])) {
            return UINT32_MAX;
        }
    }
    return enclosing_implicit(bind, bind->decl_chains, leaf_node);
}

static bool enclosing_receiver_facts(const Bind *bind, uint32_t decl_idx, MsfSemaFacts *facts) {
    const MsfDecl *decl = &bind->out->decls[decl_idx];
    if (find_writes_rule(bind, MSF_SEMA_WRITES_ENCLOSING) == NULL ||
        !decl->implicit ||
        decl->typed != TYPED_ENCLOSING_IMPLICIT) {
        return false;
    }
    *facts = facts_of_node((Bind *)bind, decl->node, bind->rules->check_writes_facts);
    return true;
}

int writes_through(Bind *bind, const MsfSemaRef *ref) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaFacts all;
    MsfSemaFacts any;
    if (!facts_of_ref(bind, ref, &all, &any)) {
        return THROUGH_UNKNOWN;
    }
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t kind = MSF_SEMA_NO_NAME;
        if (!owner_kind(bind, bind->out->targets[ref->first + idx], &kind)) {
            return THROUGH_UNKNOWN;
        }
    }

    for (int32_t rule_idx = msf_sema_chain_first(&rules->by_writes_how, MSF_SEMA_WRITES_THROUGH);
         rule_idx >= 0;
         rule_idx = rules->by_writes_how.next[rule_idx]) {
        const MsfSemaWrites *rule = &rules->writes[rule_idx];
        if (msf_sema_facts_some(any, rule->but)) {
            continue;
        }
        bool all_match = true;
        for (uint32_t idx = 0; all_match && idx < ref->count; idx++) {
            uint32_t kind = MSF_SEMA_NO_NAME;
            all_match = owner_kind(bind, bind->out->targets[ref->first + idx], &kind) &&
                        spelled_name(bind, kind, rule->kinds);
        }
        if (all_match) {
            return THROUGH_YES;
        }
    }
    return THROUGH_NO;
}

static uint32_t count_implicit_targets(const Bind *bind, const MsfSemaRef *ref) {
    uint32_t count = 0;
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t target = bind->out->targets[ref->first + idx];
        if (target != MSF_SEMA_OUTSIDE &&
            !msf_sema_is_place(target) &&
            bind->out->decls[target].implicit) {
            count++;
        }
    }
    return count;
}

static uint32_t closure_parameter_place(
    const Bind *bind,
    const MsfDecl *decl,
    uint32_t name,
    uint32_t *param_index_out
) {
    if (decl->implicit) {
        int32_t num_rule = bind->rules->numbered_implicit;
        uint32_t length = 0;
        const uint8_t *text = num_rule >= 0 ? msf_names_text(bind->names, name, &length) : NULL;
        if (num_rule >= 0 &&
            numbered_index(bind, &bind->rules->implicits[num_rule], text, length, param_index_out)) {
            return node_has_kind_flag(bind, node(bind, decl->node)->kind, MSF_SEMA_NK_CLOSURE)
                ? decl->node
                : UINT32_MAX;
        }
        return UINT32_MAX;
    }

    uint32_t slot_id = decl->node;
    uint32_t head_id = bind->parent[slot_id];
    const MsfSemaTypeOf *rule = head_id == UINT32_MAX ? NULL : type_rule(bind, head_id);
    if (rule != NULL && rule->params < 0 && bind->parent[head_id] != UINT32_MAX) {
        slot_id = head_id;
        head_id = bind->parent[head_id];
        rule = type_rule(bind, head_id);
    }
    if (rule == NULL ||
        rule->how != MSF_SEMA_TYPE_FUNCTION ||
        rule->params < 0 ||
        bind->parent[head_id] == UINT32_MAX ||
        !node_has_kind_flag(bind, node(bind, bind->parent[head_id])->kind, MSF_SEMA_NK_CLOSURE)) {
        return UINT32_MAX;
    }

    const MsfParserNode *head_node = node(bind, head_id);
    *param_index_out = 0;
    for (uint32_t idx = 0; idx < head_node->nkids; idx++) {
        uint32_t child_id = kid(bind, head_node, idx);
        if (child_id == slot_id) {
            return bind->parent[head_id];
        }
        if (node(bind, child_id)->kind == rule->params ||
            (node(bind, child_id)->kind == MSF_PARSER_LEAF && !word_leaf(bind, child_id))) {
            (*param_index_out)++;
        }
    }
    return UINT32_MAX;
}

static bool expected_closure_param_facts(
    Bind *bind,
    uint32_t decl_idx,
    uint32_t name,
    MsfSemaFacts *facts
) {
    const MsfDecl *decl = &bind->out->decls[decl_idx];
    const MsfSemaWrites *rule = find_writes_rule(bind, MSF_SEMA_WRITES_EXPECTED);
    bool is_asked = rule != NULL &&
                    (decl->implicit || msf_sema_facts_has(decl->facts, rule->fact));
    uint32_t param_idx = 0;
    uint32_t closure_id = is_asked
        ? closure_parameter_place(bind, decl, name, &param_idx)
        : UINT32_MAX;
    uint32_t fn_id = closure_id == UINT32_MAX
        ? UINT32_MAX
        : function_type_node(bind, expected_type_node(bind, closure_id));
    if (fn_id == UINT32_MAX || node(bind, fn_id)->nkids < 2) {
        return false;
    }

    const MsfParserNode *params_node = node(bind, kid(bind, node(bind, fn_id), 0));
    const MsfSemaTupleOf *tuple = tuple_rule(bind, params_node->kind);
    U32Buf values = { 0 };
    U32Buf labels = { 0 };
    uint32_t count = tuple != NULL ? tuple_elements(bind, params_node, tuple, &values, &labels) : 0;
    uint32_t element_id = param_idx < count ? u32_buf_cdata(&values)[param_idx] : UINT32_MAX;
    u32_buf_free(&values);
    u32_buf_free(&labels);
    if (element_id == UINT32_MAX) {
        return false;
    }

    while (bind->parent[element_id] != UINT32_MAX &&
           node(bind, bind->parent[element_id]) != params_node) {
        element_id = bind->parent[element_id];
    }
    *facts = facts_of_node(bind, element_id, bind->rules->check_writes_facts);
    return true;
}

static bool write_subject_facts(Bind *bind, const MsfSemaRef *ref, Subject *subject) {
    uint32_t first_target = bind->out->targets[ref->first];
    if (ref->count == 1 &&
        first_target != MSF_SEMA_OUTSIDE &&
        !msf_sema_is_place(first_target) &&
        (enclosing_receiver_facts(bind, first_target, &subject->all) ||
         expected_closure_param_facts(bind, first_target, ref->name, &subject->all))) {
        subject->any = subject->all;
        return true;
    }
    return count_implicit_targets(bind, ref) == 0 &&
           facts_of_ref(bind, ref, &subject->all, &subject->any);
}


/* ============================================================================
 * L-VALUE STEP UNWRAPPING AND WRITE PROPAGATION
 * ============================================================================ */

static uint32_t last_written_name(const Bind *bind, Written value, Written *base_out) {
    *base_out = make_written_node(UINT32_MAX, UINT32_MAX);
    for (;;) {
        const MsfParserNode *cur_node = node(bind, value.node);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            return value.node;
        }
        if (node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_THROUGH) &&
            cur_node->nkids == 1) {
            value = make_written_node(kid(bind, cur_node, 0), UINT32_MAX);
            continue;
        }
        if (!node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CHAIN)) {
            return UINT32_MAX;
        }

        uint32_t upto = value.upto == UINT32_MAX ? cur_node->nkids : value.upto;
        if (upto == 1) {
            value = make_written_node(kid(bind, cur_node, 0), UINT32_MAX);
            continue;
        }

        const MsfParserNode *last_step = node(bind, kid(bind, cur_node, upto - 1));
        const MsfSemaStep *step = step_rule(bind, last_step->kind);
        if (step == NULL || step->how != MSF_SEMA_STEP_MEMBER) {
            return UINT32_MAX;
        }
        *base_out = make_written_node(value.node, upto - 1);
        return kid_in(bind, last_step, step->field);
    }
}

static uint32_t last_written_subscript(const Bind *bind, Written value, Written *base_out) {
    for (;;) {
        const MsfParserNode *cur_node = node(bind, value.node);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            return UINT32_MAX;
        }
        if (node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_THROUGH) &&
            cur_node->nkids == 1) {
            value = make_written_node(kid(bind, cur_node, 0), UINT32_MAX);
            continue;
        }

        uint32_t upto = value.upto == UINT32_MAX ? cur_node->nkids : value.upto;
        if (!node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CHAIN) || upto < 2) {
            return UINT32_MAX;
        }

        uint32_t step_id = kid(bind, cur_node, upto - 1);
        const MsfSemaStep *step = step_rule(bind, node(bind, step_id)->kind);
        if (step == NULL || step->how != MSF_SEMA_STEP_SUBSCRIPT) {
            return UINT32_MAX;
        }
        *base_out = make_written_node(value.node, upto - 1);
        return step_id;
    }
}

static bool ask_enclosing_receiver_write(
    Bind *bind,
    Written value,
    uint8_t flag,
    uint32_t at_tok,
    bool through,
    bool subscripted
) {
    Subject subject = {
        .place = value.place,
        .token = at_tok,
        .name = bind->out->decls[value.decl].name,
        .target = value.decl,
        .flags = msf_sema_flag(flag),
        .through = through,
        .subscripted = subscripted,
        .implicit = true,
    };
    if (!enclosing_receiver_facts(bind, value.decl, &subject.all)) {
        return true;
    }
    subject.any = subject.all;
    int said = SAID_NOTHING;
    return decide_said(bind, MSF_SEMA_CHECK_WRITES, &subject, &said);
}

static bool check_write_from(Bind *bind, Written value, uint8_t flag, uint32_t at_tok) {
    bool subscripted = false;
    for (bool through = false;; through = true) {
        if (value.decl != UINT32_MAX) {
            return ask_enclosing_receiver_write(
                bind,
                value,
                flag,
                at_tok,
                through,
                subscripted
            );
        }

        Written base;
        uint32_t sub_step = value.node == UINT32_MAX
            ? UINT32_MAX
            : last_written_subscript(bind, value, &base);
        if (sub_step != UINT32_MAX) {
            const MsfSemaRef *indexed = ref_for(bind, bind->ix, node(bind, sub_step)->first);
            if (indexed == NULL ||
                indexed->count == 0 ||
                indexed->guess ||
                writes_through(bind, indexed) != THROUGH_YES) {
                return true;
            }
            subscripted |= !through;
            value = base;
            continue;
        }

        uint32_t leaf_id = value.node == UINT32_MAX
            ? UINT32_MAX
            : last_written_name(bind, value, &base);
        const MsfSemaRef *ref = leaf_id == UINT32_MAX
            ? NULL
            : ref_for(bind, bind->ix, node(bind, leaf_id)->first);
        if (ref == NULL || ref->count == 0 || ref->guess) {
            return true;
        }

        Subject subject = {
            .place = leaf_id,
            .token = at_tok,
            .name = ref->name,
            .ref = ref,
            .target = local_decl(bind, bind->out->targets[ref->first]),
            .flags = msf_sema_flag(flag),
            .through = through,
            .subscripted = subscripted,
            .implicit = count_implicit_targets(bind, ref) == ref->count,
        };
        if (!write_subject_facts(bind, ref, &subject)) {
            return true;
        }
        where_targets(bind, ref, &subject.elsewhere, &subject.member);
        subject.top = targets_at_top(bind, ref);

        int said = SAID_NOTHING;
        if (!decide_said(bind, MSF_SEMA_CHECK_WRITES, &subject, &said)) {
            return false;
        }
        if (said != SAID_NONE || writes_through(bind, ref) != THROUGH_YES) {
            return true;
        }

        if (base.node == UINT32_MAX) {
            base = (Written) {
                UINT32_MAX,
                UINT32_MAX,
                enclosing_receiver_of(bind, ref, leaf_id),
                leaf_id,
            };
        }
        value = base;
        if (value.node == UINT32_MAX && value.decl == UINT32_MAX) {
            return true;
        }
    }
}

static bool dispatch_write(
    Bind *bind,
    WriteVisit visit,
    void *ctx,
    const MsfSemaWrites *rule,
    Written value,
    uint32_t at_tok
) {
    Write write = { rule, value, at_tok };
    if (visit != NULL) {
        return visit(bind, ctx, &write);
    }
    return rule->how == MSF_SEMA_WRITES_OPERAND ||
           check_write_from(bind, value, rule->flag, at_tok);
}


/* ============================================================================
 * WRITE SITE DISCOVERY ACROSS SYNTAX RULES
 * ============================================================================ */

static bool collect_writes_first_at(
    Bind *bind,
    uint32_t node_id,
    const MsfSemaWrites *rule,
    WriteVisit visit,
    void *ctx
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (!has_kid_of_kind(bind, cur_node, rule->with)) {
        return true;
    }
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t operand_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, operand_id)) {
            continue;
        }
        Written base;
        uint32_t sub_step = last_written_subscript(
            bind,
            make_written_node(operand_id, UINT32_MAX),
            &base
        );
        uint32_t at_tok = sub_step == UINT32_MAX
            ? node(bind, operand_id)->end - 1
            : node(bind, sub_step)->first;
        return dispatch_write(
            bind,
            visit,
            ctx,
            rule,
            make_written_node(operand_id, UINT32_MAX),
            at_tok
        );
    }
    return true;
}

static bool collect_writes_operand_at(
    Bind *bind,
    uint32_t node_id,
    const MsfSemaWrites *rule,
    WriteVisit visit,
    void *ctx
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->nkids == 0) {
        return true;
    }
    uint32_t operand_id = kid(bind, cur_node, cur_node->nkids - 1);
    return dispatch_write(
        bind,
        visit,
        ctx,
        rule,
        make_written_node(operand_id, UINT32_MAX),
        node(bind, operand_id)->end - 1
    );
}

typedef struct {
    Write *v;
    size_t n;
    size_t cap;
} WriteVec;

static bool collect_write_into_cache(Bind *bind, void *ctx, const Write *write) {
    WriteVec *vec = ctx;
    PUSH(bind->out, vec->v, vec->n, vec->cap, *write);
    return !bind->out->out_of_memory;
}

/* Single AST pass for FIRST/OPERAND write rules via AOT `by_writes_node` index (C-1), bucketed
   by rule index so `ensure_writes_cached` emits writes in exact `.scope` rule order. */
static bool collect_writes_by_node_bucketed(
    Bind *bind,
    WriteVec *by_rule,
    uint32_t nwrites
) {
    const MsfSemaTables *rules = bind->rules;
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        if (node_is_dropped(bind, node_id)) {
            continue;
        }
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            continue;
        }
        for (int32_t r = msf_sema_chain_first(&rules->by_writes_node, cur_node->kind);
             r >= 0;
             r = rules->by_writes_node.next[r]) {
            if ((uint32_t)r >= nwrites) {
                continue;
            }
            const MsfSemaWrites *rule = &rules->writes[r];
            bool ok = true;
            if (rule->how == MSF_SEMA_WRITES_FIRST) {
                ok = collect_writes_first_at(bind, node_id, rule, collect_write_into_cache, &by_rule[r]);
            } else if (rule->how == MSF_SEMA_WRITES_OPERAND) {
                ok = collect_writes_operand_at(bind, node_id, rule, collect_write_into_cache, &by_rule[r]);
            }
            if (!ok) {
                return false;
            }
        }
    }
    return true;
}

static bool all_targets_take_first_inout(Bind *bind, const MsfSemaRef *ref) {
    ParamBuf params = { 0 };
    bool ok = ref->count > 0;
    for (uint32_t idx = 0; ok && idx < ref->count; idx++) {
        if (!target_signature(bind, bind->out->targets[ref->first + idx], &params) ||
            params.count == 0 ||
            (param_buf_cdata(&params)[0].flags & MSF_SEMA_PARAM_INOUT) == 0) {
            ok = false;
        }
    }
    param_buf_free(&params);
    return ok;
}

static bool collect_writes_inout(
    Bind *bind,
    const MsfSemaWrites *rule,
    const uint32_t *leaf_at,
    uint32_t token_count,
    WriteVisit visit,
    void *ctx
) {
    for (size_t ref_idx = 0; ref_idx < bind->out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &bind->out->refs[ref_idx];
        uint32_t leaf_id = ref->token < token_count ? leaf_at[ref->token] : UINT32_MAX;
        if (leaf_id == UINT32_MAX ||
            !is_operator(bind, leaf_id) ||
            bind->parent[leaf_id] == UINT32_MAX ||
            !all_targets_take_first_inout(bind, ref)) {
            continue;
        }

        const MsfParserNode *apply_node = node(bind, bind->parent[leaf_id]);
        for (uint32_t idx = 1; idx < apply_node->nkids; idx++) {
            if (kid(bind, apply_node, idx) == leaf_id) {
                uint32_t lhs_id = kid(bind, apply_node, idx - 1);
                if (!dispatch_write(
                        bind,
                        visit,
                        ctx,
                        rule,
                        make_written_node(lhs_id, UINT32_MAX),
                        ref->token
                    )) {
                    return false;
                }
                break;
            }
        }
    }
    return true;
}

static bool calls_nonmutating_witnesses(const Bind *bind, uint32_t callee) {
    if (bind->solved_calls == NULL) {
        return false;
    }
    int32_t call = chain(&bind->calls_by_node, callee);
    if (call < 0) {
        return false;
    }
    for (; call >= 0; call = bind->calls_by_node.next[call]) {
        if (!bind->solved_calls[call].nonmutating_witness) {
            return false;
        }
    }
    return true;
}

static bool collect_writes_base(
    Bind *bind,
    const MsfSemaWrites *rule,
    const uint32_t *leaf_at,
    uint32_t token_count,
    WriteVisit visit,
    void *ctx
) {
    for (size_t ref_idx = 0; ref_idx < bind->out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &bind->out->refs[ref_idx];
        uint32_t leaf_id = ref->token < token_count ? leaf_at[ref->token] : UINT32_MAX;
        uint32_t step_id = leaf_id == UINT32_MAX ? UINT32_MAX : bind->parent[leaf_id];
        uint32_t chain_id = step_id == UINT32_MAX ? UINT32_MAX : bind->parent[step_id];
        MsfSemaFacts all;
        MsfSemaFacts any;
        if (step_id == UINT32_MAX ||
            !facts_of_ref(bind, ref, &all, &any) ||
            !msf_sema_facts_has(all, rule->fact) ||
            calls_nonmutating_witnesses(bind, leaf_id)) {
            continue;
        }

        const MsfParserNode *step_or_chain = node(bind, step_id);
        if (node_has_kind_flag(bind, step_or_chain->kind, MSF_SEMA_NK_CHAIN) &&
            step_or_chain->nkids > 1 &&
            kid(bind, step_or_chain, 0) == leaf_id) {
            Written on_self = {
                UINT32_MAX,
                UINT32_MAX,
                enclosing_receiver_of(bind, ref, leaf_id),
                leaf_id,
            };
            if (on_self.decl != UINT32_MAX &&
                !dispatch_write(bind, visit, ctx, rule, on_self, ref->token)) {
                return false;
            }
            continue;
        }

        const MsfSemaStep *step = step_rule(bind, step_or_chain->kind);
        if (chain_id == UINT32_MAX ||
            step == NULL ||
            step->how != MSF_SEMA_STEP_MEMBER ||
            !node_has_kind_flag(bind, node(bind, chain_id)->kind, MSF_SEMA_NK_CHAIN)) {
            continue;
        }

        const MsfParserNode *chain_node = node(bind, chain_id);
        for (uint32_t idx = 1; idx < chain_node->nkids; idx++) {
            if (kid(bind, chain_node, idx) == step_id) {
                if (!dispatch_write(
                        bind,
                        visit,
                        ctx,
                        rule,
                        make_written_node(chain_id, idx),
                        ref->token
                    )) {
                    return false;
                }
                break;
            }
        }
    }
    return true;
}

static bool all_targets_take_arg_inout(
    Bind *bind,
    const MsfSemaRef *ref,
    const CallArgs *call,
    uint32_t arg_idx
) {
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    bool ok = ref->count > 0;

    for (uint32_t idx = 0; ok && idx < ref->count; idx++) {
        uint32_t target = bind->out->targets[ref->first + idx];
        if (target == MSF_SEMA_OUTSIDE ||
            !target_signature(bind, target, &params) ||
            !call_args_to_params(
                bind,
                bind->out->tyargs,
                param_buf_cdata(&params),
                params.count,
                call,
                &param_of
            ) ||
            (param_buf_cdata(&params)[u32_buf_cdata(&param_of)[arg_idx]].flags &
             MSF_SEMA_PARAM_INOUT) == 0) {
            ok = false;
        }
    }
    param_buf_free(&params);
    u32_buf_free(&param_of);
    return ok;
}

static uint32_t extract_argument_value_node(const Bind *bind, const MsfParserNode *argument) {
    for (uint32_t idx = 0; idx < argument->nkids; idx++) {
        uint32_t child_id = kid(bind, argument, idx);
        if (!word_leaf(bind, child_id)) {
            return child_id;
        }
    }
    return UINT32_MAX;
}

static bool collect_writes_argument(
    Bind *bind,
    const MsfSemaWrites *rule,
    WriteVisit visit,
    void *ctx
) {
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *chain_node = node(bind, node_id);
        if (node_is_dropped(bind, node_id) ||
            chain_node->kind == MSF_PARSER_LEAF ||
            !node_has_kind_flag(bind, chain_node->kind, MSF_SEMA_NK_CHAIN)) {
            continue;
        }

        for (uint32_t step_idx = 1; step_idx < chain_node->nkids; step_idx++) {
            const MsfSemaStep *step = step_rule(
                bind,
                node(bind, kid(bind, chain_node, step_idx))->kind
            );
            if (step == NULL ||
                (step->how != MSF_SEMA_STEP_CALL && step->how != MSF_SEMA_STEP_TRAILING) ||
                call_first_step(bind, chain_node, step_idx) != step_idx) {
                continue;
            }

            uint32_t leaf_id = callee_leaf(bind, node_id, step_idx);
            const MsfSemaRef *ref = leaf_id == UINT32_MAX
                ? NULL
                : ref_for(bind, bind->ix, node(bind, leaf_id)->first);
            CallArgs call = { 0 };
            if (ref == NULL ||
                ref->count == 0 ||
                ref->guess ||
                !call_args(bind, chain_node, step_idx, &call) ||
                call.unsure) {
                call_args_free(&call);
                continue;
            }

            const CallArg *args = call_args_cdata(&call);
            uint32_t arg_count = call_args_count(&call);
            for (uint32_t arg_idx = 0; arg_idx < arg_count; arg_idx++) {
                const MsfParserNode *arg_node = node(bind, args[arg_idx].node);
                uint32_t val_id = arg_node->kind == (uint16_t)rule->node
                    ? extract_argument_value_node(bind, arg_node)
                    : UINT32_MAX;
                bool takes_inout = false;
                if (val_id != UINT32_MAX) {
                    bool solved_hit = false;
                    if (leaf_id != UINT32_MAX && bind->solved_calls != NULL) {
                        for (int32_t ci = chain(&bind->calls_by_node, leaf_id);
                             ci >= 0 && !solved_hit;
                             ci = bind->calls_by_node.next[ci]) {
                            const SolvedCall *sc = &bind->solved_calls[ci];
                            for (uint32_t k = 0; k < sc->nargs; k++) {
                                const SolvedCallArg *sa = &bind->solved_call_args[sc->args_first + k];
                                if (sa->arg_node == args[arg_idx].node || sa->arg_node == val_id) {
                                    takes_inout = (sa->param_flags & MSF_SEMA_PARAM_INOUT) != 0;
                                    solved_hit = true;
                                    break;
                                }
                            }
                        }
                    }
                    if (!solved_hit) {
                        takes_inout = all_targets_take_arg_inout(bind, ref, &call, arg_idx);
                    }
                }
                if (val_id != UINT32_MAX &&
                    takes_inout &&
                    !dispatch_write(
                        bind,
                        visit,
                        ctx,
                        rule,
                        make_written_node(val_id, UINT32_MAX),
                        arg_node->first
                    )) {
                    call_args_free(&call);
                    return false;
                }
            }
            call_args_free(&call);
        }
    }
    return true;
}

static bool ensure_writes_cached(Bind *bind) {
    if (bind->writes_cached && bind->writes_cache_ix == bind->ix) {
        return true;
    }
    free(bind->writes_cache);
    bind->writes_cache = NULL;
    bind->nwrites_cache = 0;
    bind->writes_cached = false;
    bind->writes_cache_ix = NULL;

    uint32_t token_count = 0;
    const uint32_t *leaf_at = leaves_by_token(bind, &token_count);
    if (leaf_at == NULL) {
        return false;
    }

    uint32_t nwrites = bind->rules->nwrites;
    WriteVec *by_rule = nwrites ? new_zeroed_array(nwrites, sizeof *by_rule) : NULL;
    if (nwrites && by_rule == NULL) {
        bind->out->out_of_memory = true;
        return false;
    }

    WriteVec vec = { 0 };
    bool ok = nwrites ? collect_writes_by_node_bucketed(bind, by_rule, nwrites) : true;
    for (uint32_t idx = 0; ok && idx < nwrites; idx++) {
        const MsfSemaWrites *rule = &bind->rules->writes[idx];
        switch (rule->how) {
            case MSF_SEMA_WRITES_FIRST:
            case MSF_SEMA_WRITES_OPERAND:
                for (size_t k = 0; ok && k < by_rule[idx].n; k++) {
                    ok = collect_write_into_cache(bind, &vec, &by_rule[idx].v[k]);
                }
                break;
            case MSF_SEMA_WRITES_INOUT:
                ok = collect_writes_inout(bind, rule, leaf_at, token_count,
                                          collect_write_into_cache, &vec);
                break;
            case MSF_SEMA_WRITES_BASE:
                ok = collect_writes_base(bind, rule, leaf_at, token_count,
                                         collect_write_into_cache, &vec);
                break;
            case MSF_SEMA_WRITES_ARGUMENT:
                ok = collect_writes_argument(bind, rule, collect_write_into_cache, &vec);
                break;
            default:
                ok = true;
                break;
        }
    }

    for (uint32_t idx = 0; idx < nwrites; idx++) {
        free(by_rule[idx].v);
    }
    free(by_rule);

    if (!ok || bind->out->out_of_memory) {
        free(vec.v);
        return false;
    }
    bind->writes_cache = vec.v;
    bind->nwrites_cache = vec.n;
    bind->writes_cache_ix = bind->ix;
    bind->writes_cached = true;
    return true;
}

bool each_write(Bind *bind, WriteVisit visit, void *ctx) {
    if (!ensure_writes_cached(bind)) {
        return false;
    }

    const Write *writes = bind->writes_cache;
    for (size_t i = 0; i < bind->nwrites_cache; i++) {
        const Write *w = &writes[i];
        bool ok = visit != NULL
            ? visit(bind, ctx, w)
            : (w->rule->how == MSF_SEMA_WRITES_OPERAND ||
               check_write_from(bind, w->value, w->rule->flag, w->at));
        if (!ok) {
            return false;
        }
    }
    return !bind->out->out_of_memory;
}

bool check_write_subjects(Bind *bind) {
    if (!checks_of(bind, MSF_SEMA_CHECK_WRITES) || bind->ix == NULL) {
        return true;
    }
    return each_write(bind, NULL, NULL);
}


/* ============================================================================
 * ACCESS-PATH DECISION RECORDING (`MsfSemaResult.accesses`)
 * ============================================================================ */

typedef struct {
    VEC_(MsfSemaAccess) accesses;
    VEC_(MsfSemaAccessStep) steps;
} AccessAccumulator;

static MsfSemaAccessStep make_access_step(
    Bind *bind,
    uint8_t kind,
    uint32_t node_id,
    const MsfSemaRef *ref
) {
    MsfSemaAccessStep step = { .kind = kind, .node = node_id };
    if (ref != NULL && ref->count == 1 && ref->first < bind->out->ntargets) {
        step.decl = msf_sema_target_decl(bind->out, bind->out->targets[ref->first]);
    }
    return step;
}

static bool record_write_access(Bind *bind, void *ctx, const Write *write) {
    AccessAccumulator *acc = ctx;
    MsfSemaResult *out = bind->out;
    MsfSemaAccess access = {
        .how = write->rule->how,
        .node = write->value.node,
        .at = write->at,
        .steps = (uint32_t)acc->steps.n,
    };

    Written value = write->value;
    for (int guard = 0; guard < 256; guard++) {
        if (value.decl != UINT32_MAX) {
            MsfSemaAccessStep self_step = {
                .kind = MSF_SEMA_ACCESS_SELF,
                .node = value.place,
                .decl = msf_sema_file_decl(out, value.decl),
            };
            PUSH(out, acc->steps.v, acc->steps.n, acc->steps.cap, self_step);
            break;
        }
        if (value.node == UINT32_MAX) {
            break;
        }

        Written base;
        uint32_t sub_step = last_written_subscript(bind, value, &base);
        if (sub_step != UINT32_MAX) {
            const MsfSemaRef *sub_ref = ref_for(bind, bind->ix, node(bind, sub_step)->first);
            PUSH(
                out,
                acc->steps.v,
                acc->steps.n,
                acc->steps.cap,
                make_access_step(bind, MSF_SEMA_ACCESS_SUBSCRIPT, sub_step, sub_ref)
            );
            value = base;
            continue;
        }

        uint32_t leaf_id = last_written_name(bind, value, &base);
        const MsfSemaRef *ref = leaf_id == UINT32_MAX
            ? NULL
            : ref_for(bind, bind->ix, node(bind, leaf_id)->first);
        if (leaf_id == UINT32_MAX) {
            MsfSemaAccessStep unknown_step = {
                .kind = MSF_SEMA_ACCESS_UNKNOWN,
                .node = value.node,
            };
            PUSH(out, acc->steps.v, acc->steps.n, acc->steps.cap, unknown_step);
            break;
        }

        bool is_member = base.node != UINT32_MAX;
        for (uint32_t idx = 0; ref != NULL && base.node == UINT32_MAX && idx < ref->count; idx++) {
            is_member = member_target(bind, out->targets[ref->first + idx]);
        }

        uint8_t step_kind = (ref != NULL && ref->element)
            ? MSF_SEMA_ACCESS_ELEMENT
            : (is_member ? MSF_SEMA_ACCESS_MEMBER : MSF_SEMA_ACCESS_ROOT);
        PUSH(
            out,
            acc->steps.v,
            acc->steps.n,
            acc->steps.cap,
            make_access_step(bind, step_kind, leaf_id, ref)
        );

        if (base.node == UINT32_MAX && step_kind == MSF_SEMA_ACCESS_MEMBER && ref != NULL) {
            base = (Written) {
                UINT32_MAX,
                UINT32_MAX,
                enclosing_receiver_of(bind, ref, leaf_id),
                leaf_id,
            };
        }
        if (base.node == UINT32_MAX && base.decl == UINT32_MAX) {
            break;
        }
        value = base;
    }

    access.nsteps = (uint32_t)acc->steps.n - access.steps;
    for (uint32_t idx = 0; idx < access.nsteps / 2; idx++) {
        MsfSemaAccessStep tmp = acc->steps.v[access.steps + idx];
        acc->steps.v[access.steps + idx] = acc->steps.v[access.steps + access.nsteps - 1 - idx];
        acc->steps.v[access.steps + access.nsteps - 1 - idx] = tmp;
    }

    PUSH(out, acc->accesses.v, acc->accesses.n, acc->accesses.cap, access);
    return !out->out_of_memory;
}

static int compare_access_by_node(const void *lhs, const void *rhs) {
    const MsfSemaAccess *a = lhs;
    const MsfSemaAccess *b = rhs;
    if (a->node != b->node) {
        return (a->node > b->node) - (a->node < b->node);
    }
    return (a->steps > b->steps) - (a->steps < b->steps);
}

bool keep_accesses(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (!bind->decisions || bind->decl_chains == NULL) {
        return true;
    }

    RefIndex index;
    if (!ref_index(bind, &index)) {
        return false;
    }

    const RefIndex *saved_ix = bind->ix;
    bind->ix = &index;
    AccessAccumulator acc = { 0 };
    bool ok = each_write(bind, record_write_access, &acc);
    bind->ix = saved_ix;
    free(index.by_token);

    if (acc.accesses.n > 1) {
        qsort(acc.accesses.v, acc.accesses.n, sizeof *acc.accesses.v, compare_access_by_node);
    }
    out->accesses = acc.accesses.v;
    out->naccesses = acc.accesses.n;
    out->access_steps = acc.steps.v;
    out->naccess_steps = acc.steps.n;
    return ok && !out->out_of_memory;
}
