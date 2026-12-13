/*
 * module.c
 *
 * Cross-file and cross-module symbol table (`MsfModule`: `msf_module_new`, `msf_module_add`,
 * `msf_module_seal`, `msf_module_free`).
 *
 * Ownership and invariants:
 *   - Copies each file's top-level declarations, nominal/extension `ModuleType` records, members,
 *     type aliases, `where` conditions/equations, and structural `MsfSemaTy` trees into the
 *     module's own string (`module->names`) and type-argument (`module->tyargs`) arenas so
 *     individual file `MsfSemaResult`s can be freed or solved independently.
 *   - Once `msf_module_seal` builds the hash chains (`top_by_name`, `types_by_name`,
 *     `members_by_type`, `members_by_name`, `aliases_by_name`, `nested_by_last`,
 *     `aliases_by_type`), the module is immutable and safe for concurrent Pass-2 reads across
 *     worker threads.
 */

#include "../internal.h"


/* ============================================================
 * MODULE LIFECYCLE AND METADATA
 * ============================================================ */

static void free_sealed_chains(MsfModule *module) {
    Chains *all_chains[] = {
        &module->top_by_name,
        &module->types_by_name,
        &module->members_by_type,
        &module->aliases_by_name,
        &module->members_by_name,
        &module->nested_by_last,
        &module->aliases_by_type
    };

    for (size_t i = 0; i < sizeof all_chains / sizeof *all_chains; i++) {
        chains_free(all_chains[i]);
    }
    module->sealed = false;
}


bool msf_module_named(MsfModule *module, const char *name, uint32_t file) {
    free(module->name);
    size_t length = strlen(name) + 1;
    module->name = malloc(length);
    if (module->name != NULL) {
        memcpy(module->name, name, length);
    }
    module->name_file = file;
    return module->name != NULL;
}


void msf_module_foreign(MsfModule *module) {
    module->foreign = true;
}


void msf_module_source(MsfModule *module) {
    module->source = true;
}


bool msf_module_export(MsfModule *module, const MsfModule *other) {
    for (size_t i = 0; i < module->exports.n; i++) {
        if (module->exports.v[i] == other) {
            return true;
        }
    }

    VEC_APPEND(module, module->exports, other);
    return true;
}


bool msf_module_import(MsfModule *module, const char *name, uint8_t how) {
    uint32_t id = msf_names_add(&module->names, (const uint8_t *)name, (uint32_t)strlen(name));
    if (id == UINT32_MAX) {
        return false;
    }

    MsfModuleImport imported = { id, how };
    VEC_APPEND(module, module->imports, imported);
    return true;
}


MsfModule *msf_module_new(void) {
    MsfModule *module = calloc(1, sizeof *module);
    if (module != NULL) {
        msf_names_init(&module->names);
    }
    return module;
}


void msf_module_free(MsfModule *module) {
    if (module == NULL) {
        return;
    }

    msf_names_free(&module->names);
    free(module->name);
    free(module->exports.v);
    free(module->places.v);
    free(module->top.v);
    free(module->members.v);
    free(module->types.v);
    free(module->inherits.v);
    free(module->conditions.v);
    free(module->aliases.v);
    free(module->params.v);
    free(module->tyargs.v);
    free(module->sigs.v);
    free(module->equates.v);
    free(module->imports.v);
    free(module->versions.v);
    free_sealed_chains(module);
    free(module);
}


/* ============================================================
 * TYPE EXPORT AND PER-SCOPE INDEXING
 * ============================================================ */

/* Deep-copies a file's structural type `type` into `module->names` and `module->tyargs`. */
static bool export_ty(
    MsfModule *module,
    const MsfNames *names,
    const MsfSemaResult *bound,
    MsfSemaTy *type,
    int depth
) {
    if (type->kind == MSF_SEMA_TY_NONE) {
        return true;
    }

    if (type->name != MSF_SEMA_NO_NAME) {
        type->name = msf_names_add_from(&module->names, names, type->name);
        if (type->name == UINT32_MAX) {
            return false;
        }
    }
    if (type->bound != MSF_SEMA_NO_NAME) {
        type->bound = msf_names_add_from(&module->names, names, type->bound);
        if (type->bound == UINT32_MAX) {
            return false;
        }
    }
    if (type->kind == MSF_SEMA_TY_DEPENDENT_MEMBER &&
        type->assoc_protocol != MSF_SEMA_NO_NAME) {
        type->assoc_protocol = msf_names_add_from(&module->names, names, type->assoc_protocol);
        if (type->assoc_protocol == UINT32_MAX) {
            return false;
        }
    }
    if (type->written != 0) {
        uint32_t written = msf_names_add_from(&module->names, names, type->written - 1);
        if (written == UINT32_MAX) {
            return false;
        }
        type->written = written + 1;
    }
    if (type->kind == MSF_SEMA_TY_FUNCTION && type->isolated_attr != 0) {
        uint32_t attr = msf_names_add_from(&module->names, names, type->isolated_attr - 1);
        if (attr == UINT32_MAX) {
            return false;
        }
        type->isolated_attr = attr + 1;
    }

    if (type->kind == MSF_SEMA_TY_GENERIC_PARAM) {
        type->param_scope = 0;
    } else if (type->kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        type->assoc_decl = 0;
    } else if (type->kind == MSF_SEMA_TY_OPAQUE) {
        type->hidden_by = 0;
    }

    if (type->nargs == 0) {
        return true;
    }
    if (depth > TYPE_DEPTH) {
        type->nargs = 0;
        return true;
    }

    TyBuf args = { 0 };
    uint32_t arg_count = type->nargs;
    if (!ty_buf_reserve(&args, arg_count, &module->out_of_memory)) {
        return false;
    }

    MsfSemaTy *arg_items = ty_buf_data(&args);
    for (uint32_t i = 0; i < arg_count; i++) {
        arg_items[i] = bound->tyargs[type->args + i];
        if (!export_ty(module, names, bound, &arg_items[i], depth + 1)) {
            ty_buf_free(&args);
            return false;
        }
    }

    type->args = (uint32_t)module->tyargs.n;
    for (uint32_t i = 0; i < arg_count; i++) {
        if (!module->out_of_memory) {
            PUSH(module, module->tyargs.v, module->tyargs.n, module->tyargs.cap, arg_items[i]);
        }
        if (module->out_of_memory) {
            ty_buf_free(&args);
            return false;
        }
    }

    ty_buf_free(&args);
    return true;
}

static bool export_ty_slot(
    MsfModule *module,
    const MsfNames *names,
    const MsfSemaResult *bound,
    MsfSemaTy type,
    uint32_t *slot_out
) {
    if (type.kind == MSF_SEMA_TY_NONE) {
        *slot_out = 0;
        return true;
    }
    if (!export_ty(module, names, bound, &type, 0)) {
        return false;
    }
    VEC_APPEND(module, module->tyargs, type);
    *slot_out = (uint32_t)module->tyargs.n;
    return true;
}


uint32_t sc_aliased(const MsfSemaResult *bound, uint32_t decl_index) {
    const MsfSemaTypeAlias *alias = file_decl_alias(bound, decl_index, true);
    return (alias != NULL && alias->plain) ? alias->type : MSF_SEMA_NO_NAME;
}


MsfSemaTy sc_alias_written(const MsfSemaResult *bound, uint32_t decl_index) {
    const MsfSemaTypeAlias *alias = file_decl_alias(bound, decl_index, true);
    return alias != NULL ? alias->written : ty_none();
}


typedef struct {
    uint32_t *decl_first;
    uint32_t *decls;
    uint32_t *equate_first;
    uint32_t *equates;
} ByScope;


static bool sort_by_scope(
    size_t scope_count,
    size_t item_count,
    const uint32_t *scope_of,
    uint32_t **first_out,
    uint32_t **items_out
) {
    *first_out = new_zeroed_array(scope_count + 2, sizeof **first_out);
    *items_out = new_array(item_count + 1, sizeof **items_out);
    if (*first_out == NULL || *items_out == NULL) {
        return false;
    }

    for (size_t i = 0; i < item_count; i++) {
        if (scope_of[i] < scope_count) {
            (*first_out)[scope_of[i] + 1]++;
        }
    }
    for (size_t s = 0; s < scope_count; s++) {
        (*first_out)[s + 1] += (*first_out)[s];
    }

    uint32_t *cursor = new_array(scope_count + 1, sizeof *cursor);
    if (cursor == NULL) {
        return false;
    }
    memcpy(cursor, *first_out, scope_count * sizeof *cursor);

    for (size_t i = 0; i < item_count; i++) {
        if (scope_of[i] < scope_count) {
            (*items_out)[cursor[scope_of[i]]++] = (uint32_t)i;
        }
    }

    free(cursor);
    return true;
}


static void by_scope_free(ByScope *by_scope) {
    free(by_scope->decl_first);
    free(by_scope->decls);
    free(by_scope->equate_first);
    free(by_scope->equates);
}


static bool by_scope_init(ByScope *by_scope, const MsfSemaResult *bound) {
    size_t max_items = bound->ndecls > bound->nequates ? bound->ndecls : bound->nequates;
    uint32_t *scope_of = new_array(max_items + 1, sizeof *scope_of);
    if (scope_of == NULL) {
        return false;
    }

    for (size_t i = 0; i < bound->ndecls; i++) {
        scope_of[i] = bound->decls[i].scope;
    }
    bool ok = sort_by_scope(
        bound->nscopes,
        bound->ndecls,
        scope_of,
        &by_scope->decl_first,
        &by_scope->decls
    );

    for (size_t i = 0; ok && i < bound->nequates; i++) {
        scope_of[i] = bound->equates[i].scope;
    }
    ok = ok && sort_by_scope(
        bound->nscopes,
        bound->nequates,
        scope_of,
        &by_scope->equate_first,
        &by_scope->equates
    );

    free(scope_of);
    return ok;
}


static MsfSemaTy find_assoc_default(const MsfSemaResult *bound, uint32_t decl_index) {
    for (size_t i = 0; i < bound->nassoc_defaults; i++) {
        if (bound->assoc_defaults[i].decl == decl_index) {
            return bound->assoc_defaults[i].type;
        }
    }
    return ty_none();
}


/* ============================================================
 * ADDING FILE DECLARATIONS AND TYPES (msf_module_add)
 * ============================================================ */

static bool append_scope_decls(
    MsfModule *module,
    ModuleDecls *list,
    uint32_t file,
    const MsfSemaResult *bound,
    uint32_t scope,
    const MsfNames *names,
    const MsfLexerToken *tokens,
    bool is_generic,
    const ByScope *by_scope,
    uint32_t *entry_of
) {
    uint32_t start = scope < bound->nscopes ? by_scope->decl_first[scope] : 0;
    uint32_t end = scope < bound->nscopes ? by_scope->decl_first[scope + 1] : 0;

    for (uint32_t pos = start; pos < end; pos++) {
        uint32_t decl_idx = by_scope->decls[pos];
        const MsfDecl *decl = &bound->decls[decl_idx];
        if (decl->implicit && !decl->twin) {
            continue;
        }

        uint32_t name = msf_names_add_from(&module->names, names, decl->name);
        if (name == UINT32_MAX) {
            return false;
        }

        const MsfLexerToken *token = &tokens[decl->token];
        MsfSemaPlace place = { file, token->line, token->col };
        VEC_APPEND(module, module->places, place);

        ModuleDecl mod_decl = {
            .name = name,
            .place = (uint32_t)module->places.n - 1,
            .overloads = decl->overloads,
            .type = decl->type,
            .sig = MSF_SEMA_NO_NAME,
            .nsig = 0,
            .facts = decl->facts,
            .owner = scope != 0 ? (uint32_t)module->types.n : UINT32_MAX,
            .twin = decl->twin,
            .said = 0,
            .aliased = MSF_SEMA_NO_NAME,
            .written_ty = 0,
            .equates = 0,
            .nequates = 0,
            .version = 0,
            .avail_version = 0,
            .attrs = 0,
            .nattrs = 0,
            .node_kind = decl->node_kind,
            .outside = decl->outside,
            .level = decl->level,
            .level_last = decl->level_last,
            .level_known = decl->level_known,
            .parameter = decl->parameter,
            .generic = is_generic,
            .params = 0,
            .nparams = 0,
            .conditions = 0,
            .nconditions = 0,
            .rule = decl->twin ? decl->twin_rule : decl->held_rule,
            .attributes_ty = 0,
            .wrapped_ty = 0
        };

        uint32_t aliased = sc_aliased(bound, decl_idx);
        MsfSemaTy written_ty = sc_alias_written(bound, decl_idx);
        if (written_ty.kind == MSF_SEMA_TY_NONE && decl->parameter) {
            written_ty = find_assoc_default(bound, decl_idx);
        }
        if (!export_ty_slot(module, names, bound, written_ty, &mod_decl.written_ty)) {
            return false;
        }

        mod_decl.equates = (uint32_t)module->equates.n;
        if (decl->own >= 0) {
            uint32_t eq_start = by_scope->equate_first[decl->own];
            uint32_t eq_end = by_scope->equate_first[decl->own + 1];
            for (uint32_t k = eq_start; k < eq_end; k++) {
                MsfSemaEquate equate = bound->equates[by_scope->equates[k]];
                if (!export_ty(module, names, bound, &equate.left, 0) ||
                    !export_ty(module, names, bound, &equate.right, 0)) {
                    return false;
                }
                VEC_APPEND(module, module->equates, equate);
            }
        }
        mod_decl.nequates = (uint32_t)module->equates.n - mod_decl.equates;

        mod_decl.params = (uint32_t)module->params.n;
        if (decl->own >= 0) {
            uint32_t own_start = by_scope->decl_first[decl->own];
            uint32_t own_end = by_scope->decl_first[decl->own + 1];
            for (uint32_t k = own_start; k < own_end; k++) {
                const MsfDecl *own_decl = &bound->decls[by_scope->decls[k]];
                if (!own_decl->parameter) {
                    continue;
                }
                uint32_t param_name = msf_names_add_from(&module->names, names, own_decl->name);
                if (param_name == UINT32_MAX) {
                    return false;
                }
                VEC_APPEND(module, module->params, param_name);
            }
        }
        mod_decl.nparams = (uint32_t)module->params.n - mod_decl.params;

        mod_decl.conditions = (uint32_t)module->conditions.n;
        for (uint32_t c = 0; c < decl->nconditions; c++) {
            MsfSemaCondition condition = bound->conditions[decl->conditions + c];
            condition.name = msf_names_add_from(&module->names, names, condition.name);
            condition.bound = msf_names_add_from(&module->names, names, condition.bound);
            if (condition.name == UINT32_MAX || condition.bound == UINT32_MAX) {
                return false;
            }
            VEC_APPEND(module, module->conditions, condition);
        }
        mod_decl.nconditions = (uint32_t)module->conditions.n - mod_decl.conditions;

        if (aliased != MSF_SEMA_NO_NAME) {
            mod_decl.aliased = msf_names_add_from(&module->names, names, aliased);
            if (mod_decl.aliased == UINT32_MAX) {
                return false;
            }
        }
        if (decl->said != 0) {
            uint32_t said = msf_names_add_from(&module->names, names, decl->said - 1);
            if (said == UINT32_MAX) {
                return false;
            }
            mod_decl.said = said + 1;
        }
        if (decl->version != 0) {
            uint32_t version = msf_names_add_from(&module->names, names, decl->version - 1);
            if (version == UINT32_MAX) {
                return false;
            }
            mod_decl.version = version + 1;
        }
        if (decl->avail_version.nparts != 0 ||
            decl->avail_version.platform != MSF_SEMA_NO_NAME) {
            MsfSemaVersion ver = {
                .platform = MSF_SEMA_NO_NAME,
                .parts = {
                    decl->avail_version.parts[0],
                    decl->avail_version.parts[1],
                    decl->avail_version.parts[2]
                },
                .nparts = decl->avail_version.nparts
            };
            if (decl->avail_version.platform != MSF_SEMA_NO_NAME) {
                ver.platform = msf_names_add_from(
                    &module->names,
                    names,
                    decl->avail_version.platform
                );
                if (ver.platform == UINT32_MAX) {
                    return false;
                }
            }
            VEC_APPEND(module, module->versions, ver);
            mod_decl.avail_version = (uint32_t)module->versions.n;
        }
        if (decl->nattrs != 0) {
            mod_decl.attrs = (uint32_t)module->params.n;
            for (uint32_t a = 0; a < decl->nattrs; a++) {
                uint32_t attr_name = msf_names_add_from(
                    &module->names,
                    names,
                    bound->params[decl->attrs + a]
                );
                if (attr_name == UINT32_MAX) {
                    return false;
                }
                VEC_APPEND(module, module->params, attr_name);
            }
            mod_decl.nattrs = decl->nattrs;
        }

        MsfSemaTy wrapped_ty = decl->twin ? bound->decls[decl->twin_of].type : ty_none();
        if (!export_ty(module, names, bound, &mod_decl.type, 0) ||
            !export_ty_slot(module, names, bound, decl->attributes, &mod_decl.attributes_ty) ||
            !export_ty_slot(module, names, bound, wrapped_ty, &mod_decl.wrapped_ty)) {
            return false;
        }

        if (decl->sig != MSF_SEMA_NO_NAME) {
            mod_decl.sig = (uint32_t)module->sigs.n;
            mod_decl.nsig = decl->nsig;

            for (uint32_t k = 0; k < decl->nsig; k++) {
                MsfSemaParam param = bound->sigs[decl->sig + k];
                if (param.label != MSF_SEMA_NO_NAME) {
                    param.label = msf_names_add_from(&module->names, names, param.label);
                    if (param.label == UINT32_MAX) {
                        return false;
                    }
                }
                if (param.attribute != 0) {
                    uint32_t attr = msf_names_add_from(&module->names, names, param.attribute - 1);
                    if (attr == UINT32_MAX) {
                        return false;
                    }
                    param.attribute = attr + 1;
                }
                if (!export_ty(module, names, bound, &param.type, 0)) {
                    return false;
                }
                VEC_APPEND(module, module->sigs, param);
            }
        }

        entry_of[decl_idx] = (uint32_t)list->n;
        VEC_APPEND(module, *list, mod_decl);
    }

    return true;
}


/* Merges `where` equations from both the type's member scope and its enclosing header scope. */
static bool append_type_equates(
    MsfModule *module,
    ModuleType *mod_type,
    const MsfSemaResult *bound,
    int32_t scope,
    const MsfNames *names,
    const ByScope *by_scope
) {
    mod_type->equates = (uint32_t)module->equates.n;
    int32_t parent = scope >= 0 ? bound->scopes[scope].parent : -1;

    uint32_t own_cursor = scope >= 0 ? by_scope->equate_first[scope] : 0;
    uint32_t own_end = scope >= 0 ? by_scope->equate_first[scope + 1] : 0;
    uint32_t parent_cursor = parent >= 0 ? by_scope->equate_first[parent] : 0;
    uint32_t parent_end = parent >= 0 ? by_scope->equate_first[parent + 1] : 0;

    while (own_cursor < own_end || parent_cursor < parent_end) {
        bool take_own =
            parent_cursor >= parent_end ||
            (own_cursor < own_end &&
             by_scope->equates[own_cursor] < by_scope->equates[parent_cursor]);

        uint32_t eq_index = by_scope->equates[take_own ? own_cursor++ : parent_cursor++];
        MsfSemaEquate equate = bound->equates[eq_index];
        if (!export_ty(module, names, bound, &equate.left, 0) ||
            !export_ty(module, names, bound, &equate.right, 0)) {
            return false;
        }
        VEC_APPEND(module, module->equates, equate);
    }

    mod_type->nequates = (uint32_t)module->equates.n - mod_type->equates;
    return true;
}


static void link_type_decl(
    ModuleType *mod_type,
    const MsfSemaResult *bound,
    const MsfSemaType *type,
    const uint32_t *entry_of
) {
    mod_type->decl_where = MSF_DECL_NONE;
    uint32_t decl_index = type->decl;
    if (decl_index == UINT32_MAX || entry_of[decl_index] == UINT32_MAX) {
        return;
    }

    mod_type->decl_where = bound->decls[decl_index].scope == 0 ? MSF_DECL_TOP : MSF_DECL_MEMBER;
    mod_type->decl = entry_of[decl_index];
}


static bool add_file_contents(
    MsfModule *module,
    uint32_t file,
    const MsfSemaResult *bound,
    const MsfNames *names,
    const MsfLexerToken *tokens,
    const ByScope *by_scope,
    uint32_t *entry_of
) {
    if (!append_scope_decls(
            module,
            &module->top,
            file,
            bound,
            0,
            names,
            tokens,
            false,
            by_scope,
            entry_of)) {
        return false;
    }

    for (size_t t = 0; t < bound->ntypes; t++) {
        const MsfSemaType *type = &bound->types[t];
        ModuleType mod_type = {
            .name = msf_names_add_from(&module->names, names, type->name),
            .file = file,
            .extends = type->extends,
            .members = (uint32_t)module->members.n,
            .inherits = (uint32_t)module->inherits.n,
            .ninherits = type->ninherits,
            .required_first = type->required_first,
            .nrequired = type->nrequired,
            .kind = MSF_SEMA_NO_NAME,
            .final = type->final,
            .is_protocol = type->is_protocol,
            .nested = type->nested,
            .overloads = type->overloads,
            .facts = type->facts,
            .implied = type->implied,
            .attrs = 0,
            .nattrs = 0,
            .node_kind = type->node_kind,
            .decl_where = MSF_DECL_NONE,
            .decl = 0
        };

        if (!append_type_equates(module, &mod_type, bound, type->scope, names, by_scope)) {
            return false;
        }
        if (type->kind != MSF_SEMA_NO_NAME) {
            mod_type.kind = msf_names_add_from(&module->names, names, type->kind);
            if (mod_type.kind == UINT32_MAX) {
                return false;
            }
        }
        if (mod_type.name == UINT32_MAX) {
            return false;
        }
        if (type->scope >= 0 &&
            !append_scope_decls(
                module,
                &module->members,
                file,
                bound,
                (uint32_t)type->scope,
                names,
                tokens,
                false,
                by_scope,
                entry_of)) {
            return false;
        }
        mod_type.nmembers = (uint32_t)module->members.n - mod_type.members;

        if (type->own >= 0 &&
            type->own != type->scope &&
            !append_scope_decls(
                module,
                &module->members,
                file,
                bound,
                (uint32_t)type->own,
                names,
                tokens,
                true,
                by_scope,
                entry_of)) {
            return false;
        }
        mod_type.ngenerics = (uint32_t)module->members.n - mod_type.members - mod_type.nmembers;

        mod_type.params = (uint32_t)module->params.n;
        for (uint32_t i = 0; i < type->nparams; i++) {
            uint32_t param_name = msf_names_add_from(
                &module->names,
                names,
                bound->params[type->params + i]
            );
            if (param_name == UINT32_MAX) {
                return false;
            }
            VEC_APPEND(module, module->params, param_name);
        }
        mod_type.nparams = type->nparams;

        if (type->nattrs != 0) {
            mod_type.attrs = (uint32_t)module->params.n;
            for (uint32_t a = 0; a < type->nattrs; a++) {
                uint32_t attr_name = msf_names_add_from(
                    &module->names,
                    names,
                    bound->params[type->attrs + a]
                );
                if (attr_name == UINT32_MAX) {
                    return false;
                }
                VEC_APPEND(module, module->params, attr_name);
            }
            mod_type.nattrs = type->nattrs;
        }

        mod_type.conditions = (uint32_t)module->conditions.n;
        for (uint32_t i = 0; i < type->nconditions; i++) {
            MsfSemaCondition cond = bound->conditions[type->conditions + i];
            cond.name = msf_names_add_from(&module->names, names, cond.name);
            cond.bound = msf_names_add_from(&module->names, names, cond.bound);
            if (cond.name == UINT32_MAX || cond.bound == UINT32_MAX) {
                return false;
            }
            VEC_APPEND(module, module->conditions, cond);
        }
        mod_type.nconditions = type->nconditions;

        mod_type.member_conditions = (uint32_t)module->conditions.n;
        for (uint32_t i = 0; i < type->nmember_conditions; i++) {
            MsfSemaCondition cond = bound->conditions[type->member_conditions + i];
            cond.name = msf_names_add_from(&module->names, names, cond.name);
            cond.bound = msf_names_add_from(&module->names, names, cond.bound);
            if (cond.name == UINT32_MAX || cond.bound == UINT32_MAX) {
                return false;
            }
            VEC_APPEND(module, module->conditions, cond);
        }
        mod_type.nmember_conditions = type->nmember_conditions;

        for (uint32_t i = 0; i < type->ninherits; i++) {
            uint32_t inherited = msf_names_add_from(
                &module->names,
                names,
                bound->inherits[type->inherits + i]
            );
            if (inherited == UINT32_MAX) {
                return false;
            }
            VEC_APPEND(module, module->inherits, inherited);
        }

        link_type_decl(&mod_type, bound, type, entry_of);
        VEC_APPEND(module, module->types, mod_type);
    }

    for (size_t a = 0; a < bound->naliases; a++) {
        uint32_t alias_name = msf_names_add_from(&module->names, names, bound->aliases[a].name);
        uint32_t alias_type = bound->aliases[a].type == MSF_SEMA_NO_NAME
            ? MSF_SEMA_NO_NAME
            : msf_names_add_from(&module->names, names, bound->aliases[a].type);

        MsfSemaTypeAlias alias = {
            alias_name,
            alias_type,
            UINT32_MAX,
            bound->aliases[a].plain,
            UINT32_MAX,
            { 0 },
            bound->aliases[a].nested,
            MSF_SEMA_NO_NAME
        };

        if (alias.name == UINT32_MAX ||
            (bound->aliases[a].type != MSF_SEMA_NO_NAME && alias.type == UINT32_MAX)) {
            return false;
        }
        if (bound->aliases[a].owner != MSF_SEMA_NO_NAME) {
            alias.owner = msf_names_add_from(&module->names, names, bound->aliases[a].owner);
            if (alias.owner == UINT32_MAX) {
                return false;
            }
        }
        VEC_APPEND(module, module->aliases, alias);
    }

    module->sealed = false;
    return true;
}


bool msf_module_add(
    MsfModule *module,
    uint32_t file,
    const MsfSemaResult *bound,
    const MsfNames *names,
    const MsfLexerToken *tokens
) {
    uint32_t *entry_of = new_array(bound->ndecls + 1, sizeof *entry_of);
    if (entry_of == NULL) {
        return false;
    }

    for (size_t d = 0; d < bound->ndecls; d++) {
        entry_of[d] = UINT32_MAX;
    }

    ByScope by_scope = { 0 };
    bool ok = by_scope_init(&by_scope, bound) &&
              add_file_contents(module, file, bound, names, tokens, &by_scope, entry_of);

    by_scope_free(&by_scope);
    free(entry_of);
    return ok;
}


/* ============================================================
 * SEALING MODULE HASH CHAINS (msf_module_seal)
 * ============================================================ */

#define SHRINK_ARRAY(ptr, count, cap)                                                              \
    do {                                                                                           \
        if ((ptr) != NULL && (count) < (cap)) {                                                    \
            if ((count) == 0) {                                                                    \
                free(ptr);                                                                         \
                (ptr) = NULL;                                                                      \
                (cap) = 0;                                                                         \
            } else {                                                                               \
                void *shrunk_ = realloc((ptr), (count) * sizeof *(ptr));                           \
                if (shrunk_ != NULL) {                                                             \
                    (ptr) = shrunk_;                                                               \
                    (cap) = (count);                                                               \
                }                                                                                  \
            }                                                                                      \
        }                                                                                          \
    } while (0)

static void shrink_sealed_module(MsfModule *module) {
    SHRINK_ARRAY(module->places.v, module->places.n, module->places.cap);
    SHRINK_ARRAY(module->top.v, module->top.n, module->top.cap);
    SHRINK_ARRAY(module->members.v, module->members.n, module->members.cap);
    SHRINK_ARRAY(module->types.v, module->types.n, module->types.cap);
    SHRINK_ARRAY(module->inherits.v, module->inherits.n, module->inherits.cap);
    SHRINK_ARRAY(module->conditions.v, module->conditions.n, module->conditions.cap);
    SHRINK_ARRAY(module->aliases.v, module->aliases.n, module->aliases.cap);
    SHRINK_ARRAY(module->params.v, module->params.n, module->params.cap);
    SHRINK_ARRAY(module->tyargs.v, module->tyargs.n, module->tyargs.cap);
    SHRINK_ARRAY(module->sigs.v, module->sigs.n, module->sigs.cap);
    SHRINK_ARRAY(module->equates.v, module->equates.n, module->equates.cap);
    SHRINK_ARRAY(module->imports.v, module->imports.n, module->imports.cap);
    SHRINK_ARRAY(module->versions.v, module->versions.n, module->versions.cap);
    SHRINK_ARRAY(module->names.entries, module->names.count, module->names.cap);
    SHRINK_ARRAY(module->names.text, module->names.text_size, module->names.text_cap);
}

#undef SHRINK_ARRAY

bool msf_module_seal(MsfModule *module) {
    if (module->sealed) {
        return true;
    }

    shrink_sealed_module(module);

    size_t non_generic_members = 0;
    for (size_t i = 0; i < module->members.n; i++) {
        non_generic_members += !module->members.v[i].generic;
    }

    size_t nested_types = 0;
    for (size_t t = 0; t < module->types.n; t++) {
        const ModuleType *type = &module->types.v[t];
        if (!type->extends) {
            uint32_t len = 0;
            const uint8_t *text = msf_names_text(&module->names, type->name, &len);
            if (text != NULL && memchr(text, '.', len) != NULL) {
                nested_types++;
            }
        }
    }

    size_t typed_aliases = 0;
    for (size_t i = 0; i < module->aliases.n; i++) {
        typed_aliases += module->aliases.v[i].type != MSF_SEMA_NO_NAME;
    }

    free_sealed_chains(module);
    if (!chains_init(&module->members_by_name, non_generic_members, module->members.n) ||
        !chains_init(&module->aliases_by_name, module->aliases.n, module->aliases.n) ||
        !chains_init(&module->top_by_name, module->top.n, module->top.n) ||
        !chains_init(&module->types_by_name, module->types.n, module->types.n) ||
        !chains_init(&module->members_by_type, module->members.n, module->members.n) ||
        !chains_init(&module->nested_by_last, nested_types, module->types.n) ||
        !chains_init(&module->aliases_by_type, typed_aliases, module->aliases.n)) {
        return false;
    }

    for (size_t i = module->members.n; i-- > 0;) {
        if (!module->members.v[i].generic) {
            chains_push(&module->members_by_name, module->members.v[i].name, (int32_t)i);
        }
    }

    for (size_t i = module->aliases.n; i-- > 0;) {
        chains_push(&module->aliases_by_name, module->aliases.v[i].name, (int32_t)i);
        if (module->aliases.v[i].type != MSF_SEMA_NO_NAME) {
            chains_push(&module->aliases_by_type, module->aliases.v[i].type, (int32_t)i);
        }
    }

    for (size_t i = module->top.n; i-- > 0;) {
        chains_push(&module->top_by_name, module->top.v[i].name, (int32_t)i);
    }

    for (size_t t = module->types.n; t-- > 0;) {
        const ModuleType *type = &module->types.v[t];
        chains_push(&module->types_by_name, type->name, (int32_t)t);

        uint32_t len = 0;
        const uint8_t *text = type->extends
            ? NULL
            : msf_names_text(&module->names, type->name, &len);
        const uint8_t *last_dot = NULL;

        for (uint32_t i = 0; text != NULL && i < len; i++) {
            if (text[i] == '.') {
                last_dot = text + i;
            }
        }

        if (last_dot != NULL) {
            uint32_t tail_len = (uint32_t)(text + len - last_dot - 1);
            uint32_t last_name = msf_names_find(&module->names, last_dot + 1, tail_len);
            if (last_name != UINT32_MAX) {
                chains_push(&module->nested_by_last, last_name, (int32_t)t);
            }
        }

        for (uint32_t k = type->nmembers + type->ngenerics; k-- > 0;) {
            uint32_t member_idx = type->members + k;
            uint64_t key = chain_key((uint32_t)t, module->members.v[member_idx].name);
            chains_push(&module->members_by_type, key, (int32_t)member_idx);
        }
    }

    module->sealed = true;
    return true;
}
