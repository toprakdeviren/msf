/*
 * assoc.c — Associated-type lookup, dependent-member construction, and protocol value upgrade.
 *
 * Resolves `Base.Member` on generic parameters, protocol `Self`, and chained
 * dependent members against protocol bounds and `where` member conditions across
 * both the current file and the sealed `MsfModule` universe. Also upgrades bare
 * protocol nominal types (`P`, `Collection<Int>`) into `MSF_SEMA_TY_EXISTENTIAL`
 * once protocol declarations are known.
 */

#include "internal.h"

/* ============================================================================
 * PROTOCOL ASSOCIATED-TYPE BOUNDS & IDENTITY
 * ============================================================================ */

static uint32_t member_condition_bound(
    Bind *bind,
    uint32_t protocol_name,
    uint32_t member_name,
    int depth
) {
    const MsfSemaResult *out = bind->out;
    if (depth > 4 || protocol_name == MSF_SEMA_NO_NAME) {
        return MSF_SEMA_NO_NAME;
    }

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->name != protocol_name || type->extends) {
            continue;
        }
        for (uint32_t cond_idx = 0; cond_idx < type->nmember_conditions; cond_idx++) {
            const MsfSemaCondition *cond = &out->conditions[type->member_conditions + cond_idx];
            if (cond->name == member_name) {
                return cond->bound;
            }
        }
        for (uint32_t inh_idx = 0; inh_idx < type->ninherits; inh_idx++) {
            uint32_t inherited = out->inherits[type->inherits + inh_idx];
            uint32_t found = member_condition_bound(bind, inherited, member_name, depth + 1);
            if (found != MSF_SEMA_NO_NAME) {
                return found;
            }
        }
    }

    uint32_t length = 0;
    const uint8_t *named = msf_names_text(bind->names, protocol_name, &length);
    uint32_t member_len = 0;
    const uint8_t *member_text = msf_names_text(bind->names, member_name, &member_len);
    if (!named || !member_text) {
        return MSF_SEMA_NO_NAME;
    }

    uint8_t text_inline[256];
    uint8_t *text_heap = NULL;
    uint8_t *text = text_inline;
    if (length > sizeof text_inline) {
        text_heap = malloc(length);
        if (!text_heap) {
            bind->out->out_of_memory = true;
            return MSF_SEMA_NO_NAME;
        }
        text = text_heap;
    }
    if (length != 0) {
        memcpy(text, named, length);
    }

    uint8_t member_inline[256];
    uint8_t *member_heap = NULL;
    uint8_t *member_copy = member_inline;
    if (member_len > sizeof member_inline) {
        member_heap = malloc(member_len);
        if (!member_heap) {
            free(text_heap);
            bind->out->out_of_memory = true;
            return MSF_SEMA_NO_NAME;
        }
        member_copy = member_heap;
    }
    if (member_len != 0) {
        memcpy(member_copy, member_text, member_len);
    }

    QueuedType hits[4];
    uint32_t hit_count = types_seen(bind, text, length, hits, 4);
    uint32_t result = MSF_SEMA_NO_NAME;
    for (uint32_t hit_idx = 0; hit_idx < hit_count && result == MSF_SEMA_NO_NAME; hit_idx++) {
        const MsfModule *module = bind->universe[hits[hit_idx].module];
        const ModuleType *mod_type = &module->types.v[hits[hit_idx].type];
        for (uint32_t cond_idx = 0; cond_idx < mod_type->nmember_conditions; cond_idx++) {
            MsfSemaCondition cond = module->conditions.v[mod_type->member_conditions + cond_idx];
            uint32_t cond_len = 0;
            const uint8_t *cond_text = msf_names_text(&module->names, cond.name, &cond_len);
            if (same_bytes(cond_text, cond_len, member_copy, member_len)) {
                uint32_t bound = msf_names_add_from(bind->names, &module->names, cond.bound);
                if (bound == UINT32_MAX) {
                    bind->out->out_of_memory = true;
                    result = MSF_SEMA_NO_NAME;
                } else {
                    result = bound;
                }
                break;
            }
        }
        for (uint32_t inh_idx = 0;
             inh_idx < mod_type->ninherits && result == MSF_SEMA_NO_NAME;
             inh_idx++) {
            uint32_t raw_inherited = module->inherits.v[mod_type->inherits + inh_idx];
            uint32_t inherited = msf_names_add_from(bind->names, &module->names, raw_inherited);
            if (inherited == UINT32_MAX) {
                bind->out->out_of_memory = true;
                break;
            }
            uint32_t found = member_condition_bound(bind, inherited, member_name, depth + 1);
            if (found != MSF_SEMA_NO_NAME) {
                result = found;
                break;
            }
        }
    }
    free(member_heap);
    free(text_heap);
    return result;
}

static bool place_is_parameter(const Bind *bind, uint32_t target) {
    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return false;
    }
    return module_decl_at(bind->universe[place->module], place->from, place->index)->parameter;
}

static bool target_is_assoc_type(
    Bind *bind,
    const Chains *chains,
    uint32_t target,
    uint32_t *bound_out
) {
    const MsfSemaResult *out = bind->out;
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }

    bool is_param = msf_sema_is_place(target)
                        ? place_is_parameter(bind, target)
                        : out->decls[target].parameter;
    if (!is_param) {
        return false;
    }

    MsfSemaTy own_type = ty_of_target(bind, chains, target, 1);
    if (bound_out) {
        if (own_type.kind == MSF_SEMA_TY_METATYPE && own_type.nargs == 1) {
            *bound_out = out->tyargs[own_type.args].bound;
        } else {
            *bound_out = own_type.bound;
        }
    }
    return true;
}

uint32_t assoc_decl_in(
    Bind *bind,
    const Chains *chains,
    uint32_t protocol_name,
    uint32_t assoc_name,
    uint32_t *bound_out
) {
    MsfSemaResult *out = bind->out;
    size_t target_mark = out->ntargets;
    MsfSemaRef ref = {
        .name = assoc_name,
        .first = (uint32_t)target_mark,
        .leaf = UINT32_MAX,
    };
    bool open = false;
    bool known = false;
    uint32_t best_bound = MSF_SEMA_NO_NAME;
    uint32_t single_decl = 0;
    uint32_t decl_count = 0;

    if (protocol_name != MSF_SEMA_NO_NAME &&
        look_in_types(bind, chains, protocol_name, &ref, &open, &known)) {
        for (uint32_t idx = 0; idx < ref.count; idx++) {
            uint32_t target = out->targets[ref.first + idx];
            uint32_t own_bound = MSF_SEMA_NO_NAME;
            if (!target_is_assoc_type(bind, chains, target, &own_bound)) {
                continue;
            }

            if (!msf_sema_is_place(target)) {
                single_decl = target + 1;
                decl_count++;
            } else {
                const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
                if (place->module > 0 && place->from == FROM_MEMBER) {
                    single_decl = place->index + 1;
                } else if (place->module == 0 && place->from == FROM_MEMBER &&
                           bind->own_types != UINT32_MAX &&
                           place->index >= bind->own_members &&
                           place->index - bind->own_members < bind->nown_members) {
                    single_decl = bind->own_decl[place->index - bind->own_members] + 1;
                } else if (place->module == 0 && place->from == FROM_MEMBER) {
                    single_decl = place->index + 1;
                }
                decl_count++;
            }

            if (own_bound == MSF_SEMA_NO_NAME) {
                continue;
            }

            bool unknown = false;
            if (best_bound != MSF_SEMA_NO_NAME && best_bound != own_bound &&
                !type_reaches_name(bind, own_bound, best_bound, &unknown)) {
                if (unknown || !type_reaches_name(bind, best_bound, own_bound, &unknown)) {
                    best_bound = MSF_SEMA_NO_NAME;
                    break;
                }
                continue;
            }
            best_bound = own_bound;
        }
    }
    out->ntargets = target_mark;

    uint32_t cond_bound = member_condition_bound(bind, protocol_name, assoc_name, 0);
    bool unknown = false;
    if (cond_bound != MSF_SEMA_NO_NAME &&
        (best_bound == MSF_SEMA_NO_NAME || cond_bound == best_bound ||
         type_reaches_name(bind, cond_bound, best_bound, &unknown))) {
        best_bound = cond_bound;
    }

    if (bound_out) {
        *bound_out = best_bound;
    }
    return (decl_count == 1) ? single_decl : 0;
}

uint32_t assoc_bound_in(
    Bind *bind,
    const Chains *chains,
    uint32_t protocol_name,
    uint32_t assoc_name
) {
    uint32_t bound = MSF_SEMA_NO_NAME;
    assoc_decl_in(bind, chains, protocol_name, assoc_name, &bound);
    return bound;
}

static bool associated_walked(
    Bind *bind,
    const Chains *chains,
    uint32_t owner_name,
    uint32_t assoc_name
) {
    MsfSemaResult *out = bind->out;
    size_t target_mark = out->ntargets;
    MsfSemaRef ref = {
        .name = assoc_name,
        .first = (uint32_t)target_mark,
        .leaf = UINT32_MAX,
    };
    bool open = false;
    bool known = false;
    bool found = false;

    if (owner_name != MSF_SEMA_NO_NAME &&
        look_in_types(bind, chains, owner_name, &ref, &open, &known)) {
        for (uint32_t idx = 0; idx < ref.count && !found; idx++) {
            found = target_is_assoc_type(bind, chains, out->targets[ref.first + idx], NULL);
        }
    }
    out->ntargets = target_mark;
    return found;
}

bool associated_of(Bind *bind, const Chains *chains, uint32_t owner_name, uint32_t assoc_name) {
    uint32_t cached = 0;
    if (pair_memo_get(&bind->associated_memo, owner_name, assoc_name, &cached)) {
        return cached != 0;
    }
    bool found = associated_walked(bind, chains, owner_name, assoc_name);
    pair_memo_put(&bind->associated_memo, owner_name, assoc_name, found);
    return found;
}

static uint32_t associated_in(
    Bind *bind,
    const Chains *chains,
    const Protocols *protocols,
    uint32_t assoc_name
) {
    for (uint32_t index = 0; index < protocols->n; index++) {
        if (associated_of(bind, chains, protocols->names[index], assoc_name)) {
            return protocols->names[index];
        }
    }
    return MSF_SEMA_NO_NAME;
}

/* ============================================================================
 * STRUCTURAL DEPENDENT-MEMBER UPGRADE
 * ============================================================================ */

typedef struct {
    const Chains *chains;
    MsfSemaTy owner_type;
    const Protocols *protocols;
} DependentCtx;

static MsfSemaTy dependent_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    const DependentCtx *dep_ctx = ctx;
    return dependent(
        bind,
        dep_ctx->chains,
        dep_ctx->owner_type,
        dep_ctx->protocols,
        child,
        depth
    );
}

/*
 * Rewrites bare associated types belonging to `owner_type`'s constraining
 * protocols into structural `MSF_SEMA_TY_DEPENDENT_MEMBER` nodes (`owner.Index`,
 * `Range<owner.Index>`).
 */
MsfSemaTy dependent(
    Bind *bind,
    const Chains *chains,
    MsfSemaTy owner_type,
    const Protocols *protocols,
    MsfSemaTy type,
    int depth
) {
    if (!ty_is_resolved(type) || depth > TYPE_DEPTH) {
        return type;
    }
    if (type.nargs) {
        DependentCtx dep_ctx = {chains, owner_type, protocols};
        type = ty_map_args(bind, type, depth, TY_MAP_DEFAULT, dependent_child, &dep_ctx);
        if (type.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }
    if ((type.kind != MSF_SEMA_TY_NOMINAL && type.kind != MSF_SEMA_TY_GENERIC_PARAM) ||
        type.nargs) {
        return type;
    }

    uint32_t protocol = chains ? associated_in(bind, chains, protocols, type.name)
                               : MSF_SEMA_NO_NAME;
    if (protocol == MSF_SEMA_NO_NAME) {
        return type;
    }

    uint32_t bound = type.bound;
    uint32_t assoc_decl = assoc_decl_in(bind, chains, protocol, type.name, &bound);
    if (bound == MSF_SEMA_NO_NAME && type.kind == MSF_SEMA_TY_GENERIC_PARAM) {
        bound = type.bound;
    }
    return ty_make_dependent(bind, owner_type, type.name, bound, protocol, assoc_decl);
}

/* ============================================================================
 * UNIQUE NOMINAL DECLARATION & PROTOCOL EXISTENTIAL UPGRADE
 * ============================================================================ */

bool declared_once(Bind *bind, uint32_t name) {
    uint32_t count = 0;
    bool hides_imported = false;
    const FileTypes *ft = file_types(bind);

    for (int32_t idx = ft ? chain(&ft->by_name, name) : -1;
         idx >= 0 && count < 2;
         idx = ft->by_name.next[idx]) {
        const MsfSemaType *type = &bind->out->types[idx];
        count += !type->extends;
        hides_imported |= (!type->extends && !type->nested && !type->overloads);
    }

    for (size_t mod_idx = 0;
         mod_idx < bind->nuniverse && count < 2 && !(mod_idx > 0 && hides_imported);
         mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        for (int32_t idx = chain_in_module(bind, mod_idx, &module->types_by_name, name);
             idx >= 0 && count < 2;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *type = &module->types.v[idx];
            bool is_own_file = (mod_idx == 0 && type->file == bind->file);
            bool counted = !type->extends && !is_own_file;
            count += counted;
            hides_imported |= (mod_idx == 0 && counted && !type->nested && !type->overloads);
        }
    }
    return count == 1;
}

bool existential(Bind *bind, MsfSemaTy type) {
    if (type.calls) {
        return false;
    }
    if (type.kind == MSF_SEMA_TY_EXISTENTIAL) {
        return type.nargs > 0;
    }

    uint32_t kind_name = MSF_SEMA_NO_NAME;
    bool is_final = false;
    if (type.kind != MSF_SEMA_TY_NOMINAL || !kind_of_type(bind, type.name, &kind_name, &is_final)) {
        return false;
    }

    return name_is_protocol_kind(bind, kind_name);
}

static bool existential_member_inert(const Bind *bind, uint32_t name) {
    return spelled_in(bind, bind->rules->all_inert_types, name);
}

static MsfSemaTy upgrade_protocol_inner(Bind *bind, MsfSemaTy type, int depth);

static MsfSemaTy upgrade_protocol_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    (void)ctx;
    return upgrade_protocol_inner(bind, child, depth);
}

/*
 * Recursively upgrades bare protocol nominal value types (`P`, `Collection<Int>`)
 * into `MSF_SEMA_TY_EXISTENTIAL` once protocol declarations are visible, leaving
 * `MSF_SEMA_TY_OPAQUE` constraints and `METATYPE(TYPE, NOMINAL(P))` summaries intact.
 */
static MsfSemaTy upgrade_protocol_inner(Bind *bind, MsfSemaTy type, int depth) {
    if (depth > TYPE_DEPTH || !ty_is_resolved(type)) {
        return type;
    }
    if (type.kind == MSF_SEMA_TY_OPAQUE) {
        return type;
    }

    if (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs > 0) {
        TyBuf args = {0};
        uint32_t count = type.nargs;
        if (!ty_buf_reserve(&args, count, &bind->out->out_of_memory)) {
            return ty_none();
        }
        MsfSemaTy *arg_items = ty_buf_data(&args);
        bool changed = false;
        uint32_t non_inert_count = 0;
        MsfSemaTy single_non_inert = ty_none();

        for (uint32_t index = 0; index < count; index++) {
            MsfSemaTy orig = bind->out->tyargs[type.args + index];
            MsfSemaTy upgraded = orig;
            if (upgraded.nargs && upgraded.kind != MSF_SEMA_TY_EXISTENTIAL) {
                upgraded = ty_map_args(
                    bind,
                    upgraded,
                    depth,
                    TY_MAP_DEFAULT,
                    upgrade_protocol_child,
                    NULL
                );
                if (upgraded.kind == MSF_SEMA_TY_NONE) {
                    ty_buf_free(&args);
                    return ty_none();
                }
            }
            arg_items[index] = upgraded;
            changed |= (memcmp(&orig, &upgraded, sizeof orig) != 0);

            bool is_inert = count >= 2 &&
                            upgraded.kind == MSF_SEMA_TY_NOMINAL &&
                            existential_member_inert(bind, upgraded.name);
            if (!is_inert) {
                non_inert_count++;
                single_non_inert = upgraded;
            }
        }

        bool stored = !changed || set_args(bind, &type, arg_items, count);
        ty_buf_free(&args);
        if (!stored) {
            return ty_none();
        }

        if (non_inert_count == 1 &&
            single_non_inert.kind == MSF_SEMA_TY_NOMINAL &&
            type_named(bind, single_non_inert.name) &&
            !type_is_protocol(bind, single_non_inert.name)) {
            if (type.written && !single_non_inert.written) {
                single_non_inert.written = type.written;
            }
            return single_non_inert;
        }
        return type;
    }

    if (type.nargs && type.kind != MSF_SEMA_TY_EXISTENTIAL && type.kind != MSF_SEMA_TY_METATYPE) {
        type = ty_map_args(bind, type, depth, TY_MAP_DEFAULT, upgrade_protocol_child, NULL);
        if (type.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }

    if (type.kind == MSF_SEMA_TY_NOMINAL && !type.calls && type_is_protocol(bind, type.name)) {
        bool calls = type.calls;
        uint32_t written = type.written;
        type.written = 0;
        MsfSemaTy ex = ty_make_existential(bind, &type, 1, MSF_SEMA_NO_NAME);
        ex.calls = calls;
        ex.written = written;
        return ex;
    }
    return type;
}

MsfSemaTy upgrade_protocol_value(Bind *bind, MsfSemaTy type) {
    bool calls = type.calls;
    type.calls = false;
    type = upgrade_protocol_inner(bind, type, 0);
    if (type.kind != MSF_SEMA_TY_NONE) {
        type.calls = calls;
    }
    return type;
}
