/*
 * flags.c
 *
 * Upward syntax-tree context walk (`flags_at`, `flags_at_for`) for `.scope` `context` and `reset`
 * rules, including `guard #available` version dominance across active `#if` branches and
 * diagnostic placeholder resolution (`{name}`, `{other}`, `{third}`).
 *
 * Ownership and invariants:
 *   - Walks outward from a subject's AST node (`node_id`) toward the root until every bit in
 *     `needed` is either activated (`flags`) or blocked by a `reset` node / `reset once` group
 *     (`closed`).
 *   - Records the innermost AST node that activated each flag `f` in `at_nodes[f]` so `inside`,
 *     `outside`, `first`, and `at <flag>` clauses in `decide.c` anchor to the exact scope.
 */

#include "internal.h"


/* ============================================================================
 * AVAILABILITY GUARD DOMINANCE AND ENCLOSING CONTEXT MATCHING
 * ============================================================================ */

static bool declares_type_of_context(Bind *bind, uint32_t node_id, const MsfSemaContext *rule) {
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        if (bind->type_kept.v[type_idx].node != node_id) {
            continue;
        }
        uint32_t name = bind->out->types[type_idx].name;
        uint32_t length = 0;
        const uint8_t *text = msf_names_text(bind->names, name, &length);

        for (uint32_t slot = 0; slot < rule->of.n; slot++) {
            const uint32_t *sp = &bind->rules->spellings[2 * (rule->of.at + slot)];
            if (named_kind_is(bind, text, length, bind->rules->text + sp[0], sp[1])) {
                return true;
            }
        }
        return rule->of_generic && params_of(bind, name, NULL) != 0;
    }
    return false;
}

typedef struct {
    const MsfSemaRef *ref;
    uint32_t parts[3];
    bool checked;
    bool known;
} VersionRequirement;

static bool read_target_version_parts(Bind *bind, uint32_t target, uint32_t parts[3]) {
    if (target == MSF_SEMA_OUTSIDE || bind->target == NULL || bind->target->platform == NULL) {
        return false;
    }
    size_t plat_len = strlen(bind->target->platform);

    if (!msf_sema_is_place(target)) {
        const MsfSemaVersion *ver = &bind->out->decls[target].avail_version;
        if (ver->nparts == 0 || ver->platform == MSF_SEMA_NO_NAME) {
            return false;
        }
        uint32_t length = 0;
        const uint8_t *text = msf_names_text(bind->names, ver->platform, &length);
        if (text == NULL ||
            !same_bytes(text, length, (const uint8_t *)bind->target->platform, plat_len)) {
            return false;
        }
        parts[0] = ver->parts[0];
        parts[1] = ver->parts[1];
        parts[2] = ver->parts[2];
        return true;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from == FROM_MODULE) {
        return false;
    }
    const MsfModule *module = bind->universe[from->module];
    MsfSemaVersion ver_val = module_decl_avail_version(
        module, module_decl_at(module, from->from, from->index)
    );
    const MsfSemaVersion *ver = &ver_val;
    if (ver->nparts == 0 || ver->platform == MSF_SEMA_NO_NAME) {
        return false;
    }
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(&module->names, ver->platform, &length);
    if (text == NULL ||
        !same_bytes(text, length, (const uint8_t *)bind->target->platform, plat_len)) {
        return false;
    }
    parts[0] = ver->parts[0];
    parts[1] = ver->parts[1];
    parts[2] = ver->parts[2];
    return true;
}

/* Uses an enclosing `#available` guard only when it dominates every candidate target. */
static bool read_version_requirement(Bind *bind, VersionRequirement *required) {
    if (required->ref == NULL || required->ref->count == 0) {
        return false;
    }
    for (uint32_t idx = 0; idx < required->ref->count; idx++) {
        uint32_t parts[3] = { 0, 0, 0 };
        if (!read_target_version_parts(
                bind,
                bind->out->targets[required->ref->first + idx],
                parts
            )) {
            return false;
        }
        if (version_compare(parts, required->parts) > 0) {
            memcpy(required->parts, parts, sizeof parts);
        }
    }
    return true;
}

static bool version_node_covers(
    Bind *bind,
    uint32_t node_id,
    MsfSemaFacts facts,
    const uint32_t required[3]
) {
    const MsfParserNode *parent_node = node(bind, node_id);
    for (uint32_t idx = 0;
         parent_node->kind != MSF_PARSER_LEAF && idx < parent_node->nkids;
         idx++) {
        uint32_t arg_id = kid(bind, parent_node, idx);
        uint32_t parts[3];
        if (msf_sema_facts_some(facts_of_node(bind, arg_id, facts), facts) &&
            version_after_word(bind, arg_id, parts) != 0 &&
            version_compare(parts, required) >= 0) {
            return true;
        }
    }
    return false;
}

static bool meets_version_guard(
    Bind *bind,
    uint32_t node_id,
    const MsfSemaContext *rule,
    VersionRequirement *required
) {
    if (rule->version_fact == 0) {
        return true;
    }
    if (!required->checked) {
        required->checked = true;
        required->known = read_version_requirement(bind, required);
    }
    if (!required->known) {
        return false;
    }
    if (rule->version_field != 0) {
        node_id = kid_in(bind, node(bind, node_id), rule->version_field);
    }
    if (node_id == UINT32_MAX) {
        return false;
    }

    MsfSemaFacts facts = msf_sema_fact(rule->version_fact - 1);
    if (rule->version_via < 0) {
        return version_node_covers(bind, node_id, facts, required->parts);
    }

    const MsfParserNode *parent_node = node(bind, node_id);
    MsfSemaFacts via_facts = msf_sema_fact((unsigned)rule->version_via);
    for (uint32_t idx = 0;
         parent_node->kind != MSF_PARSER_LEAF && idx < parent_node->nkids;
         idx++) {
        uint32_t group_id = kid(bind, parent_node, idx);
        if (msf_sema_facts_some(facts_of_node(bind, group_id, via_facts), via_facts) &&
            version_node_covers(bind, group_id, facts, required->parts)) {
            return true;
        }
    }
    return false;
}

static bool node_meets_context_when(Bind *bind, uint32_t node_id, const MsfSemaContext *rule) {
    if (!rule->when) {
        return true;
    }

    const MsfParserNode *cur_node = node(bind, node_id);
    if (has_kid(bind, cur_node, rule->spellings, rule->when_kinds)) {
        return true;
    }
    if ((rule->of.n != 0 || rule->of_generic) && declares_type_of_context(bind, node_id, rule)) {
        return true;
    }
    if (msf_sema_facts_any(rule->when_facts) &&
        msf_sema_facts_some(facts_of_node(bind, node_id, rule->when_facts), rule->when_facts)) {
        return true;
    }
    if ((rule->kept || rule->kept_unknown) && bind->ix != NULL) {
        int kept = closure_kept(bind, bind->ix, node_id);
        return (rule->kept && kept == KEPT_YES) || (rule->kept_unknown && kept == KEPT_UNKNOWN);
    }
    return false;
}

static uint32_t chosen_conditional_arm(Bind *bind, uint32_t cond_node) {
    const MsfSemaConditional *cond = &bind->rules->conditional;
    if (bind->branches == NULL ||
        bind->nbranches == 0 ||
        cond->node < 0 ||
        node(bind, cond_node)->kind != cond->node) {
        return UINT32_MAX;
    }

    int32_t taken = MSF_SEMA_BRANCH_UNKNOWN;
    bool found = false;
    for (size_t idx = 0; idx < bind->nbranches; idx++) {
        if (bind->branches[idx].node == cond_node) {
            taken = bind->branches[idx].taken;
            found = true;
            break;
        }
    }
    if (!found || taken < 0) {
        return UINT32_MAX;
    }
    if (taken == 0) {
        return cond_node;
    }

    const MsfParserNode *cur_node = node(bind, cond_node);
    int32_t arm_idx = 0;
    for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
        uint32_t child_id = kid(bind, cur_node, idx);
        if (node(bind, child_id)->kind != MSF_PARSER_LEAF &&
            selects(bind, cond->branches, node(bind, child_id)->kind)) {
            arm_idx++;
            if (arm_idx == taken) {
                return child_id;
            }
        }
    }
    return UINT32_MAX;
}

static bool earlier_stmt_matches_context(
    Bind *bind,
    uint32_t earlier_id,
    const MsfSemaContext *rule,
    VersionRequirement *required,
    int depth
) {
    if (node_meets_context_when(bind, earlier_id, rule) &&
        meets_version_guard(bind, earlier_id, rule, required)) {
        return true;
    }
    if (depth >= 8) {
        return false;
    }

    uint32_t arm_id = chosen_conditional_arm(bind, earlier_id);
    if (arm_id == UINT32_MAX) {
        return false;
    }

    const MsfSemaConditional *cond = &bind->rules->conditional;
    const MsfParserNode *arm_node = node(bind, arm_id);
    for (uint32_t idx = 0; arm_node->kind != MSF_PARSER_LEAF && idx < arm_node->nkids; idx++) {
        uint32_t stmt_id = kid(bind, arm_node, idx);
        int32_t stmt_kind = node(bind, stmt_id)->kind;
        if (stmt_kind == MSF_PARSER_LEAF ||
            stmt_kind == cond->test ||
            selects(bind, cond->branches, stmt_kind)) {
            continue;
        }
        if (earlier_stmt_matches_context(bind, stmt_id, rule, required, depth + 1)) {
            return true;
        }
    }
    return false;
}

static bool matches_context_rule(
    Bind *bind,
    uint32_t parent_id,
    uint32_t child_id,
    const MsfSemaContext *rule,
    VersionRequirement *required
) {
    if (!rule->when && rule->version_fact == 0) {
        return true;
    }
    if (!rule->preceded) {
        return node_meets_context_when(bind, parent_id, rule) &&
               meets_version_guard(bind, parent_id, rule, required);
    }

    const MsfParserNode *parent_node = node(bind, parent_id);
    for (uint32_t idx = 0;
         parent_node->kind != MSF_PARSER_LEAF && idx < parent_node->nkids;
         idx++) {
        uint32_t earlier_id = kid(bind, parent_node, idx);
        if (earlier_id == child_id) {
            break;
        }
        if (earlier_stmt_matches_context(bind, earlier_id, rule, required, 0)) {
            return true;
        }
    }
    return false;
}

static inline bool is_flag_held_off(
    const MsfSemaTables *rules,
    MsfSemaFlags active_flags,
    uint8_t flag
) {
    return flag < MSF_SEMA_MAX_FLAGS &&
           msf_sema_flags_some(active_flags, rules->reset_once_hold[flag]);
}

MsfSemaFlags flags_at_for(
    Bind *bind,
    uint32_t node_id,
    MsfSemaFlags needed,
    uint32_t *at_nodes,
    const MsfSemaRef *ref
) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaFlags flags = msf_sema_flags_empty();
    MsfSemaFlags closed = msf_sema_flags_empty();
    VersionRequirement required = { .ref = ref };

    for (uint32_t child_id = node_id, parent_id = bind->parent[node_id];
         parent_id != UINT32_MAX && !msf_sema_flags_all(msf_sema_flags_or(flags, closed), needed);
         child_id = parent_id, parent_id = bind->parent[parent_id]) {
        const MsfParserNode *parent_node = node(bind, parent_id);
        int32_t parent_kind = parent_node->kind;
        MsfSemaFlags open = msf_sema_flags_and(
            needed,
            msf_sema_flags_not(msf_sema_flags_or(flags, closed))
        );

        if (parent_kind >= 0 &&
            (uint32_t)parent_kind < rules->ncontext_flag_mask_by_kind &&
            msf_sema_flags_some(open, rules->context_flag_mask_by_kind[parent_kind])) {
            uint32_t from = rules->context_offs[parent_kind];
            uint32_t end = rules->context_offs[parent_kind + 1];

            for (uint32_t idx = from; idx < end; idx++) {
                const MsfSemaContext *rule = &rules->contexts[rules->context_rules[idx]];
                if (!msf_sema_flags_has(needed, (int)rule->flag) ||
                    msf_sema_flags_has(msf_sema_flags_or(flags, closed), (int)rule->flag) ||
                    (rule->field != 0 && node(bind, child_id)->field != rule->field) ||
                    selects(bind, rule->except, node(bind, child_id)->kind) ||
                    (rule->after >= 0 &&
                     (!msf_sema_flags_has(flags, (int)rule->after) ||
                      at_nodes[rule->after] == parent_id)) ||
                    !matches_context_rule(bind, parent_id, child_id, rule, &required) ||
                    is_flag_held_off(rules, flags, rule->flag)) {
                    continue;
                }
                flags = msf_sema_flags_or(flags, msf_sema_flag(rule->flag));
                at_nodes[rule->flag] = parent_id;
            }
        }

        if (parent_kind >= 0 && (uint32_t)parent_kind < rules->nreset_flags_by_kind) {
            closed = msf_sema_flags_or(closed, rules->reset_flags_by_kind[parent_kind]);
        }
        MsfSemaFlags active_once = msf_sema_flags_and(flags, rules->reset_once_mask);
        for (unsigned word = 0; word < MSF_SEMA_MAX_FLAGS / 64; word++) {
            for (uint64_t bits = active_once.w[word]; bits != 0; bits &= bits - 1) {
                unsigned flag = word * 64u + (unsigned)__builtin_ctzll(bits);
                closed = msf_sema_flags_or(closed, rules->reset_close_by_flag[flag]);
            }
        }
    }
    return flags;
}

MsfSemaFlags flags_at(Bind *bind, uint32_t node_id, MsfSemaFlags needed, uint32_t *at_nodes) {
    return flags_at_for(bind, node_id, needed, at_nodes, NULL);
}


/* ============================================================================
 * DIAGNOSTIC PLACEHOLDER AND SUBJECT PREDICATE HELPERS
 * ============================================================================ */

uint32_t other_of(Bind *bind, uint32_t node_id, bool as_kind) {
    if (as_kind) {
        for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
            if (bind->type_kept.v[type_idx].node != node_id) {
                continue;
            }
            uint32_t kind = MSF_SEMA_NO_NAME;
            bool is_final = false;
            if (bind->out->types[type_idx].extends) {
                return kind_of_type(bind, bind->out->types[type_idx].name, &kind, &is_final)
                    ? kind
                    : MSF_SEMA_NO_NAME;
            }
            return bind->out->types[type_idx].kind;
        }
        return MSF_SEMA_NO_NAME;
    }

    for (size_t decl_idx = 0; decl_idx < bind->out->ndecls; decl_idx++) {
        if (!bind->out->decls[decl_idx].implicit &&
            bind->parent[bind->out->decls[decl_idx].node] == node_id) {
            return name_with_labels(bind, &bind->out->decls[decl_idx]);
        }
    }
    return MSF_SEMA_NO_NAME;
}

uint32_t labeled_name(Bind *bind, const MsfSemaRef *ref) {
    uint32_t labeled = target_labels_name(bind, bind->out->targets[ref->first]);
    return labeled == MSF_SEMA_NO_NAME ? ref->name : labeled;
}

uint32_t text_of_field(Bind *bind, uint32_t node_id, uint16_t field) {
    uint32_t child_id = node_id == UINT32_MAX
        ? UINT32_MAX
        : kid_in(bind, node(bind, node_id), field);
    if (child_id == UINT32_MAX) {
        return MSF_SEMA_NO_NAME;
    }

    const MsfParserNode *child_node = node(bind, child_id);
    if (child_node->end <= child_node->first) {
        return MSF_SEMA_NO_NAME;
    }

    uint32_t from_tok = child_node->first;
    for (uint32_t idx = 0; idx < child_node->nkids; idx++) {
        uint32_t sub_id = kid(bind, child_node, idx);
        if (!word_leaf(bind, sub_id)) {
            from_tok = node(bind, sub_id)->first;
            break;
        }
    }
    if (from_tok >= child_node->end) {
        return MSF_SEMA_NO_NAME;
    }

    const MsfLexerToken *first_tok = &bind->tokens[from_tok];
    const MsfLexerToken *last_tok = &bind->tokens[child_node->end - 1];
    uint32_t name = msf_names_add(
        bind->names,
        bind->src + first_tok->pos,
        last_tok->pos + last_tok->len - first_tok->pos
    );
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return name;
}

void where_targets(
    const Bind *bind,
    const MsfSemaRef *ref,
    bool *elsewhere_out,
    bool *member_out
) {
    bool is_elsewhere = ref->count > 0 && !bind->one_source && bind->closed;
    bool is_member = ref->count > 0;

    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t target = bind->out->targets[ref->first + idx];
        if (target == MSF_SEMA_OUTSIDE) {
            *elsewhere_out = false;
            *member_out = false;
            return;
        }
        if (!msf_sema_is_place(target)) {
            const MsfDecl *decl = &bind->out->decls[target];
            is_elsewhere = false;
            is_member &= decl->scope < bind->out->nscopes &&
                         bind->scope_kept.v[decl->scope].type_of >= 0;
            continue;
        }

        const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
        is_elsewhere &= from->module == 0 &&
                        bind->out->places[msf_sema_place_index(target)].file != bind->file;
        is_member &= from->from == FROM_MEMBER;
    }

    *elsewhere_out = is_elsewhere;
    *member_out = is_member;
}

bool targets_at_top(const Bind *bind, const MsfSemaRef *ref) {
    if (ref == NULL || ref->count == 0) {
        return false;
    }
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t target = bind->out->targets[ref->first + idx];
        if (target == MSF_SEMA_OUTSIDE) {
            return false;
        }
        if (!msf_sema_is_place(target)) {
            const MsfDecl *decl = &bind->out->decls[target];
            if (decl->scope != 0 || decl->implicit) {
                return false;
            }
        } else if (bind->place_from.v[msf_sema_place_index(target)].from != FROM_TOP) {
            return false;
        }
    }
    return true;
}

bool on_other_base(const Bind *bind, uint32_t leaf_node) {
    uint32_t step_id = leaf_node == UINT32_MAX ? UINT32_MAX : bind->parent[leaf_node];
    uint32_t chain_id = step_id == UINT32_MAX ? UINT32_MAX : bind->parent[step_id];
    if (chain_id == UINT32_MAX ||
        !node_has_kind_flag(bind, node(bind, chain_id)->kind, MSF_SEMA_NK_CHAIN)) {
        return false;
    }

    const MsfSemaStep *step = step_rule(bind, node(bind, step_id)->kind);
    if (step == NULL || step->how != MSF_SEMA_STEP_MEMBER) {
        return false;
    }

    const MsfParserNode *chain_node = node(bind, chain_id);
    for (uint32_t idx = 1; idx < chain_node->nkids; idx++) {
        if (kid(bind, chain_node, idx) == step_id) {
            const MsfParserNode *base_node = node(bind, kid(bind, chain_node, idx - 1));
            return base_node->kind != MSF_PARSER_LEAF ||
                   !spelled_as(bind, &bind->tokens[base_node->first], bind->rules->names_refer);
        }
    }
    return false;
}

static bool all_targets_owned_by(Bind *bind, const MsfSemaRef *ref, MsfSemaList words) {
    if (ref == NULL || ref->count == 0) {
        return false;
    }
    for (uint32_t idx = 0; idx < ref->count; idx++) {
        uint32_t kind = MSF_SEMA_NO_NAME;
        if (!owner_kind(bind, bind->out->targets[ref->first + idx], &kind) ||
            !spelled_name(bind, kind, words)) {
            return false;
        }
    }
    return true;
}

bool asks(Bind *bind, const MsfSemaCheck *check, uint8_t kind, const Subject *subject) {
    return check->subject == kind &&
           msf_sema_facts_all(subject->all, check->facts) &&
           !msf_sema_facts_some(subject->any, check->but) &&
           (check->owner_of.n == 0 || all_targets_owned_by(bind, subject->ref, check->owner_of)) &&
           (check->named.n == 0 || spelled_in(bind, check->named, subject->name));
}

uint32_t said_of(Bind *bind, const MsfSemaRef *ref) {
    if (ref == NULL || ref->count == 0) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t target = bind->out->targets[ref->first];
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_NO_NAME;
    }
    if (!msf_sema_is_place(target)) {
        return bind->out->decls[target].said != 0
            ? bind->out->decls[target].said - 1
            : MSF_SEMA_NO_NAME;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from == FROM_MODULE) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfModule *module = bind->universe[from->module];
    const ModuleDecl *mod_decl = module_decl_at(module, from->from, from->index);
    if (mod_decl->said == 0) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t name = msf_names_add_from(bind->names, &module->names, mod_decl->said - 1);
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return name;
}

static uint32_t target_version_name(Bind *bind, uint32_t target, const MsfNames **names_out) {
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_NO_NAME;
    }
    if (!msf_sema_is_place(target)) {
        *names_out = bind->names;
        return bind->out->decls[target].version != 0
            ? bind->out->decls[target].version - 1
            : MSF_SEMA_NO_NAME;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from == FROM_MODULE) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfModule *module = bind->universe[from->module];
    const ModuleDecl *mod_decl = module_decl_at(module, from->from, from->index);
    *names_out = &module->names;
    return mod_decl->version != 0 ? mod_decl->version - 1 : MSF_SEMA_NO_NAME;
}

uint32_t version_of(Bind *bind, const MsfSemaRef *ref) {
    if (ref == NULL || ref->count == 0) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfNames *names = NULL;
    uint32_t name = target_version_name(bind, bind->out->targets[ref->first], &names);
    if (name == MSF_SEMA_NO_NAME || names == bind->names) {
        return name;
    }
    uint32_t interned = msf_names_add_from(bind->names, names, name);
    if (interned == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return interned;
}

uint32_t target_name(Bind *bind) {
    if (bind->target == NULL || bind->target->platform == NULL) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t name = msf_names_add(
        bind->names,
        (const uint8_t *)bind->target->platform,
        (uint32_t)strlen(bind->target->platform)
    );
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return name;
}
