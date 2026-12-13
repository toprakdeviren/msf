/*
 * aliases.c — `typealias` inspection, generic alias opening, and member-type projection.
 *
 * Inspects plain and structured `typealias` declarations across the current
 * file and imported `MsfModule` tables (`aliased_of`, `plain_alias_named`,
 * `written_alias_named`, `alias_named_type`), opens generic and nested type
 * aliases (`opened_alias`), and projects member/associated types on instantiated
 * nominal or existential bases (`member_type_named`, `element_of`).
 */

#include "internal.h"

/* ============================================================================
 * TYPEALIAS TARGET & SURFACE NAME QUERIES
 * ============================================================================ */

uint32_t aliased_of(Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_NO_NAME;
    }
    if (!msf_sema_is_place(target)) {
        return sc_aliased(bind->out, target);
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfModule *module = bind->universe[place->module];
    uint32_t aliased = module_decl_at(module, place->from, place->index)->aliased;
    if (aliased == MSF_SEMA_NO_NAME) {
        return aliased;
    }
    uint32_t interned = msf_names_add_from(bind->names, &module->names, aliased);
    if (interned == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return interned;
}

MsfSemaTy written_alias_named(Bind *bind, uint32_t name) {
    MsfSemaTy found = ty_none();
    uint32_t count = 0;
    uint32_t seen_token = UINT32_MAX;

    for (size_t idx = 0; idx < bind->out->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &bind->out->aliases[idx];
        if (alias->name == name && !alias->nested && ty_is_resolved(alias->written) &&
            alias->token != seen_token) {
            count++;
            found = alias->written;
            seen_token = alias->token;
        }
    }

    bool in_file = count > 0;
    for (size_t mod_idx = 0; !in_file && mod_idx < bind->nuniverse && count < 2; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = in_module(bind, mod_idx, name);
        for (int32_t idx = (mod_name == UINT32_MAX) ? -1 : chain(&module->top_by_name, mod_name);
             idx >= 0 && count < 2;
             idx = module->top_by_name.next[idx]) {
            MsfSemaTy type = module_decl_written(module, &module->top.v[idx]);
            if (ty_is_resolved(type) && import_ty(bind, module, &type, 0)) {
                count++;
                found = type;
            }
        }
    }
    return (count == 1 && !has_parameter(bind, found, 0)) ? found : ty_none();
}

uint32_t plain_alias_named(Bind *bind, uint32_t name) {
    if (nominal_named(bind, name)) {
        return MSF_SEMA_NO_NAME;
    }

    const MsfSemaResult *out = bind->out;
    uint32_t found = MSF_SEMA_NO_NAME;
    uint32_t seen_token = UINT32_MAX;
    uint32_t decl_count = 0;
    uint32_t entry_count = 0;

    for (size_t idx = 0; idx < out->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &out->aliases[idx];
        if (alias->name != name || alias->nested) {
            continue;
        }
        if (alias->token != seen_token) {
            decl_count++;
            seen_token = alias->token;
            entry_count = 1;
            found = (alias->plain && alias->type != name) ? alias->type : MSF_SEMA_NO_NAME;
        } else {
            entry_count++;
            found = MSF_SEMA_NO_NAME;
        }
    }

    if (decl_count > 0) {
        int32_t decl_idx = alias_decl_index(out, seen_token, name);
        bool invalid = decl_count != 1 ||
                       entry_count != 1 ||
                       found == MSF_SEMA_NO_NAME ||
                       (decl_idx >= 0 && target_has_own_params(bind, (uint32_t)decl_idx));
        return invalid ? MSF_SEMA_NO_NAME : found;
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = in_module(bind, mod_idx, name);
        for (int32_t idx = (mod_name == UINT32_MAX) ? -1 : chain(&module->top_by_name, mod_name);
             idx >= 0;
             idx = module->top_by_name.next[idx]) {
            const ModuleDecl *mod_decl = &module->top.v[idx];
            if (mod_decl->nparams || mod_decl->aliased == MSF_SEMA_NO_NAME) {
                continue;
            }
            uint32_t imported = msf_names_add_from(bind->names, &module->names, mod_decl->aliased);
            if (imported == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return MSF_SEMA_NO_NAME;
            }
            if (imported == name) {
                continue;
            }
            if (found != MSF_SEMA_NO_NAME && found != imported) {
                return MSF_SEMA_NO_NAME;
            }
            found = imported;
        }
    }
    return found;
}

MsfSemaTy alias_written_of(Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return ty_none();
    }
    if (!msf_sema_is_place(target)) {
        return sc_alias_written(bind->out, target);
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return ty_none();
    }
    const MsfModule *module = bind->universe[place->module];
    MsfSemaTy written = module_decl_written(module, module_decl_at(module, place->from, place->index));
    if (written.kind != MSF_SEMA_TY_NONE && import_ty(bind, module, &written, 0)) {
        return written;
    }
    return ty_none();
}

bool target_has_own_params(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        const MsfSemaResult *out = bind->out;
        int32_t own = out->decls[target].own;
        if (own < 0) {
            return false;
        }
        for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
            if (out->decls[decl_id].scope == (uint32_t)own &&
                out->decls[decl_id].parameter &&
                !out->decls[decl_id].implicit) {
                return true;
            }
        }
        return false;
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return false;
    }
    return module_decl_at(bind->universe[place->module], place->from, place->index)->nparams > 0;
}

uint32_t alias_written_name(Bind *bind, uint32_t target, uint32_t fallback) {
    if (target == MSF_SEMA_OUTSIDE) {
        return fallback;
    }
    if (!msf_sema_is_place(target)) {
        const MsfSemaTypeAlias *alias = file_decl_alias(bind->out, target, false);
        if (!alias) {
            return fallback;
        }
        if (alias->nested && alias->owner != MSF_SEMA_NO_NAME) {
            uint32_t dotted = dotted_name(bind, alias->owner, alias->name);
            return (dotted != MSF_SEMA_NO_NAME) ? dotted : alias->name;
        }
        return alias->name;
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return fallback;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *mod_decl = module_decl_at(module, place->from, place->index);
    uint32_t name = msf_names_add_from(bind->names, &module->names, mod_decl->name);
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return fallback;
    }
    if (place->from == FROM_MEMBER && mod_decl->owner != UINT32_MAX &&
        mod_decl->owner < module->types.n) {
        uint32_t owner =
            msf_names_add_from(bind->names, &module->names, module->types.v[mod_decl->owner].name);
        if (owner == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return name;
        }
        uint32_t dotted = dotted_name(bind, owner, name);
        return (dotted != MSF_SEMA_NO_NAME) ? dotted : name;
    }
    return name;
}

MsfSemaTy alias_named_type(Bind *bind, uint32_t target, MsfSemaTy type) {
    if (type.kind != MSF_SEMA_TY_METATYPE || type.nargs != 1) {
        return type;
    }
    MsfSemaTy inner = bind->out->tyargs[type.args];
    if (inner.kind != MSF_SEMA_TY_NOMINAL || inner.nargs) {
        return type;
    }

    uint32_t orig_name = inner.name;
    uint32_t aliased = aliased_of(bind, target);
    if (aliased != MSF_SEMA_NO_NAME) {
        uint32_t shown = alias_written_name(bind, target, orig_name);
        MsfSemaTy resolved = named_ty(bind, MSF_SEMA_TY_NOMINAL, aliased);
        if (shown != MSF_SEMA_NO_NAME && shown != aliased) {
            resolved.written = shown + 1;
        }
        return ty_wrap_metatype(bind, resolved, type.metatype_kind);
    }

    if (!target_has_own_params(bind, target)) {
        MsfSemaTy written = alias_written_of(bind, target);
        if (written.kind == MSF_SEMA_TY_NOMINAL || written.kind == MSF_SEMA_TY_EXISTENTIAL) {
            uint32_t shown = alias_written_name(bind, target, orig_name);
            if (shown != MSF_SEMA_NO_NAME) {
                written.written = shown + 1;
            }
            return ty_wrap_metatype(bind, written, type.metatype_kind);
        }
    }
    return type;
}

/* ============================================================================
 * GENERIC ALIAS EXPANSION & MEMBER-TYPE PROJECTION
 * ============================================================================ */

static MsfSemaTy member_type(Bind *bind, MsfSemaTy base_type, uint32_t member_name, int depth);
static MsfSemaTy put_into_alias(Bind *bind, const Substitution *sub, MsfSemaTy type, int depth);

bool outer_parameter(Bind *bind, uint32_t owner_name, uint32_t param_name) {
    uint32_t length = 0;
    U32Buf names = {0};
    const uint8_t *text = msf_names_text(bind->names, owner_name, &length);
    bool found = false;

    for (uint32_t dot = length; !found && text && dot-- > 0;) {
        if (text[dot] == '.') {
            uint32_t outer = msf_names_find(bind->names, text, dot);
            uint32_t count = (outer == UINT32_MAX) ? 0 : params_of(bind, outer, &names);
            const uint32_t *items = u32_buf_cdata(&names);
            for (uint32_t idx = 0; idx < count; idx++) {
                if (items[idx] == param_name) {
                    found = true;
                    break;
                }
            }
        }
    }
    u32_buf_free(&names);
    return found;
}

static bool in_substitution(const Substitution *sub, uint32_t name) {
    const uint32_t *names = substitution_names(sub);
    uint32_t count = substitution_count(sub);
    for (uint32_t idx = 0; idx < count; idx++) {
        if (names[idx] == name) {
            return true;
        }
    }
    return false;
}

static MsfSemaTy resolve_dependent_alias(
    Bind *bind,
    const Substitution *sub,
    MsfSemaTy dep_type,
    int depth
) {
    MsfSemaTy root = ty_none();
    uint32_t members[DEP_MAX_PARTS];
    uint32_t member_count =
        ty_dependent_parts(bind->out->tyargs, dep_type, &root, members, DEP_MAX_PARTS);
    if (!member_count || root.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }

    if (in_substitution(sub, root.name)) {
        MsfSemaTy owner =
            put_arguments(bind, sub, ty_generic_param(root.name, MSF_SEMA_NO_NAME), 0);
        if (!ty_is_parameter_like(owner)) {
            for (uint32_t idx = 0; idx < member_count && owner.kind != MSF_SEMA_TY_NONE; idx++) {
                owner = member_type(bind, owner, members[idx], depth + 1);
            }
            return owner;
        }
        return ty_dependent_chain(bind, owner, members, member_count);
    }

    if (root.name != MSF_SEMA_NO_NAME && bind->decl_chains) {
        uint32_t outer = root.name;
        for (uint32_t idx = 0; idx + 1 < member_count && outer != MSF_SEMA_NO_NAME; idx++) {
            outer = dotted_name(bind, outer, members[idx]);
        }
        uint32_t tail_member = members[member_count - 1];
        if (outer != MSF_SEMA_NO_NAME && type_named(bind, outer)) {
            outer = aliased_type_name(bind, outer);
            MsfSemaTy written = alias_member(bind, bind->decl_chains, outer, tail_member);
            if (written.kind != MSF_SEMA_TY_NONE) {
                return put_into_alias(bind, sub, written, depth + 1);
            }
            MsfSemaTy plain = ty_nominal(outer);
            MsfSemaTy param = ty_generic_param(tail_member, MSF_SEMA_NO_NAME);
            MsfSemaTy witnessed = witness_alias(bind, bind->decl_chains, plain, param);
            return (witnessed.kind != MSF_SEMA_TY_GENERIC_PARAM &&
                    witnessed.kind != MSF_SEMA_TY_NONE)
                       ? witnessed
                       : ty_none();
        }
    }
    return ty_none();
}

static MsfSemaTy put_into_alias_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    return put_into_alias(bind, (const Substitution *)ctx, child, depth);
}

static MsfSemaTy put_into_alias(Bind *bind, const Substitution *sub, MsfSemaTy type, int depth) {
    if (depth > TYPE_DEPTH || !ty_is_resolved(type)) {
        return ty_none();
    }
    if (type.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        return resolve_dependent_alias(bind, sub, type, depth);
    }
    if (type.kind == MSF_SEMA_TY_GENERIC_PARAM || type.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        return in_substitution(sub, type.name) ? put_arguments(bind, sub, type, 0) : ty_none();
    }
    if (type.kind == MSF_SEMA_TY_NOMINAL && !type.nargs && !type.top &&
        in_substitution(sub, type.name)) {
        return put_arguments(bind, sub, ty_generic_param(type.name, MSF_SEMA_NO_NAME), 0);
    }
    return ty_map_args(
        bind,
        type,
        depth,
        TY_MAP_FAIL_ON_NONE | TY_MAP_REWRAP_ALWAYS,
        put_into_alias_child,
        (void *)sub
    );
}

static MsfSemaTy nested_member(Bind *bind, MsfSemaTy type, int depth) {
    if (type.kind == MSF_SEMA_TY_OPTIONAL && type.nargs == 1 && depth <= TYPE_DEPTH) {
        MsfSemaTy inner = nested_member(bind, bind->out->tyargs[type.args], depth + 1);
        return (inner.kind == MSF_SEMA_TY_NONE)
                   ? type
                   : ty_wrap_optional(bind, inner, type.iuo, type.explicit_optional);
    }

    uint32_t owner = MSF_SEMA_NO_NAME;
    uint32_t member_name = MSF_SEMA_NO_NAME;
    if (type.kind != MSF_SEMA_TY_NOMINAL || nominal_named(bind, type.name) ||
        depth > TYPE_DEPTH || !split_dotted_name(bind, type.name, &owner, &member_name) ||
        !type_named(bind, owner)) {
        return type;
    }

    MsfSemaTy owner_type = type;
    owner_type.name = owner;
    MsfSemaTy projected = member_type(bind, owner_type, member_name, depth + 1);
    return (projected.kind == MSF_SEMA_TY_NONE) ? type : projected;
}

static MsfSemaTy opened_generic_alias(Bind *bind, MsfSemaTy type) {
    if (type.kind != MSF_SEMA_TY_NOMINAL || !type.nargs) {
        return ty_none();
    }

    const MsfSemaResult *out = bind->out;
    MsfSemaTy written = ty_none();
    Substitution sub = {0};
    U32Buf param_names = {0};
    uint32_t match_count = 0;

    for (size_t idx = 0; idx < out->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &out->aliases[idx];
        if (alias->nested || alias->name != type.name ||
            alias->written.kind == MSF_SEMA_TY_NONE) {
            continue;
        }
        int32_t decl_idx = alias_decl_index(out, alias->token, alias->name);
        if (decl_idx < 0 || out->decls[decl_idx].own < 0) {
            continue;
        }
        u32_buf_clear(&param_names);
        for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
            if (out->decls[decl_id].scope == (uint32_t)out->decls[decl_idx].own &&
                out->decls[decl_id].parameter && !out->decls[decl_id].implicit &&
                !u32_buf_push(&param_names, out->decls[decl_id].name, &bind->out->out_of_memory)) {
                goto fail;
            }
        }
        if (param_names.count == type.nargs) {
            match_count++;
            written = alias->written;
            substitution_clear(&sub);
            const uint32_t *pitems = u32_buf_cdata(&param_names);
            for (uint32_t arg_idx = 0; arg_idx < param_names.count; arg_idx++) {
                if (!substitution_push(
                        &sub,
                        pitems[arg_idx],
                        out->tyargs[type.args + arg_idx],
                        &bind->out->out_of_memory
                    )) {
                    goto fail;
                }
            }
        }
    }

    bool in_file = match_count > 0;
    for (size_t mod_idx = 0;
         !in_file && mod_idx < bind->nuniverse && !(mod_idx == 1 && match_count);
         mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = in_module(bind, mod_idx, type.name);
        for (int32_t idx = (mod_name == UINT32_MAX) ? -1 : chain(&module->top_by_name, mod_name);
             idx >= 0;
             idx = module->top_by_name.next[idx]) {
            const ModuleDecl *mod_decl = &module->top.v[idx];
            if (mod_decl->nparams != type.nargs || mod_decl->written_ty == 0) {
                continue;
            }
            MsfSemaTy imported = module_decl_written(module, mod_decl);
            if (!import_ty(bind, module, &imported, 0)) {
                goto fail;
            }
            match_count++;
            written = imported;
            substitution_clear(&sub);
            for (uint32_t arg_idx = 0; arg_idx < mod_decl->nparams; arg_idx++) {
                uint32_t raw_param = module->params.v[mod_decl->params + arg_idx];
                uint32_t param_name = msf_names_add_from(bind->names, &module->names, raw_param);
                if (param_name == UINT32_MAX ||
                    !substitution_push(
                        &sub,
                        param_name,
                        out->tyargs[type.args + arg_idx],
                        &bind->out->out_of_memory
                    )) {
                    goto fail;
                }
            }
        }
    }

    u32_buf_free(&param_names);
    if (match_count != 1 || written.kind == MSF_SEMA_TY_NONE) {
        substitution_free(&sub);
        return ty_none();
    }
    MsfSemaTy expanded = put_into_alias(bind, &sub, written, 0);
    substitution_free(&sub);
    return expanded;

fail:
    u32_buf_free(&param_names);
    substitution_free(&sub);
    return ty_none();
}

MsfSemaTy opened_alias(Bind *bind, MsfSemaTy type) {
    if (type.calls || !bind->decl_chains) {
        return type;
    }
    if (type.kind == MSF_SEMA_TY_OPTIONAL && type.nargs == 1) {
        MsfSemaTy inner = opened_alias(bind, bind->out->tyargs[type.args]);
        if (memcmp(&inner, &bind->out->tyargs[type.args], sizeof inner) != 0) {
            return ty_wrap_optional(bind, inner, type.iuo, type.explicit_optional);
        }
        return type;
    }
    if (type.kind != MSF_SEMA_TY_NOMINAL) {
        return type;
    }

    if (!type.outer) {
        if (type.nargs) {
            MsfSemaTy generic = opened_generic_alias(bind, type);
            return (generic.kind != MSF_SEMA_TY_NONE) ? generic : type;
        }
        if (types_nested_alias_named(bind, type.name)) {
            MsfSemaTy nested = nested_member(bind, type, 0);
            if ((nested.kind == MSF_SEMA_TY_TUPLE && nested.nargs > 0) ||
                (nested.kind == MSF_SEMA_TY_NOMINAL && nested.name != type.name) ||
                nested.kind == MSF_SEMA_TY_OPTIONAL ||
                nested.kind == MSF_SEMA_TY_EXISTENTIAL) {
                return nested;
            }
        }
        return type;
    }

    MsfSemaTy opened = nested_member(bind, type, 0);
    if (opened.kind != MSF_SEMA_TY_NONE &&
        (opened.kind != MSF_SEMA_TY_NOMINAL || opened.name != type.name)) {
        return opened;
    }

    uint32_t owner = MSF_SEMA_NO_NAME;
    uint32_t member_name = MSF_SEMA_NO_NAME;
    if (nominal_named(bind, type.name) ||
        !split_dotted_name(bind, type.name, &owner, &member_name) ||
        !type_named(bind, owner)) {
        return type;
    }

    MsfSemaTy owner_type = type;
    owner_type.name = owner;
    MsfSemaTy plain = ty_nominal(owner);
    MsfSemaTy param = ty_generic_param(member_name, MSF_SEMA_NO_NAME);
    MsfSemaTy witnessed = witness_alias(bind, bind->decl_chains, plain, param);
    if ((witnessed.kind != MSF_SEMA_TY_NOMINAL && witnessed.kind != MSF_SEMA_TY_EXISTENTIAL) ||
        witnessed.nargs || witnessed.name == member_name) {
        return type;
    }

    Substitution outer_args = substitution_of(bind, &owner_type);
    if (in_substitution(&outer_args, witnessed.name) ||
        type_has_param(bind, owner, witnessed.name)) {
        witnessed = put_arguments(
            bind,
            &outer_args,
            ty_generic_param(witnessed.name, MSF_SEMA_NO_NAME),
            0
        );
    }
    substitution_free(&outer_args);
    return witnessed;
}

static MsfSemaTy member_type(Bind *bind, MsfSemaTy base_type, uint32_t member_name, int depth) {
    if (base_type.kind == MSF_SEMA_TY_NONE || depth > TYPE_DEPTH) {
        return ty_none();
    }

    Substitution sub = substitution_of(bind, &base_type);
    MsfSemaTy param = ty_generic_param(member_name, MSF_SEMA_NO_NAME);
    MsfSemaTy nom = base_type;
    if (nom.kind == MSF_SEMA_TY_EXISTENTIAL && nom.nargs == 1) {
        nom = bind->out->tyargs[nom.args];
    }

    if (nom.kind == MSF_SEMA_TY_NOMINAL && bind->decl_chains) {
        MsfSemaTy written = alias_member(bind, bind->decl_chains, nom.name, member_name);
        if (written.kind != MSF_SEMA_TY_NONE) {
            MsfSemaTy resolved =
                nested_member(bind, put_into_alias(bind, &sub, written, depth + 1), depth + 1);
            substitution_free(&sub);
            return resolved;
        }
        if (in_substitution(&sub, member_name) && declared_once(bind, nom.name) &&
            associated_of(bind, bind->decl_chains, nom.name, member_name)) {
            MsfSemaTy inferred = inferred_assoc_ty(bind, bind->decl_chains, nom.name, member_name);
            if (inferred.kind != MSF_SEMA_TY_NONE) {
                MsfSemaTy resolved = put_into_alias(bind, &sub, inferred, depth + 1);
                if (resolved.kind != MSF_SEMA_TY_NONE) {
                    substitution_free(&sub);
                    return nested_member(bind, resolved, depth + 1);
                }
            }
        }
    }

    if (in_substitution(&sub, member_name)) {
        if (nom.kind == MSF_SEMA_TY_NOMINAL && bind->decl_chains &&
            declared_once(bind, nom.name) &&
            associated_of(bind, bind->decl_chains, nom.name, member_name)) {
            MsfSemaTy explicit_al = alias_member(bind, bind->decl_chains, nom.name, member_name);
            MsfSemaTy override_ty = (explicit_al.kind != MSF_SEMA_TY_NONE)
                                        ? explicit_al
                                        : inferred_assoc_ty(
                                              bind,
                                              bind->decl_chains,
                                              nom.name,
                                              member_name
                                          );
            bool trivial_self =
                (override_ty.kind == MSF_SEMA_TY_GENERIC_PARAM ||
                 override_ty.kind == MSF_SEMA_TY_NOMINAL) &&
                !override_ty.nargs &&
                override_ty.name == member_name;
            if (override_ty.kind != MSF_SEMA_TY_NONE && !trivial_self) {
                MsfSemaTy resolved = put_into_alias(bind, &sub, override_ty, depth + 1);
                if (resolved.kind != MSF_SEMA_TY_NONE) {
                    substitution_free(&sub);
                    return nested_member(bind, resolved, depth + 1);
                }
            }

            MsfSemaTy def_ty = witness_default(bind, bind->decl_chains, nom, member_name);
            if (def_ty.kind == MSF_SEMA_TY_NONE) {
                def_ty = witness_inferred_default(bind, bind->decl_chains, nom, member_name);
            }
            bool resolved_param = false;
            if (def_ty.kind == MSF_SEMA_TY_GENERIC_PARAM && !def_ty.nargs &&
                def_ty.name != member_name) {
                def_ty = member_type(bind, nom, def_ty.name, depth + 1);
                resolved_param = (def_ty.kind != MSF_SEMA_TY_NONE);
            } else if (def_ty.kind == MSF_SEMA_TY_NOMINAL && !def_ty.nargs &&
                       def_ty.name != nom.name && def_ty.name != member_name &&
                       witnessable(bind, bind->decl_chains, nom.name, def_ty.name)) {
                def_ty = member_type(bind, nom, def_ty.name, depth + 1);
                resolved_param = (def_ty.kind != MSF_SEMA_TY_NONE);
            }
            if (def_ty.kind != MSF_SEMA_TY_NONE &&
                (resolved_param || def_ty.kind != MSF_SEMA_TY_GENERIC_PARAM)) {
                substitution_free(&sub);
                return nested_member(bind, def_ty, depth + 1);
            }
        }

        MsfSemaTy substituted = put_arguments(bind, &sub, param, 0);
        substitution_free(&sub);
        return substituted;
    }

    MsfSemaTy witnessed = param;
    if (nom.kind == MSF_SEMA_TY_NOMINAL && bind->decl_chains) {
        MsfSemaTy plain = ty_nominal(nom.name);
        witnessed = witness_alias(bind, bind->decl_chains, plain, param);
        if (witnessed.kind == MSF_SEMA_TY_NOMINAL && nom.nargs && !witnessed.nargs) {
            if (in_substitution(&sub, witnessed.name)) {
                MsfSemaTy substituted = put_arguments(
                    bind,
                    &sub,
                    ty_generic_param(witnessed.name, MSF_SEMA_NO_NAME),
                    0
                );
                substitution_free(&sub);
                return substituted;
            }
            if (type_has_param(bind, nom.name, witnessed.name)) {
                witnessed = ty_none();
            }
        }
        if (witnessed.kind == MSF_SEMA_TY_NOMINAL && !witnessed.nargs &&
            outer_parameter(bind, nom.name, witnessed.name)) {
            witnessed = ty_none();
        }
        if ((witnessed.kind == MSF_SEMA_TY_GENERIC_PARAM ||
             witnessed.kind == MSF_SEMA_TY_NONE) &&
            declared_once(bind, nom.name) &&
            associated_of(bind, bind->decl_chains, nom.name, member_name)) {
            MsfSemaTy inferred = inferred_assoc_ty(bind, bind->decl_chains, nom.name, member_name);
            if (inferred.kind != MSF_SEMA_TY_NONE && inferred.nargs > 0) {
                MsfSemaTy resolved = put_into_alias(bind, &sub, inferred, depth + 1);
                if (resolved.kind != MSF_SEMA_TY_NONE) {
                    substitution_free(&sub);
                    return nested_member(bind, resolved, depth + 1);
                }
            }
        }
        if (witnessed.kind == MSF_SEMA_TY_GENERIC_PARAM || witnessed.kind == MSF_SEMA_TY_NONE) {
            MsfSemaTy def_ty = witness_default(bind, bind->decl_chains, nom, member_name);
            if (def_ty.kind == MSF_SEMA_TY_NONE) {
                def_ty = witness_inferred_default(bind, bind->decl_chains, nom, member_name);
            }
            bool resolved_param = false;
            if (def_ty.kind == MSF_SEMA_TY_GENERIC_PARAM && !def_ty.nargs &&
                def_ty.name != member_name) {
                def_ty = member_type(bind, nom, def_ty.name, depth + 1);
                resolved_param = (def_ty.kind != MSF_SEMA_TY_NONE);
            } else if (def_ty.kind == MSF_SEMA_TY_NOMINAL && !def_ty.nargs &&
                       def_ty.name != nom.name && def_ty.name != member_name &&
                       witnessable(bind, bind->decl_chains, nom.name, def_ty.name)) {
                def_ty = member_type(bind, nom, def_ty.name, depth + 1);
                resolved_param = (def_ty.kind != MSF_SEMA_TY_NONE);
            }
            if (def_ty.kind != MSF_SEMA_TY_NONE &&
                (resolved_param || def_ty.kind != MSF_SEMA_TY_GENERIC_PARAM)) {
                substitution_free(&sub);
                return nested_member(bind, def_ty, depth + 1);
            }
        }
    }

    substitution_free(&sub);
    return (witnessed.kind == MSF_SEMA_TY_GENERIC_PARAM) ? ty_none() : witnessed;
}

MsfSemaTy member_type_named(Bind *bind, MsfSemaTy base_type, uint32_t member_name) {
    return member_type(bind, base_type, member_name, 0);
}
