/*
 * mark.c
 *
 * Declaration fact materialization (`mark_facts`), late-fact cache invalidation and refresh
 * (`forget_solver_facts`, `refresh_inherited_facts`), cross-module attribute-fact projection
 * (`module_decl_facts`, `module_type_facts`), and reference fact aggregation (`facts_of_ref`).
 *
 * Ownership and invariants:
 *   - Computes initial `MsfDecl.facts` and `MsfSemaType.facts` at the end of Pass 1, refreshes
 *     `inherited_facts` once `bind->universe` is attached in Pass 2, and clears
 *     `solver_late_facts` once `solve_types` populates `bind->closure_places` and
 *     `out->decl_tys`.
 *   - `facts_of_ref` returns `false` whenever any candidate target is `MSF_SEMA_OUTSIDE` so
 *     post-solve checks never guess diagnostics on unresolved imports.
 */

#include "internal.h"


/* ============================================================================
 * PASS-1 FACT AND ACCESS-VISIBILITY MATERIALIZATION
 * ============================================================================ */

static bool is_attributed_node_kind(const Bind *bind, int32_t kind) {
    return node_has_kind_flag(bind, kind, MSF_SEMA_NK_ATTRIBUTED);
}

static bool collect_node_attrs(
    Bind *bind,
    uint32_t node_id,
    bool declares,
    uint32_t *attrs_out,
    uint32_t *nattrs_out
) {
    MsfSemaResult *out = bind->out;
    *attrs_out = (uint32_t)out->nparams;
    *nattrs_out = 0;
    if (!msf_sema_facts_any(bind->rules->attributed_facts_mask)) {
        return true;
    }

    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
        uint32_t child_id = kid(bind, cur_node, idx);
        if (!is_attributed_node_kind(bind, node(bind, child_id)->kind)) {
            continue;
        }
        uint32_t attr_name = attribute_target_name(bind, child_id);
        if (attr_name != MSF_SEMA_NO_NAME) {
            size_t before = out->nparams;
            APPEND(out, out->params, out->nparams, out->params_cap, attr_name);
            if (out->nparams == before) {
                return false;
            }
            (*nattrs_out)++;
        }
    }

    if (declares) {
        const MsfParserNode *maker_node = node(bind, maker_of(bind, node_id));
        cur_node = node(bind, node_id);
        for (uint32_t idx = 0;
             maker_node != cur_node &&
             maker_node->kind != MSF_PARSER_LEAF &&
             idx < maker_node->nkids;
             idx++) {
            uint32_t maker_kid = kid(bind, maker_node, idx);
            if (node(bind, maker_kid)->end > cur_node->first) {
                break;
            }
            if (!is_attributed_node_kind(bind, node(bind, maker_kid)->kind)) {
                continue;
            }
            uint32_t attr_name = attribute_target_name(bind, maker_kid);
            if (attr_name != MSF_SEMA_NO_NAME) {
                size_t before = out->nparams;
                APPEND(out, out->params, out->nparams, out->params_cap, attr_name);
                if (out->nparams == before) {
                    return false;
                }
                (*nattrs_out)++;
            }
        }
    }
    return true;
}

static bool mark_outside_visibility(Bind *bind) {
    const MsfSemaLevels *levels = &bind->rules->levels;
    MsfSemaResult *out = bind->out;
    if (levels->n == 0 || levels->default_ < 0) {
        return true;
    }

    NodeU32Map type_at;
    if (!node_u32_map_init(&type_at, out->ntypes)) {
        out->out_of_memory = true;
        return false;
    }

    for (size_t type_idx = 0; type_idx < out->ntypes && type_idx < bind->type_kept.n; type_idx++) {
        if (bind->type_kept.v[type_idx].node < bind->tree->nnodes) {
            *node_u32_map_slot(&type_at, bind->type_kept.v[type_idx].node) = (uint32_t)type_idx + 1;
        }
    }

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        MsfDecl *decl = &out->decls[decl_idx];
        uint32_t decl_parent = decl->implicit ? UINT32_MAX : bind->parent[decl->node];
        if (decl_parent == UINT32_MAX) {
            continue;
        }

        bool outermost = false;
        bool known = false;
        int last = 0;
        int rank = declared_level(bind, &type_at, NULL, decl_parent, &outermost, &known, &last);
        decl->outside = !msf_sema_facts_has(bind->rules->moduleonly, levels->fact[rank]);
        decl->level = (int8_t)rank;
        decl->level_last = (int8_t)last;
        decl->level_known = known;
    }

    node_u32_map_free(&type_at);
    return true;
}

static bool allocate_node_facts(Bind *bind) {
    size_t count = bind->tree->nnodes;
    bind->node_fact_slots = new_zeroed_array(count, sizeof *bind->node_fact_slots);
    bind->holds = new_zeroed_array(count, sizeof *bind->holds);
    bind->nnode_fact_slots = 0;
    bind->node_facts_cap = 0;
    bind->node_facts = NULL;
    bind->node_known = NULL;
    return bind->node_fact_slots != NULL && bind->holds != NULL;
}

bool mark_facts(Bind *bind) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaResult *out = bind->out;
    if (rules->nfacts == 0) {
        return true;
    }
    if (rules->nfacts > MSF_SEMA_MAX_FACTS) {
        return false;
    }

    if (!allocate_node_facts(bind)) {
        out->out_of_memory = true;
        return false;
    }

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        if (!out->decls[decl_idx].implicit &&
            bind->parent[out->decls[decl_idx].node] != UINT32_MAX) {
            bind->marks[bind->parent[out->decls[decl_idx].node]] |= DECLARES_NAME;
        }
    }

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        MsfDecl *decl = &out->decls[decl_idx];
        if (!decl->implicit && bind->parent[decl->node] != UINT32_MAX) {
            uint32_t decl_parent = bind->parent[decl->node];
            decl->node_kind = node(bind, decl_parent)->kind;
            decl->facts = facts_of_node(bind, decl_parent, rules->all_facts);
            if (!collect_node_attrs(bind, decl_parent, true, &decl->attrs, &decl->nattrs)) {
                return false;
            }

            decl = &out->decls[decl_idx];
            if (rules->said_node >= 0) {
                decl->said = said_text(bind, decl_parent);
                version_requirement(bind, decl_parent, &decl->avail_version);
                decl->version = version_text(bind, decl_parent);
            }
            if (msf_sema_facts_any(rules->operator_name_facts) && is_operator(bind, decl->node)) {
                decl->facts = msf_sema_facts_or(decl->facts, rules->operator_name_facts);
            }
        }
    }

    for (size_t type_idx = 0; type_idx < out->ntypes && type_idx < bind->type_kept.n; type_idx++) {
        uint32_t type_node = bind->type_kept.v[type_idx].node;
        if (type_node < bind->tree->nnodes) {
            out->types[type_idx].node_kind = node(bind, type_node)->kind;
            out->types[type_idx].facts = facts_of_node(bind, type_node, rules->all_facts);
            if (!collect_node_attrs(
                    bind,
                    type_node,
                    false,
                    &out->types[type_idx].attrs,
                    &out->types[type_idx].nattrs
                )) {
                return false;
            }
        }
    }

    return mark_outside_visibility(bind);
}


/* ============================================================================
 * CROSS-MODULE ATTRIBUTE PROJECTION AND LATE-FACT REFRESH
 * ============================================================================ */

static MsfSemaFacts apply_module_attrs(
    Bind *bind,
    const MsfModule *module,
    MsfSemaFacts base,
    int16_t node_kind,
    uint32_t attrs,
    uint32_t nattrs
) {
    if (nattrs == 0 || !msf_sema_facts_any(bind->rules->attributed_facts_mask)) {
        return base;
    }

    MsfSemaFacts facts = base;
    const MsfSemaFacts *mask = &bind->rules->attributed_facts_mask;

    for (uint32_t attr_idx = 0; attr_idx < nattrs; attr_idx++) {
        uint32_t attr_name = msf_names_add_from(
            bind->names,
            &module->names,
            module->params.v[attrs + attr_idx]
        );
        if (attr_name == UINT32_MAX) {
            bind->out->out_of_memory = true;
            continue;
        }

        for (uint32_t word_idx = 0; word_idx < MSF_SEMA_MAX_FACTS / 64; word_idx++) {
            uint64_t bits = mask->w[word_idx] & ~facts.w[word_idx];
            while (bits != 0) {
                uint32_t bit = (uint32_t)__builtin_ctzll(bits);
                uint32_t fact_idx = word_idx * 64 + bit;
                bits &= bits - 1;
                if (fact_idx >= bind->rules->nfacts) {
                    break;
                }

                const MsfSemaFact *fact = &bind->rules->facts[fact_idx];
                if ((fact->kinds.n != 0 && (node_kind < 0 || !selects(bind, fact->kinds, node_kind))) ||
                    msf_sema_facts_some(facts, fact->but)) {
                    continue;
                }
                if (named_target_has_facts(bind, attr_name, fact->attributed_facts)) {
                    facts.w[word_idx] |= (uint64_t)1 << bit;
                }
            }
        }
    }

    if (!msf_sema_facts_eq(facts, base)) {
        const MsfSemaFacts *inh_mask = &bind->rules->inherited_facts;
        for (uint32_t word_idx = 0; word_idx < MSF_SEMA_MAX_FACTS / 64; word_idx++) {
            uint64_t bits = inh_mask->w[word_idx] & facts.w[word_idx];
            while (bits != 0) {
                uint32_t bit = (uint32_t)__builtin_ctzll(bits);
                uint32_t fact_idx = word_idx * 64 + bit;
                bits &= bits - 1;
                if (fact_idx < bind->rules->nfacts &&
                    msf_sema_facts_some(facts, bind->rules->facts[fact_idx].but)) {
                    facts.w[word_idx] &= ~((uint64_t)1 << bit);
                }
            }
        }
    }

    return facts;
}

MsfSemaFacts module_decl_facts(Bind *bind, size_t module_index, const ModuleDecl *decl) {
    return apply_module_attrs(
        bind,
        bind->universe[module_index],
        decl->facts,
        decl->node_kind,
        decl->attrs,
        decl->nattrs
    );
}

MsfSemaFacts module_type_facts(Bind *bind, size_t module_index, const ModuleType *type) {
    return apply_module_attrs(
        bind,
        bind->universe[module_index],
        type->facts,
        type->node_kind,
        type->attrs,
        type->nattrs
    );
}

static void forget_node_facts(Bind *bind, MsfSemaFacts late_mask) {
    MsfSemaFacts keep_mask = msf_sema_facts_not(late_mask);
    for (size_t slot = 0; slot < bind->nnode_fact_slots; slot++) {
        bind->node_known[slot] = msf_sema_facts_and(bind->node_known[slot], keep_mask);
        bind->node_facts[slot] = msf_sema_facts_and(bind->node_facts[slot], keep_mask);
    }
}

void forget_solver_facts(Bind *bind) {
    pair_memo_free(&bind->attr_facts_memo);
    MsfSemaFacts late_mask = bind->rules->solver_late_facts;
    if (msf_sema_facts_any(late_mask) && bind->node_fact_slots != NULL) {
        forget_node_facts(bind, late_mask);
    }
}

static void refresh_ty_isolated(Bind *bind, MsfSemaTy *ty) {
    if (ty->kind == MSF_SEMA_TY_FUNCTION &&
        !ty->isolated &&
        ty->isolated_attr != 0 &&
        bind->rules->isolated_type_fact >= 0 &&
        named_target_has_facts(
            bind,
            ty->isolated_attr - 1,
            msf_sema_fact((unsigned)bind->rules->isolated_type_fact)
        )) {
        ty->isolated = true;
    }
}

void refresh_inherited_facts(Bind *bind) {
    pair_memo_free(&bind->attr_facts_memo);
    MsfSemaFacts late_mask = bind->rules->inherited_facts;
    MsfSemaResult *out = bind->out;

    if (msf_sema_facts_any(late_mask) && bind->node_fact_slots != NULL) {
        forget_node_facts(bind, late_mask);
        MsfSemaFacts keep_mask = msf_sema_facts_not(late_mask);

        for (size_t type_idx = 0;
             type_idx < out->ntypes && type_idx < bind->type_kept.n;
             type_idx++) {
            uint32_t type_node = bind->type_kept.v[type_idx].node;
            if (type_node < bind->tree->nnodes) {
                out->types[type_idx].facts = msf_sema_facts_or(
                    msf_sema_facts_and(out->types[type_idx].facts, keep_mask),
                    msf_sema_facts_and(facts_of_node(bind, type_node, late_mask), late_mask)
                );
            }
        }

        for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
            if (!out->decls[decl_idx].implicit &&
                bind->parent[out->decls[decl_idx].node] != UINT32_MAX) {
                uint32_t decl_parent = bind->parent[out->decls[decl_idx].node];
                out->decls[decl_idx].facts = msf_sema_facts_or(
                    msf_sema_facts_and(out->decls[decl_idx].facts, keep_mask),
                    msf_sema_facts_and(facts_of_node(bind, decl_parent, late_mask), late_mask)
                );
            }
        }

        if (bind->alone != NULL) {
            if (bind->own_types != UINT32_MAX) {
                for (uint32_t idx = 0; idx < bind->nown_types; idx++) {
                    int32_t local_type = bind->own_type_of[idx];
                    if (local_type >= 0 && (size_t)local_type < out->ntypes) {
                        bind->alone->types.v[bind->own_types + idx].facts =
                            out->types[local_type].facts;
                    }
                }
                for (uint32_t idx = 0; idx < bind->nown_members; idx++) {
                    uint32_t local_decl = bind->own_decl[idx];
                    if (local_decl < out->ndecls) {
                        bind->alone->members.v[bind->own_members + idx].facts =
                            out->decls[local_decl].facts;
                    }
                }
            }

            for (size_t top_idx = 0; top_idx < bind->alone->top.n; top_idx++) {
                ModuleDecl *mod_decl = &bind->alone->top.v[top_idx];
                const MsfSemaPlace *place = &bind->alone->places.v[mod_decl->place];
                for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
                    const MsfDecl *decl = &out->decls[decl_idx];
                    if (decl->scope == 0 &&
                        (!decl->implicit || decl->twin) &&
                        bind->tokens[decl->token].line == place->line &&
                        bind->tokens[decl->token].col == place->col) {
                        mod_decl->facts = decl->facts;
                        break;
                    }
                }
            }
        }
    }

    if (bind->rules->isolated_type_fact >= 0) {
        for (size_t idx = 0; idx < out->ntyargs; idx++) {
            refresh_ty_isolated(bind, &out->tyargs[idx]);
        }
        for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
            refresh_ty_isolated(bind, &out->decls[decl_idx].type);
        }
        for (size_t sig_idx = 0; sig_idx < out->nsigs; sig_idx++) {
            refresh_ty_isolated(bind, &out->sigs[sig_idx].type);
        }
    }
}


/* ============================================================================
 * TARGET AND REFERENCE FACT AGGREGATION
 * ============================================================================ */

bool facts_of_target(Bind *bind, uint32_t target, MsfSemaFacts *facts) {
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        *facts = bind->out->decls[target].facts;
        return true;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from == FROM_MODULE) {
        return false;
    }
    *facts = module_decl_facts(
        bind,
        from->module,
        module_decl_at(bind->universe[from->module], from->from, from->index)
    );
    return true;
}

bool facts_of_ref(Bind *bind, const MsfSemaRef *ref, MsfSemaFacts *all, MsfSemaFacts *any) {
    if (ref == NULL || ref->count == 0) {
        return false;
    }

    *all = msf_sema_facts_not((MsfSemaFacts) { { 0 } });
    *any = (MsfSemaFacts) { { 0 } };

    for (uint32_t idx = 0; idx < ref->count; idx++) {
        MsfSemaFacts target_facts;
        if (!facts_of_target(bind, bind->out->targets[ref->first + idx], &target_facts)) {
            return false;
        }
        *all = msf_sema_facts_and(*all, target_facts);
        *any = msf_sema_facts_or(*any, target_facts);
    }
    return true;
}
