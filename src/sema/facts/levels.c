/*
 * levels.c
 *
 * Access-level computation (`level_of_facts`, `declared_level`) and signature visibility checking
 * (`check_level_subjects` for `check levels` in `16-access-signature.scope`).
 *
 * Ownership and invariants:
 *   - Computes each declaration's effective and outermost access rank (`MsfDecl.level`,
 *     `level_last`, `outside`) from explicit modifiers, enclosing type/extension scopes, and
 *     protocol/enum rules declared in `MsfSemaLevels`.
 *   - Verifies that every type referenced in a declaration's parameters, result, thrown error,
 *     generics, or inheritance clause is at least as visible as the declaration itself.
 */

#include "internal.h"


/* ============================================================================
 * ACCESS-LEVEL COMPUTATION
 * ============================================================================ */

typedef struct {
    const NodeU32Map *type_at;
    const NodeU32Map *decl_at;
} LevelMaps;

typedef struct {
    int rank;
    int compared;
    bool written;
} Level;

int level_of_facts(const MsfSemaLevels *levels, MsfSemaFacts facts) {
    bool skip_setter = msf_sema_facts_some(facts, levels->but) != 0;
    for (int rank = 0; rank < levels->n; rank++) {
        if (msf_sema_facts_has(facts, levels->fact[rank])) {
            if (skip_setter) {
                skip_setter = false;
                continue;
            }
            return rank;
        }
    }
    return -1;
}

int declared_level(
    Bind *bind,
    const NodeU32Map *type_at,
    const NodeU32Map *decl_at,
    uint32_t node_id,
    bool *outermost,
    bool *known,
    int *last
) {
    const MsfSemaLevels *levels = &bind->rules->levels;
    bool ignored_known = false;
    if (known == NULL) {
        known = &ignored_known;
    }
    *known = true;
    *outermost = true;

    int own_rank = level_of_facts(levels, facts_of_node(bind, node_id, bind->rules->levels_facts_mask));
    bool inherits_around = own_rank < 0 && selects(bind, levels->around, node(bind, node_id)->kind);
    int rank = own_rank >= 0 ? own_rank : levels->default_;
    *last = rank;

    for (uint32_t anc = bind->parent[node_id]; anc != UINT32_MAX; anc = bind->parent[anc]) {
        uint32_t anc_type = node_u32_map_get(type_at, anc);
        if (decl_at != NULL && anc_type == 0 && node_u32_map_get(decl_at, anc) != 0) {
            uint32_t own_type = node_u32_map_get(type_at, node_id);
            bool written_extension = own_rank >= 0 &&
                                     own_type != 0 &&
                                     bind->out->types[own_type - 1].extends;
            *known = written_extension;
            return rank;
        }
        if (anc_type == 0) {
            continue;
        }

        const MsfSemaType *enclosing_type = &bind->out->types[anc_type - 1];
        int enclosing_written = level_of_facts(levels, enclosing_type->facts);
        if (enclosing_type->extends) {
            if (*outermost && own_rank < 0 && enclosing_written >= 0) {
                rank = enclosing_written;
            }
            *known = false;
            return rank;
        }

        int type_level = enclosing_written >= 0 ? enclosing_written : levels->default_;
        if (*outermost &&
            own_rank < 0 &&
            (inherits_around ||
             (enclosing_type->kind != MSF_SEMA_NO_NAME &&
              spelled_name(bind, enclosing_type->kind, levels->around_words)))) {
            rank = type_level;
        } else if (levels->like[type_level] < levels->like[rank]) {
            rank = type_level;
        }

        *last = type_level;
        *outermost = false;
    }
    return rank;
}

static Level level_of_node(
    Bind *bind,
    const LevelMaps *maps,
    uint32_t node_id,
    bool *outermost,
    bool *known
) {
    const MsfSemaLevels *levels = &bind->rules->levels;
    int last = 0;
    int rank = declared_level(
        bind,
        maps->type_at,
        maps->decl_at,
        node_id,
        outermost,
        known,
        &last
    );
    bool is_written =
        level_of_facts(levels, facts_of_node(bind, node_id, bind->rules->levels_facts_mask)) >= 0;
    Level result = { rank, levels->like[rank], is_written };
    if (levels->outer_from >= 0 && last == levels->outer_from && rank == levels->outer_from) {
        result.compared = levels->outer_to;
    }
    return result;
}


/* ============================================================================
 * SIGNATURE VISIBILITY CHECKING (`check levels`)
 * ============================================================================ */

static bool level_of_target(
    Bind *bind,
    const LevelMaps *maps,
    const MsfSemaRef *ref,
    Level *out_level
) {
    const NodeU32Map *type_at = maps->type_at;
    if (ref == NULL || ref->count == 0) {
        return false;
    }

    const MsfSemaLevels *levels = &bind->rules->levels;
    uint32_t target = bind->out->targets[ref->first];
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }

    if (!msf_sema_is_place(target)) {
        uint32_t at_node = bind->parent[bind->out->decls[target].node];
        bool outermost = false;
        bool known = false;
        uint32_t at_type = at_node != UINT32_MAX ? node_u32_map_get(type_at, at_node) : 0;
        if (at_type == 0 || bind->out->types[at_type - 1].extends) {
            return false;
        }
        *out_level = level_of_node(bind, maps, at_node, &outermost, &known);
        return known;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->module != 0 || from->from == FROM_MODULE) {
        return false;
    }

    const MsfModule *own_mod = bind->universe[0];
    const ModuleDecl *mod_decl = module_decl_at(own_mod, from->from, from->index);
    bool is_nominal_type = false;

    for (int32_t idx = chain_in_module(bind, 0, &own_mod->types_by_name, ref->name);
         idx >= 0 && !is_nominal_type;
         idx = own_mod->types_by_name.next[idx]) {
        const ModuleType *mod_type = &own_mod->types.v[idx];
        is_nominal_type = !mod_type->extends &&
                          mod_type->file == own_mod->places.v[mod_decl->place].file &&
                          mod_type->nested == (mod_decl->owner != UINT32_MAX) &&
                          msf_sema_facts_eq(mod_type->facts, mod_decl->facts);
    }
    if (!is_nominal_type || !mod_decl->level_known) {
        return false;
    }

    *out_level = (Level) {
        .rank = mod_decl->level,
        .compared = 0,
        .written = level_of_facts(levels, mod_decl->facts) >= 0,
    };
    out_level->compared = (levels->outer_from >= 0 &&
                           mod_decl->level_last == levels->outer_from &&
                           out_level->rank == levels->outer_from)
        ? levels->outer_to
        : levels->like[out_level->rank];
    return true;
}

static void find_narrowest_under(
    Bind *bind,
    const LevelMaps *maps,
    int16_t stop_kind,
    uint32_t node_id,
    Level *best,
    bool *found
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind == stop_kind) {
        return;
    }

    if (cur_node->kind == MSF_PARSER_LEAF) {
        Level candidate;
        if (is_name(bind, node_id) &&
            level_of_target(bind, maps, ref_for(bind, bind->ix, cur_node->first), &candidate) &&
            (!*found ||
             candidate.compared < best->compared ||
             (candidate.compared == best->compared && candidate.rank < best->rank))) {
            *best = candidate;
            *found = true;
        }
        return;
    }

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        find_narrowest_under(bind, maps, stop_kind, kid(bind, cur_node, idx), best, found);
    }
}

static bool level_of_type_named(
    Bind *bind,
    const LevelMaps *maps,
    uint32_t name,
    Level *out_level
) {
    uint32_t found_idx = UINT32_MAX;
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        if (bind->out->types[type_idx].name == name && !bind->out->types[type_idx].extends) {
            if (found_idx != UINT32_MAX) {
                return false;
            }
            found_idx = (uint32_t)type_idx;
        }
    }
    if (found_idx == UINT32_MAX) {
        return false;
    }

    bool outermost = false;
    bool known = false;
    *out_level = level_of_node(bind, maps, bind->type_kept.v[found_idx].node, &outermost, &known);
    return known;
}

bool check_level_subjects(Bind *bind) {
    const MsfSemaTables *rules = bind->rules;
    if (!checks_of(bind, MSF_SEMA_CHECK_LEVELS) || rules->levels.n == 0 || bind->ix == NULL) {
        return true;
    }

    MsfSemaResult *out = bind->out;
    NodeU32Map type_at = { 0 };
    NodeU32Map decl_at = { 0 };
    if (!node_u32_map_init(&type_at, out->ntypes) || !node_u32_map_init(&decl_at, out->ndecls)) {
        node_u32_map_free(&type_at);
        node_u32_map_free(&decl_at);
        return false;
    }

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        *node_u32_map_slot(&type_at, bind->type_kept.v[type_idx].node) = (uint32_t)type_idx + 1;
    }
    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        if (!out->decls[decl_idx].implicit &&
            bind->parent[out->decls[decl_idx].node] != UINT32_MAX) {
            *node_u32_map_slot(&decl_at, bind->parent[out->decls[decl_idx].node]) =
                (uint32_t)decl_idx + 1;
        }
    }

    LevelMaps maps = { &type_at, &decl_at };
    bool ok = true;

    for (int32_t check_idx = msf_sema_chain_first(&rules->by_check_subject, MSF_SEMA_CHECK_LEVELS);
         ok && check_idx >= 0;
         check_idx = rules->by_check_subject.next[check_idx]) {
        const MsfSemaCheck *check = &rules->checks[check_idx];
        bool inferred_asked = rules->levels_asks_inferred;

        for (uint32_t node_id = 0; ok && node_id < bind->tree->nnodes; node_id++) {
            const MsfParserNode *cur_node = node(bind, node_id);
            if (node_is_dropped(bind, node_id) || cur_node->kind == MSF_PARSER_LEAF) {
                continue;
            }

            Level best = { 0, 0, false };
            bool found = false;
            bool any_field = false;
            uint16_t field_used = 0;

            for (uint8_t field_idx = 0; field_idx < check->nlevel_fields; field_idx++) {
                uint32_t field_kid = kid_in(bind, cur_node, check->level_fields[field_idx]);
                if (field_kid == UINT32_MAX) {
                    continue;
                }
                any_field = true;
                bool per_child = (check->level_each & (1u << field_idx)) != 0;
                uint32_t entity_count = per_child ? node(bind, field_kid)->nkids : 1;

                for (uint32_t ent_idx = 0; ent_idx < entity_count; ent_idx++) {
                    uint32_t entity_id = per_child
                        ? kid(bind, node(bind, field_kid), ent_idx)
                        : field_kid;
                    Level own_best = { 0, 0, false };
                    bool own_found = false;
                    find_narrowest_under(
                        bind,
                        &maps,
                        check->level_kind,
                        entity_id,
                        &own_best,
                        &own_found
                    );
                    if (own_found && (!found || own_best.compared < best.compared)) {
                        best = own_best;
                        found = true;
                        field_used = check->level_fields[field_idx];
                    }
                }
            }

            bool is_inferred = false;
            uint32_t type_name = MSF_SEMA_NO_NAME;
            uint32_t decl_entry = !any_field && inferred_asked
                ? node_u32_map_get(&decl_at, node_id)
                : 0;
            if (decl_entry != 0) {
                MsfSemaTy ty = decl_ty(bind, decl_entry - 1);
                MsfSemaTy inner = ty;
                for (int depth = 0; !ty.calls && depth < TYPE_DEPTH; depth++) {
                    if (msf_sema_ty_is_optional(inner) ||
                        msf_sema_ty_is_metatype(inner) ||
                        msf_sema_ty_is_opaque(inner) ||
                        (inner.kind == MSF_SEMA_TY_EXISTENTIAL && inner.nargs == 1)) {
                        inner = msf_sema_ty_inner(bind->out->tyargs, inner);
                    } else {
                        break;
                    }
                }
                if (inner.kind == MSF_SEMA_TY_NOMINAL &&
                    !ty.guess &&
                    !ty.calls &&
                    inner.name != MSF_SEMA_NO_NAME &&
                    level_of_type_named(bind, &maps, inner.name, &best)) {
                    found = true;
                    is_inferred = true;
                    type_name = ty_spelled(bind, ty, false);
                }
            }
            if (!found) {
                continue;
            }

            MsfSemaFacts level_ask = msf_sema_facts_or(
                rules->levels_facts_mask,
                msf_sema_facts_or(check->facts, check->but)
            );
            for (uint32_t ci = 0; ci < check->nclauses; ci++) {
                const MsfSemaClause *cl = &rules->clauses[check->clauses + ci];
                level_ask = msf_sema_facts_or(level_ask, msf_sema_facts_or(cl->facts, cl->but));
            }
            MsfSemaFacts facts = facts_of_node_uncached(bind, node_id, level_ask);
            if (!msf_sema_facts_all(facts, check->facts) ||
                msf_sema_facts_some(facts, check->but)) {
                continue;
            }

            bool outermost = false;
            Level own_level = level_of_node(bind, &maps, node_id, &outermost, NULL);
            if (best.compared >= own_level.compared) {
                continue;
            }

            const MsfSemaLevels *levels = &rules->levels;
            int written_rank = level_of_facts(levels, facts);
            int needed_rank = best.compared;
            int shown_rank = written_rank >= 0 ? written_rank : own_level.rank;

            Subject subject = {
                .place = node_id,
                .token = cur_node->first,
                .name = type_name,
                .target = UINT32_MAX,
                .all = facts,
                .any = facts,
                .place_of_own = node_id,
                .type = MSF_SEMA_NO_NAME,
                .level_field = field_used,
                .written = written_rank >= 0,
                .inferred = is_inferred,
                .level_word = vocab_name(bind, rules->levels_word_vocab[shown_rank]),
                .needed_word = (outermost &&
                                needed_rank == levels->outer_to &&
                                rules->vocab_levels_outer_word != MSF_SEMA_VOCAB_NONE)
                    ? vocab_name(bind, rules->vocab_levels_outer_word)
                    : vocab_name(bind, rules->levels_word_vocab[needed_rank]),
                .uses_word = vocab_name(bind, rules->levels_uses_vocab[best.rank]),
                .used_word = vocab_name(bind, rules->levels_word_vocab[best.rank]),
                .own_uses_word = vocab_name(bind, rules->levels_uses_vocab[own_level.rank]),
            };
            ok = decide(bind, MSF_SEMA_CHECK_LEVELS, &subject);
        }
    }

    node_u32_map_free(&type_at);
    node_u32_map_free(&decl_at);
    return ok;
}
