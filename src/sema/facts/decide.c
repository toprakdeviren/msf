/*
 * decide.c
 *
 * Clause evaluator for `.scope` `check` tables (`decide`, `decide_said`, `checks_of`,
 * `local_decl`).
 *
 * Ownership and invariants:
 *   - Evaluates a `Subject` against all `MsfSemaCheck` blocks of a subject kind (`calls`, `refs`,
 *     `uses`, `decls`, `nodes`, `writes`, `levels`), combining target `MsfSemaFacts`
 *     (`subject->all`, `subject->any`) with enclosing `MsfSemaFlags` from `flags_at_for` and
 *     argument-held flags from `call_holds`.
 *   - Within each `check` block, the first matching clause wins: a `none` clause suppresses
 *     diagnostics for that block (`SAID_NONE`), a diagnostic clause appends one `MsfSemaDiag`
 *     (`SAID_REPORTED`), and no matching clause leaves `*said = SAID_NOTHING`.
 */

#include "internal.h"


/* ============================================================================
 * CALL-ARGUMENT HELD FLAGS AND TARGET LOCATION HELPERS
 * ============================================================================ */

static inline bool node_stops_flag(const Bind *bind, int32_t kind, uint8_t flag) {
    return kind >= 0 &&
           (uint32_t)kind < bind->rules->nreset_flags_by_kind &&
           msf_sema_flags_has(bind->rules->reset_flags_by_kind[kind], (int)flag);
}

static inline bool is_argument_path_node(const Bind *bind, const MsfParserNode *cur_node) {
    return node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_THROUGH) ||
           msf_sema_chain_first(&bind->rules->by_call_arg, cur_node->kind) >= 0;
}

static bool call_holds_flag(
    Bind *bind,
    uint32_t chain_id,
    uint32_t step_id,
    const MsfSemaHolds *holds_rule
) {
    const MsfParserNode *chain_node = node(bind, chain_id);
    MsfSemaFlags need = msf_sema_flags_or(msf_sema_flag(holds_rule->has), holds_rule->but);
    uint32_t at_nodes[MSF_SEMA_MAX_FLAGS];

    uint32_t first_step = 0;
    while (first_step < chain_node->nkids && kid(bind, chain_node, first_step) != step_id) {
        first_step++;
    }
    if (first_step == chain_node->nkids) {
        return false;
    }

    uint32_t last_step = call_last_step(bind, chain_node, first_step);
    for (uint32_t step_idx = first_step; step_idx <= last_step; step_idx++) {
        uint32_t root_kid = kid(bind, chain_node, step_idx);
        const MsfParserNode *root_node = node(bind, root_kid);
        bool root_stops = root_node->kind != MSF_PARSER_LEAF &&
                          node_stops_flag(bind, root_node->kind, holds_rule->has);
        if (root_stops && !holds_rule->direct) {
            continue;
        }
        MsfSemaFlags root_flags = flags_at(bind, root_kid, need, at_nodes);
        if (msf_sema_flags_has(root_flags, (int)holds_rule->has) &&
            !msf_sema_flags_some(root_flags, holds_rule->but)) {
            return true;
        }
        if (root_node->kind == MSF_PARSER_LEAF || root_node->nkids == 0) {
            continue;
        }

        SemaWalkFrame stack[MSF_SEMA_MAX_DEPTH + 16];
        uint32_t depth = 0;
        stack[depth++] = (SemaWalkFrame){
            .node = root_kid,
            .next_child = 0,
            .flag = !root_stops,
        };

        while (depth > 0) {
            SemaWalkFrame *frame = &stack[depth - 1];
            const MsfParserNode *cur_node = node(bind, frame->node);
            if (frame->next_child >= cur_node->nkids) {
                depth--;
                continue;
            }
            bool child_on_root = frame->flag;
            uint32_t child_id = kid(bind, cur_node, frame->next_child++);
            const MsfParserNode *child_node = node(bind, child_id);
            bool stops = child_node->kind != MSF_PARSER_LEAF &&
                         node_stops_flag(bind, child_node->kind, holds_rule->has);
            if (stops && (!holds_rule->direct || !child_on_root)) {
                continue;
            }

            MsfSemaFlags flags = flags_at(bind, child_id, need, at_nodes);
            if (msf_sema_flags_has(flags, (int)holds_rule->has) &&
                !msf_sema_flags_some(flags, holds_rule->but)) {
                return true;
            }

            if (child_node->kind != MSF_PARSER_LEAF && child_node->nkids > 0) {
                bool next_on_root = child_on_root && !stops &&
                                    is_argument_path_node(bind, child_node);
                if (depth < sizeof(stack) / sizeof(stack[0])) {
                    stack[depth++] = (SemaWalkFrame){
                        .node = child_id,
                        .next_child = 0,
                        .flag = next_on_root,
                    };
                } else {
                    note_limit_at_node(bind, child_id);
                }
            }
        }
    }
    return false;
}

static uint32_t owner_name_of_ref(Bind *bind, const MsfSemaRef *ref) {
    if (ref == NULL || ref->count == 0) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t target = bind->out->targets[ref->first];
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_NO_NAME;
    }

    if (!msf_sema_is_place(target)) {
        uint32_t scope = bind->out->decls[target].scope;
        int32_t type_idx = scope < bind->out->nscopes ? bind->scope_kept.v[scope].type_of : -1;
        return type_idx >= 0 ? bind->out->types[type_idx].name : MSF_SEMA_NO_NAME;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from != FROM_MEMBER) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfModule *module = bind->universe[from->module];
    const ModuleDecl *mod_decl = module_decl_at(module, from->from, from->index);
    if (mod_decl->owner == UINT32_MAX) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t owner_name = msf_names_add_from(
        bind->names, &module->names, module->types.v[mod_decl->owner].name
    );
    if (owner_name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return owner_name;
}

static uint32_t type_path_of_node(Bind *bind, uint32_t node_id) {
    for (size_t type_idx = 0;
         type_idx < bind->out->ntypes && type_idx < bind->type_kept.n;
         type_idx++) {
        if (bind->type_kept.v[type_idx].node == node_id) {
            char buffer[256];
            size_t len = type_path(bind, type_idx, buffer, sizeof buffer);
            if (len == 0) {
                return MSF_SEMA_NO_NAME;
            }
            uint32_t name = msf_names_add(bind->names, (const uint8_t *)buffer, (uint32_t)len);
            if (name == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return MSF_SEMA_NO_NAME;
            }
            return name;
        }
    }
    return MSF_SEMA_NO_NAME;
}

static bool owner_encloses_node(Bind *bind, uint32_t decl_idx, uint32_t node_id) {
    if (decl_idx == UINT32_MAX || node_id == UINT32_MAX) {
        return false;
    }
    uint32_t scope = bind->out->decls[decl_idx].scope;
    int32_t type_idx = scope < bind->out->nscopes ? bind->scope_kept.v[scope].type_of : -1;
    if (type_idx < 0) {
        return false;
    }

    for (uint32_t anc = bind->parent[node_id]; anc != UINT32_MAX; anc = bind->parent[anc]) {
        if (anc == bind->type_kept.v[type_idx].node) {
            return true;
        }
        for (size_t other_idx = 0; other_idx < bind->out->ntypes; other_idx++) {
            if (bind->type_kept.v[other_idx].node == anc &&
                bind->out->types[other_idx].extends &&
                bind->out->types[other_idx].name == bind->out->types[type_idx].name) {
                return true;
            }
        }
    }
    return false;
}

uint32_t local_decl(Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return UINT32_MAX;
    }
    if (!msf_sema_is_place(target)) {
        return target;
    }

    const MsfSemaPlace *place = &bind->out->places[msf_sema_place_index(target)];
    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->module != 0 || place->file != bind->file) {
        return UINT32_MAX;
    }

    for (size_t decl_idx = 0; decl_idx < bind->out->ndecls; decl_idx++) {
        const MsfLexerToken *token = &bind->tokens[bind->out->decls[decl_idx].token];
        if (!bind->out->decls[decl_idx].implicit &&
            token->line == place->line &&
            token->col == place->col) {
            return (uint32_t)decl_idx;
        }
    }
    return UINT32_MAX;
}

static bool is_first_ref_in_node(const Bind *bind, const Subject *subject, uint32_t node_id) {
    if (subject->ref == NULL || subject->ref->count == 0) {
        return false;
    }
    const MsfParserNode *cur_node = node(bind, node_id);
    uint32_t target = bind->out->targets[subject->ref->first];

    for (size_t ref_idx = 0; ref_idx < bind->out->nrefs; ref_idx++) {
        const MsfSemaRef *other = &bind->out->refs[ref_idx];
        if (other != subject->ref &&
            other->count != 0 &&
            other->token >= cur_node->first &&
            other->token < subject->token &&
            bind->out->targets[other->first] == target) {
            return false;
        }
    }
    return true;
}

static bool already_reported_at_target(
    const Bind *bind,
    const MsfSemaCheck *check,
    uint32_t token_pos
) {
    for (size_t diag_idx = 0; diag_idx < bind->out->ndiags; diag_idx++) {
        if (bind->out->diags[diag_idx].token != token_pos) {
            continue;
        }
        for (uint32_t cl_idx = 0; cl_idx < check->nclauses; cl_idx++) {
            const MsfSemaClause *clause = &bind->rules->clauses[check->clauses + cl_idx];
            if (clause->at_target &&
                clause->diag >= 0 &&
                (uint32_t)clause->diag == bind->out->diags[diag_idx].diag) {
                return true;
            }
        }
    }
    return false;
}


/* ============================================================================
 * CHECK TABLE CLAUSE EVALUATION
 * ============================================================================ */

bool decide(Bind *bind, uint8_t kind, const Subject *subject) {
    int said = SAID_NOTHING;
    return decide_said(bind, kind, subject, &said);
}

bool decide_said(Bind *bind, uint8_t kind, const Subject *subject, int *said) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaResult *out = bind->out;
    uint32_t at_nodes[MSF_SEMA_MAX_FLAGS];
    MsfSemaFlags flags = msf_sema_flags_empty();
    MsfSemaFlags need = msf_sema_flags_empty();
    uint64_t asked_bits[MSF_SEMA_MAX_CHECKS / 64] = { 0 };

    for (int32_t check_idx = msf_sema_chain_first(&rules->by_check_subject, kind);
         check_idx >= 0;
         check_idx = rules->by_check_subject.next[check_idx]) {
        if ((uint32_t)check_idx < MSF_SEMA_MAX_CHECKS &&
            asks(bind, &rules->checks[check_idx], kind, subject)) {
            asked_bits[(uint32_t)check_idx / 64] |= (uint64_t)1 << ((uint32_t)check_idx % 64);
            need = msf_sema_flags_or(need, rules->check_needed_flags[check_idx]);
        }
    }

    *said = SAID_NOTHING;
    if (msf_sema_flags_any(need) && subject->place != UINT32_MAX) {
        flags = flags_at_for(bind, subject->place, need, at_nodes, subject->ref);
    }
    flags = msf_sema_flags_or(flags, subject->flags);

    if (kind == MSF_SEMA_CHECK_CALLS && subject->call_step != 0 &&
        msf_sema_flags_some(need, rules->all_holds_flags_mask)) {
        for (uint8_t hold_idx = 0; hold_idx < rules->nholds; hold_idx++) {
            const MsfSemaHolds *holds_rule = &rules->holds[hold_idx];
            if (msf_sema_flags_has(need, (int)holds_rule->flag) &&
                call_holds_flag(bind, subject->place, subject->call_step, holds_rule)) {
                flags = msf_sema_flags_or(flags, msf_sema_flag(holds_rule->flag));
            }
        }
    }

    uint32_t subj_bits =
        (subject->alone ? MSF_SEMA_CLREQ_ALONE : 0) |
        (bind->closed ? MSF_SEMA_CLREQ_CLOSED : 0) |
        (bind->script ? MSF_SEMA_CLREQ_SCRIPT : 0) |
        (bind->strict ? MSF_SEMA_CLREQ_STRICT : 0) |
        (bind->enforced ? MSF_SEMA_CLREQ_ENFORCED : 0) |
        (subject->changed ? MSF_SEMA_CLREQ_CHANGED : 0) |
        (subject->unchanged ? MSF_SEMA_CLREQ_UNCHANGED : 0) |
        (subject->final ? MSF_SEMA_CLREQ_FINAL : 0) |
        (subject->unit ? MSF_SEMA_CLREQ_UNIT : 0) |
        (subject->nonunit ? MSF_SEMA_CLREQ_NONUNIT : 0) |
        (subject->unconsumed ? MSF_SEMA_CLREQ_UNCONSUMED : 0) |
        (subject->elsewhere ? MSF_SEMA_CLREQ_ELSEWHERE : 0) |
        (subject->member ? MSF_SEMA_CLREQ_MEMBER : 0) |
        (subject->top ? MSF_SEMA_CLREQ_TOP : 0) |
        (subject->other_base ? MSF_SEMA_CLREQ_OTHER_BASE : 0) |
        (subject->through ? MSF_SEMA_CLREQ_THROUGH : 0) |
        (subject->subscripted ? MSF_SEMA_CLREQ_SUBSCRIPTED : 0) |
        (subject->implicit ? MSF_SEMA_CLREQ_IMPLICIT : 0) |
        (kind == MSF_SEMA_CHECK_LEVELS
             ? ((subject->written ? MSF_SEMA_CLREQ_WRITTEN : 0) |
                (subject->inferred ? MSF_SEMA_CLREQ_INFERRED : 0))
             : (MSF_SEMA_CLREQ_WRITTEN | MSF_SEMA_CLREQ_INFERRED));

    for (int32_t check_idx = msf_sema_chain_first(&rules->by_check_subject, kind);
         check_idx >= 0;
         check_idx = rules->by_check_subject.next[check_idx]) {
        if ((uint32_t)check_idx >= MSF_SEMA_MAX_CHECKS ||
            ((asked_bits[(uint32_t)check_idx / 64] >> ((uint32_t)check_idx % 64)) & 1u) == 0) {
            continue;
        }

        const MsfSemaCheck *check = &rules->checks[check_idx];
        uint32_t arg_types[2] = { MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME };
        uint8_t relates = (kind == MSF_SEMA_CHECK_CALLS &&
                           check->kinds.n != 0 &&
                           subject->call_step != 0)
            ? call_relations(bind, subject, check->kinds, arg_types)
            : 0;

        for (uint32_t cl_offset = 0; cl_offset < check->nclauses; cl_offset++) {
            uint32_t cl_idx = check->clauses + cl_offset;
            const MsfSemaClause *clause = &rules->clauses[cl_idx];
            if ((rules->clause_req_bits[cl_idx] & ~subj_bits) != 0) {
                continue;
            }
            if ((clause->relates & ~relates) != 0 ||
                (clause->types &&
                 (arg_types[0] == MSF_SEMA_NO_NAME || arg_types[1] == MSF_SEMA_NO_NAME))) {
                continue;
            }
            MsfSemaFlags place_flags = msf_sema_flags_or(
                clause->inside,
                msf_sema_flags_or(clause->outside, clause->first)
            );
            if (!msf_sema_flags_all(flags, clause->flags) ||
                !msf_sema_flags_all(flags, place_flags) ||
                !msf_sema_facts_all(subject->all, clause->facts) ||
                msf_sema_facts_some(subject->any, clause->but) ||
                (clause->use & ~subject->use) != 0 ||
                (clause->together && (clause->use & ~subject->use_together) != 0) ||
                (clause->enclosing && !owner_encloses_node(bind, subject->target, subject->place)) ||
                (kind == MSF_SEMA_CHECK_LEVELS &&
                 clause->field != 0 &&
                 clause->field != subject->level_field)) {
                continue;
            }

            bool holds = true;
            MsfSemaFlags scope_flags = msf_sema_flags_or(clause->inside, clause->outside);
            for (unsigned word = 0; word < MSF_SEMA_MAX_FLAGS / 64 && holds; word++) {
                for (uint64_t mask = scope_flags.w[word];
                     mask != 0 && holds;
                     mask &= mask - 1) {
                    uint32_t flag = word * 64u + (uint32_t)__builtin_ctzll(mask);
                    const MsfParserNode *flag_node = node(bind, at_nodes[flag]);
                    uint32_t target_tok = subject->target == UINT32_MAX
                        ? UINT32_MAX
                        : out->decls[subject->target].token;
                    bool is_inside = target_tok != UINT32_MAX &&
                                     target_tok >= flag_node->first &&
                                     target_tok < flag_node->end;
                    bool want_inside = msf_sema_flags_has(clause->inside, (int)flag);
                    holds = subject->target != UINT32_MAX &&
                            (want_inside ? is_inside : !is_inside);
                }
            }

            for (unsigned word = 0; word < MSF_SEMA_MAX_FLAGS / 64 && holds; word++) {
                for (uint64_t mask = clause->first.w[word];
                     mask != 0 && holds;
                     mask &= mask - 1) {
                    uint32_t flag = word * 64u + (uint32_t)__builtin_ctzll(mask);
                    holds = is_first_ref_in_node(bind, subject, at_nodes[flag]);
                }
            }

            if (holds && clause->at_target && subject->target == UINT32_MAX) {
                holds = false;
            }
            if (!holds) {
                continue;
            }

            said_why(bind, clause->where, clause->nwhere);
            int outcome = clause->diag >= 0 ? SAID_REPORTED : SAID_NONE;
            if (outcome > *said) {
                *said = outcome;
            }

            if (clause->diag >= 0) {
                uint32_t where = (clause->at >= 0 && msf_sema_flags_has(flags, (int)clause->at))
                    ? node(bind, at_nodes[clause->at])->first
                    : subject->token;
                uint32_t end_kid = (clause->at_end != 0 && subject->place_of_own != UINT32_MAX)
                    ? kid_in(bind, node(bind, subject->place_of_own), clause->at_end)
                    : UINT32_MAX;
                if (end_kid != UINT32_MAX &&
                    node(bind, end_kid)->end > node(bind, end_kid)->first) {
                    where = node(bind, end_kid)->end - 1;
                }
                if (clause->at_word.n != 0 && subject->place_of_own != UINT32_MAX) {
                    uint32_t maker_first = node(bind, maker_of(bind, subject->place_of_own))->first;
                    uint32_t own_end = node(bind, subject->place_of_own)->end;
                    for (uint32_t tok_idx = maker_first; tok_idx < own_end; tok_idx++) {
                        if (spelled_as(bind, &bind->tokens[tok_idx], clause->at_word)) {
                            where = tok_idx;
                            break;
                        }
                    }
                }

                uint32_t other = MSF_SEMA_NO_NAME;
                if (clause->types) {
                    other = arg_types[1];
                } else if (clause->other == MSF_SEMA_OTHER_OWNER) {
                    other = owner_name_of_ref(bind, subject->ref);
                } else if (clause->other == MSF_SEMA_OTHER_LEVEL) {
                    other = subject->level_word;
                } else if (clause->other == MSF_SEMA_OTHER_NEEDED) {
                    other = subject->needed_word;
                } else if (clause->other == MSF_SEMA_OTHER_USES) {
                    other = subject->own_uses_word;
                } else if (clause->other == MSF_SEMA_OTHER_SAID) {
                    other = said_of(bind, subject->ref);
                } else if (clause->other == MSF_SEMA_OTHER_VERSION) {
                    other = version_of(bind, subject->ref);
                } else if (clause->other == MSF_SEMA_OTHER_TARGET) {
                    other = target_name(bind);
                } else if (clause->other == MSF_SEMA_OTHER_TYPE) {
                    bool asks_lacks = false;
                    MsfSemaFacts asked = msf_sema_facts_or(check->facts, clause->facts);
                    for (uint32_t li = 0; li < rules->nlacks_fact_ids; li++) {
                        if (msf_sema_facts_has(asked, rules->lacks_fact_ids[li])) {
                            asks_lacks = true;
                            break;
                        }
                    }
                    if (asks_lacks && subject->lacks_type != MSF_SEMA_NO_NAME) {
                        other = subject->lacks_type;
                    } else if (subject->type != MSF_SEMA_NO_NAME) {
                        other = subject->type;
                    } else {
                        other = subject->lacks_type;
                    }
                } else if (clause->other_text != 0) {
                    other = text_of_field(bind, subject->place_of_own, clause->other_text);
                } else if (clause->other == MSF_SEMA_OTHER_KIND) {
                    other = other_of(bind, subject->place_of_own, true);
                } else if (clause->other >= 0 && msf_sema_flags_has(flags, (int)clause->other)) {
                    other = other_of(bind, at_nodes[clause->other], clause->other_kind);
                }

                uint32_t name = subject->name;
                if (clause->types) {
                    name = arg_types[0];
                } else if (clause->labels) {
                    if (subject->has_resolved_target) {
                        uint32_t labeled = target_labels_name(bind, subject->resolved_target);
                        name = labeled == MSF_SEMA_NO_NAME ? subject->name : labeled;
                    } else if (subject->ref != NULL) {
                        name = labeled_name(bind, subject->ref);
                    }
                } else if (clause->name_needed) {
                    name = subject->needed_word;
                } else if (clause->name_used) {
                    name = subject->used_word;
                }

                if (clause->at_target) {
                    where = out->decls[subject->target].token;
                    if (already_reported_at_target(bind, check, where)) {
                        break;
                    }
                }

                uint32_t third = MSF_SEMA_NO_NAME;
                if (clause->third_path >= 0 && msf_sema_flags_has(flags, (int)clause->third_path)) {
                    third = type_path_of_node(bind, at_nodes[clause->third_path]);
                } else if (clause->third_said) {
                    third = said_of(bind, subject->ref);
                } else if (kind == MSF_SEMA_CHECK_LEVELS) {
                    third = clause->third_level ? subject->level_word : subject->uses_word;
                }

                APPEND(
                    out,
                    out->diags,
                    out->ndiags,
                    out->diags_cap,
                    (MsfSemaDiag) { (uint32_t)clause->diag, where, name, other, third }
                );
            }
            break;
        }
    }
    return true;
}

bool checks_of(const Bind *bind, uint8_t kind) {
    return msf_sema_chain_first(&bind->rules->by_check_subject, kind) >= 0;
}
