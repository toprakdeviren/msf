/*
 * handles.c
 *
 * Post-lookup public handle materialization (`keep_handles`, `keep_type_decls`, `keep_scopes`).
 *
 * Runs at the end of Pass 2 while the sealed module universe (`bind->universe`) is still open:
 *   - `keep_handles`: matches file-local top-level and member declarations to their `MsfModule`
 *     table indices (`MsfDecl.entry`, `out->own_tops`, `out->own_members`), populates
 *     `out->place_decls`, and back-fills `MsfSemaDecision.chosen` handles.
 *   - `keep_type_decls`: resolves extension targets (`MsfSemaType.target`) and builds the sorted
 *     `out->type_decls` index for every nominal type and type alias referenced in `MsfSemaResult`.
 *   - `keep_scopes`: builds the sorted `(scope, name) -> decl` type-parameter table
 *     (`out->param_decls`) and, under `MSF_SEMA_DECISIONS`, per-node lexical scopes
 *     (`out->node_scopes`).
 */

#include "../internal.h"
#include "../typing.h"


/* ============================================================
 * DECLARATION AND PLACE HANDLES (keep_handles)
 * ============================================================ */

static bool is_kept_by_module(const MsfDecl *decl) {
    return !decl->implicit || decl->twin;
}


/*
 * Matches the current file's top-level declarations against `own_module->top` in declaration
 * order. Returns NULL if the module was sealed from different source text or on OOM.
 */
static uint32_t *match_top_entries(
    Bind *bind,
    const MsfModule *own_module,
    uint32_t *first_out,
    uint32_t *count_out
) {
    const MsfSemaResult *out = bind->out;

    uint32_t start = 0;
    while (start < own_module->top.n &&
           own_module->places.v[own_module->top.v[start].place].file != bind->file) {
        start++;
    }

    uint32_t end = start;
    while (end < own_module->top.n &&
           own_module->places.v[own_module->top.v[end].place].file == bind->file) {
        end++;
    }

    *first_out = start;
    *count_out = end - start;

    uint32_t *decls = new_array((end - start) + 1, sizeof *decls);
    if (decls == NULL) {
        bind->out->out_of_memory = true;
        return NULL;
    }

    uint32_t cursor = start;
    for (size_t d = 0; d < out->ndecls; d++) {
        const MsfDecl *decl = &out->decls[d];
        if (decl->scope != 0 || !is_kept_by_module(decl)) {
            continue;
        }

        uint32_t length = 0;
        uint32_t own_length = 0;
        const uint8_t *text = msf_names_text(bind->names, decl->name, &length);
        const uint8_t *own_text = cursor < end
            ? msf_names_text(&own_module->names, own_module->top.v[cursor].name, &own_length)
            : NULL;

        if (own_text == NULL || !same_bytes(text, length, own_text, own_length)) {
            free(decls);
            return NULL;
        }
        decls[cursor++ - start] = (uint32_t)d;
    }

    if (cursor != end) {
        free(decls);
        return NULL;
    }

    return decls;
}


static uint32_t find_own_entry_decl(
    const Bind *bind,
    const uint32_t *tops,
    uint32_t first,
    uint32_t count,
    uint32_t from,
    uint32_t index
) {
    if (from == FROM_TOP) {
        return (tops != NULL && index - first < count) ? tops[index - first] : UINT32_MAX;
    }
    if (from == FROM_MEMBER &&
        bind->own_types != UINT32_MAX &&
        index - bind->own_members < bind->nown_members) {
        return bind->own_decl[index - bind->own_members];
    }
    return UINT32_MAX;
}


static bool copy_entry_slice(
    MsfSemaEntries *entries,
    uint32_t first,
    uint32_t count,
    const uint32_t *decls
) {
    entries->first = first;
    entries->count = count;
    entries->decls = count != 0 ? new_array(count, sizeof *entries->decls) : NULL;

    if (count != 0 && entries->decls == NULL) {
        return false;
    }
    if (count != 0) {
        memcpy(entries->decls, decls, count * sizeof *decls);
    }
    return true;
}


bool keep_handles(Bind *bind) {
    MsfSemaResult *out = bind->out;
    const MsfModule *own_module = bind->universe[0];
    bool bound_alone = bind->module == NULL;

    uint32_t first = 0;
    uint32_t count = 0;
    uint32_t *tops = match_top_entries(bind, own_module, &first, &count);
    if (tops == NULL && out->out_of_memory) {
        return false;
    }

    bool matched = tops != NULL && bind->own_types != UINT32_MAX;
    out->own_unmatched = !bound_alone && !matched;

    bool ok = true;
    if (!bound_alone && matched) {
        for (uint32_t k = 0; k < count; k++) {
            out->decls[tops[k]].entry_where = MSF_DECL_TOP;
            out->decls[tops[k]].entry = first + k;
        }
        for (uint32_t k = 0; k < bind->nown_members; k++) {
            out->decls[bind->own_decl[k]].entry_where = MSF_DECL_MEMBER;
            out->decls[bind->own_decl[k]].entry = bind->own_members + k;
        }
        ok = copy_entry_slice(&out->own_tops, first, count, tops) &&
             copy_entry_slice(
                 &out->own_members,
                 bind->own_members,
                 bind->nown_members,
                 bind->own_decl
             );
    }

    out->place_decls = out->nplaces != 0
        ? new_array(out->nplaces, sizeof *out->place_decls)
        : NULL;
    ok = ok && (out->nplaces == 0 || out->place_decls != NULL);

    for (size_t i = 0; ok && i < out->nplaces; i++) {
        const PlaceFrom *from = &bind->place_from.v[i];
        MsfDeclId id = {
            .module = bind->universe[from->module],
            .index = from->index
        };

        if (from->from == FROM_MODULE) {
            id.where = MSF_DECL_MODULE;
            id.index = 0;
        } else {
            id.where = from->from == FROM_TOP ? MSF_DECL_TOP : MSF_DECL_MEMBER;
        }

        if (from->module == 0 && bound_alone) {
            uint32_t decl_idx = find_own_entry_decl(
                bind,
                tops,
                first,
                count,
                from->from,
                from->index
            );
            id = decl_idx == UINT32_MAX
                ? (MsfDeclId) { 0 }
                : (MsfDeclId) {
                    .file = bind->file,
                    .index = decl_idx,
                    .where = MSF_DECL_FILE
                };
        }

        out->place_decls[i] = id;
    }

    free(tops);

    for (size_t i = 0; ok && i < out->ndecisions; i++) {
        MsfSemaDecision *decision = &out->decisions[i];
        bool uses_target_handle =
            decision->target_kind == MSF_SEMA_TARGET_DECL ||
            decision->target_kind == MSF_SEMA_TARGET_PLACE;

        if (uses_target_handle && decision->chosen.where == MSF_DECL_NONE) {
            decision->chosen = msf_sema_target_decl(out, decision->target);
        }
    }

    if (!ok) {
        out->out_of_memory = true;
    }
    return ok;
}


/* ============================================================
 * NOMINAL TYPE AND ALIAS DECLARATIONS (keep_type_decls)
 * ============================================================ */

static bool is_nominal_ty(MsfSemaTy type) {
    return !type.calls &&
           type.name != MSF_SEMA_NO_NAME &&
           (type.kind == MSF_SEMA_TY_NOMINAL ||
            (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs <= 1));
}


static int compare_u32_ids(const void *left, const void *right) {
    uint32_t a = *(const uint32_t *)left;
    uint32_t b = *(const uint32_t *)right;
    return a < b ? -1 : (a > b ? 1 : 0);
}


static MsfSemaTypeDecl make_universe_type_decl(
    const Bind *bind,
    uint32_t name,
    size_t module_index,
    uint32_t type_index
) {
    const MsfModule *module = bind->universe[module_index];
    MsfSemaTypeDecl found = {
        .name = name,
        .status = MSF_SEMA_TYPE_DECLARED,
        .module = module,
        .type = type_index
    };

    if (module == bind->alone) {
        found.module = NULL;
        uint32_t decl_idx = type_index < bind->out->ntypes
            ? bind->out->types[type_index].decl
            : UINT32_MAX;
        if (decl_idx != UINT32_MAX) {
            found.decl = (MsfDeclId) {
                .file = bind->file,
                .index = decl_idx,
                .where = MSF_DECL_FILE
            };
        }
        return found;
    }

    const ModuleType *mod_type = &module->types.v[type_index];
    if (mod_type->decl_where != MSF_DECL_NONE) {
        found.decl = (MsfDeclId) {
            .module = module,
            .index = mod_type->decl,
            .where = mod_type->decl_where
        };
    }
    return found;
}


static MsfSemaTy filter_concrete_alias_target(Bind *bind, MsfSemaTy type) {
    if (ty_is_resolved(type) && !type.guess && !has_parameter(bind, type, 0)) {
        return type;
    }
    return ty_none();
}


static MsfSemaTy read_file_alias_target(Bind *bind, const MsfSemaTypeAlias *alias) {
    if (alias->plain) {
        return upgrade_protocol_value(bind, ty_nominal(alias->type));
    }
    if (alias->node == UINT32_MAX || bind->decl_chains == NULL) {
        return ty_none();
    }
    return filter_concrete_alias_target(bind, type_node_ty(bind, bind->decl_chains, alias->node, 1));
}


static MsfSemaTy read_module_alias_target(
    Bind *bind,
    const MsfModule *module,
    const ModuleDecl *decl
) {
    if (decl->aliased != MSF_SEMA_NO_NAME) {
        uint32_t name = msf_names_add_from(bind->names, &module->names, decl->aliased);
        if (name == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return ty_none();
        }
        return upgrade_protocol_value(bind, ty_nominal(name));
    }

    MsfSemaTy imported = module_decl_written(module, decl);
    if (!import_ty(bind, module, &imported, 0)) {
        return ty_none();
    }
    return filter_concrete_alias_target(bind, imported);
}


static bool find_file_alias(
    Bind *bind,
    bool nested,
    uint32_t owner,
    uint32_t inner,
    MsfSemaTypeDecl *out
) {
    const MsfSemaResult *result = bind->out;
    const MsfSemaTypeAlias *matched = NULL;
    uint32_t entry_count = 0;

    for (size_t i = 0; i < result->naliases; i++) {
        const MsfSemaTypeAlias *alias = &result->aliases[i];
        if (alias->nested != nested ||
            alias->name != inner ||
            (nested && alias->owner != owner)) {
            continue;
        }
        if (matched != NULL && alias->token != matched->token) {
            out->status = MSF_SEMA_TYPE_SEVERAL;
            out->count = 2;
            return true;
        }
        matched = alias;
        entry_count++;
    }

    if (matched == NULL) {
        return false;
    }

    out->status = MSF_SEMA_TYPE_ALIAS;
    int32_t decl_idx = alias_decl_index(result, matched->token, inner);
    if (decl_idx >= 0) {
        out->decl = msf_sema_file_decl(result, (uint32_t)decl_idx);
    }
    if (entry_count == 1) {
        out->aliased = read_file_alias_target(bind, matched);
    }
    return true;
}


static MsfSemaTypeDecl resolve_nested_alias_type(Bind *bind, uint32_t name) {
    MsfSemaTypeDecl found = {
        .name = name,
        .status = MSF_SEMA_TYPE_UNKNOWN,
        .aliased = ty_none()
    };

    uint32_t outer = 0;
    uint32_t inner = 0;
    if (!split_dotted_name(bind, name, &outer, &inner)) {
        return found;
    }
    if (find_file_alias(bind, true, outer, inner, &found)) {
        return found;
    }

    const MsfModule *matched_module = NULL;
    int32_t matched_index = -1;
    uint32_t count = 0;

    for (size_t mod_idx = 0;
         mod_idx < bind->nuniverse && !(mod_idx == 1 && count != 0);
         mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_outer = module == bind->alone ? UINT32_MAX : in_module(bind, mod_idx, outer);
        uint32_t mod_inner = module == bind->alone ? UINT32_MAX : in_module(bind, mod_idx, inner);
        if (mod_outer == UINT32_MAX || mod_inner == UINT32_MAX) {
            continue;
        }

        for (int32_t t = chain(&module->types_by_name, mod_outer);
             t >= 0;
             t = module->types_by_name.next[t]) {
            for (int32_t d = chain(&module->members_by_type, chain_key((uint32_t)t, mod_inner));
                 d >= 0;
                 d = module->members_by_type.next[d]) {
                const ModuleDecl *decl = &module->members.v[d];
                if (!decl->parameter &&
                    (decl->aliased != MSF_SEMA_NO_NAME || decl->written_ty != 0)) {
                    count++;
                    matched_module = module;
                    matched_index = d;
                }
            }
        }
    }

    if (count > 1) {
        found.status = MSF_SEMA_TYPE_SEVERAL;
        found.count = count;
    } else if (count == 1) {
        found.status = MSF_SEMA_TYPE_ALIAS;
        found.decl = (MsfDeclId) {
            .module = matched_module,
            .index = (uint32_t)matched_index,
            .where = MSF_DECL_MEMBER
        };
        found.aliased = read_module_alias_target(
            bind,
            matched_module,
            &matched_module->members.v[matched_index]
        );
    }

    return found;
}


static MsfSemaTypeDecl resolve_alias_type(Bind *bind, uint32_t name) {
    MsfSemaTypeDecl found = {
        .name = name,
        .status = MSF_SEMA_TYPE_UNKNOWN,
        .aliased = ty_none()
    };

    if (find_file_alias(bind, false, MSF_SEMA_NO_NAME, name, &found)) {
        return found;
    }

    const MsfModule *matched_module = NULL;
    int32_t matched_index = -1;
    uint32_t count = 0;

    for (size_t mod_idx = 0;
         mod_idx < bind->nuniverse && !(mod_idx == 1 && count != 0);
         mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = module == bind->alone ? UINT32_MAX : in_module(bind, mod_idx, name);

        for (int32_t d = mod_name == UINT32_MAX ? -1 : chain(&module->top_by_name, mod_name);
             d >= 0;
             d = module->top_by_name.next[d]) {
            const ModuleDecl *decl = &module->top.v[d];
            if (decl->aliased != MSF_SEMA_NO_NAME || decl->written_ty != 0) {
                count++;
                matched_module = module;
                matched_index = d;
            }
        }
    }

    if (count > 1) {
        found.status = MSF_SEMA_TYPE_SEVERAL;
        found.count = count;
    } else if (count == 1) {
        found.status = MSF_SEMA_TYPE_ALIAS;
        found.decl = (MsfDeclId) {
            .module = matched_module,
            .index = (uint32_t)matched_index,
            .where = MSF_DECL_TOP
        };
        found.aliased = read_module_alias_target(
            bind,
            matched_module,
            &matched_module->top.v[matched_index]
        );
    }

    if (found.status == MSF_SEMA_TYPE_UNKNOWN) {
        found = resolve_nested_alias_type(bind, name);
    }

    return found;
}


MsfSemaTy nested_function_alias(Bind *bind, uint32_t name) {
    MsfSemaTypeDecl td = resolve_nested_alias_type(bind, name);
    if (td.status == MSF_SEMA_TYPE_ALIAS && td.aliased.kind == MSF_SEMA_TY_FUNCTION) {
        return td.aliased;
    }
    return ty_none();
}


static MsfSemaTypeDecl resolve_type_at_depth(Bind *bind, uint32_t name, int depth) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);

    uint8_t copy[256];
    MsfSemaTypeDecl none = {
        .name = name,
        .status = MSF_SEMA_TYPE_UNKNOWN
    };
    if (text == NULL || length > sizeof copy || depth > 8) {
        return none;
    }
    memcpy(copy, text, length);

    QueuedType hits[8];
    uint32_t hit_count = types_seen(bind, copy, length, hits, 8);
    if (hit_count == 1) {
        return make_universe_type_decl(bind, name, hits[0].module, hits[0].type);
    }

    if (hit_count == 2 && hits[0].module == hits[1].module) {
        const MsfModule *module = bind->universe[hits[0].module];
        const ModuleType *first_type = &module->types.v[hits[0].type];
        const ModuleType *second_type = &module->types.v[hits[1].type];

        if (first_type->nested &&
            second_type->nested &&
            first_type->file == second_type->file &&
            first_type->kind == second_type->kind &&
            first_type->nmembers == second_type->nmembers &&
            first_type->nconditions == 0 &&
            second_type->nconditions == 0) {
            uint32_t chosen = hits[0].type < hits[1].type ? hits[0].type : hits[1].type;
            return make_universe_type_decl(bind, name, hits[0].module, chosen);
        }
    }

    if (hit_count > 1) {
        MsfSemaTypeDecl several = none;
        several.status = MSF_SEMA_TYPE_SEVERAL;
        several.count = hit_count;
        return several;
    }

    const FileTypes *local_types = file_types(bind);
    MsfSemaTypeDecl found = none;
    for (int32_t t = local_types != NULL ? chain(&local_types->by_name, name) : -1;
         t >= 0;
         t = local_types->by_name.next[t]) {
        const MsfSemaType *type = &bind->out->types[t];
        if (type->extends) {
            continue;
        }
        if (found.status == MSF_SEMA_TYPE_DECLARED) {
            found.status = MSF_SEMA_TYPE_SEVERAL;
            found.count = 2;
            found.decl = (MsfDeclId) { 0 };
            break;
        }
        found.status = MSF_SEMA_TYPE_DECLARED;
        found.type = (uint32_t)t;
        if (type->decl != UINT32_MAX) {
            found.decl = msf_sema_file_decl(bind->out, type->decl);
        }
    }

    if (found.status == MSF_SEMA_TYPE_UNKNOWN) {
        found = resolve_alias_type(bind, name);
    }

    if (found.status == MSF_SEMA_TYPE_UNKNOWN) {
        const uint8_t *dot = memchr(copy, '.', length);
        if (dot != NULL && dot > copy && (size_t)(dot - copy) + 1 < length) {
            uint32_t head = msf_names_add(bind->names, copy, (uint32_t)(dot - copy));
            uint32_t rest = msf_names_add(
                bind->names,
                dot + 1,
                (uint32_t)(length - (size_t)(dot - copy) - 1)
            );

            if (head != UINT32_MAX && rest != UINT32_MAX) {
                uint32_t target_head = aliased_type_name(bind, head);
                if (target_head == head) {
                    MsfSemaTypeDecl head_decl = resolve_alias_type(bind, head);
                    bool single_nominal_target =
                        head_decl.status == MSF_SEMA_TYPE_ALIAS &&
                        ((head_decl.aliased.kind == MSF_SEMA_TY_NOMINAL &&
                          head_decl.aliased.nargs == 0) ||
                         (head_decl.aliased.kind == MSF_SEMA_TY_EXISTENTIAL &&
                          head_decl.aliased.nargs == 1));
                    if (single_nominal_target) {
                        target_head = head_decl.aliased.name;
                    }
                }
                if (target_head != MSF_SEMA_NO_NAME && target_head != head) {
                    uint32_t qualified = dotted_name(bind, target_head, rest);
                    if (qualified != MSF_SEMA_NO_NAME && qualified != name) {
                        found = resolve_type_at_depth(bind, qualified, depth + 1);
                        found.name = name;
                    }
                }
            }
        }
    }

    if (found.status == MSF_SEMA_TYPE_UNKNOWN && spelled_in(bind, bind->rules->tops, name)) {
        found.status = MSF_SEMA_TYPE_BUILTIN;
    }

    return found;
}


static MsfSemaTypeDecl resolve_type_decl(Bind *bind, uint32_t name) {
    return resolve_type_at_depth(bind, name, 0);
}


static void collect_live_ty_names(
    const MsfSemaResult *out,
    U32Buf *buf,
    bool *oom,
    MsfSemaTy type,
    int depth
) {
    if (depth > TYPE_DEPTH || *oom || type.kind == MSF_SEMA_TY_NONE) {
        return;
    }

    if (is_nominal_ty(type)) {
        u32_buf_push(buf, type.name, oom);
    }
    if (!type.calls && type.written != 0) {
        uint32_t written_name = type.written - 1;
        if (written_name != MSF_SEMA_NO_NAME) {
            u32_buf_push(buf, written_name, oom);
        }
    }

    for (uint32_t i = 0; i < type.nargs && !*oom && out->tyargs != NULL; i++) {
        collect_live_ty_names(out, buf, oom, out->tyargs[type.args + i], depth + 1);
    }
}


static size_t collect_distinct_nominal_names(const MsfSemaResult *out, uint32_t **names_out) {
    U32Buf buf = { 0 };
    bool oom = false;

    for (size_t i = 0; i < out->ndecls && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->decls[i].type, 0);
    }
    for (size_t i = 0; i < out->nsigs && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->sigs[i].type, 0);
    }
    for (size_t i = 0; i < out->naliases && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->aliases[i].written, 0);
    }
    for (size_t i = 0; i < out->nassoc_defaults && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->assoc_defaults[i].type, 0);
    }
    for (size_t i = 0; i < out->nequates && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->equates[i].left, 0);
        collect_live_ty_names(out, &buf, &oom, out->equates[i].right, 0);
    }
    for (size_t i = 0; out->expr_tys != NULL && i < out->nexpr_tys && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->expr_tys[i], 0);
    }
    for (size_t i = 0; i < out->nthrown_tys && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->thrown_tys[i].type, 0);
    }
    for (size_t i = 0; out->decl_tys != NULL && i < out->ndecls && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->decl_tys[i], 0);
    }
    for (size_t i = 0; i < out->ndecisions && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->decisions[i].type, 0);
    }
    for (size_t i = 0; i < out->nsubstitutions && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->substitutions[i].type, 0);
    }
    for (size_t i = 0; i < out->ncall_params && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->call_params[i].type, 0);
    }
    for (size_t i = 0; i < out->nconversions && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->conversions[i].have, 0);
        collect_live_ty_names(out, &buf, &oom, out->conversions[i].want, 0);
    }
    for (size_t i = 0; i < out->nassoc_bindings && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->assoc_bindings[i].type, 0);
    }
    for (size_t i = 0; i < out->nliterals && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->literals[i].interpolation, 0);
    }
    for (size_t i = 0; i < out->nopaques && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->opaques[i].underlying, 0);
    }
    for (size_t i = 0; i < out->nwrappers && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->wrappers[i].wrapper, 0);
        collect_live_ty_names(out, &buf, &oom, out->wrappers[i].projected, 0);
    }
    for (size_t i = 0; i < out->ntests && !oom; i++) {
        collect_live_ty_names(out, &buf, &oom, out->tests[i].subject, 0);
        collect_live_ty_names(out, &buf, &oom, out->tests[i].type, 0);
    }

    if (oom) {
        u32_buf_free(&buf);
        *names_out = NULL;
        return 0;
    }

    *names_out = new_array(buf.count + 1, sizeof **names_out);
    if (*names_out == NULL) {
        u32_buf_free(&buf);
        return 0;
    }

    if (buf.count != 0) {
        memcpy(*names_out, u32_buf_cdata(&buf), buf.count * sizeof **names_out);
    }
    size_t count = buf.count;
    u32_buf_free(&buf);

    qsort(*names_out, count, sizeof **names_out, compare_u32_ids);

    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        if (kept == 0 || (*names_out)[kept - 1] != (*names_out)[i]) {
            (*names_out)[kept++] = (*names_out)[i];
        }
    }
    return kept;
}


static void backfill_implicit_initializer_decls(MsfSemaResult *out) {
    for (size_t i = 0; i < out->ndecisions; i++) {
        MsfSemaDecision *decision = &out->decisions[i];
        if (!decision->initializer || decision->chosen.where != MSF_DECL_NONE) {
            continue;
        }
        MsfSemaTypeDecl type_decl = msf_sema_ty_decl(out, decision->type);
        if (type_decl.status == MSF_SEMA_TYPE_DECLARED) {
            decision->chosen = type_decl.decl;
        }
    }
}


typedef struct {
    MsfSemaTypeDecl *v;
    size_t n;
    size_t cap;
    size_t sorted;
    bool out_of_memory;
} TypeDecls;


static bool has_recorded_type_decl(const TypeDecls *kept, uint32_t name) {
    size_t low = 0;
    size_t high = kept->sorted;

    while (low < high) {
        size_t mid = (low + high) / 2;
        if (kept->v[mid].name < name) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    if (low < kept->sorted && kept->v[low].name == name) {
        return true;
    }
    for (size_t i = kept->sorted; i < kept->n; i++) {
        if (kept->v[i].name == name) {
            return true;
        }
    }
    return false;
}


static void record_alias_target_names(
    Bind *bind,
    TypeDecls *kept,
    MsfSemaTy type,
    int depth
) {
    if (depth > TYPE_DEPTH) {
        return;
    }

    if (is_nominal_ty(type) &&
        type.name != self_name(bind) &&
        !has_recorded_type_decl(kept, type.name)) {
        MsfSemaTypeDecl found = resolve_type_decl(bind, type.name);
        PUSH(kept, kept->v, kept->n, kept->cap, found);
    }

    for (uint32_t i = 0; i < type.nargs && !kept->out_of_memory; i++) {
        record_alias_target_names(bind, kept, bind->out->tyargs[type.args + i], depth + 1);
    }
}


static int compare_type_decls_by_name(const void *left, const void *right) {
    uint32_t a = ((const MsfSemaTypeDecl *)left)->name;
    uint32_t b = ((const MsfSemaTypeDecl *)right)->name;
    return a < b ? -1 : (a > b ? 1 : 0);
}


static MsfDeclId resolve_extension_target(Bind *bind, size_t type_index) {
    const MsfSemaType *type = &bind->out->types[type_index];
    if (!type->extends) {
        return (MsfDeclId) { 0 };
    }

    uint32_t name = type->name;
    if (type_index < bind->type_kept.n && bind->type_kept.v[type_index].node < bind->tree->nnodes) {
        const MsfParserNode *ext_node = node(bind, bind->type_kept.v[type_index].node);
        int32_t mrule = msf_sema_chain_first(&bind->rules->by_members, ext_node->kind);
        uint32_t name_node = mrule >= 0
            ? kid_in(bind, ext_node, bind->rules->members[mrule].name)
            : UINT32_MAX;

        uint32_t leaves[8];
        uint32_t nleaves = name_leaves(bind, name_node, leaves, 8);
        if (nleaves >= 2) {
            const MsfLexerToken *first_tok = &bind->tokens[node(bind, leaves[0])->first];
            int32_t mod_idx = universe_named(bind, bind->src + first_tok->pos, first_tok->len);
            if (mod_idx >= 0) {
                const MsfModule *module = bind->universe[mod_idx];
                uint32_t tlen = 0;
                const uint8_t *ttext = msf_names_text(bind->names, type->name, &tlen);
                uint32_t in_mod = ttext != NULL
                    ? msf_names_find(&module->names, ttext, tlen)
                    : UINT32_MAX;

                uint32_t found_type = UINT32_MAX;
                uint32_t hit_count = 0;
                for (int32_t mt = in_mod == UINT32_MAX ? -1 : chain(&module->types_by_name, in_mod);
                     mt >= 0;
                     mt = module->types_by_name.next[mt]) {
                    if (!module->types.v[mt].extends) {
                        found_type = (uint32_t)mt;
                        hit_count++;
                    }
                }
                if (hit_count == 1) {
                    return make_universe_type_decl(bind, type->name, (size_t)mod_idx, found_type).decl;
                }
            }
        }
    }

    for (int depth = 0; depth < 8; depth++) {
        MsfSemaTypeDecl found = resolve_type_decl(bind, name);
        if (found.status == MSF_SEMA_TYPE_DECLARED) {
            return found.decl;
        }

        bool single_nominal_alias =
            found.status == MSF_SEMA_TYPE_ALIAS &&
            ((found.aliased.kind == MSF_SEMA_TY_NOMINAL && found.aliased.nargs == 0) ||
             (found.aliased.kind == MSF_SEMA_TY_EXISTENTIAL && found.aliased.nargs == 1)) &&
            found.aliased.name != name;

        if (single_nominal_alias) {
            name = found.aliased.name;
            continue;
        }
        break;
    }

    return (MsfDeclId) { 0 };
}


bool keep_type_decls(Bind *bind) {
    MsfSemaResult *out = bind->out;

    for (size_t t = 0; t < out->ntypes; t++) {
        if (out->types[t].extends) {
            out->types[t].target = resolve_extension_target(bind, t);
        }
    }

    uint32_t *names = NULL;
    size_t count = collect_distinct_nominal_names(out, &names);
    if (names == NULL) {
        out->out_of_memory = true;
        return false;
    }

    TypeDecls kept = { 0 };
    MAKE_ROOM_FOR(&kept, kept.v, kept.n, kept.cap, count);

    for (size_t i = 0; i < count && !kept.out_of_memory; i++) {
        if (names[i] != self_name(bind)) {
            MsfSemaTypeDecl resolved = resolve_type_decl(bind, names[i]);
            PUSH(&kept, kept.v, kept.n, kept.cap, resolved);
        }
    }
    free(names);

    kept.sorted = kept.n;
    for (size_t i = 0; i < kept.n && !kept.out_of_memory; i++) {
        if (kept.v[i].status == MSF_SEMA_TYPE_ALIAS) {
            record_alias_target_names(bind, &kept, kept.v[i].aliased, 0);
        }
    }

    if (kept.out_of_memory) {
        free(kept.v);
        out->out_of_memory = true;
        return false;
    }

    if (kept.n > kept.sorted) {
        qsort(kept.v, kept.n, sizeof *kept.v, compare_type_decls_by_name);
    }

    out->type_decls = kept.v;
    out->ntype_decls = kept.n;
    backfill_implicit_initializer_decls(out);
    return !out->out_of_memory;
}


/* ============================================================
 * TYPE PARAMETERS AND NODE SCOPES (keep_scopes)
 * ============================================================ */

static int compare_param_decls(const void *left, const void *right) {
    const MsfSemaParamDecl *a = left;
    const MsfSemaParamDecl *b = right;

    if (a->scope != b->scope) {
        return a->scope < b->scope ? -1 : 1;
    }
    if (a->name != b->name) {
        return a->name < b->name ? -1 : 1;
    }
    return a->decl < b->decl ? -1 : (a->decl > b->decl ? 1 : 0);
}


bool keep_scopes(Bind *bind) {
    MsfSemaResult *out = bind->out;

    size_t param_count = 0;
    for (size_t d = 0; d < out->ndecls; d++) {
        if (out->decls[d].parameter) {
            param_count++;
        }
    }

    out->param_decls = param_count != 0
        ? new_array(param_count, sizeof *out->param_decls)
        : NULL;
    if (param_count != 0 && out->param_decls == NULL) {
        return false;
    }

    for (size_t d = 0; d < out->ndecls; d++) {
        if (out->decls[d].parameter) {
            out->param_decls[out->nparam_decls++] = (MsfSemaParamDecl) {
                .scope = out->decls[d].scope,
                .name = out->decls[d].name,
                .decl = (uint32_t)d
            };
        }
    }
    qsort(out->param_decls, out->nparam_decls, sizeof *out->param_decls, compare_param_decls);

    if (!bind->decisions) {
        return true;
    }

    size_t node_count = bind->tree->nnodes;
    out->node_scopes = new_array(node_count + 1, sizeof *out->node_scopes);
    if (out->node_scopes == NULL) {
        return false;
    }
    out->tree_nodes = node_count;

    for (size_t id = 0; id < node_count; id++) {
        out->node_scopes[id] = UINT32_MAX;
    }

    for (size_t id = 0; id < node_count; id++) {
        uint32_t ancestor = (uint32_t)id;
        uint32_t depth = 0;

        while (ancestor != UINT32_MAX &&
               bind->opened[ancestor] < 0 &&
               out->node_scopes[ancestor] == UINT32_MAX &&
               depth++ < node_count) {
            ancestor = bind->parent[ancestor];
        }

        uint32_t scope = ancestor == UINT32_MAX
            ? 0
            : (bind->opened[ancestor] >= 0
                ? (uint32_t)bind->opened[ancestor]
                : out->node_scopes[ancestor]);

        for (uint32_t cur = (uint32_t)id;
             cur != ancestor && cur != UINT32_MAX;
             cur = bind->parent[cur]) {
            out->node_scopes[cur] = scope;
        }
        if (ancestor != UINT32_MAX) {
            out->node_scopes[ancestor] = bind->opened[ancestor] >= 0
                ? (uint32_t)bind->opened[ancestor]
                : scope;
        }
    }

    return true;
}
