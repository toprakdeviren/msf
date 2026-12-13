/*
 * facts.c
 *
 * Lazy per-node evaluation and caching of `.scope` `fact` predicates (`facts_of_node`,
 * `node_facts_of`), attribute-target resolution (`attribute_target_name`,
 * `named_target_has_facts`), and type-inheritance fact propagation.
 *
 * Ownership and invariants:
 *   - Evaluates structural, lexical, attribute-target (`attributed`), type-inheritance
 *     (`inherits`), and solver-placement (`placed`, `concurrent`) predicates on demand and caches
 *     computed bits in `bind->node_facts` / `bind->node_known`, indexed by non-leaf slots.
 *   - Facts that depend on sealed module inheritance (`bind->rules->inherited_facts`) or solver
 *     closure placements (`bind->rules->solver_late_facts`) are invalidated and refreshed by
 *     `mark.c` when those phases complete.
 */

#include "internal.h"


/* ============================================================================
 * WRITTEN TYPE-NODE SPELLING PREDICATES
 * ============================================================================ */

static bool own_type_words_are(const Bind *bind, uint32_t node_id, MsfSemaList list) {
    for (int depth = 0; depth < 8; depth++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            return spelled_as(bind, &bind->tokens[cur_node->first], list);
        }

        uint32_t inner_id = UINT32_MAX;
        uint32_t child_count = 0;
        bool is_optional = false;
        for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
            uint32_t child_id = kid(bind, cur_node, idx);
            if (word_leaf(bind, child_id)) {
                if (spelled_as(bind, &bind->tokens[node(bind, child_id)->first], list)) {
                    return true;
                }
            } else if (node_has_kind_flag(bind, node(bind, child_id)->kind, MSF_SEMA_NK_OPTIONAL)) {
                is_optional = true;
            } else {
                if (child_count == 0) {
                    inner_id = child_id;
                }
                child_count++;
            }
        }

        if (child_count != 1 || (!is_optional && tuple_rule(bind, cur_node->kind) == NULL)) {
            return false;
        }
        node_id = inner_id;
    }
    return false;
}

static bool typed_node_is_spelled(
    const Bind *bind,
    uint32_t node_id,
    MsfSemaList list,
    bool allow_optional
) {
    uint32_t opt_depth = 0;
    for (int depth = 0; depth < 8; depth++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (cur_node->kind == MSF_PARSER_LEAF) {
            uint32_t max_opts = allow_optional ? 1u : 0u;
            return opt_depth <= max_opts && spelled_as(bind, &bind->tokens[cur_node->first], list);
        }

        uint32_t inner_id = UINT32_MAX;
        uint32_t child_count = 0;
        uint32_t step_opts = 0;
        for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
            uint32_t child_id = kid(bind, cur_node, idx);
            if (word_leaf(bind, child_id)) {
                continue;
            }
            if (node_has_kind_flag(bind, node(bind, child_id)->kind, MSF_SEMA_NK_OPTIONAL)) {
                step_opts++;
            } else {
                if (child_count == 0) {
                    inner_id = child_id;
                }
                child_count++;
            }
        }

        const MsfSemaTypeOf *rule = type_rule(bind, node_id);
        if (child_count == 1 &&
            (step_opts != 0 ||
             tuple_rule(bind, cur_node->kind) != NULL ||
             (rule != NULL && rule->how == MSF_SEMA_TYPE_FIRST))) {
            opt_depth += step_opts;
            node_id = inner_id;
            continue;
        }

        if (child_count == 2 &&
            step_opts == 0 &&
            bind->rules->optional_ntext != 0 &&
            cur_node->nkids >= 2) {
            uint32_t first_id = kid(bind, cur_node, 0);
            uint32_t second_id = kid(bind, cur_node, 1);
            const MsfParserNode *first_node = node(bind, first_id);
            const MsfParserNode *second_node = node(bind, second_id);

            if (first_node->kind == MSF_PARSER_LEAF &&
                same_bytes(
                    bind->src + bind->tokens[first_node->first].pos,
                    bind->tokens[first_node->first].len,
                    bind->rules->text + bind->rules->optional_text,
                    bind->rules->optional_ntext
                ) &&
                second_node->kind != MSF_PARSER_LEAF) {
                uint32_t arg_id = UINT32_MAX;
                uint32_t arg_count = 0;
                for (uint32_t idx = 0; idx < second_node->nkids; idx++) {
                    uint32_t arg_kid = kid(bind, second_node, idx);
                    if (!word_leaf(bind, arg_kid)) {
                        if (arg_count == 0) {
                            arg_id = arg_kid;
                        }
                        arg_count++;
                    }
                }
                if (arg_count == 1) {
                    opt_depth++;
                    node_id = arg_id;
                    continue;
                }
            }
        }
        return false;
    }
    return false;
}


/* ============================================================================
 * ATTRIBUTE TARGET RESOLUTION (`attributed` FACTS)
 * ============================================================================ */

uint32_t attribute_target_name(Bind *bind, uint32_t attr_node) {
    if (attr_node >= bind->tree->nnodes) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfParserNode *cur_node = node(bind, attr_node);
    if (cur_node->kind == MSF_PARSER_LEAF || cur_node->nkids == 0) {
        return MSF_SEMA_NO_NAME;
    }

    uint32_t result = MSF_SEMA_NO_NAME;
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t part_id = kid(bind, cur_node, idx);
        const MsfParserNode *part_node = node(bind, part_id);
        if (part_node->kind == MSF_PARSER_LEAF) {
            if (word_leaf(bind, part_id)) {
                if (result == MSF_SEMA_NO_NAME) {
                    return MSF_SEMA_NO_NAME;
                }
                break;
            }
            if (!is_name(bind, part_id) &&
                leaf_token_of_kind(bind, part_id, bind->rules->names_declared) == NULL) {
                continue;
            }

            uint32_t leaf_name = MSF_SEMA_NO_NAME;
            if (!name_of(bind, part_id, &leaf_name)) {
                return MSF_SEMA_NO_NAME;
            }
            result = result == MSF_SEMA_NO_NAME
                ? leaf_name
                : dotted_name(bind, result, leaf_name);
            if (result == MSF_SEMA_NO_NAME) {
                return MSF_SEMA_NO_NAME;
            }
        } else if (node_has_kind_flag(bind, part_node->kind, MSF_SEMA_NK_ARGUMENTS)) {
            continue;
        } else {
            break;
        }
    }
    return result;
}

bool named_target_has_facts(Bind *bind, uint32_t attr_name, MsfSemaFacts wanted) {
    if (attr_name == MSF_SEMA_NO_NAME ||
        !msf_sema_facts_any(wanted) ||
        bind->attr_depth >= 8) {
        return false;
    }

    bool use_memo = bind->attr_depth == 0 && bind->nuniverse != 0;
    MsfSemaFacts pending = wanted;
    if (use_memo) {
        for (uint32_t word_idx = 0; word_idx < MSF_SEMA_MAX_FACTS / 64; word_idx++) {
            uint64_t bits = pending.w[word_idx];
            while (bits != 0) {
                uint32_t bit = (uint32_t)__builtin_ctzll(bits);
                uint32_t fact_idx = word_idx * 64 + bit;
                bits &= bits - 1;
                uint32_t cached = 0;
                if (pair_memo_get(&bind->attr_facts_memo, attr_name, fact_idx, &cached)) {
                    if (cached != 0) {
                        return true;
                    }
                    pending.w[word_idx] &= ~((uint64_t)1 << bit);
                }
            }
        }
        if (!msf_sema_facts_any(pending)) {
            return false;
        }
        wanted = pending;
    }

    bind->attr_depth++;
    bool hit = false;
    const MsfSemaResult *out = bind->out;

    for (size_t type_idx = 0;
         !hit && type_idx < out->ntypes && type_idx < bind->type_kept.n;
         type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->extends) {
            continue;
        }
        if (type->name == attr_name || bind->type_kept.v[type_idx].written == attr_name) {
            uint32_t type_node = bind->type_kept.v[type_idx].node;
            if (type_node < bind->tree->nnodes &&
                msf_sema_facts_some(facts_of_node(bind, type_node, wanted), wanted)) {
                hit = true;
            }
        }
    }

    for (size_t decl_idx = 0; !hit && decl_idx < out->ndecls; decl_idx++) {
        const MsfDecl *decl = &out->decls[decl_idx];
        if (decl->implicit ||
            decl->name != attr_name ||
            bind->parent[decl->node] == UINT32_MAX) {
            continue;
        }
        if (msf_sema_facts_some(facts_of_node(bind, bind->parent[decl->node], wanted), wanted)) {
            hit = true;
        }
    }

    for (size_t alias_idx = 0; !hit && alias_idx < out->naliases; alias_idx++) {
        const MsfSemaTypeAlias *alias = &out->aliases[alias_idx];
        if (alias->plain &&
            alias->name == attr_name &&
            alias->type != MSF_SEMA_NO_NAME &&
            alias->type != attr_name) {
            hit = named_target_has_facts(bind, alias->type, wanted);
        }
    }

    if (!hit && bind->nuniverse != 0) {
        uint32_t length = 0;
        const uint8_t *raw = msf_names_text(bind->names, attr_name, &length);
        uint8_t copy[512];
        if (raw != NULL && length <= sizeof copy) {
            memcpy(copy, raw, length);
            TypesOfName hits = types_named(bind, copy, length);

            for (uint32_t idx = 0; !hit && idx < hits.count; idx++) {
                QueuedType match = bind->type_hits.v[hits.first + idx];
                const MsfModule *module = bind->universe[match.module];
                const ModuleType *mod_type = &module->types.v[match.type];
                if (match.module == 0 && mod_type->file == bind->file) {
                    continue;
                }
                if (msf_sema_facts_some(
                        module_type_facts(bind, match.module, mod_type),
                        wanted
                    )) {
                    hit = true;
                }
            }

            for (size_t mod_idx = 0; !hit && mod_idx < bind->nuniverse; mod_idx++) {
                const MsfModule *module = bind->universe[mod_idx];
                uint32_t mod_name = msf_names_find(&module->names, copy, length);
                for (int32_t idx = mod_name == UINT32_MAX ? -1 : chain(&module->top_by_name, mod_name);
                     !hit && idx >= 0;
                     idx = module->top_by_name.next[idx]) {
                    const ModuleDecl *mod_decl = &module->top.v[idx];
                    if (mod_idx == 0 && module->places.v[mod_decl->place].file == bind->file) {
                        continue;
                    }
                    if (msf_sema_facts_some(module_decl_facts(bind, mod_idx, mod_decl), wanted)) {
                        hit = true;
                    }
                }
            }

            const uint8_t *dot = memchr(copy, '.', length);
            if (!hit && dot != NULL) {
                uint32_t mod_len = (uint32_t)(dot - copy);
                uint32_t rest_len = length - mod_len - 1;
                int32_t mod_u = (mod_len != 0 && rest_len != 0)
                    ? universe_named(bind, copy, mod_len)
                    : -1;
                if (mod_u >= 0) {
                    const MsfModule *module = bind->universe[mod_u];
                    uint32_t mod_name = msf_names_find(&module->names, dot + 1, rest_len);

                    for (int32_t idx = mod_name == UINT32_MAX ? -1 : chain(&module->types_by_name, mod_name);
                         !hit && idx >= 0;
                         idx = module->types_by_name.next[idx]) {
                        const ModuleType *mod_type = &module->types.v[idx];
                        if (!mod_type->extends &&
                            msf_sema_facts_some(
                                module_type_facts(bind, (size_t)mod_u, mod_type),
                                wanted
                            )) {
                            hit = true;
                        }
                    }

                    for (int32_t idx = mod_name == UINT32_MAX ? -1 : chain(&module->top_by_name, mod_name);
                         !hit && idx >= 0;
                         idx = module->top_by_name.next[idx]) {
                        const ModuleDecl *mod_decl = &module->top.v[idx];
                        if (msf_sema_facts_some(
                                module_decl_facts(bind, (size_t)mod_u, mod_decl),
                                wanted
                            )) {
                            hit = true;
                        }
                    }

                    for (int32_t idx = mod_name == UINT32_MAX ? -1 : chain(&module->aliases_by_name, mod_name);
                         !hit && idx >= 0;
                         idx = module->aliases_by_name.next[idx]) {
                        const MsfSemaTypeAlias *alias = &module->aliases.v[idx];
                        if (!alias->nested && alias->type != MSF_SEMA_NO_NAME) {
                            uint32_t target_id = msf_names_add_from(
                                bind->names,
                                &module->names,
                                alias->type
                            );
                            if (target_id == UINT32_MAX) {
                                bind->out->out_of_memory = true;
                            } else if (target_id != attr_name) {
                                hit = named_target_has_facts(bind, target_id, wanted);
                            }
                        }
                    }
                }
            }
        }
    }

    bind->attr_depth--;

    if (use_memo && !bind->out->out_of_memory) {
        if (!hit) {
            for (uint32_t word_idx = 0; word_idx < MSF_SEMA_MAX_FACTS / 64; word_idx++) {
                uint64_t bits = wanted.w[word_idx];
                while (bits != 0) {
                    uint32_t bit = (uint32_t)__builtin_ctzll(bits);
                    bits &= bits - 1;
                    pair_memo_put(&bind->attr_facts_memo, attr_name, word_idx * 64 + bit, 0);
                }
            }
        } else {
            uint32_t bit_count = 0;
            uint32_t single_bit = 0;
            for (uint32_t word_idx = 0; word_idx < MSF_SEMA_MAX_FACTS / 64; word_idx++) {
                uint64_t bits = wanted.w[word_idx];
                while (bits != 0) {
                    uint32_t bit = (uint32_t)__builtin_ctzll(bits);
                    bits &= bits - 1;
                    single_bit = word_idx * 64 + bit;
                    bit_count++;
                }
            }
            if (bit_count == 1) {
                pair_memo_put(&bind->attr_facts_memo, attr_name, single_bit, 1);
            }
        }
    }

    return hit;
}

static bool attr_kid_matches(
    Bind *bind,
    uint32_t attr_node,
    int16_t attr_kind,
    MsfSemaFacts wanted
) {
    if (node(bind, attr_node)->kind != attr_kind) {
        return false;
    }
    uint32_t attr_name = attribute_target_name(bind, attr_node);
    return attr_name != MSF_SEMA_NO_NAME && named_target_has_facts(bind, attr_name, wanted);
}

static bool node_has_attributed_fact(
    Bind *bind,
    uint32_t node_id,
    int16_t attr_kind,
    MsfSemaFacts wanted,
    bool declares
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
        if (attr_kid_matches(bind, kid(bind, cur_node, idx), attr_kind, wanted)) {
            return true;
        }
    }

    if (declares) {
        const MsfParserNode *maker_node = node(bind, maker_of(bind, node_id));
        for (uint32_t idx = 0;
             maker_node != cur_node &&
             maker_node->kind != MSF_PARSER_LEAF &&
             idx < maker_node->nkids;
             idx++) {
            uint32_t maker_kid = kid(bind, maker_node, idx);
            if (node(bind, maker_kid)->end > cur_node->first) {
                break;
            }
            if (attr_kid_matches(bind, maker_kid, attr_kind, wanted)) {
                return true;
            }
        }
    }
    return false;
}


/* ============================================================================
 * TYPE INHERITANCE FACT PROPAGATION (`inherits` FACTS)
 * ============================================================================ */

static bool type_own_has_facts(
    Bind *bind,
    uint32_t name,
    MsfSemaFacts facts,
    bool native_only,
    bool *found_out
) {
    const MsfSemaResult *out = bind->out;
    for (size_t type_idx = 0;
         type_idx < out->ntypes && type_idx < bind->type_kept.n;
         type_idx++) {
        if (out->types[type_idx].name != name) {
            continue;
        }
        if (found_out != NULL) {
            *found_out = true;
        }
        if (msf_sema_facts_some(
                facts_of_node(bind, bind->type_kept.v[type_idx].node, facts),
                facts
            )) {
            return true;
        }
    }

    if (bind->nuniverse == 0) {
        return false;
    }

    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    uint8_t copy[512];
    if (text == NULL || length > sizeof copy) {
        return false;
    }
    memcpy(copy, text, length);

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t in_table = msf_names_find(&module->names, copy, length);
        for (int32_t idx = in_table == UINT32_MAX ? -1 : chain(&module->types_by_name, in_table);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (found_out != NULL) {
                *found_out = true;
            }
            if (mod_idx == 0 && mod_type->file == bind->file) {
                continue;
            }
            if (native_only && module->foreign) {
                continue;
            }
            if (msf_sema_facts_some(module_type_facts(bind, mod_idx, mod_type), facts)) {
                return true;
            }
        }
    }
    return false;
}

static bool seen_in_buf(const U32Buf *visited, uint32_t name) {
    const uint32_t *items = u32_buf_cdata(visited);
    for (uint32_t idx = 0; idx < visited->count; idx++) {
        if (items[idx] == name) {
            return true;
        }
    }
    return false;
}

static bool name_inherits_facts(
    Bind *bind,
    uint32_t name,
    MsfSemaFacts facts,
    bool known,
    bool native_only,
    U32Buf *visited
) {
    const MsfSemaResult *out = bind->out;
    if (seen_in_buf(visited, name)) {
        return false;
    }
    if (!u32_buf_push(visited, name, &bind->out->out_of_memory)) {
        return !known;
    }

    bool found = false;
    if (type_own_has_facts(bind, name, facts, native_only, &found)) {
        return true;
    }

    for (size_t type_idx = 0;
         type_idx < out->ntypes && type_idx < bind->type_kept.n;
         type_idx++) {
        if (out->types[type_idx].name != name) {
            continue;
        }
        for (uint32_t inh_idx = 0; inh_idx < out->types[type_idx].ninherits; inh_idx++) {
            uint32_t inh_name = out->inherits[out->types[type_idx].inherits + inh_idx];
            if (name_inherits_facts(bind, inh_name, facts, known, native_only, visited)) {
                return true;
            }
        }
    }

    if (bind->nuniverse != 0) {
        uint32_t length = 0;
        const uint8_t *text = msf_names_text(bind->names, name, &length);
        uint8_t copy[512];
        if (text == NULL || length > sizeof copy) {
            return !known;
        }
        memcpy(copy, text, length);

        for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
            const MsfModule *module = bind->universe[mod_idx];
            uint32_t in_table = msf_names_find(&module->names, copy, length);
            for (int32_t idx = in_table == UINT32_MAX ? -1 : chain(&module->types_by_name, in_table);
                 idx >= 0;
                 idx = module->types_by_name.next[idx]) {
                const ModuleType *mod_type = &module->types.v[idx];
                if (mod_idx == 0 && mod_type->file == bind->file) {
                    continue;
                }
                if (native_only && module->foreign) {
                    continue;
                }
                for (uint32_t inh_idx = 0; inh_idx < mod_type->ninherits; inh_idx++) {
                    uint32_t inh_name = msf_names_add_from(
                        bind->names,
                        &module->names,
                        module->inherits.v[mod_type->inherits + inh_idx]
                    );
                    if (inh_name == UINT32_MAX) {
                        bind->out->out_of_memory = true;
                        return !known;
                    }
                    if (name_inherits_facts(bind, inh_name, facts, known, native_only, visited)) {
                        return true;
                    }
                }
            }
        }
    }

    return !found && !known;
}

static bool super_inherits_facts(Bind *bind, const MsfSemaType *type, const MsfSemaFact *fact) {
    if (type->extends ||
        type->kind == MSF_SEMA_NO_NAME ||
        !spelled_name(bind, type->kind, fact->inherits_kinds)) {
        return false;
    }

    U32Buf visited = { 0 };
    bool hit = false;
    if (u32_buf_push(&visited, type->name, &bind->out->out_of_memory)) {
        bool local = false;
        uint32_t cur_super = superclass_of_kinds(bind, fact->inherits_kinds, type->name, &local);
        while (cur_super != MSF_SEMA_NO_NAME && !seen_in_buf(&visited, cur_super)) {
            if (!u32_buf_push(&visited, cur_super, &bind->out->out_of_memory)) {
                break;
            }
            bool found = false;
            if (type_own_has_facts(bind, cur_super, fact->inherits, fact->inherits_native, &found)) {
                hit = true;
                break;
            }
            if (!found && !fact->inherits_known) {
                hit = true;
                break;
            }
            cur_super = superclass_of_kinds(bind, fact->inherits_kinds, cur_super, &local);
        }
    }
    u32_buf_free(&visited);
    return hit;
}

static bool type_inherits_facts(Bind *bind, uint32_t node_id, const MsfSemaFact *fact) {
    for (size_t type_idx = 0;
         type_idx < bind->type_kept.n && type_idx < bind->out->ntypes;
         type_idx++) {
        if (bind->type_kept.v[type_idx].node != node_id) {
            continue;
        }

        const MsfSemaType *type = &bind->out->types[type_idx];
        if (fact->inherits_own) {
            bool found = false;
            bool own = type_own_has_facts(
                bind,
                type->name,
                fact->inherits,
                fact->inherits_native,
                &found
            );
            return own || (!found && !fact->inherits_known);
        }
        if (fact->inherits_super) {
            return super_inherits_facts(bind, type, fact);
        }

        U32Buf visited = { 0 };
        bool result = name_inherits_facts(
            bind,
            type->name,
            fact->inherits,
            fact->inherits_known,
            fact->inherits_native,
            &visited
        );
        u32_buf_free(&visited);
        return result;
    }
    return false;
}


/* ============================================================================
 * NODE FACT PREDICATE EVALUATION AND CACHING
 * ============================================================================ */

static bool place_without_effects(
    const Bind *bind,
    const MsfSemaFact *fact,
    const ClosurePlace *place
) {
    if (fact->without.n == 0) {
        return true;
    }
    if (!place->effects_known) {
        return false;
    }

    uint32_t fact_idx = (uint32_t)(fact - bind->rules->facts);
    return (place->effects & bind->rules->fact_without_effects[fact_idx]) == 0;
}

static bool placed_closure_meets(Bind *bind, const MsfSemaFact *fact, uint32_t node_id) {
    const ClosurePlace *place = bind->closure_places != NULL
        ? &bind->closure_places[node_id]
        : NULL;
    uint32_t by = place != NULL ? place->by : CONCURRENT_NOT;
    if (by == CONCURRENT_NOT ||
        (fact->concurrent && !place->concurrent) ||
        !place_without_effects(bind, fact, place)) {
        return false;
    }
    if (fact->concurrent_given < 0) {
        return true;
    }
    if (by == CONCURRENT_UNGIVEN) {
        return fact->concurrent_unless;
    }

    MsfSemaFacts target_facts;
    if (by == CONCURRENT_UNKNOWN || !facts_of_target(bind, by - CONCURRENT_BY, &target_facts)) {
        return false;
    }
    return msf_sema_facts_has(target_facts, (unsigned)fact->concurrent_given) !=
           fact->concurrent_unless;
}

static bool has_fact_source(
    Bind *bind,
    uint32_t node_id,
    const MsfSemaFact *fact,
    uint32_t ops,
    bool declares
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if ((ops & MSF_SEMA_FOP_KINDS) != 0 && !selects(bind, fact->kinds, cur_node->kind)) {
        return false;
    }
    if ((ops & MSF_SEMA_FOP_BLOCKED_TYPE) != 0) {
        return false;
    }
    if ((ops & MSF_SEMA_FOP_TARGET) != 0 && !meets_target(bind, node_id, fact)) {
        return false;
    }
    if ((ops & MSF_SEMA_FOP_OTHERS_MASK) == 0) {
        return (ops & MSF_SEMA_FOP_KINDS) != 0;
    }

    for (uint32_t anc = (ops & MSF_SEMA_FOP_AROUND) != 0 ? bind->parent[node_id] : UINT32_MAX;
         anc != UINT32_MAX;
         anc = bind->parent[anc]) {
        int32_t scope = bind->opened[anc];
        int32_t owner_type = scope < 0
            ? -1
            : (bind->scope_kept.v[scope].type_around >= 0
                   ? bind->scope_kept.v[scope].type_around
                   : bind->scope_kept.v[scope].type_of);
        if (owner_type < 0 || bind->type_kept.v[owner_type].node != anc) {
            continue;
        }
        if (msf_sema_facts_all(facts_of_node(bind, anc, fact->around), fact->around)) {
            return true;
        }
        break;
    }

    if ((ops & MSF_SEMA_FOP_INHERITS) != 0 && type_inherits_facts(bind, node_id, fact)) {
        return true;
    }
    if ((ops & MSF_SEMA_FOP_ATTRIBUTED) != 0 &&
        node_has_attributed_fact(
            bind,
            node_id,
            fact->attributed_kind,
            fact->attributed_facts,
            declares
        )) {
        return true;
    }
    if ((ops & MSF_SEMA_FOP_PLACED) != 0 && placed_closure_meets(bind, fact, node_id)) {
        return true;
    }

    if ((ops & MSF_SEMA_FOP_ALONE) != 0 &&
        bind->parent[node_id] != UINT32_MAX &&
        selects(bind, fact->alone, node(bind, bind->parent[node_id])->kind)) {
        const MsfParserNode *parent_node = node(bind, bind->parent[node_id]);
        uint32_t non_word_count = 0;
        for (uint32_t idx = 0; idx < parent_node->nkids; idx++) {
            if (!word_leaf(bind, kid(bind, parent_node, idx))) {
                non_word_count++;
            }
        }

        uint32_t grand_id = bind->parent[bind->parent[node_id]];
        bool is_param_list = false;
        if (fact->alone_but.n != 0 &&
            grand_id != UINT32_MAX &&
            selects(bind, fact->alone_but, node(bind, grand_id)->kind)) {
            const MsfParserNode *grand_node = node(bind, grand_id);
            for (uint32_t idx = 0; idx < grand_node->nkids; idx++) {
                uint32_t grand_kid = kid(bind, grand_node, idx);
                if (node(bind, grand_kid)->kind != MSF_PARSER_LEAF) {
                    is_param_list = grand_kid == bind->parent[node_id];
                    break;
                }
            }
        }
        if (non_word_count == 1 && !is_param_list) {
            return true;
        }
    }

    for (size_t type_idx = 0;
         (ops & MSF_SEMA_FOP_OF) != 0 &&
         type_idx < bind->out->ntypes &&
         type_idx < bind->type_kept.n;
         type_idx++) {
        if (bind->type_kept.v[type_idx].node != node_id) {
            continue;
        }
        uint32_t length = 0;
        uint32_t name = bind->out->types[type_idx].name;
        const uint8_t *text = msf_names_text(bind->names, name, &length);

        const FileTypes *ft = file_types(bind);
        for (uint32_t slot = 0; slot < fact->of.n; slot++) {
            const uint32_t *sp = &bind->rules->spellings[2 * (fact->of.at + slot)];
            if (named_kind_is(bind, text, length, bind->rules->text + sp[0], sp[1])) {
                return true;
            }
            if (ft != NULL) {
                for (int32_t other_idx = chain(&ft->by_name, name);
                     other_idx >= 0;
                     other_idx = ft->by_name.next[other_idx]) {
                    const MsfSemaType *other = &bind->out->types[other_idx];
                    if (!other->extends &&
                        vocab_slot_equals_name(bind, fact->of.at + slot, other->kind)) {
                        return true;
                    }
                }
            } else {
                for (size_t other_idx = 0; other_idx < bind->out->ntypes; other_idx++) {
                    const MsfSemaType *other = &bind->out->types[other_idx];
                    if (other->name == name &&
                        !other->extends &&
                        vocab_slot_equals_name(bind, fact->of.at + slot, other->kind)) {
                        return true;
                    }
                }
            }
        }
    }

    if ((ops & MSF_SEMA_FOP_SPELLINGS) != 0 &&
        has_kid(bind, cur_node, fact->spellings, (MsfSemaList) { 0, 0 })) {
        return true;
    }

    if ((ops & MSF_SEMA_FOP_FIELDS) != 0) {
        for (uint32_t slot = 0; slot < fact->fields.n; slot++) {
            uint16_t field_id = bind->rules->selectors[fact->fields.at + slot].id;
            if (kid_in(bind, cur_node, field_id) != UINT32_MAX) {
                return true;
            }
        }
    }

    if ((ops & MSF_SEMA_FOP_BEFORE) != 0 && declares) {
        uint32_t maker_id = maker_of(bind, node_id);
        for (uint32_t tok_idx = node(bind, maker_id)->first; tok_idx < cur_node->first; tok_idx++) {
            if (spelled_as(bind, &bind->tokens[tok_idx], fact->before)) {
                return true;
            }
        }
    }

    if ((ops & MSF_SEMA_FOP_WORDS) != 0 && declares) {
        uint32_t maker_id = maker_of(bind, node_id);
        uint32_t maker_first = node(bind, maker_id)->first;
        uint32_t from_tok = maker_first < cur_node->first ? maker_first : cur_node->first;
        if (words_are(bind, from_tok, cur_node->end, fact->words)) {
            return true;
        }
    }

    if ((ops & MSF_SEMA_FOP_IN) != 0) {
        uint32_t field_kid = kid_in(bind, cur_node, fact->in);
        if (field_kid != UINT32_MAX && fact->in_tail) {
            const MsfParserNode *field_node = node(bind, field_kid);
            bool all_match = field_node->end - field_node->first >= fact->ends.n;
            for (uint32_t slot = 0; all_match && slot < fact->ends.n; slot++) {
                const uint32_t *sp = &bind->rules->spellings[2 * (fact->ends.at + slot)];
                const MsfLexerToken *token = &bind->tokens[field_node->end - fact->ends.n + slot];
                all_match = same_bytes(
                    bind->src + token->pos,
                    token->len,
                    bind->rules->text + sp[0],
                    sp[1]
                );
            }
            if (all_match) {
                return true;
            }
        } else if (field_kid != UINT32_MAX && fact->in_own) {
            if (own_type_words_are(bind, field_kid, fact->ends)) {
                return true;
            }
        } else if (field_kid != UINT32_MAX && fact->in_typed) {
            if (typed_node_is_spelled(bind, field_kid, fact->ends, fact->in_optional)) {
                return true;
            }
        } else if (field_kid != UINT32_MAX) {
            const MsfParserNode *field_node = node(bind, field_kid);
            bool matches = fact->in_ends
                ? words_end_with(bind, field_node->first, field_node->end, fact->ends)
                : words_are(bind, field_node->first, field_node->end, fact->ends);
            if (matches) {
                return true;
            }
        }
    }

    if ((ops & MSF_SEMA_FOP_LAST) != 0) {
        uint32_t target_id = fact->last_in != 0 ? kid_in(bind, cur_node, fact->last_in) : node_id;
        const MsfParserNode *target_node = target_id == UINT32_MAX ? NULL : node(bind, target_id);
        if (target_node != NULL &&
            target_node->kind != MSF_PARSER_LEAF &&
            target_node->nkids != 0) {
            uint32_t last_id = kid(bind, target_node, target_node->nkids - 1);
            if (msf_sema_facts_all(facts_of_node(bind, last_id, fact->last_all), fact->last_all)) {
                return true;
            }
        }
    }

    if ((ops & MSF_SEMA_FOP_HAS) != 0) {
        uint32_t target_id = fact->has_in != 0 ? kid_in(bind, cur_node, fact->has_in) : node_id;
        if (target_id != UINT32_MAX && kid_has(bind, target_id, fact->has_all, fact->has_none)) {
            return true;
        }
        if (fact->has_in == 0 && declares) {
            const MsfParserNode *maker_node = node(bind, maker_of(bind, node_id));
            MsfSemaFacts mask = msf_sema_facts_or(fact->has_all, fact->has_none);
            for (uint32_t idx = 0;
                 maker_node != cur_node &&
                 maker_node->kind != MSF_PARSER_LEAF &&
                 idx < maker_node->nkids;
                 idx++) {
                uint32_t maker_kid = kid(bind, maker_node, idx);
                if (node(bind, maker_kid)->end > cur_node->first) {
                    break;
                }
                MsfSemaFacts kid_facts = facts_of_node(bind, maker_kid, mask);
                if (msf_sema_facts_all(kid_facts, fact->has_all) &&
                    !msf_sema_facts_some(kid_facts, fact->has_none)) {
                    return true;
                }
            }
        }
    }

    return false;
}

static bool evaluate_node_fact(
    Bind *bind,
    uint32_t node_id,
    const MsfSemaFact *fact,
    uint32_t ops,
    bool declares
) {
    if (!has_fact_source(bind, node_id, fact, ops, declares)) {
        return false;
    }
    return (ops & MSF_SEMA_FOP_BUT) == 0 ||
           !msf_sema_facts_some(facts_of_node(bind, node_id, fact->but), fact->but);
}

static uint32_t ensure_node_fact_slot(Bind *bind, uint32_t node_id) {
    uint32_t raw = bind->node_fact_slots[node_id];
    if (raw != 0) {
        return raw - 1;
    }
    if (bind->nnode_fact_slots == bind->node_facts_cap) {
        size_t old_cap = bind->node_facts_cap;
        size_t new_cap = old_cap == 0 ? 256 : old_cap + (old_cap < 65536 ? old_cap : (old_cap >> 1));
        if (new_cap <= old_cap || new_cap > UINT32_MAX - 1 ||
            new_cap > SIZE_MAX / sizeof *bind->node_facts) {
            bind->out->out_of_memory = true;
            return UINT32_MAX;
        }
        MsfSemaFacts *new_facts = realloc(bind->node_facts, new_cap * sizeof *new_facts);
        if (new_facts == NULL) {
            bind->out->out_of_memory = true;
            return UINT32_MAX;
        }
        bind->node_facts = new_facts;
        MsfSemaFacts *new_known = realloc(bind->node_known, new_cap * sizeof *new_known);
        if (new_known == NULL) {
            bind->out->out_of_memory = true;
            return UINT32_MAX;
        }
        bind->node_known = new_known;
        memset(bind->node_facts + old_cap, 0, (new_cap - old_cap) * sizeof *bind->node_facts);
        memset(bind->node_known + old_cap, 0, (new_cap - old_cap) * sizeof *bind->node_known);
        bind->node_facts_cap = new_cap;
    }
    uint32_t slot = (uint32_t)bind->nnode_fact_slots++;
    bind->node_fact_slots[node_id] = slot + 1;
    return slot;
}

MsfSemaFacts facts_of_node(Bind *bind, uint32_t node_id, MsfSemaFacts wanted) {
    int32_t kind = node(bind, node_id)->kind;
    if (kind == MSF_PARSER_LEAF || bind->node_fact_slots == NULL) {
        return (MsfSemaFacts){ { 0 } };
    }
    const MsfSemaFacts *applicable = (uint32_t)kind < bind->rules->nfact_mask_by_kind
        ? &bind->rules->fact_mask_by_kind[kind]
        : NULL;

    uint32_t raw = bind->node_fact_slots[node_id];
    if (raw == 0) {
        if (applicable != NULL && !msf_sema_facts_some(wanted, *applicable)) {
            return (MsfSemaFacts){ { 0 } };
        }
    }
    uint32_t slot = ensure_node_fact_slot(bind, node_id);
    if (slot == UINT32_MAX) {
        return (MsfSemaFacts){ { 0 } };
    }

    bool declares = (bind->marks[node_id] & DECLARES_NAME) != 0;

    for (uint32_t word_idx = 0; word_idx < MSF_SEMA_MAX_FACTS / 64; word_idx++) {
        uint64_t pending = wanted.w[word_idx] & ~bind->node_known[slot].w[word_idx];
        if (pending == 0) {
            continue;
        }
        if (applicable != NULL) {
            bind->node_known[slot].w[word_idx] |= pending & ~applicable->w[word_idx];
            pending &= applicable->w[word_idx];
        }

        while (pending != 0) {
            uint32_t bit = (uint32_t)__builtin_ctzll(pending);
            uint32_t fact_idx = word_idx * 64 + bit;
            pending &= pending - 1;
            if (fact_idx >= bind->rules->nfacts) {
                break;
            }

            const MsfSemaFact *fact = &bind->rules->facts[fact_idx];
            uint32_t ops = bind->rules->fact_op_bits[fact_idx];
            if (evaluate_node_fact(bind, node_id, fact, ops, declares)) {
                bind->node_facts[slot].w[word_idx] |= (uint64_t)1 << bit;
            }
            bind->node_known[slot].w[word_idx] |= (uint64_t)1 << bit;
        }
    }
    return bind->node_facts[slot];
}

MsfSemaFacts facts_of_node_uncached(Bind *bind, uint32_t node_id, MsfSemaFacts wanted) {
    int32_t kind = node(bind, node_id)->kind;
    if (kind == MSF_PARSER_LEAF || bind->node_fact_slots == NULL) {
        return (MsfSemaFacts){ { 0 } };
    }
    if (bind->node_fact_slots[node_id] != 0) {
        return facts_of_node(bind, node_id, wanted);
    }
    const MsfSemaFacts *applicable = (uint32_t)kind < bind->rules->nfact_mask_by_kind
        ? &bind->rules->fact_mask_by_kind[kind]
        : NULL;
    if (applicable != NULL && !msf_sema_facts_some(wanted, *applicable)) {
        return (MsfSemaFacts){ { 0 } };
    }

    bool declares = (bind->marks[node_id] & DECLARES_NAME) != 0;
    MsfSemaFacts result = { { 0 } };
    for (uint32_t word_idx = 0; word_idx < MSF_SEMA_MAX_FACTS / 64; word_idx++) {
        uint64_t pending = wanted.w[word_idx];
        if (applicable != NULL) {
            pending &= applicable->w[word_idx];
        }
        while (pending != 0) {
            uint32_t bit = (uint32_t)__builtin_ctzll(pending);
            uint32_t fact_idx = word_idx * 64 + bit;
            pending &= pending - 1;
            if (fact_idx >= bind->rules->nfacts) {
                break;
            }
            const MsfSemaFact *fact = &bind->rules->facts[fact_idx];
            uint32_t ops = bind->rules->fact_op_bits[fact_idx];
            if (evaluate_node_fact(bind, node_id, fact, ops, declares)) {
                result.w[word_idx] |= (uint64_t)1 << bit;
            }
        }
    }
    return result;
}

MsfSemaFacts node_facts_of(Bind *bind, uint32_t node_id) {
    return bind->node_fact_slots != NULL
        ? facts_of_node(bind, node_id, bind->rules->all_facts)
        : (MsfSemaFacts) { { 0 } };
}
