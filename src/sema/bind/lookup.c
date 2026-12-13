/*
 * lookup.c
 *
 * Lexical scope, enclosing member, and module-universe reference resolution (`look_up_ref`,
 * `look_in`), binary reference search (`ref_search`), and candidate target deduplication and
 * shadowing filters (`drop_repeats`, `generic_target`, `bind_drop_*`).
 *
 * Hash chains and sealed module-universe indexing live in `bind/universe.c`; inheritance,
 * extension, and protocol graph traversal live in `bind/type_walk.c`; Pass-2 orchestration lives
 * in `sema.c`.
 */

#include "internal.h"


/* ============================================================
 * SCOPE LOOKUP AND BINARY REFERENCE SEARCH
 * ============================================================ */

static bool matches_numbered_prefix(
    const Bind *bind,
    const uint8_t *prefix,
    uint32_t prefix_len,
    uint32_t name
) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    if (len <= prefix_len || memcmp(text, prefix, prefix_len) != 0) {
        return false;
    }

    for (uint32_t i = prefix_len; i < len; i++) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }
    return true;
}


/* Stops outward scope lookup for `$0` at the innermost closure scope owning a numbered rule. */
static bool numbered_lookup_stops_at_scope(const Bind *bind, uint32_t scope, uint32_t name) {
    int16_t rule_id = bind->scope_kept.v[scope].numbered_rule;
    if (rule_id < 0) {
        return false;
    }

    const MsfSemaImplicit *rule = &bind->rules->implicits[rule_id];
    return matches_numbered_prefix(
        bind,
        (const uint8_t *)bind->rules->text + rule->text,
        rule->ntext,
        name
    );
}


bool bind_add_target(MsfSemaResult *out, uint32_t target, MsfSemaRef *ref) {
    APPEND(out, out->targets, out->ntargets, out->targets_cap, target);
    ref->count++;
    return true;
}


int32_t ref_search(
    const MsfSemaRef *refs,
    size_t count,
    const uint32_t *by_token_order,
    uint32_t token
) {
    size_t low = 0;
    size_t high = count;

    while (low < high) {
        size_t mid = (low + high) / 2;
        uint32_t index = by_token_order != NULL ? by_token_order[mid] : (uint32_t)mid;
        if (refs[index].token < token) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    if (low == count) {
        return -1;
    }

    uint32_t found = by_token_order != NULL ? by_token_order[low] : (uint32_t)low;
    return refs[found].token == token ? (int32_t)found : -1;
}


bool add_outside(MsfSemaResult *out, MsfSemaRef *ref) {
    return ref->count == 0 || bind_add_target(out, MSF_SEMA_OUTSIDE, ref);
}


static bool has_earlier_value_in_scope(
    const MsfSemaResult *out,
    const Chains *decl_chains,
    uint32_t scope,
    int32_t decl_index
) {
    const MsfDecl *later = &out->decls[decl_index];

    for (int32_t e = chain(decl_chains, chain_key(scope, later->name));
         e >= 0;
         e = out->decls[e].next) {
        const MsfDecl *earlier = &out->decls[e];
        if (e != decl_index &&
            !earlier->implicit &&
            earlier->sig == MSF_SEMA_NO_NAME &&
            earlier->seen_from < later->seen_from) {
            return true;
        }
    }

    return false;
}


bool look_in(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t scope_id,
    MsfSemaRef *ref,
    bool *overloads
) {
    MsfSemaResult *out = bind->out;
    const MsfSemaScopeOf *scope = &out->scopes[scope_id];
    uint32_t shadow_from = 0;

    if (scope->ordered) {
        for (int32_t d = chain(decl_chains, chain_key(scope_id, ref->name));
             d >= 0;
             d = out->decls[d].next) {
            const MsfDecl *decl = &out->decls[d];
            bool is_value = !decl->implicit && decl->sig == MSF_SEMA_NO_NAME && !decl->overloads;
            bool shadows_earlier =
                decl->hides ||
                (is_value && has_earlier_value_in_scope(out, decl_chains, scope_id, d));

            if (shadows_earlier &&
                decl->seen_from <= ref->token &&
                decl->seen_from > shadow_from &&
                !(ref->token >= decl->hidden_first && ref->token < decl->hidden_end)) {
                shadow_from = decl->seen_from;
            }
        }
    }

    for (int32_t d = chain(decl_chains, chain_key(scope_id, ref->name));
         d >= 0;
         d = out->decls[d].next) {
        const MsfDecl *decl = &out->decls[d];
        if (scope->ordered && decl->seen_from > ref->token) {
            continue;
        }
        if (ref->token >= decl->hidden_first && ref->token < decl->hidden_end) {
            continue;
        }
        if (shadow_from != 0 && decl->seen_from < shadow_from) {
            continue;
        }

        *overloads |= decl->overloads;
        if (!bind_add_target(out, (uint32_t)d, ref)) {
            return false;
        }
    }

    return true;
}


/* ============================================================
 * TARGET CLASSIFICATION, DEDUPLICATION, AND SHADOWING
 * ============================================================ */

bool same_target(const MsfSemaResult *out, uint32_t target, uint32_t other) {
    if (msf_sema_is_place(target) && msf_sema_is_place(other)) {
        return memcmp(
            &out->places[msf_sema_place_index(target)],
            &out->places[msf_sema_place_index(other)],
            sizeof(MsfSemaPlace)
        ) == 0;
    }
    return other == target;
}


void drop_repeats(MsfSemaResult *out, MsfSemaRef *ref, uint32_t before) {
    for (uint32_t k = before; k < ref->count; k++) {
        uint32_t target = out->targets[ref->first + k];
        bool duplicate = false;

        for (uint32_t j = 0; j < before && !duplicate; j++) {
            duplicate = same_target(out, target, out->targets[ref->first + j]);
        }

        if (duplicate) {
            out->targets[ref->first + k] = out->targets[ref->first + ref->count - 1];
            ref->count--;
            out->ntargets--;
            k--;
        }
    }
}


static bool is_twin_target(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        return bind->out->decls[target].twin;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    return from->from != FROM_MODULE &&
           module_decl_at(bind->universe[from->module], from->from, from->index)->twin;
}


void bind_drop_twins(const Bind *bind, MsfSemaRef *ref) {
    MsfSemaResult *out = bind->out;
    bool has_written = false;

    for (uint32_t k = 0; k < ref->count && !has_written; k++) {
        uint32_t target = out->targets[ref->first + k];
        has_written = target != MSF_SEMA_OUTSIDE && !is_twin_target(bind, target);
    }

    if (!has_written) {
        return;
    }

    for (uint32_t k = 0; k < ref->count; k++) {
        if (is_twin_target(bind, out->targets[ref->first + k])) {
            out->targets[ref->first + k] = out->targets[ref->first + ref->count - 1];
            ref->count--;
            out->ntargets--;
            k--;
        }
    }
}


bool generic_target(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        const MsfDecl *decl = &bind->out->decls[target];
        int32_t owner = bind->scope_kept.v[decl->scope].type_around;
        return decl->parameter &&
               !decl->implicit &&
               owner >= 0 &&
               bind->out->types[owner].scope != (int32_t)decl->scope;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    return from->from != FROM_MODULE &&
           module_decl_at(bind->universe[from->module], from->from, from->index)->generic;
}


void bind_drop_hidden_by_generic(const Bind *bind, MsfSemaRef *ref) {
    MsfSemaResult *out = bind->out;
    bool has_generic = false;

    for (uint32_t k = 0; k < ref->count && !has_generic; k++) {
        has_generic = generic_target(bind, out->targets[ref->first + k]);
    }
    if (!has_generic) {
        return;
    }

    for (uint32_t k = 0; k < ref->count; k++) {
        if (!generic_target(bind, out->targets[ref->first + k])) {
            out->targets[ref->first + k] = out->targets[ref->first + ref->count - 1];
            ref->count--;
            out->ntargets--;
            k--;
        }
    }
}


bool bind_associated_target(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE || generic_target(bind, target)) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        return bind->out->decls[target].parameter && !bind->out->decls[target].implicit;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    return from->from != FROM_MODULE &&
           module_decl_at(bind->universe[from->module], from->from, from->index)->parameter;
}


static bool is_declared_type_target(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE ||
        generic_target(bind, target) ||
        bind_associated_target(bind, target)) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        return bind->out->decls[target].type.kind == MSF_SEMA_TY_METATYPE;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    return from->from != FROM_MODULE &&
           module_decl_at(bind->universe[from->module], from->from, from->index)->type.kind ==
               MSF_SEMA_TY_METATYPE;
}


void bind_drop_hidden_nested_types(
    Bind *bind,
    MsfSemaRef *ref,
    uint32_t type_name,
    uint32_t before
) {
    MsfSemaResult *out = bind->out;
    bool has_own = false;

    for (uint32_t k = before; k < ref->count && !has_own; k++) {
        uint32_t target = out->targets[ref->first + k];
        has_own = is_declared_type_target(bind, target) && target_owned_by(bind, target, type_name);
    }
    if (!has_own) {
        return;
    }

    uint32_t write_pos = before;
    for (uint32_t k = before; k < ref->count; k++) {
        uint32_t target = out->targets[ref->first + k];
        if (!is_declared_type_target(bind, target) || target_owned_by(bind, target, type_name)) {
            out->targets[ref->first + write_pos++] = target;
        }
    }
    out->ntargets -= ref->count - write_pos;
    ref->count = write_pos;
}


void bind_drop_witnessed_associated(const Bind *bind, MsfSemaRef *ref) {
    MsfSemaResult *out = bind->out;
    bool has_declared_type = false;

    for (uint32_t k = 0; k < ref->count && !has_declared_type; k++) {
        has_declared_type = is_declared_type_target(bind, out->targets[ref->first + k]);
    }
    if (!has_declared_type) {
        return;
    }

    for (uint32_t k = 0; k < ref->count; k++) {
        if (bind_associated_target(bind, out->targets[ref->first + k])) {
            out->targets[ref->first + k] = out->targets[ref->first + ref->count - 1];
            ref->count--;
            out->ntargets--;
            k--;
        }
    }
}


void bind_keep_only_generics(const Bind *bind, MsfSemaRef *ref, uint32_t before) {
    MsfSemaResult *out = bind->out;

    for (uint32_t k = before; k < ref->count; k++) {
        if (!generic_target(bind, out->targets[ref->first + k])) {
            out->targets[ref->first + k] = out->targets[ref->first + ref->count - 1];
            ref->count--;
            out->ntargets--;
            k--;
        }
    }
}


bool requirement_self(const Bind *bind, const uint8_t *text, uint32_t length) {
    return spelled_bytes(bind->rules, text, length, bind->rules->all_requires_texts);
}


/* ============================================================
 * FULL REFERENCE RESOLUTION (`look_up_ref`)
 * ============================================================ */

enum { MAX_HIDDEN_ASIDE = 32 };


static bool is_fileonly_in_other_file(const Bind *bind, uint32_t target) {
    const MsfSemaTables *rules = bind->rules;
    if (!msf_sema_facts_any(rules->fileonly) ||
        bind->one_source ||
        target == MSF_SEMA_OUTSIDE ||
        !msf_sema_is_place(target)) {
        return false;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->module != 0 ||
        from->from == FROM_MODULE ||
        bind->out->places[msf_sema_place_index(target)].file == bind->file) {
        return false;
    }

    MsfSemaFacts facts = module_decl_facts(
        (Bind *)bind,
        0,
        module_decl_at(bind->universe[0], from->from, from->index)
    );
    return msf_sema_facts_some(facts, rules->fileonly) &&
           !msf_sema_facts_some(facts, rules->fileonly_but);
}


static void filter_or_set_aside_hidden(
    Bind *bind,
    MsfSemaRef *ref,
    uint32_t *aside,
    uint32_t *naside
) {
    MsfSemaResult *out = bind->out;
    uint32_t visible_count = 0;

    for (uint32_t k = 0; k < ref->count; k++) {
        if (!is_fileonly_in_other_file(bind, out->targets[ref->first + k])) {
            visible_count++;
        }
    }

    if (visible_count == ref->count) {
        return;
    }
    if (visible_count == 0) {
        for (uint32_t k = 0; k < ref->count && *naside < MAX_HIDDEN_ASIDE; k++) {
            aside[(*naside)++] = out->targets[ref->first + k];
        }
        out->ntargets -= ref->count;
        ref->count = 0;
        return;
    }

    uint32_t write_pos = 0;
    for (uint32_t k = 0; k < ref->count; k++) {
        uint32_t target = out->targets[ref->first + k];
        if (!is_fileonly_in_other_file(bind, target)) {
            out->targets[ref->first + write_pos++] = target;
        }
    }
    out->ntargets -= ref->count - write_pos;
    ref->count = write_pos;
}


static bool is_nested_type_declared_twice(const Bind *bind, const MsfSemaType *type) {
    if (!type->nested) {
        return false;
    }

    uint32_t count = 0;
    for (size_t k = 0; k < bind->out->ntypes && count < 2; k++) {
        if (bind->out->types[k].name == type->name && !bind->out->types[k].extends) {
            count++;
        }
    }

    for (size_t u = 0; u < bind->nuniverse && count < 2; u++) {
        const MsfModule *module = bind->universe[u];
        for (int32_t i = chain_in_module((Bind *)bind, u, &module->types_by_name, type->name);
             i >= 0 && count < 2;
             i = module->types_by_name.next[i]) {
            if (!module->types.v[i].extends &&
                !(u == 0 && module->types.v[i].file == bind->file)) {
                count++;
            }
        }
    }

    return count > 1;
}


static bool own_non_overloading_member_hides(
    const Bind *bind,
    const MsfSemaRef *ref,
    uint32_t scope
) {
    for (uint32_t k = 0; k < ref->count; k++) {
        uint32_t target = bind->out->targets[ref->first + k];
        if (target == MSF_SEMA_OUTSIDE ||
            msf_sema_is_place(target) ||
            bind->out->decls[target].overloads ||
            bind->out->decls[target].scope != scope) {
            return false;
        }
    }
    return ref->count > 0;
}


static bool prefer_outer_generic_over_associated(
    Bind *bind,
    const Chains *decl_chains,
    const MsfSemaType *type,
    MsfSemaRef *ref
) {
    if ((!type->nested && !type->extends) || ref->count == 0) {
        return true;
    }

    MsfSemaResult *out = bind->out;
    for (uint32_t k = 0; k < ref->count; k++) {
        if (!bind_associated_target(bind, out->targets[ref->first + k])) {
            return true;
        }
    }
    if (type_is_protocol(bind, type->name)) {
        return true;
    }

    MsfSemaRef outer = *ref;
    outer.first = (uint32_t)out->ntargets;
    outer.count = 0;
    if (!bind_look_in_outer_generics(bind, decl_chains, type->name, &outer)) {
        return false;
    }

    if (outer.count != 0) {
        memmove(
            out->targets + ref->first,
            out->targets + outer.first,
            outer.count * sizeof *out->targets
        );
        ref->count = outer.count;
        out->ntargets = (size_t)ref->first + ref->count;
    }
    return true;
}


bool look_up_ref(Bind *bind, const Chains *decl_chains, MsfSemaRef *ref) {
    MsfSemaResult *out = bind->out;
    uint32_t aside[MAX_HIDDEN_ASIDE];
    uint32_t naside = 0;
    ref->first = (uint32_t)out->ntargets;

    bool overloads = false;
    bool open = false;
    bool inner = false;
    int32_t s = (int32_t)ref->scope;

    for (; s >= 0; s = out->scopes[s].parent) {
        const ScopeKept *kept = &bind->scope_kept.v[s];

        if (kept->type_of >= 0) {
            bool members_open = false;
            const MsfSemaType *type = &out->types[kept->type_of];
            if (!bind_look_in_types_at(
                    bind,
                    decl_chains,
                    type->name,
                    ref,
                    &members_open,
                    NULL,
                    true,
                    0) ||
                !prefer_outer_generic_over_associated(bind, decl_chains, type, ref)) {
                return false;
            }
            if (ref->count == 0 &&
                type->extends &&
                !bind_look_in_outer_generics(bind, decl_chains, type->name, ref)) {
                return false;
            }
            if (ref->count > 0) {
                members_open |= is_nested_type_declared_twice(bind, type);
            }
            open |= members_open && !own_non_overloading_member_hides(bind, ref, (uint32_t)s);
            inner |= s != (int32_t)ref->scope;
        } else {
            if (!look_in(bind, decl_chains, (uint32_t)s, ref, &overloads)) {
                return false;
            }

            if (out->scopes[s].parent < 0) {
                if (!look_in_tops(bind, 0, ref, &overloads)) {
                    return false;
                }
                filter_or_set_aside_hidden(bind, ref, aside, &naside);

                if (ref->count == 0 || overloads) {
                    for (size_t u = 1; u < bind->nuniverse; u++) {
                        if (!look_in_tops(bind, u, ref, &overloads)) {
                            return false;
                        }
                    }
                }
            }

            if (ref->count == 0 && kept->type_around >= 0) {
                const MsfSemaType *type = &out->types[kept->type_around];
                if (!bind_look_in_types_at(
                        bind,
                        decl_chains,
                        type->name,
                        ref,
                        &open,
                        NULL,
                        true,
                        0) ||
                    !prefer_outer_generic_over_associated(bind, decl_chains, type, ref) ||
                    (ref->count == 0 &&
                     type->extends &&
                     !bind_look_in_outer_generics(bind, decl_chains, type->name, ref))) {
                    return false;
                }
            }
        }

        filter_or_set_aside_hidden(bind, ref, aside, &naside);
        if (ref->count != 0 || numbered_lookup_stops_at_scope(bind, (uint32_t)s, ref->name)) {
            break;
        }
    }

    if (bind->rules->names_modules && ref->count == 0) {
        for (size_t u = 0; ref->count == 0 && u < bind->nuniverse; u++) {
            const MsfModule *module = bind->universe[u];
            uint32_t len = 0;
            const uint8_t *text = msf_names_text(bind->names, ref->name, &len);

            if (module->name != NULL &&
                same_bytes(module->name, strlen(module->name), text, len) &&
                !bind_add_place_from(
                    bind,
                    (MsfSemaPlace) { module->name_file, 0, 0 },
                    u,
                    FROM_MODULE,
                    0,
                    ref)) {
                return false;
            }
        }
    }

    for (uint32_t k = 0; ref->count == 0 && k < naside; k++) {
        if (!bind_add_target(out, aside[k], ref)) {
            return false;
        }
    }

    bool may_have_outside =
        open ||
        (bind->noutside == 0 && overloads && s >= 0 && out->scopes[s].parent < 0);
    ref->open = open && inner;
    return !may_have_outside || add_outside(out, ref);
}
