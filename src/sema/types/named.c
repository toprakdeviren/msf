/*
 * named.c — Named type lookup, cross-module `import_ty`, target clauses, and cycle checks.
 *
 * Resolves references at tokens (`ref_at`, `any_ref_at`, `module_named`),
 * checks whether names denote nominal types or protocols (`nominal_named`,
 * `type_named`, `type_is_protocol`), imports `MsfSemaTy` trees and `where`
 * conditions/equates across `MsfModule` boundaries (`import_ty`,
 * `target_conditions`, `target_equates`), instantiates contextual protocol
 * `Self` (`self_of_protocol`), and diagnoses circular inferred value bindings
 * (`note_cycle`, `check_circular`).
 */

#include "internal.h"

/* ============================================================================
 * TOKEN REFERENCE INDEXING & NOMINAL EXISTENCE
 * ============================================================================ */

static bool index_refs(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    for (; bind->nrefs_indexed < out->nrefs; bind->nrefs_indexed++) {
        uint32_t token = out->refs[bind->nrefs_indexed].token;
        if (token >= bind->nlast_ref_at) {
            size_t room = bind->nlast_ref_at ? bind->nlast_ref_at : 256;
            while (room <= token) {
                room *= 2;
            }
            uint32_t *grown = realloc(bind->last_ref_at, room * sizeof *grown);
            if (!grown) {
                return false;
            }
            for (size_t idx = bind->nlast_ref_at; idx < room; idx++) {
                grown[idx] = UINT32_MAX;
            }
            bind->last_ref_at = grown;
            bind->nlast_ref_at = room;
        }
        bind->last_ref_at[token] = (uint32_t)bind->nrefs_indexed;
    }
    return true;
}

bool any_ref_at(Bind *bind, uint32_t token, MsfSemaRef *ref_out) {
    if (!index_refs(bind)) {
        bind->out->out_of_memory = true;
        return false;
    }
    if (token >= bind->nlast_ref_at || bind->last_ref_at[token] == UINT32_MAX) {
        return false;
    }
    *ref_out = bind->out->refs[bind->last_ref_at[token]];
    return true;
}

bool ref_at(const Bind *bind, uint32_t token, MsfSemaRef *ref_out) {
    int32_t ref_idx = ref_search(bind->out->refs, bind->nbase_refs, NULL, token);
    if (ref_idx >= 0) {
        *ref_out = bind->out->refs[ref_idx];
    }
    return ref_idx >= 0;
}

uint32_t module_named(const Bind *bind, uint32_t leaf_id) {
    MsfSemaRef ref;
    if (node(bind, leaf_id)->kind != MSF_PARSER_LEAF ||
        !ref_at(bind, node(bind, leaf_id)->first, &ref) ||
        ref.count != 1 || ref.first >= bind->out->ntargets) {
        return UINT32_MAX;
    }
    uint32_t target = bind->out->targets[ref.first];
    if (target == MSF_SEMA_OUTSIDE || !msf_sema_is_place(target)) {
        return UINT32_MAX;
    }
    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    return (place->from == FROM_MODULE) ? place->module : UINT32_MAX;
}

MsfSemaTy call_ty(Bind *bind, MsfSemaTy type) {
    if (type.calls) {
        type.calls = false;
        return type;
    }
    if (type.kind == MSF_SEMA_TY_METATYPE && type.nargs == 1) {
        return bind->out->tyargs[type.args];
    }
    return ty_none();
}

bool types_nested_alias_named(Bind *bind, uint32_t name) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    uint32_t dot = text ? len : 0;
    while (dot > 0 && text[dot - 1] != '.') {
        dot--;
    }
    if (!dot) {
        return false;
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t inner = msf_names_find(&module->names, text + dot, len - dot);
        uint32_t owner_len = 0;
        for (int32_t idx = (inner == UINT32_MAX) ? -1 : chain(&module->aliases_by_name, inner);
             idx >= 0;
             idx = module->aliases_by_name.next[idx]) {
            const MsfSemaTypeAlias *alias = &module->aliases.v[idx];
            const uint8_t *owner =
                (alias->owner != MSF_SEMA_NO_NAME)
                    ? msf_names_text(&module->names, alias->owner, &owner_len)
                    : NULL;
            if (owner && same_bytes(owner, owner_len, text, dot - 1)) {
                return true;
            }
        }
    }

    for (size_t idx = 0; idx < bind->out->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &bind->out->aliases[idx];
        uint32_t owner_len = 0;
        uint32_t inner_len = 0;
        const uint8_t *owner =
            (alias->owner != MSF_SEMA_NO_NAME)
                ? msf_names_text(bind->names, alias->owner, &owner_len)
                : NULL;
        const uint8_t *inner = msf_names_text(bind->names, alias->name, &inner_len);
        if (owner && inner &&
            same_bytes(owner, owner_len, text, dot - 1) &&
            same_bytes(inner, inner_len, text + dot, len - dot)) {
            return true;
        }
    }
    return false;
}

bool nominal_named(Bind *bind, uint32_t name) {
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        uint32_t mod_name = in_module(bind, mod_idx, name);
        if (mod_name != UINT32_MAX &&
            chain(&bind->universe[mod_idx]->types_by_name, mod_name) >= 0) {
            return true;
        }
    }
    for (size_t idx = 0; idx < bind->out->ntypes; idx++) {
        if (bind->out->types[idx].name == name) {
            return true;
        }
    }
    return false;
}

bool type_named(Bind *bind, uint32_t name) {
    if (universe_has_type_or_alias(bind, name)) {
        return true;
    }
    for (size_t idx = 0; idx < bind->out->ntypes; idx++) {
        if (bind->out->types[idx].name == name) {
            return true;
        }
    }
    for (size_t idx = 0; idx < bind->out->naliases; idx++) {
        if (bind->out->aliases[idx].name == name) {
            return true;
        }
    }
    return types_nested_alias_named(bind, name);
}

/* ============================================================================
 * CROSS-MODULE TYPE IMPORT & DEFERRED SUMMARY RESOLUTION
 * ============================================================================ */

static MsfSemaTy ty_of_module_decl(
    Bind *bind,
    const Chains *chains,
    size_t mod_idx,
    uint32_t from_kind,
    uint32_t decl_index,
    int depth
);

static MsfSemaTy resolve_named(
    Bind *bind,
    const Chains *chains,
    uint8_t summary_kind,
    uint32_t name,
    int depth
) {
    if (depth > EXPR_DEPTH) {
        bind->cuts++;
        return ty_none();
    }

    MsfSemaTy type = ty_none();
    if (type_named(bind, name)) {
        bool has_member = bind->nuniverse &&
                          chain_in_module(bind, 0, &bind->universe[0]->members_by_name, name) >= 0;
        for (size_t decl_id = 0; decl_id < bind->out->ndecls && !has_member; decl_id++) {
            const MsfDecl *decl = &bind->out->decls[decl_id];
            has_member = (decl->name == name && decl->scope != 0 && !decl->implicit);
        }
        if (!has_member) {
            type = ty_wrap_metatype(bind, ty_nominal(name), MSF_SEMA_METATYPE_TYPE);
        }
    } else {
        int32_t decl_id = chain(chains, chain_key(0, name));
        if (decl_id >= 0) {
            type = ty_of_decl(bind, chains, (uint32_t)decl_id, depth + 1);
        } else {
            for (size_t mod_idx = 0;
                 mod_idx < bind->nuniverse && type.kind == MSF_SEMA_TY_NONE;
                 mod_idx++) {
                int32_t top_idx =
                    chain_in_module(bind, mod_idx, &bind->universe[mod_idx]->top_by_name, name);
                if (top_idx >= 0) {
                    type = ty_of_module_decl(bind, chains, mod_idx, FROM_TOP, (uint32_t)top_idx, depth + 1);
                }
            }
        }
    }
    return (summary_kind == MSF_SEMA_TY_UNRESOLVED_CALL) ? call_ty(bind, type) : type;
}

static bool module_declares(const MsfModule *module, uint32_t name) {
    for (int32_t idx = chain(&module->types_by_name, name);
         idx >= 0;
         idx = module->types_by_name.next[idx]) {
        if (!module->types.v[idx].extends && !module->types.v[idx].nested) {
            return true;
        }
    }
    return false;
}

bool import_ty(Bind *bind, const MsfModule *module, MsfSemaTy *type, int depth) {
    if (type->kind == MSF_SEMA_TY_NONE) {
        return true;
    }

    if (type->name != MSF_SEMA_NO_NAME) {
        bool own_type = type->kind == MSF_SEMA_TY_NOMINAL &&
                        module->sealed &&
                        module_declares(module, type->name);
        if (own_type) {
            uint32_t length = 0;
            const uint8_t *text = msf_names_text(&module->names, type->name, &length);
            type->name = identity_name(bind, module, text, length);
        } else {
            type->name = msf_names_add_from(bind->names, &module->names, type->name);
        }
        if (type->name == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
    }

    if (type->bound != MSF_SEMA_NO_NAME) {
        type->bound = msf_names_add_from(bind->names, &module->names, type->bound);
        if (type->bound == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
    }
    if (type->kind == MSF_SEMA_TY_DEPENDENT_MEMBER &&
        type->assoc_protocol != MSF_SEMA_NO_NAME) {
        type->assoc_protocol =
            msf_names_add_from(bind->names, &module->names, type->assoc_protocol);
        if (type->assoc_protocol == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
    }
    if (type->written) {
        uint32_t written = msf_names_add_from(bind->names, &module->names, type->written - 1);
        if (written == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
        type->written = written + 1;
    }
    if (type->kind == MSF_SEMA_TY_FUNCTION && type->isolated_attr) {
        uint32_t attr = msf_names_add_from(bind->names, &module->names, type->isolated_attr - 1);
        if (attr == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
        type->isolated_attr = attr + 1;
        if (!type->isolated && bind->rules->isolated_type_fact >= 0) {
            MsfSemaFacts iso_fact = msf_sema_fact((unsigned)bind->rules->isolated_type_fact);
            if (named_target_has_facts(bind, attr, iso_fact)) {
                type->isolated = true;
            }
        }
    }
    if (!type->nargs) {
        return true;
    }

    TyBuf args = {0};
    uint32_t count = (depth > TYPE_DEPTH) ? 0 : type->nargs;
    if (count && !ty_buf_reserve(&args, count, &bind->out->out_of_memory)) {
        return false;
    }
    MsfSemaTy *arg_items = ty_buf_data(&args);
    for (uint32_t idx = 0; idx < count; idx++) {
        arg_items[idx] = module->tyargs.v[type->args + idx];
        if (!import_ty(bind, module, &arg_items[idx], depth + 1)) {
            ty_buf_free(&args);
            return false;
        }
    }
    bool stored = set_args(bind, type, arg_items, count);
    ty_buf_free(&args);
    return stored;
}

typedef struct {
    const MsfModule *module;
    uint32_t owner_idx;
} QualifyCtx;

static MsfSemaTy qualify_owner_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    const QualifyCtx *qual = ctx;
    return qualify_owner_nested(bind, qual->module, qual->owner_idx, child, depth);
}

MsfSemaTy qualify_owner_nested(
    Bind *bind,
    const MsfModule *module,
    uint32_t owner_idx,
    MsfSemaTy type,
    int depth
) {
    if (owner_idx == UINT32_MAX || depth > TYPE_DEPTH || !ty_is_resolved(type)) {
        return type;
    }
    if (type.nargs) {
        QualifyCtx qual = {module, owner_idx};
        type = ty_map_args(bind, type, depth, TY_MAP_DEFAULT, qualify_owner_child, &qual);
        if (type.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }
    if (type.kind == MSF_SEMA_TY_NOMINAL && !type.top && nested_candidate(bind, type.name)) {
        uint32_t owner =
            msf_names_add_from(bind->names, &module->names, module->types.v[owner_idx].name);
        if (owner == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return type;
        }
        uint32_t qualified = nested_named_once(bind, owner, type.name);
        if (qualified != MSF_SEMA_NO_NAME) {
            type.name = qualified;
        }
    }
    return type;
}

static MsfSemaTy subst_self_ty(Bind *bind, MsfSemaTy type, MsfSemaTy self_ty, int depth);

static MsfSemaTy subst_self_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    return subst_self_ty(bind, child, *(const MsfSemaTy *)ctx, depth);
}

static MsfSemaTy subst_self_ty(Bind *bind, MsfSemaTy type, MsfSemaTy self_ty, int depth) {
    if (!ty_is_resolved(type) || depth > TYPE_DEPTH) {
        return type;
    }
    if ((type.kind == MSF_SEMA_TY_GENERIC_PARAM || type.kind == MSF_SEMA_TY_DYNAMIC_SELF) &&
        type.name == self_name(bind)) {
        return self_ty;
    }
    if (type.nargs) {
        type = ty_map_args(bind, type, depth, TY_MAP_DEFAULT, subst_self_child, &self_ty);
        if (type.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }
    return type;
}

static MsfSemaTy resolve_member_summary(
    Bind *bind,
    const Chains *chains,
    MsfSemaTy summary,
    int depth
) {
    if (!chains || depth > EXPR_DEPTH || summary.nargs != 1) {
        return ty_none();
    }

    MsfSemaTy owner_ty = bind->out->tyargs[summary.args];
    if (owner_ty.kind == MSF_SEMA_TY_UNRESOLVED_REF && !owner_ty.nargs) {
        if (!type_named(bind, owner_ty.name)) {
            return ty_none();
        }
        owner_ty = ty_nominal(owner_ty.name);
    }
    if (owner_ty.kind != MSF_SEMA_TY_NOMINAL || owner_ty.nargs) {
        return ty_none();
    }

    bool is_op = (summary.kind == MSF_SEMA_TY_UNRESOLVED_CALL);
    size_t saved_targets = bind->out->ntargets;
    MsfSemaRef ref = {
        .name = summary.name,
        .first = (uint32_t)saved_targets,
        .count = 0,
        .scope = 0,
        .leaf = UINT32_MAX,
    };
    bool open = false;
    if (!look_in_types(bind, chains, owner_ty.name, &ref, &open, NULL)) {
        bind->out->ntargets = saved_targets;
        return ty_none();
    }

    U32Buf targets = {0};
    uint32_t target_count = ref.count;
    if (target_count != 0) {
        if (!u32_buf_reserve(&targets, target_count, &bind->out->out_of_memory)) {
            bind->out->ntargets = saved_targets;
            return ty_none();
        }
        uint32_t *target_items = u32_buf_data(&targets);
        for (uint32_t idx = 0; idx < target_count; idx++) {
            target_items[idx] = bind->out->targets[ref.first + idx];
        }
        targets.count = target_count;
    }
    bind->out->ntargets = saved_targets;

    const uint32_t *target_items = u32_buf_cdata(&targets);
    MsfSemaTy found = ty_none();
    for (uint32_t idx = 0; idx < target_count; idx++) {
        if (target_items[idx] == MSF_SEMA_OUTSIDE) {
            continue;
        }
        if (is_op) {
            ParamBuf pbuf = {0};
            bool has_sig = target_signature(bind, target_items[idx], &pbuf);
            uint32_t param_count = pbuf.count;
            param_buf_free(&pbuf);
            if (!has_sig || param_count != 2) {
                continue;
            }
        }

        MsfSemaTy cand = ty_of_target(bind, chains, target_items[idx], depth + 1);
        if (!ty_is_resolved(cand)) {
            continue;
        }
        if (!is_op && cand.calls) {
            continue;
        }
        if (is_op) {
            cand.calls = false;
        }
        cand = subst_self_ty(bind, cand, owner_ty, 0);
        if (!ty_is_resolved(cand)) {
            continue;
        }
        if (found.kind == MSF_SEMA_TY_NONE) {
            found = cand;
        } else if (same_ty(bind, found, cand) != SAME_YES) {
            u32_buf_free(&targets);
            return ty_none();
        }
    }
    u32_buf_free(&targets);
    return found;
}

static MsfSemaTy ty_of_module_decl(
    Bind *bind,
    const Chains *chains,
    size_t mod_idx,
    uint32_t from_kind,
    uint32_t decl_index,
    int depth
) {
    const MsfModule *module = bind->universe[mod_idx];
    const ModuleDecl *decl = module_decl_at(module, from_kind, decl_index);
    MsfSemaTy type = decl->type;
    if (type.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }
    if (depth > EXPR_DEPTH) {
        bind->cuts++;
        return ty_none();
    }

    if (type.kind == MSF_SEMA_TY_UNRESOLVED_REF && decl->owner < module->types.n) {
        const ModuleType *owner = &module->types.v[decl->owner];
        uint32_t match = UINT32_MAX;
        for (uint32_t idx = owner->members; idx < owner->members + owner->nmembers; idx++) {
            const ModuleDecl *sibling = &module->members.v[idx];
            if (sibling->name != type.name || sibling->twin) {
                continue;
            }
            if (match != UINT32_MAX) {
                return ty_none();
            }
            match = idx;
        }
        if (match != UINT32_MAX && module->members.v[match].type.calls) {
            return ty_none();
        }
        if (match != UINT32_MAX) {
            return ty_of_module_decl(bind, chains, mod_idx, FROM_MEMBER, match, depth + 1);
        }
    }

    if (!import_ty(bind, module, &type, 0)) {
        return ty_none();
    }
    type = qualify_owner_nested(bind, module, decl->owner, type, 0);
    if (type.kind == MSF_SEMA_TY_UNRESOLVED_REF || type.kind == MSF_SEMA_TY_UNRESOLVED_CALL) {
        MsfSemaTy resolved = (type.nargs == 1)
                                 ? resolve_member_summary(bind, chains, type, depth + 1)
                                 : resolve_named(bind, chains, type.kind, type.name, depth + 1);
        if (resolved.kind != MSF_SEMA_TY_NONE) {
            resolved.calls |= type.calls;
        }
        return resolved;
    }
    if (!decl->parameter) {
        type = upgrade_protocol_value(bind, type);
    }
    return type;
}

MsfSemaTy ty_of_target(Bind *bind, const Chains *chains, uint32_t target, int depth) {
    if (target == MSF_SEMA_OUTSIDE) {
        return ty_none();
    }
    if (msf_sema_is_place(target)) {
        const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
        if (place->from == FROM_MODULE) {
            return ty_none();
        }
        return ty_of_module_decl(bind, chains, place->module, place->from, place->index, depth);
    }
    return ty_of_decl(bind, chains, target, depth);
}

/* ============================================================================
 * TARGET WHERE-CLAUSE CONDITIONS & SAME-TYPE EQUATES
 * ============================================================================ */

static bool extension_scope(const Bind *bind, int32_t scope_id) {
    const ScopeKept *kept = &bind->scope_kept.v[scope_id];
    int32_t type_idx = (kept->type_of >= 0) ? kept->type_of : kept->type_around;
    return type_idx >= 0 && bind->out->types[type_idx].extends;
}

static int ascending_index(const void *left_ptr, const void *right_ptr) {
    uint32_t left = *(const uint32_t *)left_ptr;
    uint32_t right = *(const uint32_t *)right_ptr;
    return (left < right) ? -1 : (left > right);
}

bool import_module_conditions(
    Bind *bind,
    const MsfModule *module,
    uint32_t first,
    uint32_t count,
    CondBuf *dst
) {
    bool all_ok = true;
    for (uint32_t idx = 0; idx < count; idx++) {
        MsfSemaCondition cond = module->conditions.v[first + idx];
        cond.name = msf_names_add_from(bind->names, &module->names, cond.name);
        cond.bound = msf_names_add_from(bind->names, &module->names, cond.bound);
        if (cond.name == UINT32_MAX || cond.bound == UINT32_MAX) {
            all_ok = false;
        } else if (!cond_buf_push(dst, cond, &bind->out->out_of_memory)) {
            all_ok = false;
        }
    }
    return all_ok;
}

void import_module_equates(
    Bind *bind,
    const MsfModule *module,
    uint32_t owner_idx,
    uint32_t first,
    uint32_t count,
    EquateBuf *dst
) {
    for (uint32_t idx = 0; idx < count; idx++) {
        MsfSemaEquate equate = module->equates.v[first + idx];
        if (import_ty(bind, module, &equate.left, 0) &&
            import_ty(bind, module, &equate.right, 0)) {
            equate.left = qualify_owner_nested(bind, module, owner_idx, equate.left, 0);
            equate.right = qualify_owner_nested(bind, module, owner_idx, equate.right, 0);
            equate_buf_push(dst, equate, &bind->out->out_of_memory);
        }
    }
}

static uint32_t collect_file_equates(
    Bind *bind,
    int32_t own_scope_id,
    int32_t walk_from_scope,
    EquateBuf *equates
) {
    const MsfSemaResult *out = bind->out;
    const FileEquates *fe = file_equates(bind);
    if (!fe) {
        return 0;
    }

    uint32_t *found = NULL;
    size_t found_count = 0;
    size_t found_cap = 0;
    for (int32_t idx = (own_scope_id >= 0) ? chain(&fe->by_scope, (uint32_t)own_scope_id) : -1;
         idx >= 0;
         idx = fe->by_scope.next[idx]) {
        PUSH(bind->out, found, found_count, found_cap, (uint32_t)idx);
    }

    for (int32_t scope = walk_from_scope; scope >= 0; scope = out->scopes[scope].parent) {
        bool should_scan = (scope != own_scope_id && extension_scope(bind, scope));
        for (int32_t idx = should_scan ? chain(&fe->by_scope, (uint32_t)scope) : -1;
             idx >= 0;
             idx = fe->by_scope.next[idx]) {
            PUSH(bind->out, found, found_count, found_cap, (uint32_t)idx);
        }
    }

    if (found_count > 1) {
        qsort(found, found_count, sizeof *found, ascending_index);
    }
    for (size_t idx = 0; idx < found_count; idx++) {
        equate_buf_push(equates, out->equates[found[idx]], &bind->out->out_of_memory);
    }
    free(found);
    return equates->count;
}

uint32_t target_equates(Bind *bind, uint32_t target, EquateBuf *equates) {
    equate_buf_clear(equates);
    if (target == MSF_SEMA_OUTSIDE) {
        return 0;
    }
    if (!msf_sema_is_place(target)) {
        const MsfDecl *decl = &bind->out->decls[target];
        return collect_file_equates(bind, own_scope(bind, decl), (int32_t)decl->scope, equates);
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from != FROM_MEMBER) {
        return 0;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *decl = module_decl_at(module, place->from, place->index);
    if (decl->owner == UINT32_MAX || !module->types.v[decl->owner].extends) {
        return 0;
    }
    const ModuleType *mod_type = &module->types.v[decl->owner];
    import_module_equates(bind, module, decl->owner, mod_type->equates, mod_type->nequates, equates);
    return equates->count;
}

uint32_t target_conditions(Bind *bind, uint32_t target, CondBuf *conds) {
    cond_buf_clear(conds);
    if (target == MSF_SEMA_OUTSIDE) {
        return 0;
    }
    if (!msf_sema_is_place(target)) {
        const MsfSemaResult *out = bind->out;
        for (int32_t scope = (int32_t)out->decls[target].scope;
             scope >= 0;
             scope = out->scopes[scope].parent) {
            const ScopeKept *kept = &bind->scope_kept.v[scope];
            int32_t type_idx = (kept->type_of >= 0) ? kept->type_of : kept->type_around;
            if (type_idx < 0 || !out->types[type_idx].extends) {
                continue;
            }
            for (uint32_t idx = 0; idx < out->types[type_idx].nconditions; idx++) {
                cond_buf_push(
                    conds,
                    out->conditions[out->types[type_idx].conditions + idx],
                    &bind->out->out_of_memory
                );
            }
        }
        return conds->count;
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from != FROM_MEMBER) {
        return 0;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *decl = module_decl_at(module, place->from, place->index);
    if (decl->owner == UINT32_MAX || !module->types.v[decl->owner].extends) {
        return 0;
    }
    const ModuleType *mod_type = &module->types.v[decl->owner];
    import_module_conditions(bind, module, mod_type->conditions, mod_type->nconditions, conds);
    return conds->count;
}

uint32_t target_own_conditions(Bind *bind, uint32_t target, CondBuf *conds) {
    cond_buf_clear(conds);
    if (target == MSF_SEMA_OUTSIDE) {
        return 0;
    }
    if (!msf_sema_is_place(target)) {
        const MsfDecl *decl = &bind->out->decls[target];
        for (uint32_t idx = 0; idx < decl->nconditions; idx++) {
            cond_buf_push(
                conds,
                bind->out->conditions[decl->conditions + idx],
                &bind->out->out_of_memory
            );
        }
        return conds->count;
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return 0;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *decl = module_decl_at(module, place->from, place->index);
    import_module_conditions(bind, module, decl->conditions, decl->nconditions, conds);
    return conds->count;
}

uint32_t target_own_equates(Bind *bind, uint32_t target, EquateBuf *equates) {
    equate_buf_clear(equates);
    if (target == MSF_SEMA_OUTSIDE) {
        return 0;
    }
    if (!msf_sema_is_place(target)) {
        int32_t own = bind->out->decls[target].own;
        return (own < 0) ? 0 : collect_file_equates(bind, own, -1, equates);
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return 0;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *decl = module_decl_at(module, place->from, place->index);
    import_module_equates(bind, module, decl->owner, decl->equates, decl->nequates, equates);
    return equates->count;
}

/* ============================================================================
 * PROTOCOL SELF INSTANTIATION & CIRCULAR VALUE CHECKS
 * ============================================================================ */

uint32_t self_name(Bind *bind) {
    if (bind->rules->itself_implicit < 0) {
        return MSF_SEMA_NO_NAME;
    }
    return vocab_name(bind, bind->rules->implicit_text_vocab[bind->rules->itself_implicit]);
}

bool type_slice_is_protocol(Bind *bind, const uint8_t *text, uint32_t length) {
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    if (!text || !reqs->nkind) {
        return false;
    }

    uint8_t copy_inline[256];
    uint8_t *copy_heap = NULL;
    uint8_t *copy = copy_inline;
    if (length > sizeof copy_inline) {
        copy_heap = malloc(length);
        if (!copy_heap) {
            bind->out->out_of_memory = true;
            return false;
        }
        copy = copy_heap;
    }
    if (length != 0) {
        memcpy(copy, text, length);
    }

    bool result = named_kind_is(
        bind, copy, length, bind->rules->text + reqs->kind, reqs->nkind
    );
    if (!result) {
        uint32_t name = msf_names_find(bind->names, copy, length);
        if (name != UINT32_MAX) {
            const FileTypes *ft = file_types(bind);
            if (ft) {
                for (int32_t idx = chain(&ft->by_name, name);
                     idx >= 0;
                     idx = ft->by_name.next[idx]) {
                    const MsfSemaType *type = &bind->out->types[idx];
                    if (!type->extends && name_is_protocol_kind(bind, type->kind)) {
                        result = true;
                        break;
                    }
                }
            } else {
                for (size_t idx = 0; idx < bind->out->ntypes; idx++) {
                    const MsfSemaType *type = &bind->out->types[idx];
                    if (!type->extends && type->name == name &&
                        name_is_protocol_kind(bind, type->kind)) {
                        result = true;
                        break;
                    }
                }
            }
        }
    }

    free(copy_heap);
    return result;
}

bool type_is_protocol(Bind *bind, uint32_t name) {
    if (name == MSF_SEMA_NO_NAME) {
        return false;
    }
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    return type_slice_is_protocol(bind, text, length);
}

MsfSemaTy self_of_protocol(Bind *bind, MsfSemaTy type) {
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    if (type.kind != MSF_SEMA_TY_NOMINAL || type.nargs || !reqs->nkind ||
        !bind->rules->has_itself_parameter) {
        return type;
    }

    bool is_protocol = type_is_protocol(bind, type.name);
    uint32_t self_id = is_protocol ? self_name(bind) : MSF_SEMA_NO_NAME;
    if (self_id == MSF_SEMA_NO_NAME && !is_protocol) {
        U32Buf params = {0};
        uint32_t outer = 0;
        uint32_t count = outer_and_own_params(bind, type.name, &params, &outer);
        if (count) {
            TyBuf args = {0};
            if (!ty_buf_reserve(&args, count, &bind->out->out_of_memory)) {
                u32_buf_free(&params);
                return ty_none();
            }
            const uint32_t *param_items = u32_buf_cdata(&params);
            MsfSemaTy *arg_items = ty_buf_data(&args);
            for (uint32_t idx = 0; idx < count; idx++) {
                arg_items[idx] = ty_generic_param(param_items[idx], MSF_SEMA_NO_NAME);
            }
            bool stored = set_args(bind, &type, arg_items, count);
            ty_buf_free(&args);
            u32_buf_free(&params);
            if (!stored) {
                return ty_none();
            }
        } else {
            u32_buf_free(&params);
        }
        type.outer = outer;
        return type;
    }
    if (self_id == MSF_SEMA_NO_NAME) {
        return type;
    }
    return ty_protocol_self(self_id, type.name);
}

static bool typed_by_value(const Bind *bind, uint32_t decl_id) {
    const MsfSemaTyped *rule = typed_rule(bind, &bind->out->decls[decl_id]);
    return rule && rule->how == MSF_SEMA_TYPED_EXPR && !rule->nelement &&
           !bind->out->decls[decl_id].implicit;
}

void note_cycle(Bind *bind, uint32_t decl_id) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaResult *out = bind->out;
    if (rules->circular < 0 || !bind->circular) {
        return;
    }

    size_t cycle_start = bind->typing.n;
    while (cycle_start > 0 && bind->typing.v[cycle_start - 1] != decl_id) {
        cycle_start--;
    }
    if (!cycle_start) {
        return;
    }

    uint32_t earliest = UINT32_MAX;
    for (size_t idx = cycle_start - 1; idx < bind->typing.n; idx++) {
        uint32_t entry = bind->typing.v[idx];
        if (!typed_by_value(bind, entry) || bind->circular[entry]) {
            return;
        }
        if (earliest == UINT32_MAX || out->decls[entry].token < out->decls[earliest].token) {
            earliest = entry;
        }
    }
    for (size_t idx = cycle_start - 1; idx < bind->typing.n; idx++) {
        bind->circular[bind->typing.v[idx]] = 1;
    }

    uint32_t name_node = out->decls[earliest].node;
    uint32_t decl_node = bind->parent[name_node];
    uint32_t holder = (decl_node == UINT32_MAX) ? UINT32_MAX : bind->parent[decl_node];
    uint32_t diag_token = out->decls[earliest].token;
    if (holder != UINT32_MAX) {
        const MsfParserNode *holder_node = node(bind, holder);
        for (uint32_t idx = 0;
             idx < holder_node->nkids && kid(bind, holder_node, idx) != decl_node;
             idx++) {
            uint32_t kid_id = kid(bind, holder_node, idx);
            if (word_leaf(bind, kid_id)) {
                diag_token = node(bind, kid_id)->first;
            }
        }
    }

    PUSH(
        out,
        out->diags,
        out->ndiags,
        out->diags_cap,
        ((MsfSemaDiag){
            (uint32_t)rules->circular,
            diag_token,
            out->decls[earliest].name,
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME,
        })
    );
}

bool check_circular(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    if (!bind->circular || !bind->decl_chains || !bind->decl_memo) {
        return true;
    }
    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        if (typed_by_value(bind, (uint32_t)decl_id) &&
            out->decls[decl_id].scope < out->nscopes &&
            (out->decls[decl_id].scope == 0 ||
             bind->scope_kept.v[out->decls[decl_id].scope].type_of >= 0)) {
            ty_of_decl(bind, bind->decl_chains, (uint32_t)decl_id, 0);
        }
    }
    return !out->out_of_memory;
}
