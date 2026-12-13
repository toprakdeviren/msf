/*
 * bridge.c
 *
 * Structural instantiation of `MsfSemaTy` trees into `SolverType` nodes (`instantiate_type`,
 * `instantiate_part`, `instantiate_written`, `note_hidden_by`).
 *
 * Type-parameter mapping lives in `type_map.c`; exporting solved `SolverType` graphs back to
 * persistent `MsfSemaTy` trees lives in `bridge_export.c`.
 */
#include "internal.h"

enum { INSTANTIATE_MAX_DEPTH = 32 };


/* ============================================================================
 * SELF AND ALIAS RESOLUTION
 * ============================================================================ */

static uint32_t own_self_type(Solver *solver, const TypeParamMap *type_params) {
    Bind *bind = solver->bind;
    if (!type_params || !opt_has(type_params->at) || opt_has(type_params->self) ||
        map_find(type_params, self_name(bind)) != NONE) {
        return NONE;
    }

    uint32_t at = opt_get(type_params->at);
    uint32_t scope = scope_at(bind, at, UINT32_MAX);
    MsfSemaTy around = enclosing_ty(bind, scope);
    if (around.kind != MSF_SEMA_TY_NOMINAL) {
        return NONE;
    }
    if (type_is_protocol(bind, around.name)) {
        MsfSemaTy equated = self_equated(bind, scope);
        return ty_is_resolved(equated) ? instantiate_written(solver, equated, at) : NONE;
    }
    if (!concrete_name(bind, around.name) || dynamic_self(bind, around.name)) {
        return NONE;
    }
    return around_type(solver, around.name, at);
}

static MsfSemaTy member_through_alias(Bind *bind, uint32_t name) {
    uint32_t length;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    uint32_t dot = 0;
    while (dot < length && text[dot] != '.') {
        dot++;
    }
    if (!text || dot == 0 || dot + 1 >= length) {
        return ty_none();
    }

    uint32_t first = name_add(bind, text, dot);
    text = msf_names_text(bind->names, name, &length);
    uint32_t rest = name_add(bind, text + dot + 1, length - dot - 1);
    if (first == MSF_SEMA_NO_NAME || rest == MSF_SEMA_NO_NAME) {
        return ty_none();
    }

    MsfSemaTy aliased = written_alias_named(bind, first);
    if (aliased.kind != MSF_SEMA_TY_NOMINAL || !aliased.nargs) {
        return ty_none();
    }
    uint32_t member = dotted_name(bind, aliased.name, rest);
    if (member == MSF_SEMA_NO_NAME || !nominal_named(bind, member)) {
        return ty_none();
    }

    TyBuf args = { 0 };
    uint32_t nargs = aliased.nargs;
    if (nargs && !ty_buf_reserve(&args, nargs, &bind->out->out_of_memory)) {
        return ty_none();
    }
    MsfSemaTy *arg_items = ty_buf_data(&args);
    for (uint32_t i = 0; i < nargs; i++) {
        arg_items[i] = bind->out->tyargs[aliased.args + i];
    }

    MsfSemaTy made = ty_nominal(member);
    made.outer = nargs;
    bool ok = set_args(bind, &made, arg_items, nargs);
    ty_buf_free(&args);
    return ok ? made : ty_none();
}

static MsfSemaTy alias_target(Bind *bind, MsfSemaTy type) {
    if (type.kind != MSF_SEMA_TY_NOMINAL) {
        return ty_none();
    }
    if (!type.nargs) {
        MsfSemaTy written = written_alias_named(bind, type.name);
        if (ty_is_resolved(written) && written.kind != MSF_SEMA_TY_FUNCTION &&
            written.kind != MSF_SEMA_TY_METATYPE &&
            (written.kind != MSF_SEMA_TY_TUPLE || written.nargs > 0)) {
            return written;
        }
        MsfSemaTy nested_fn = nested_function_alias(bind, type.name);
        if (nested_fn.kind != MSF_SEMA_TY_NONE) {
            return nested_fn;
        }
        MsfSemaTy through = member_through_alias(bind, type.name);
        if (through.kind == MSF_SEMA_TY_NOMINAL) {
            return through;
        }
        uint32_t plain_alias = plain_alias_named(bind, type.name);
        if (plain_alias != MSF_SEMA_NO_NAME) {
            return upgrade_protocol_value(bind, ty_nominal(plain_alias));
        }
    }

    MsfSemaTy opened = opened_alias(bind, type);
    if (opened.kind != MSF_SEMA_TY_NONE &&
        (opened.kind != MSF_SEMA_TY_NOMINAL || opened.name != type.name)) {
        return opened;
    }
    return ty_none();
}

static uint32_t named_by_map(Solver *solver, MsfSemaTy type, TypeParamMap *type_params) {
    Bind *bind = solver->bind;
    if (map_find(type_params, type.name) != NONE ||
        type_param_map_has_own(type_params, type.name) ||
        declared_by_candidate(solver, type_params, type.name)) {
        return map_parameter(solver, type_params, type.name, MSF_SEMA_NO_NAME);
    }
    if (!type_params) {
        return NONE;
    }

    uint32_t own = type.name == self_name(bind) ? own_self_type(solver, type_params) : NONE;
    if (own != NONE) {
        return own;
    }
    if (type.name == self_name(bind)) {
        uint32_t scope = opt_has(type_params->at)
                             ? scope_at(bind, opt_get(type_params->at), UINT32_MAX)
                             : UINT32_MAX;
        MsfSemaTy ctx_self = scope != UINT32_MAX ? contextual_self_ty(bind, scope) : ty_none();
        if (ctx_self.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
            return instantiate_type(solver, ctx_self, type_params, 0);
        }
        return map_parameter_full(solver, type_params, type.name, ctx_self.bound, ctx_self);
    }
    if (associated_here(solver, type_params, type.name)) {
        return make_associated_type(solver, type_params, opt_get(type_params->self), type.name);
    }
    return NONE;
}


/* ============================================================================
 * PARAMETER PACKS AND WRITTEN SPELLING WRAPPERS
 * ============================================================================ */

static bool is_pack(Solver *solver, uint32_t type) {
    const SolverType *of = &solver->types[follow_bindings(solver, type)];
    if (type_is_pack(solver, of)) {
        return true;
    }
    if (of->kind != TYPE_PARAMETER) {
        return false;
    }

    const MsfSemaResult *out = solver->bind->out;
    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        if (out->decls[decl_idx].parameter &&
            out->decls[decl_idx].name == of->name &&
            declared_as_pack(solver->bind, out->decls[decl_idx].node)) {
            return true;
        }
    }
    return false;
}

static uint32_t pack_parameter_of(Solver *solver, uint32_t name, uint32_t *count) {
    Bind *bind = solver->bind;
    const MsfSemaResult *out = bind->out;
    const FileDecls *file = file_decls(bind);
    const MsfSemaType *declared = NULL;

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        if (out->types[type_idx].name == name && !out->types[type_idx].extends) {
            if (declared) {
                return NONE;
            }
            declared = &out->types[type_idx];
        }
    }
    if (!declared || declared->own < 0 || !file) {
        return NONE;
    }

    *count = declared->nparams;
    for (uint32_t param_idx = 0; param_idx < declared->nparams; param_idx++) {
        for (int32_t decl_idx = chain(&file->by_scope, (uint32_t)declared->own);
             decl_idx >= 0;
             decl_idx = file->by_scope.next[decl_idx]) {
            if (out->decls[decl_idx].parameter &&
                out->decls[decl_idx].name == out->params[declared->params + param_idx] &&
                declared_as_pack(bind, out->decls[decl_idx].node)) {
                return param_idx;
            }
        }
    }
    return NONE;
}

static uint32_t pack_arguments(Solver *solver, MsfSemaTy type, uint32_t *args) {
    uint32_t count = 0;
    uint32_t pack_index = type.nargs ? pack_parameter_of(solver, type.name, &count) : NONE;
    if (pack_index == NONE || type.nargs + 1 < count) {
        return type.nargs;
    }

    uint32_t in_pack = type.nargs + 1 - count;
    MsfSemaTy alone = solver->bind->out->tyargs[type.args + pack_index];
    if (in_pack == 1 &&
        (((alone.pack || msf_sema_ty_is_pack_expansion(alone)) && alone.kind != MSF_SEMA_TY_TUPLE) ||
         is_pack(solver, args[pack_index]))) {
        return type.nargs;
    }

    U32Buf elements = { 0 };
    U32Buf label_leaves = { 0 };
    if (!u32_buf_reserve(&elements, in_pack, &solver->out_of_memory) ||
        !u32_buf_reserve(&label_leaves, in_pack, &solver->out_of_memory)) {
        u32_buf_free(&elements);
        u32_buf_free(&label_leaves);
        return type.nargs;
    }

    uint32_t *elem_items = u32_buf_data(&elements);
    uint32_t *lbl_items = u32_buf_data(&label_leaves);
    for (uint32_t i = 0; i < in_pack; i++) {
        elem_items[i] = args[pack_index + i];
        lbl_items[i] = NONE;
    }
    uint32_t labels = tuple_labels_name(solver->bind, lbl_items, in_pack);
    uint32_t pack = make_type(solver, TYPE_TUPLE, labels, elem_items, in_pack);
    u32_buf_free(&elements);
    u32_buf_free(&label_leaves);
    if (pack == solver->error_type) {
        return type.nargs;
    }

    solver->types[pack].as.tuple.pack = true;
    args[pack_index] = pack;
    for (uint32_t i = pack_index + 1; i + in_pack - 1 < type.nargs; i++) {
        args[i] = args[i + in_pack - 1];
    }
    return count;
}

static uint32_t with_written(Solver *solver, uint32_t type, uint32_t name) {
    if (name == MSF_SEMA_NO_NAME) {
        return type;
    }
    type = follow_bindings(solver, type);
    const SolverType *found = &solver->types[type];
    if (found->kind == TYPE_VARIABLE || found->kind == TYPE_ERROR) {
        return type;
    }
    if (opt_has(found->written) && opt_get(found->written) == name) {
        return type;
    }

    uint32_t count = found->nargs;
    U32Buf args = { 0 };
    if (count && !u32_buf_reserve(&args, count, &solver->out_of_memory)) {
        return type;
    }
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t i = 0; i < count; i++) {
        arg_items[i] = type_arg(solver, type, i);
    }

    uint32_t copy = make_type(
        solver, solver->types[type].kind, solver->types[type].name, arg_items, count
    );
    u32_buf_free(&args);
    if (copy == solver->error_type) {
        return copy;
    }

    SolverType made = solver->types[type];
    made.args = solver->types[copy].args;
    made.written = opt_some(name);
    solver->types[copy] = made;
    return copy;
}


/* ============================================================================
 * PER-KIND INSTANTIATORS (MsfSemaTy -> SolverType)
 * ============================================================================ */

static uint32_t instantiate_pack(Solver *solver, MsfSemaTy type, TypeParamMap *type_params) {
    if (msf_sema_ty_is_pack_expansion(type)) {
        type = solver->bind->out->tyargs[type.args];
    } else if (!type.pack || type.kind == MSF_SEMA_TY_TUPLE) {
        return NONE;
    }
    if (type.nargs || (type.kind != MSF_SEMA_TY_GENERIC_PARAM && type.kind != MSF_SEMA_TY_NOMINAL)) {
        return NONE;
    }
    if (!type_params) {
        if (type.kind != MSF_SEMA_TY_GENERIC_PARAM || !type.pack) {
            return NONE;
        }
    } else if (type.kind != MSF_SEMA_TY_GENERIC_PARAM &&
               map_find(type_params, type.name) == NONE &&
               !type_params->fresh &&
               !type_param_map_has_own(type_params, type.name)) {
        return NONE;
    }

    uint32_t pack = map_parameter_full(solver, type_params, type.name, type.bound, type);
    uint32_t pack_id = follow_bindings(solver, pack);
    const SolverType *made = &solver->types[pack_id];
    if (type_params && opt_has(type_params->pack_element)) {
        uint32_t element = opt_get(type_params->pack_element);
        return made->kind == TYPE_TUPLE && made->as.tuple.pack && element < made->nargs
                   ? type_arg(solver, pack_id, element)
                   : solver->error_type;
    }
    if (made->kind == TYPE_VARIABLE) {
        SOLVER_SET_VAR_BOOL(solver, pack_id, pack, true);
    } else if (made->kind == TYPE_PARAMETER) {
        SOLVER_SET_TYPE_BOOL(solver, pack_id, as.param.pack, true);
    } else if (!type_is_pack(solver, made)) {
        return NONE;
    }
    return pack;
}

static uint32_t instantiate_named(
    Solver *solver,
    MsfSemaTy type,
    TypeParamMap *type_params,
    int depth
) {
    Bind *bind = solver->bind;
    if (!type.nargs && !type.top) {
        uint32_t mapped = named_by_map(solver, type, type_params);
        if (mapped != NONE) {
            return mapped;
        }
        if (builtin_existential_name(bind, type.name)) {
            return make_existential(solver, NULL, 0, type.name);
        }
        if (type_is_protocol(bind, type.name)) {
            uint32_t proto = make_type(solver, TYPE_NOMINAL, type.name, NULL, 0);
            return make_existential(solver, &proto, 1, MSF_SEMA_NO_NAME);
        }
    }

    MsfSemaTy aliased = alias_target(bind, type);
    if (aliased.kind != MSF_SEMA_TY_NONE) {
        uint32_t resolved = instantiate_type(solver, aliased, type_params, depth + 1);
        uint32_t shown = type.written ? type.written - 1
                                      : (!type.nargs ? type.name : MSF_SEMA_NO_NAME);
        return shown != MSF_SEMA_NO_NAME ? with_written(solver, resolved, shown) : resolved;
    }

    U32Buf args = { 0 };
    if (type.nargs && !u32_buf_reserve(&args, type.nargs, &solver->out_of_memory)) {
        return solver->error_type;
    }
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t i = 0; i < type.nargs; i++) {
        arg_items[i] = instantiate_type(
            solver, bind->out->tyargs[type.args + i], type_params, depth + 1
        );
    }
    uint32_t nargs = pack_arguments(solver, type, arg_items);
    uint32_t made = make_type(solver, TYPE_NOMINAL, type.name, arg_items, nargs);
    u32_buf_free(&args);
    if (solver->types[made].kind == TYPE_NOMINAL) {
        solver->types[made].as.nominal.top = type.top;
        solver->types[made].as.nominal.outer = type.outer <= nargs ? type.outer : 0;
    }
    return made;
}

static uint32_t instantiate_function(
    Solver *solver,
    MsfSemaTy type,
    TypeParamMap *type_params,
    int depth
) {
    const MsfSemaResult *out = solver->bind->out;
    uint32_t nparts = type.nargs - type.thrown;
    U32Buf parts = { 0 };
    if (nparts && !u32_buf_reserve(&parts, nparts, &solver->out_of_memory)) {
        return solver->error_type;
    }

    uint32_t *part_items = u32_buf_data(&parts);
    for (uint32_t i = 0; i < nparts; i++) {
        out = solver->bind->out;
        part_items[i] = instantiate_part(solver, out->tyargs[type.args + i], type_params, depth + 1);
    }
    out = solver->bind->out;
    uint32_t thrown = type.thrown
                          ? instantiate_type(
                                solver, out->tyargs[type.args + nparts], type_params, depth + 1
                            )
                          : NONE;

    uint32_t function = make_type(solver, TYPE_FUNCTION, type.name, part_items, nparts);
    u32_buf_free(&parts);
    if (solver->types[function].kind == TYPE_FUNCTION) {
        set_fn_param_flags_from_ty(solver, function, type);
        solver->types[function].as.fn.effects = type.effects;
        solver->types[function].as.fn.effects_known = type.effects_known;
        solver->types[function].as.fn.thrown = opt_from(thrown);
        solver->types[function].as.fn.concurrent = type.concurrent;
        solver->types[function].as.fn.isolated = type.isolated;
        solver->types[function].as.fn.non_escaping = type.non_escaping;
        solver->types[function].as.fn.convention = type.convention;
    }
    return function;
}

static bool expansion_length(
    Solver *solver,
    MsfSemaTy pattern,
    TypeParamMap *map,
    uint32_t *length,
    int depth
) {
    if (depth > INSTANTIATE_MAX_DEPTH) {
        return false;
    }
    if (pattern.pack && !pattern.nargs && pattern.kind == MSF_SEMA_TY_GENERIC_PARAM) {
        uint32_t binding = map_find(map, pattern.name);
        if (binding == NONE) {
            return false;
        }
        const SolverType *pack = &solver->types[follow_bindings(solver, binding)];
        if (pack->kind != TYPE_TUPLE ||
            !pack->as.tuple.pack ||
            (*length != NONE && *length != pack->nargs)) {
            return false;
        }
        *length = pack->nargs;
    }
    for (uint32_t i = 0; i < pattern.nargs; i++) {
        if (!expansion_length(
                solver, solver->bind->out->tyargs[pattern.args + i], map, length, depth + 1
            )) {
            return false;
        }
    }
    return true;
}

/* `(repeat Wrapper<each T>)` becomes the tuple of `Wrapper` specialized for each element of `T`. */
static uint32_t expand_tuple_pattern(
    Solver *solver,
    MsfSemaTy element,
    TypeParamMap *map,
    int depth
) {
    MsfSemaTy pattern =
        msf_sema_ty_is_pack_expansion(element) ? solver->bind->out->tyargs[element.args] : element;
    uint32_t count = NONE;
    if (!map || (!msf_sema_ty_is_pack_expansion(element) && !element.pack) || !pattern.nargs ||
        opt_has(map->pack_element) || !expansion_length(solver, pattern, map, &count, depth) ||
        count == NONE) {
        return NONE;
    }

    U32Buf elements = { 0 };
    U32Buf labels = { 0 };
    if (!u32_buf_reserve(&elements, count, &solver->out_of_memory) ||
        !u32_buf_reserve(&labels, count, &solver->out_of_memory)) {
        u32_buf_free(&elements);
        u32_buf_free(&labels);
        return solver->error_type;
    }

    pattern.pack = false;
    pattern.guess = false;
    uint32_t *items = u32_buf_data(&elements);
    uint32_t *unlabelled = u32_buf_data(&labels);
    for (uint32_t i = 0; i < count; i++) {
        map->pack_element = opt_some(i);
        items[i] = instantiate_type(solver, pattern, map, depth + 1);
        unlabelled[i] = NONE;
    }
    map->pack_element = OPT_NONE;

    uint32_t tuple = count == 1
                         ? items[0]
                         : make_type(
                               solver, TYPE_TUPLE, tuple_labels_name(solver->bind, unlabelled, count),
                               items, count
                           );
    u32_buf_free(&elements);
    u32_buf_free(&labels);
    return tuple;
}

static uint32_t instantiate_tuple(
    Solver *solver,
    MsfSemaTy type,
    TypeParamMap *type_params,
    int depth
) {
    const MsfSemaResult *out = solver->bind->out;
    if (type.nargs == 1) {
        uint32_t pack = instantiate_pack(solver, out->tyargs[type.args], type_params);
        if (pack != NONE && solver->types[follow_bindings(solver, pack)].kind != TYPE_PARAMETER) {
            if (is_concrete_pack_tuple(solver, pack)) {
                return materialize_packs(solver, pack, true, depth + 1);
            }
            return pack;
        }
        uint32_t expanded = expand_tuple_pattern(
            solver, out->tyargs[type.args], type_params, depth + 1
        );
        if (expanded != NONE) {
            return expanded;
        }
    }

    U32Buf elements = { 0 };
    if (type.nargs && !u32_buf_reserve(&elements, type.nargs, &solver->out_of_memory)) {
        return solver->error_type;
    }
    uint32_t *elem_items = u32_buf_data(&elements);
    for (uint32_t i = 0; i < type.nargs; i++) {
        out = solver->bind->out;
        elem_items[i] = instantiate_type(solver, out->tyargs[type.args + i], type_params, depth + 1);
    }

    uint32_t made = make_type(solver, TYPE_TUPLE, type.name, elem_items, type.nargs);
    u32_buf_free(&elements);
    if (solver->types[made].kind == TYPE_TUPLE) {
        solver->types[made].as.tuple.pack = type.pack;
    }
    return made;
}

static uint32_t instantiate_parameter(Solver *solver, MsfSemaTy type, TypeParamMap *type_params) {
    Bind *bind = solver->bind;
    if (type.protocol_self || type.name == self_name(bind)) {
        uint32_t mapped = map_find(type_params, type.name);
        if (mapped != NONE) {
            return mapped;
        }
        if (type.protocol_self || !solver->rigid_callee) {
            uint32_t own = own_self_type(solver, type_params);
            if (own != NONE) {
                return own;
            }
        }
        return map_parameter_full(solver, type_params, type.name, type.bound, type);
    }
    if (!type.nargs && type_params && opt_has(type_params->self) &&
        map_find(type_params, type.name) == NONE && associated_here(solver, type_params, type.name)) {
        return make_associated_type(solver, type_params, opt_get(type_params->self), type.name);
    }
    return map_parameter_full(solver, type_params, type.name, type.bound, type);
}

static uint32_t instantiate_dynamic_self(
    Solver *solver,
    MsfSemaTy type,
    TypeParamMap *type_params
) {
    uint32_t mapped = map_find(type_params, type.name);
    if (mapped != NONE) {
        return mapped;
    }
    uint32_t made = make_type(solver, TYPE_DYNAMIC_SELF, type.name, NULL, 0);
    if (solver->types[made].kind == TYPE_DYNAMIC_SELF) {
        solver->types[made].as.dyn_self.bound = type.bound;
        if (type_params) {
            solver->types[made].as.dyn_self.seen_at = type_params->at;
        }
    }
    if (type_params) {
        type_param_map_add(solver, type_params, type.name, made);
    }
    return made;
}

static uint32_t instantiate_dependent(
    Solver *solver,
    MsfSemaTy type,
    TypeParamMap *type_params,
    int depth
) {
    Bind *bind = solver->bind;
    MsfSemaTy base_ty = bind->out->tyargs[type.args];

    /* Ensure an undeclared-in-map candidate own parameter (`T.Code` before `as: T.Type`) is mapped
     * before instantiating the base. */
    if (type_params &&
        (base_ty.kind == MSF_SEMA_TY_GENERIC_PARAM ||
         (base_ty.kind == MSF_SEMA_TY_NOMINAL && !base_ty.nargs && !base_ty.top)) &&
        map_find(type_params, base_ty.name) == NONE &&
        declared_by_candidate(solver, type_params, base_ty.name)) {
        map_parameter_full(solver, type_params, base_ty.name, base_ty.bound, base_ty);
    }

    uint32_t owner = instantiate_type(solver, base_ty, type_params, depth + 1);
    owner = follow_bindings(solver, owner);
    if (owner == solver->error_type) {
        return solver->error_type;
    }

    const SolverType *owner_type = &solver->types[owner];
    if (owner_type->kind == TYPE_VARIABLE || owner_type->kind == TYPE_NOMINAL ||
        owner_type->kind == TYPE_OPTIONAL || owner_type->kind == TYPE_TUPLE) {
        return make_associated_type(solver, type_params, owner, type.name);
    }
    if (type_is_param_like(owner_type)) {
        uint32_t at = type_params ? opt_or(type_params->at, NONE) : NONE;
        uint32_t resolved = parameter_member(solver, owner, type.name, at, 0);
        if (resolved != NONE && solver->types[resolved].kind == TYPE_DEPENDENT_MEMBER) {
            assert(!solver->active_trial || resolved >= solver->active_trial->ntypes);
            if (solver->types[resolved].as.dep.bound == MSF_SEMA_NO_NAME &&
                type.bound != MSF_SEMA_NO_NAME) {
                solver->types[resolved].as.dep.bound = type.bound;
            }
            if (solver->types[resolved].as.dep.assoc_protocol == MSF_SEMA_NO_NAME &&
                type.assoc_protocol != MSF_SEMA_NO_NAME) {
                solver->types[resolved].as.dep.assoc_protocol = type.assoc_protocol;
            }
            if (!solver->types[resolved].as.dep.assoc_decl && type.assoc_decl) {
                solver->types[resolved].as.dep.assoc_decl = type.assoc_decl;
            }
        }
        return resolved;
    }
    return solver->error_type;
}

static uint32_t instantiate_existential(
    Solver *solver,
    MsfSemaTy type,
    TypeParamMap *type_params,
    int depth
) {
    if (type.nargs == 0) {
        return make_existential(solver, NULL, 0, type.name);
    }

    U32Buf members = { 0 };
    if (!u32_buf_reserve(&members, type.nargs, &solver->out_of_memory)) {
        return solver->error_type;
    }
    for (uint32_t i = 0; i < type.nargs; i++) {
        MsfSemaTy part = solver->bind->out->tyargs[type.args + i];
        /* Keep protocol nominal members as TYPE_NOMINAL inside TYPE_EXISTENTIAL, expanding
         * protocol composition aliases (`Codable` -> `Decodable & Encodable`) when present. */
        uint32_t member_type = NONE;
        if (part.kind == MSF_SEMA_TY_NOMINAL && !part.nargs) {
            MsfSemaTy aliased = alias_target(solver->bind, part);
            if (aliased.kind == MSF_SEMA_TY_EXISTENTIAL) {
                member_type = instantiate_existential(solver, aliased, type_params, depth + 1);
            } else {
                member_type = make_type(solver, TYPE_NOMINAL, part.name, NULL, 0);
            }
        } else {
            member_type = instantiate_type(solver, part, type_params, depth + 1);
        }
        if (!u32_buf_push(&members, member_type, &solver->out_of_memory)) {
            u32_buf_free(&members);
            return solver->error_type;
        }
    }
    uint32_t made = make_existential(
        solver, u32_buf_cdata(&members), members.count, MSF_SEMA_NO_NAME
    );
    u32_buf_free(&members);
    return made;
}


/* ============================================================================
 * PUBLIC INSTANTIATION ENTRY POINTS
 * ============================================================================ */

uint32_t instantiate_part(Solver *solver, MsfSemaTy type, TypeParamMap *type_params, int depth) {
    if (type.kind == MSF_SEMA_TY_NOMINAL && !type.nargs && !type.top && type_params &&
        !type_named(solver->bind, type.name) && type.name != self_name(solver->bind)) {
        uint32_t mapped = map_parameter(solver, type_params, type.name, MSF_SEMA_NO_NAME);
        return type.written ? with_written(solver, mapped, type.written - 1) : mapped;
    }
    return instantiate_type(solver, type, type_params, depth);
}

uint32_t instantiate_type(Solver *solver, MsfSemaTy type, TypeParamMap *type_params, int depth) {
    uint32_t pack = (solver->rigid_callee && msf_sema_ty_is_pack_expansion(type))
                        ? NONE
                        : instantiate_pack(solver, type, type_params);
    if (pack != NONE) {
        return pack;
    }

    MsfSemaTy elem0 = type.nargs == 1 ? solver->bind->out->tyargs[type.args] : ty_none();
    bool single_pack_tuple = type.kind == MSF_SEMA_TY_TUPLE &&
                             !type.pack &&
                             type.nargs == 1 &&
                             (elem0.pack || msf_sema_ty_is_pack_expansion(elem0));
    MsfSemaTy peeled = msf_sema_ty_peel_optionals(solver->bind->out->tyargs, type, NULL, NULL);
    bool unknown_metatype = msf_sema_ty_is_metatype(peeled) && peeled.guess;
    if (depth > INSTANTIATE_MAX_DEPTH || !ty_is_resolved(type) ||
        (type.guess && !single_pack_tuple && !unknown_metatype &&
         !msf_sema_ty_is_pack_expansion(type))) {
        return solver->error_type;
    }

    uint32_t made = solver->error_type;
    switch (type.kind) {
    case MSF_SEMA_TY_OPTIONAL: {
        MsfSemaTy inner_ty = solver->bind->out->tyargs[type.args];
        uint32_t inner = instantiate_type(solver, inner_ty, type_params, depth + 1);
        made = make_optional(solver, inner);
        if (solver->types[made].kind == TYPE_OPTIONAL) {
            solver->types[made].as.optional.implicit = type.iuo;
            solver->types[made].as.optional.explicit_optional = type.explicit_optional;
        }
        break;
    }
    case MSF_SEMA_TY_METATYPE: {
        MsfSemaTy inner_ty = solver->bind->out->tyargs[type.args];
        uint32_t inner = NONE;
        if (unknown_metatype) {
            inner = solver->error_type;
        } else if (inner_ty.kind == MSF_SEMA_TY_NOMINAL && !inner_ty.nargs &&
                   declared_by_candidate(solver, type_params, inner_ty.name)) {
            inner = map_parameter(solver, type_params, inner_ty.name, inner_ty.bound);
        } else if (inner_ty.kind == MSF_SEMA_TY_NOMINAL && !inner_ty.nargs && !inner_ty.top &&
                   named_by_map(solver, inner_ty, type_params) == NONE &&
                   type_is_protocol(solver->bind, inner_ty.name)) {
            inner = make_type(solver, TYPE_NOMINAL, inner_ty.name, NULL, 0);
        } else {
            inner = instantiate_type(solver, inner_ty, type_params, depth + 1);
        }
        made = make_metatype(solver, inner, type.metatype_kind);
        break;
    }
    case MSF_SEMA_TY_TUPLE:
        made = instantiate_tuple(solver, type, type_params, depth);
        break;
    case MSF_SEMA_TY_FUNCTION:
        made = type.nargs ? instantiate_function(solver, type, type_params, depth)
                          : solver->error_type;
        break;
    case MSF_SEMA_TY_EXISTENTIAL:
        made = instantiate_existential(solver, type, type_params, depth);
        break;
    case MSF_SEMA_TY_OPAQUE: {
        MsfSemaTy inner_ty = solver->bind->out->tyargs[type.args];
        uint32_t constraint = instantiate_type(solver, inner_ty, type_params, depth + 1);
        OptIndex hidden_by = type.hidden_by ? opt_some(type.hidden_by - 1) : OPT_NONE;
        made = make_opaque(solver, constraint, hidden_by);
        break;
    }
    case MSF_SEMA_TY_PACK_EXPANSION: {
        MsfSemaTy pat_ty = solver->bind->out->tyargs[type.args];
        uint32_t pat = instantiate_type(solver, pat_ty, type_params, depth + 1);
        made = make_type(solver, TYPE_PACK_EXPANSION, MSF_SEMA_NO_NAME, &pat, 1);
        break;
    }
    case MSF_SEMA_TY_GENERIC_PARAM:
        made = instantiate_parameter(solver, type, type_params);
        break;
    case MSF_SEMA_TY_DYNAMIC_SELF:
        made = instantiate_dynamic_self(solver, type, type_params);
        break;
    case MSF_SEMA_TY_DEPENDENT_MEMBER:
        made = instantiate_dependent(solver, type, type_params, depth);
        break;
    case MSF_SEMA_TY_NOMINAL:
        made = instantiate_named(solver, type, type_params, depth);
        break;
    default:
        return solver->error_type;
    }

    if (type.written) {
        made = with_written(solver, made, type.written - 1);
    }
    return made;
}

uint32_t instantiate_written(Solver *solver, MsfSemaTy type, uint32_t at) {
    TypeParamMap rigid = written_at(at);
    uint32_t result = instantiate_type(solver, type, &rigid, 0);
    type_param_map_free(&rigid);
    return result;
}

/* ============================================================================
 * POST-BINDING PACK EXPANSION MATERIALIZATION
 * ============================================================================ */

bool is_concrete_pack_tuple(Solver *solver, uint32_t type) {
    type = follow_bindings(solver, type);
    const SolverType *st = &solver->types[type];
    if (st->kind != TYPE_TUPLE || !st->as.tuple.pack) {
        return false;
    }
    for (uint32_t i = 0; i < st->nargs; i++) {
        uint32_t elem = follow_bindings(solver, type_arg(solver, type, i));
        const SolverType *et = &solver->types[elem];
        if (et->kind == TYPE_PACK_EXPANSION ||
            (et->kind == TYPE_PARAMETER && et->as.param.pack) ||
            (et->kind == TYPE_VARIABLE && solver->vars[et->as.var.info].pack)) {
            return false;
        }
    }
    return true;
}

static bool concrete_expansion_count(Solver *solver, uint32_t type, uint32_t *count, int depth) {
    if (depth > INSTANTIATE_MAX_DEPTH) {
        return false;
    }
    type = follow_bindings(solver, type);
    const SolverType *st = &solver->types[type];
    if (st->kind == TYPE_VARIABLE) {
        return !solver->vars[st->as.var.info].pack;
    }
    if (st->kind == TYPE_PARAMETER) {
        return !st->as.param.pack;
    }
    if (st->kind == TYPE_PACK_EXPANSION) {
        return true;
    }
    if (st->kind == TYPE_TUPLE && st->as.tuple.pack) {
        if (!is_concrete_pack_tuple(solver, type)) {
            return false;
        }
        if (*count != NONE && *count != st->nargs) {
            return false;
        }
        *count = st->nargs;
        return true;
    }
    for (uint32_t i = 0; i < st->nargs; i++) {
        if (!concrete_expansion_count(solver, type_arg(solver, type, i), count, depth + 1)) {
            return false;
        }
    }
    return true;
}

static uint32_t clone_type_with_args(
    Solver *solver, uint32_t original, const uint32_t *args, uint32_t count, uint32_t name
) {
    SolverType saved = solver->types[original];
    uint32_t copy = make_type(solver, saved.kind, name, args, count);
    if (copy == solver->error_type) {
        return copy;
    }
    uint32_t copy_args = solver->types[copy].args;
    saved.args = copy_args;
    saved.nargs = count;
    saved.name = name;
    saved.written = OPT_NONE;
    solver->types[copy] = saved;
    return copy;
}

static uint32_t substitute_pack_element(Solver *solver, uint32_t type, uint32_t index, int depth) {
    if (depth > INSTANTIATE_MAX_DEPTH) {
        return type;
    }
    type = follow_bindings(solver, type);
    const SolverType *st = &solver->types[type];
    if (st->kind == TYPE_TUPLE && st->as.tuple.pack && index < st->nargs) {
        return type_arg(solver, type, index);
    }
    if (st->kind == TYPE_PACK_EXPANSION || !st->nargs) {
        return type;
    }

    uint32_t count = st->nargs;
    U32Buf args = { 0 };
    if (!u32_buf_reserve(&args, count, &solver->out_of_memory)) {
        return type;
    }
    uint32_t *arg_items = u32_buf_data(&args);
    bool changed = false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t orig = type_arg(solver, type, i);
        uint32_t sub = substitute_pack_element(solver, orig, index, depth + 1);
        arg_items[i] = sub;
        changed |= sub != orig;
    }
    uint32_t result = changed
                          ? clone_type_with_args(solver, type, arg_items, count, solver->types[type].name)
                          : type;
    u32_buf_free(&args);
    return result;
}

uint32_t materialize_packs(Solver *solver, uint32_t type, bool unwrap_top_pack, int depth) {
    if (depth > INSTANTIATE_MAX_DEPTH || type == NONE) {
        return type;
    }
    type = follow_bindings(solver, type);
    const SolverType *st = &solver->types[type];

    if (unwrap_top_pack && is_concrete_pack_tuple(solver, type)) {
        if (st->nargs == 1) {
            return materialize_packs(solver, type_arg(solver, type, 0), false, depth + 1);
        }
        if (st->nargs == 0) {
            return make_type(solver, TYPE_TUPLE, tuple_labels_name(solver->bind, NULL, 0), NULL, 0);
        }
        uint32_t count = st->nargs;
        U32Buf elems = { 0 };
        if (!u32_buf_reserve(&elems, count, &solver->out_of_memory)) {
            return type;
        }
        uint32_t *elem_items = u32_buf_data(&elems);
        for (uint32_t i = 0; i < count; i++) {
            elem_items[i] = materialize_packs(solver, type_arg(solver, type, i), false, depth + 1);
        }
        uint32_t made = make_type(
            solver, TYPE_TUPLE, tuple_label_names(solver->bind, NULL, count), elem_items, count
        );
        u32_buf_free(&elems);
        return made;
    }

    if (st->kind == TYPE_TUPLE && !st->as.tuple.pack && st->nargs) {
        uint32_t count = st->nargs;
        U32Buf elems = { 0 }, labels = { 0 };
        bool changed = false;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t elem = follow_bindings(solver, type_arg(solver, type, i));
            uint32_t exp_count = NONE;
            if (solver->types[elem].kind == TYPE_PACK_EXPANSION &&
                solver->types[elem].nargs == 1 &&
                concrete_expansion_count(solver, type_arg(solver, elem, 0), &exp_count, 0) &&
                exp_count != NONE) {
                uint32_t pat = type_arg(solver, elem, 0);
                changed = true;
                for (uint32_t k = 0; k < exp_count; k++) {
                    uint32_t item = substitute_pack_element(solver, pat, k, 0);
                    item = materialize_packs(solver, item, false, depth + 1);
                    if (!u32_buf_push(&elems, item, &solver->out_of_memory) ||
                        !u32_buf_push(&labels, MSF_SEMA_NO_NAME, &solver->out_of_memory)) {
                        u32_buf_free(&elems);
                        u32_buf_free(&labels);
                        return type;
                    }
                }
                continue;
            }
            uint32_t mat = materialize_packs(solver, elem, false, depth + 1);
            changed |= mat != elem;
            uint32_t label_len = 0;
            const uint8_t *label_text = tuple_label(solver->bind, &solver->types[type], i, &label_len);
            uint32_t label_id = MSF_SEMA_NO_NAME;
            if (label_text && label_len) {
                label_id = msf_names_add(solver->bind->names, label_text, label_len);
                if (label_id == UINT32_MAX) {
                    solver->bind->out->out_of_memory = true;
                    u32_buf_free(&elems);
                    u32_buf_free(&labels);
                    return type;
                }
            }
            if (!u32_buf_push(&elems, mat, &solver->out_of_memory) ||
                !u32_buf_push(&labels, label_id, &solver->out_of_memory)) {
                u32_buf_free(&elems);
                u32_buf_free(&labels);
                return type;
            }
        }
        uint32_t result = type;
        if (changed) {
            const uint32_t *elem_items = u32_buf_cdata(&elems);
            const uint32_t *label_items = u32_buf_cdata(&labels);
            if (elems.count == 1 && label_items[0] == MSF_SEMA_NO_NAME &&
                solver->types[follow_bindings(solver, elem_items[0])].kind != TYPE_PACK_EXPANSION) {
                result = elem_items[0];
            } else {
                uint32_t shape = tuple_label_names(solver->bind, label_items, elems.count);
                result = make_type(solver, TYPE_TUPLE, shape, elem_items, elems.count);
            }
        }
        u32_buf_free(&elems);
        u32_buf_free(&labels);
        return result;
    }

    if (st->kind == TYPE_NOMINAL && st->nargs) {
        uint32_t count = st->nargs;
        U32Buf args = { 0 };
        bool changed = false;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t arg = follow_bindings(solver, type_arg(solver, type, i));
            uint32_t exp_count = NONE;
            if (solver->types[arg].kind == TYPE_PACK_EXPANSION &&
                solver->types[arg].nargs == 1 &&
                concrete_expansion_count(solver, type_arg(solver, arg, 0), &exp_count, 0) &&
                exp_count != NONE) {
                uint32_t pat = type_arg(solver, arg, 0);
                changed = true;
                for (uint32_t k = 0; k < exp_count; k++) {
                    uint32_t item = substitute_pack_element(solver, pat, k, 0);
                    item = materialize_packs(solver, item, false, depth + 1);
                    if (!u32_buf_push(&args, item, &solver->out_of_memory)) {
                        u32_buf_free(&args);
                        return type;
                    }
                }
                continue;
            }
            uint32_t mat = materialize_packs(solver, arg, false, depth + 1);
            changed |= mat != arg;
            if (!u32_buf_push(&args, mat, &solver->out_of_memory)) {
                u32_buf_free(&args);
                return type;
            }
        }
        uint32_t result = changed
                              ? clone_type_with_args(
                                    solver, type, u32_buf_cdata(&args), args.count,
                                    solver->types[type].name
                                )
                              : type;
        u32_buf_free(&args);
        return result;
    }

    if (st->nargs && st->kind != TYPE_PACK_EXPANSION &&
        !(st->kind == TYPE_TUPLE && st->as.tuple.pack)) {
        uint32_t count = st->nargs;
        U32Buf args = { 0 };
        if (!u32_buf_reserve(&args, count, &solver->out_of_memory)) {
            return type;
        }
        uint32_t *arg_items = u32_buf_data(&args);
        bool changed = false;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t orig = type_arg(solver, type, i);
            uint32_t mat = materialize_packs(solver, orig, false, depth + 1);
            arg_items[i] = mat;
            changed |= mat != orig;
        }
        uint32_t result = changed
                              ? clone_type_with_args(
                                    solver, type, arg_items, count, solver->types[type].name
                                )
                              : type;
        u32_buf_free(&args);
        return result;
    }
    return type;
}

void note_hidden_by(Solver *solver, uint32_t type, uint32_t target) {
    uint32_t inner = type == NONE ? NONE : follow_bindings(solver, type);
    while (inner != NONE && solver->types[inner].kind == TYPE_OPTIONAL) {
        inner = follow_bindings(solver, type_arg(solver, inner, 0));
    }

    if (inner != NONE && solver->types[inner].kind == TYPE_OPAQUE && target != MSF_SEMA_OUTSIDE) {
        SOLVER_SET_TYPE_OPT(solver, inner, as.opaque.hidden_by, opt_some(target));
    }
}
