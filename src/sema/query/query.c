/*
 * query.c
 *
 * Read-only public inspection APIs over `MsfSemaResult`, `MsfDeclId`, `MsfModule`, and
 * `MsfSemaTables`.
 *
 * Returns value copies (`MsfDeclInfo`, `MsfSemaTypeInfo`, `MsfSemaParam`, `MsfSemaCondition`,
 * `MsfSemaEquate`) or bounds-checked pointers into `MsfSemaResult` output slices so callers
 * (drivers, code generators, test harnesses) never depend on internal module table layouts.
 */

#include "../internal.h"


/* ============================================================
 * DECLARATION AND DECISION HANDLES
 * ============================================================ */

static MsfDeclId empty_decl_id(void) {
    return (MsfDeclId) { .where = MSF_DECL_NONE };
}


MsfDeclId msf_sema_target_decl(const MsfSemaResult *result, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return empty_decl_id();
    }

    if (msf_sema_is_place(target)) {
        uint32_t place_index = msf_sema_place_index(target);
        if (result->place_decls != NULL && place_index < result->nplaces) {
            return result->place_decls[place_index];
        }
        return empty_decl_id();
    }

    if (target >= result->ndecls) {
        return empty_decl_id();
    }

    const MsfDecl *decl = &result->decls[target];
    if (decl->entry_where != MSF_DECL_NONE) {
        return (MsfDeclId) {
            .module = result->module,
            .index = decl->entry,
            .where = decl->entry_where
        };
    }

    return (MsfDeclId) {
        .module = result->module,
        .file = result->file,
        .index = target,
        .where = MSF_DECL_FILE
    };
}


MsfDeclId msf_sema_file_decl(const MsfSemaResult *result, uint32_t decl_index) {
    return msf_sema_target_decl(result, decl_index);
}


uint32_t msf_sema_entry_decl(const MsfSemaResult *result, MsfDeclId id) {
    if (id.module != result->module) {
        return UINT32_MAX;
    }

    if (id.where == MSF_DECL_FILE) {
        if (id.file == result->file && id.index < result->ndecls) {
            return id.index;
        }
        return UINT32_MAX;
    }

    const MsfSemaEntries *own_entries = id.where == MSF_DECL_TOP
        ? &result->own_tops
        : id.where == MSF_DECL_MEMBER
            ? &result->own_members
            : NULL;

    if (own_entries != NULL && id.index - own_entries->first < own_entries->count) {
        return own_entries->decls[id.index - own_entries->first];
    }

    return UINT32_MAX;
}


static bool is_single_nominal_ty(MsfSemaTy type) {
    return !type.calls &&
           type.name != MSF_SEMA_NO_NAME &&
           (type.kind == MSF_SEMA_TY_NOMINAL ||
            (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs <= 1));
}


MsfSemaTypeDecl msf_sema_ty_decl(const MsfSemaResult *result, MsfSemaTy type) {
    if (result == NULL || type.calls) {
        return (MsfSemaTypeDecl) {
            .name = type.name,
            .status = MSF_SEMA_TYPE_UNKNOWN
        };
    }

    if (msf_sema_ty_is_metatype(type)) {
        type = msf_sema_ty_inner(result->tyargs, type);
    }

    bool is_nominal = is_single_nominal_ty(type);
    size_t low = 0;
    size_t high = is_nominal ? result->ntype_decls : 0;

    while (low < high) {
        size_t mid = (low + high) / 2;
        if (result->type_decls[mid].name < type.name) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    if (is_nominal && low < result->ntype_decls && result->type_decls[low].name == type.name) {
        return result->type_decls[low];
    }

    return (MsfSemaTypeDecl) {
        .name = type.name,
        .status = MSF_SEMA_TYPE_UNKNOWN
    };
}


MsfDeclId msf_sema_hidden_by(const MsfSemaResult *result, uint32_t node_id) {
    uint32_t hidden_by = (result->hidden_by != NULL && node_id < result->nexpr_tys)
        ? result->hidden_by[node_id]
        : 0;
    return hidden_by != 0 ? msf_sema_target_decl(result, hidden_by - 1) : empty_decl_id();
}


MsfDeclId msf_sema_decl_hidden_by(const MsfSemaResult *result, uint32_t decl_index) {
    uint32_t hidden_by = (result->decl_hidden_by != NULL && decl_index < result->ndecls)
        ? result->decl_hidden_by[decl_index]
        : 0;
    return hidden_by != 0 ? msf_sema_target_decl(result, hidden_by - 1) : empty_decl_id();
}


const MsfSemaDecision *msf_sema_decision_at(const MsfSemaResult *result, uint32_t node_id) {
    size_t low = 0;
    size_t high = result->ndecisions;

    /* Binary search past the last decision recorded for `node_id`. */
    while (low < high) {
        size_t mid = (low + high) / 2;
        if (result->decisions[mid].node <= node_id) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    if (low > 0 && result->decisions[low - 1].node == node_id) {
        return &result->decisions[low - 1];
    }
    return NULL;
}


uint32_t msf_sema_conversions_at(
    const MsfSemaResult *result,
    uint32_t node_id,
    uint32_t *first
) {
    size_t low = 0;
    size_t high = result->nconversions;

    while (low < high) {
        size_t mid = (low + high) / 2;
        if (result->conversions[mid].node < node_id) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    *first = (uint32_t)low;
    uint32_t count = 0;
    while (low + count < result->nconversions && result->conversions[low + count].node == node_id) {
        count++;
    }
    return count;
}


const MsfSemaLiteralValue *msf_sema_literal_at(const MsfSemaResult *result, uint32_t node_id) {
    if (result == NULL || result->literals == NULL) {
        return NULL;
    }

    size_t low = 0;
    size_t high = result->nliterals;

    while (low < high) {
        size_t mid = (low + high) / 2;
        if (result->literals[mid].node < node_id) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    if (low < result->nliterals && result->literals[low].node == node_id) {
        return &result->literals[low];
    }
    return NULL;
}


const MsfSemaOpaque *msf_sema_opaque_of(const MsfSemaResult *result, uint32_t decl_index) {
    if (result == NULL || result->opaques == NULL) {
        return NULL;
    }

    size_t low = 0;
    size_t high = result->nopaques;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (result->opaques[mid].decl < decl_index) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    if (low < result->nopaques && result->opaques[low].decl == decl_index) {
        return &result->opaques[low];
    }
    return NULL;
}


const MsfSemaOverride *msf_sema_override_of(const MsfSemaResult *result, uint32_t decl_index) {
    if (result == NULL || result->overrides == NULL) {
        return NULL;
    }

    size_t low = 0;
    size_t high = result->noverrides;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (result->overrides[mid].decl < decl_index) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    if (low < result->noverrides && result->overrides[low].decl == decl_index) {
        return &result->overrides[low];
    }
    return NULL;
}


uint32_t msf_sema_captures_of(
    const MsfSemaResult *result,
    uint32_t closure_node,
    uint32_t *first
) {
    if (first != NULL) {
        *first = 0;
    }
    if (result == NULL || result->captures == NULL) {
        return 0;
    }

    size_t low = 0;
    size_t high = result->ncaptures;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (result->captures[mid].closure < closure_node) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    if (low >= result->ncaptures || result->captures[low].closure != closure_node) {
        return 0;
    }

    uint32_t count = 0;
    while (low + count < result->ncaptures &&
           result->captures[low + count].closure == closure_node) {
        count++;
    }
    if (first != NULL) {
        *first = (uint32_t)low;
    }
    return count;
}


const MsfSemaAccess *msf_sema_access_at(const MsfSemaResult *result, uint32_t node_id) {
    if (result == NULL || result->accesses == NULL) {
        return NULL;
    }

    size_t low = 0;
    size_t high = result->naccesses;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (result->accesses[mid].node < node_id) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    if (low < result->naccesses && result->accesses[low].node == node_id) {
        return &result->accesses[low];
    }
    return NULL;
}


uint32_t msf_sema_node_scope(const MsfSemaResult *result, uint32_t node_id) {
    if (result->node_scopes != NULL && node_id < result->tree_nodes) {
        return result->node_scopes[node_id];
    }
    return UINT32_MAX;
}


static uint32_t find_param_in_scope(
    const MsfSemaResult *result,
    uint32_t scope,
    uint32_t name
) {
    size_t low = 0;
    size_t high = result->nparam_decls;

    while (low < high) {
        size_t mid = (low + high) / 2;
        const MsfSemaParamDecl *entry = &result->param_decls[mid];
        if (entry->scope < scope || (entry->scope == scope && entry->name < name)) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    if (low < result->nparam_decls) {
        const MsfSemaParamDecl *entry = &result->param_decls[low];
        if (entry->scope == scope && entry->name == name) {
            return entry->decl;
        }
    }

    return UINT32_MAX;
}


/* Looks up an inherited generic parameter `T` on the nominal type extended by `scope`. */
static MsfDeclId find_extended_type_param(
    const MsfSemaResult *result,
    uint32_t scope,
    uint32_t name
) {
    for (size_t i = 0; i < result->ntypes; i++) {
        const MsfSemaType *type = &result->types[i];
        if (!type->extends || (type->scope != (int32_t)scope && type->own != (int32_t)scope)) {
            continue;
        }

        MsfSemaTypeDecl extended = msf_sema_ty_decl(result, ty_nominal(type->name));
        MsfSemaTypeInfo info;
        if (extended.status != MSF_SEMA_TYPE_DECLARED ||
            extended.module == NULL ||
            !msf_module_type(extended.module, extended.type, &info)) {
            return empty_decl_id();
        }

        uint32_t length = 0;
        const uint8_t *text = msf_names_text(result->names, name, &length);

        for (uint32_t k = info.nmembers; k < info.nmembers + info.ngenerics; k++) {
            MsfDeclId member = msf_sema_type_member(extended.module, extended.type, k);
            MsfDeclInfo decl_info;
            uint32_t own_length = 0;
            const uint8_t *own_text = msf_decl_info(member, &decl_info)
                ? msf_names_text(&extended.module->names, decl_info.name, &own_length)
                : NULL;

            if (own_text != NULL && same_bytes(own_text, own_length, text, length)) {
                return member;
            }
        }

        return empty_decl_id();
    }

    return empty_decl_id();
}


MsfDeclId msf_sema_param_decl(const MsfSemaResult *result, uint32_t scope, uint32_t name) {
    uint32_t current = scope;

    for (uint32_t depth = 0; current < result->nscopes && depth < 4096; depth++) {
        uint32_t decl_index = find_param_in_scope(result, current, name);
        if (decl_index != UINT32_MAX) {
            return msf_sema_file_decl(result, decl_index);
        }

        MsfDeclId extended = find_extended_type_param(result, current, name);
        if (extended.where != MSF_DECL_NONE) {
            return extended;
        }

        if (result->scopes[current].parent < 0) {
            break;
        }
        current = (uint32_t)result->scopes[current].parent;
    }

    return empty_decl_id();
}


/* ============================================================
 * MODULE METADATA AND DECLARATIONS
 * ============================================================ */

const char *msf_module_name(const MsfModule *module) {
    return module->name;
}

const MsfNames *msf_module_names(const MsfModule *module) {
    return &module->names;
}

bool msf_module_is_foreign(const MsfModule *module) {
    return module->foreign;
}

uint32_t msf_module_ntypes(const MsfModule *module) {
    return (uint32_t)module->types.n;
}

uint32_t msf_module_nexports(const MsfModule *module) {
    return (uint32_t)module->exports.n;
}

uint32_t msf_module_naliases(const MsfModule *module) {
    return (uint32_t)module->aliases.n;
}

uint32_t msf_module_nimports(const MsfModule *module) {
    return (uint32_t)module->imports.n;
}

MsfModuleImport msf_module_import_at(const MsfModule *module, uint32_t index) {
    if (index < module->imports.n) {
        return module->imports.v[index];
    }
    return (MsfModuleImport) { MSF_SEMA_NO_NAME, 0 };
}

uint32_t msf_module_count(const MsfModule *module, uint8_t where) {
    if (where == MSF_DECL_TOP) {
        return (uint32_t)module->top.n;
    }
    if (where == MSF_DECL_MEMBER) {
        return (uint32_t)module->members.n;
    }
    return 0;
}

const MsfModule *msf_module_export_at(const MsfModule *module, uint32_t index) {
    return index < module->exports.n ? module->exports.v[index] : NULL;
}

MsfSemaTy msf_module_tyarg(const MsfModule *module, uint32_t index) {
    return index < module->tyargs.n ? module->tyargs.v[index] : ty_none();
}


static const ModuleDecl *module_decl_for_id(MsfDeclId id) {
    if (id.module == NULL || (id.where != MSF_DECL_TOP && id.where != MSF_DECL_MEMBER)) {
        return NULL;
    }

    const ModuleDecls *list = id.where == MSF_DECL_TOP ? &id.module->top : &id.module->members;
    return id.index < list->n ? &list->v[id.index] : NULL;
}


bool msf_decl_info(MsfDeclId id, MsfDeclInfo *out) {
    const ModuleDecl *decl = module_decl_for_id(id);
    if (decl == NULL) {
        return false;
    }

    *out = (MsfDeclInfo) {
        .name = decl->name,
        .place = id.module->places.v[decl->place],
        .type = decl->type,
        .facts = decl->facts,
        .owner = decl->owner,
        .nsig = decl->sig == MSF_SEMA_NO_NAME ? MSF_SEMA_NO_NAME : decl->nsig,
        .nparams = decl->nparams,
        .nconditions = decl->nconditions,
        .nequates = decl->nequates,
        .aliased = decl->aliased,
        .alias_written = module_decl_written(id.module, decl),
        .overloads = decl->overloads,
        .twin = decl->twin,
        .parameter = decl->parameter,
        .generic = decl->generic,
        .outside = decl->outside,
        .level = decl->level,
        .level_last = decl->level_last,
        .level_known = decl->level_known,
        .avail_version = module_decl_avail_version(id.module, decl)
    };
    return true;
}


bool msf_sema_decl_param(MsfDeclId id, uint32_t index, MsfSemaParam *out) {
    const ModuleDecl *decl = module_decl_for_id(id);
    if (decl == NULL || decl->sig == MSF_SEMA_NO_NAME || index >= decl->nsig) {
        return false;
    }

    *out = id.module->sigs.v[decl->sig + index];
    return true;
}


uint32_t msf_sema_decl_type_param(MsfDeclId id, uint32_t index) {
    const ModuleDecl *decl = module_decl_for_id(id);
    if (decl != NULL && index < decl->nparams) {
        return id.module->params.v[decl->params + index];
    }
    return MSF_SEMA_NO_NAME;
}


bool msf_sema_decl_condition(MsfDeclId id, uint32_t index, MsfSemaCondition *out) {
    const ModuleDecl *decl = module_decl_for_id(id);
    if (decl == NULL || index >= decl->nconditions) {
        return false;
    }

    *out = id.module->conditions.v[decl->conditions + index];
    return true;
}


bool msf_sema_decl_equate(MsfDeclId id, uint32_t index, MsfSemaEquate *out) {
    const ModuleDecl *decl = module_decl_for_id(id);
    if (decl == NULL || index >= decl->nequates) {
        return false;
    }

    *out = id.module->equates.v[decl->equates + index];
    return true;
}


/* ============================================================
 * MODULE TYPES AND ALIASES
 * ============================================================ */

static const ModuleType *module_type_at(const MsfModule *module, uint32_t type_index) {
    return type_index < module->types.n ? &module->types.v[type_index] : NULL;
}


bool msf_module_type(const MsfModule *module, uint32_t type_index, MsfSemaTypeInfo *out) {
    const ModuleType *type = module_type_at(module, type_index);
    if (type == NULL) {
        return false;
    }

    *out = (MsfSemaTypeInfo) {
        .name = type->name,
        .file = type->file,
        .kind = type->kind,
        .extends = type->extends,
        .final = type->final,
        .nested = type->nested,
        .overloads = type->overloads,
        .facts = type->facts,
        .nmembers = type->nmembers,
        .ngenerics = type->ngenerics,
        .ninherits = type->ninherits,
        .required_first = type->required_first,
        .nrequired = type->nrequired,
        .nparams = type->nparams,
        .nconditions = type->nconditions,
        .nmember_conditions = type->nmember_conditions,
        .nequates = type->nequates
    };

    if (type->decl_where != MSF_DECL_NONE) {
        out->decl = (MsfDeclId) {
            .module = module,
            .index = type->decl,
            .where = type->decl_where
        };
    }

    return true;
}


MsfDeclId msf_sema_type_member(const MsfModule *module, uint32_t type_index, uint32_t member_index) {
    const ModuleType *type = module_type_at(module, type_index);
    if (type == NULL || member_index >= type->nmembers + type->ngenerics) {
        return empty_decl_id();
    }

    return (MsfDeclId) {
        .module = module,
        .index = type->members + member_index,
        .where = MSF_DECL_MEMBER
    };
}


uint32_t msf_sema_type_inherit(const MsfModule *module, uint32_t type_index, uint32_t index) {
    const ModuleType *type = module_type_at(module, type_index);
    if (type != NULL && index < type->ninherits) {
        return module->inherits.v[type->inherits + index];
    }
    return MSF_SEMA_NO_NAME;
}


uint32_t msf_sema_type_param(const MsfModule *module, uint32_t type_index, uint32_t index) {
    const ModuleType *type = module_type_at(module, type_index);
    if (type != NULL && index < type->nparams) {
        return module->params.v[type->params + index];
    }
    return MSF_SEMA_NO_NAME;
}


bool msf_sema_type_condition(
    const MsfModule *module,
    uint32_t type_index,
    uint32_t index,
    bool is_member_condition,
    MsfSemaCondition *out
) {
    const ModuleType *type = module_type_at(module, type_index);
    uint32_t first = type == NULL
        ? 0
        : (is_member_condition ? type->member_conditions : type->conditions);
    uint32_t count = type == NULL
        ? 0
        : (is_member_condition ? type->nmember_conditions : type->nconditions);

    if (index >= count) {
        return false;
    }

    *out = module->conditions.v[first + index];
    return true;
}


bool msf_sema_type_equate(
    const MsfModule *module,
    uint32_t type_index,
    uint32_t index,
    MsfSemaEquate *out
) {
    const ModuleType *type = module_type_at(module, type_index);
    if (type == NULL || index >= type->nequates) {
        return false;
    }

    *out = module->equates.v[type->equates + index];
    return true;
}


bool msf_module_alias(const MsfModule *module, uint32_t index, MsfSemaTypeAlias *out) {
    if (index >= module->aliases.n) {
        return false;
    }

    *out = module->aliases.v[index];
    return true;
}


/* ============================================================
 * SEALED MODULE NAME QUERIES AND FACT LOOKUP
 * ============================================================ */

static uint32_t find_sealed_name(const MsfModule *module, const char *text, uint32_t length) {
    if (!module->sealed) {
        return UINT32_MAX;
    }
    return msf_names_find(&module->names, (const uint8_t *)text, length);
}


uint32_t msf_module_types_named(
    const MsfModule *module,
    const char *text,
    uint32_t length,
    uint32_t *types,
    uint32_t room
) {
    uint32_t name = find_sealed_name(module, text, length);
    uint32_t count = 0;

    for (int32_t idx = name == UINT32_MAX ? -1 : chain(&module->types_by_name, name);
         idx >= 0;
         idx = module->types_by_name.next[idx], count++) {
        if (count < room) {
            types[count] = (uint32_t)idx;
        }
    }

    return count;
}


uint32_t msf_module_tops_named(
    const MsfModule *module,
    const char *text,
    uint32_t length,
    MsfDeclId *out,
    uint32_t room
) {
    uint32_t name = find_sealed_name(module, text, length);
    uint32_t count = 0;

    for (int32_t idx = name == UINT32_MAX ? -1 : chain(&module->top_by_name, name);
         idx >= 0;
         idx = module->top_by_name.next[idx], count++) {
        if (count < room) {
            out[count] = (MsfDeclId) {
                .module = module,
                .index = (uint32_t)idx,
                .where = MSF_DECL_TOP
            };
        }
    }

    return count;
}


uint32_t msf_sema_type_members_named(
    const MsfModule *module,
    uint32_t type_index,
    const char *text,
    uint32_t length,
    MsfDeclId *out,
    uint32_t room
) {
    uint32_t name = find_sealed_name(module, text, length);
    if (name == UINT32_MAX || type_index >= module->types.n) {
        return 0;
    }

    uint32_t count = 0;
    for (int32_t idx = chain(&module->members_by_type, chain_key(type_index, name));
         idx >= 0;
         idx = module->members_by_type.next[idx], count++) {
        if (count < room) {
            out[count] = (MsfDeclId) {
                .module = module,
                .index = (uint32_t)idx,
                .where = MSF_DECL_MEMBER
            };
        }
    }

    return count;
}


int32_t msf_sema_fact_named(const MsfSemaTables *rules, const char *name) {
    size_t length = strlen(name);
    if (rules->nfact_name_order == rules->nfacts && rules->nfacts > 0) {
        uint32_t lo = 0;
        uint32_t hi = rules->nfacts;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            uint16_t fact_idx = rules->fact_name_order[mid];
            const MsfSemaFact *f = &rules->facts[fact_idx];
            uint32_t min_len = f->nname < length ? f->nname : (uint32_t)length;
            int cmp = min_len ? memcmp(rules->text + f->name, name, min_len) : 0;
            if (cmp == 0) {
                cmp = f->nname < length ? -1 : (f->nname > length ? 1 : 0);
            }
            if (cmp == 0) {
                return (int32_t)fact_idx;
            }
            if (cmp < 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return -1;
    }

    for (uint32_t i = 0; i < rules->nfacts; i++) {
        if (same_bytes(
                rules->text + rules->facts[i].name,
                rules->facts[i].nname,
                (const uint8_t *)name,
                (uint32_t)length)) {
            return (int32_t)i;
        }
    }

    return -1;
}
