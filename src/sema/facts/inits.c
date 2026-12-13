/*
 * inits.c
 *
 * Class designated/convenience initializer inheritance, `override`/`required` checking,
 * delegation (`self.init` / implicit `super.init`) diagnostics, and synthesized memberwise
 * initializers (`initializers`, `init_calls`, and `memberwise` rules).
 */

#include "internal.h"


enum {
    MAX_DEPTH = 8
};

typedef struct {
    uint32_t labels_at;
    uint32_t nlabels;
    MsfSemaFacts facts;
    int32_t decl;
    uint32_t name;
} InitEntry;

typedef struct {
    InitEntry *v;
    uint32_t n;
    uint32_t cap;
    uint32_t *labels;
    MsfSemaTy *types;
    uint32_t nparams;
    uint32_t cap_params;
} InitList;

static void init_list_free(InitList *list) {
    free(list->v);
    free(list->labels);
    free(list->types);
    *list = (InitList) { 0 };
}

static InitEntry *init_list_push(Bind *bind, InitList *list, InitEntry entry) {
    if (list->n == list->cap) {
        uint32_t next_cap = list->cap ? list->cap * 2 : 8;
        InitEntry *next = realloc(list->v, next_cap * sizeof *next);
        if (next == NULL) {
            bind->out->out_of_memory = true;
            return NULL;
        }
        list->v = next;
        list->cap = next_cap;
    }
    list->v[list->n] = entry;
    return &list->v[list->n++];
}

static bool init_list_push_param(Bind *bind, InitList *list, uint32_t label, MsfSemaTy ty) {
    if (list->nparams == list->cap_params) {
        uint32_t next_cap = list->cap_params ? list->cap_params * 2 : 16;
        uint32_t *next_labels = realloc(list->labels, next_cap * sizeof *next_labels);
        if (next_labels == NULL) {
            bind->out->out_of_memory = true;
            return false;
        }
        list->labels = next_labels;
        MsfSemaTy *next_types = realloc(list->types, next_cap * sizeof *next_types);
        if (next_types == NULL) {
            bind->out->out_of_memory = true;
            return false;
        }
        list->types = next_types;
        list->cap_params = next_cap;
    }
    list->labels[list->nparams] = label;
    list->types[list->nparams] = ty;
    list->nparams++;
    return true;
}

static bool init_list_copy_entry(
    Bind *bind,
    InitList *dst,
    const InitList *src,
    const InitEntry *entry
) {
    InitEntry copy = *entry;
    copy.labels_at = dst->nparams;
    for (uint32_t i = 0; i < entry->nlabels; i++) {
        if (!init_list_push_param(
                bind,
                dst,
                src->labels[entry->labels_at + i],
                src->types[entry->labels_at + i]
            )) {
            return false;
        }
    }
    return init_list_push(bind, dst, copy) != NULL;
}

static bool init_has_fact(const InitEntry *entry, MsfSemaFactId fact) {
    return fact >= 0 && msf_sema_facts_has(entry->facts, fact);
}


/* ============================================================================
 * SUPERCLASS RESOLUTION AND OWN INITIALIZER COLLECTION
 * ============================================================================ */

static bool is_type_of_kinds(Bind *bind, MsfSemaList kinds, uint32_t name) {
    uint32_t kind = MSF_SEMA_NO_NAME;
    bool is_final = false;
    return kind_of_type(bind, name, &kind, &is_final) && spelled_name(bind, kind, kinds);
}

static uint32_t find_superclass_with_node(
    Bind *bind,
    MsfSemaList kinds,
    uint32_t name,
    bool *local_out,
    uint32_t *written_node_out
) {
    const MsfSemaResult *out = bind->out;
    if (written_node_out != NULL) {
        *written_node_out = UINT32_MAX;
    }

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->name != name || type->extends) {
            continue;
        }
        for (uint32_t inh_idx = 0; inh_idx < type->ninherits; inh_idx++) {
            uint32_t candidate = out->inherits[type->inherits + inh_idx];
            if (is_type_of_kinds(bind, kinds, candidate)) {
                *local_out = true;
                if (written_node_out != NULL) {
                    *written_node_out = bind->inherit_node.v[type->inherits + inh_idx];
                }
                return candidate;
            }
        }
        return MSF_SEMA_NO_NAME;
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        for (int32_t idx = chain_in_module(bind, mod_idx, &module->types_by_name, name);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (mod_type->extends) {
                continue;
            }
            for (uint32_t inh_idx = 0; inh_idx < mod_type->ninherits; inh_idx++) {
                uint32_t candidate = msf_names_add_from(
                    bind->names,
                    &module->names,
                    module->inherits.v[mod_type->inherits + inh_idx]
                );
                if (candidate != UINT32_MAX && is_type_of_kinds(bind, kinds, candidate)) {
                    *local_out = mod_idx == 0;
                    return candidate;
                }
            }
            return MSF_SEMA_NO_NAME;
        }
    }
    return MSF_SEMA_NO_NAME;
}

uint32_t superclass_of_kinds(Bind *bind, MsfSemaList kinds, uint32_t name, bool *local) {
    return find_superclass_with_node(bind, kinds, name, local, NULL);
}

static uint32_t class_superclass_of(Bind *bind, uint32_t name, bool *local) {
    return superclass_of_kinds(bind, bind->rules->initializers.kinds, name, local);
}

uint32_t superclass_named(Bind *bind, uint32_t name) {
    bool local = false;
    return is_type_of_kinds(bind, bind->rules->initializers.kinds, name)
        ? class_superclass_of(bind, name, &local)
        : MSF_SEMA_NO_NAME;
}

uint32_t superclass_written(Bind *bind, uint32_t name) {
    bool local = false;
    uint32_t written = UINT32_MAX;
    if (is_type_of_kinds(bind, bind->rules->initializers.kinds, name)) {
        find_superclass_with_node(
            bind,
            bind->rules->initializers.kinds,
            name,
            &local,
            &written
        );
    }
    return written;
}

static void collect_own_inits(Bind *bind, uint32_t name, InitList *out_inits) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    const MsfSemaResult *out = bind->out;
    *out_inits = (InitList) { 0 };

    const FileTypes *types_index = file_types(bind);
    const FileDecls *decls_index = file_decls(bind);
    int32_t type_head = (types_index != NULL && decls_index != NULL)
        ? chain(&types_index->by_name, name)
        : -1;

    for (int32_t type_idx = type_head;
         type_idx >= 0;
         type_idx = types_index->by_name.next[type_idx]) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->extends || type->scope < 0) {
            continue;
        }
        for (int32_t decl_idx = chain(&decls_index->by_scope, (uint32_t)type->scope);
             decl_idx >= 0;
             decl_idx = decls_index->by_scope.next[decl_idx]) {
            const MsfDecl *decl = &out->decls[decl_idx];
            if (decl->implicit || !msf_sema_facts_has(decl->facts, rule->init)) {
                continue;
            }
            uint32_t start = out_inits->nparams;
            uint32_t count = 0;
            for (uint32_t idx = 0; decl->sig != MSF_SEMA_NO_NAME && idx < decl->nsig; idx++) {
                if (!init_list_push_param(
                        bind,
                        out_inits,
                        out->sigs[decl->sig + idx].label,
                        out->sigs[decl->sig + idx].type
                    )) {
                    return;
                }
                count++;
            }
            if (init_list_push(
                    bind,
                    out_inits,
                    (InitEntry) {
                        .labels_at = start,
                        .nlabels = count,
                        .facts = decl->facts,
                        .decl = decl_idx,
                        .name = name_with_labels(bind, decl),
                    }
                ) == NULL) {
                return;
            }
        }
        return;
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        for (int32_t idx = chain_in_module(bind, mod_idx, &module->types_by_name, name);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (mod_type->extends) {
                continue;
            }
            for (uint32_t mem_idx = 0; mem_idx < mod_type->nmembers; mem_idx++) {
                const ModuleDecl *mod_decl = &module->members.v[mod_type->members + mem_idx];
                MsfSemaFacts mod_facts = module_decl_facts(bind, mod_idx, mod_decl);
                if (!msf_sema_facts_has(mod_facts, rule->init)) {
                    continue;
                }
                uint32_t start = out_inits->nparams;
                uint32_t count = 0;
                for (uint32_t sig_idx = 0;
                     mod_decl->sig != MSF_SEMA_NO_NAME && sig_idx < mod_decl->nsig;
                     sig_idx++) {
                    uint32_t raw_lbl = module->sigs.v[mod_decl->sig + sig_idx].label;
                    MsfSemaTy param_ty = module->sigs.v[mod_decl->sig + sig_idx].type;
                    if (param_ty.kind != MSF_SEMA_TY_NONE && !import_ty(bind, module, &param_ty, 0)) {
                        param_ty = ty_none();
                    }
                    uint32_t lbl = raw_lbl == MSF_SEMA_NO_NAME
                        ? raw_lbl
                        : msf_names_add_from(bind->names, &module->names, raw_lbl);
                    if (raw_lbl != MSF_SEMA_NO_NAME && lbl == UINT32_MAX) {
                        bind->out->out_of_memory = true;
                        return;
                    }
                    if (!init_list_push_param(bind, out_inits, lbl, param_ty)) {
                        return;
                    }
                    count++;
                }
                if (init_list_push(
                        bind,
                        out_inits,
                        (InitEntry) {
                            .labels_at = start,
                            .nlabels = count,
                            .facts = mod_facts,
                            .decl = -1,
                            .name = module_labels_name(bind, module, mod_decl),
                        }
                    ) == NULL) {
                    return;
                }
            }
            return;
        }
    }
}


/* ============================================================================
 * SYNTHESIZED MEMBERWISE AND DEFAULT INITIALIZERS
 * ============================================================================ */

static int classify_memberwise_property(const MsfSemaMemberwise *rule, MsfSemaFacts facts) {
    if (msf_sema_facts_some(facts, rule->unless)) {
        return -1;
    }
    if (!msf_sema_facts_has(facts, rule->stored) || msf_sema_facts_some(facts, rule->but)) {
        return 0;
    }
    if (msf_sema_facts_any(rule->skip) && msf_sema_facts_all(facts, rule->skip)) {
        return 0;
    }
    for (uint8_t idx = 0; idx < rule->ndefaults; idx++) {
        if (msf_sema_facts_any(rule->defaults[idx]) &&
            msf_sema_facts_all(facts, rule->defaults[idx])) {
            return 2;
        }
    }
    return 1;
}

static MsfSemaTy memberwise_param_type(Bind *bind, const MsfDecl *decl) {
    const MsfSemaTyped *rule = typed_rule(bind, decl);
    bool has_written_type = rule != NULL && rule->how == MSF_SEMA_TYPED_TYPE;
    return (decl->held_rule != 0 && !has_written_type)
        ? ty_none()
        : nested_in_scope(bind, decl->scope, decl->type);
}

static int own_module_memberwise(Bind *bind, uint32_t name, bool empty_only, ParamBuf *params) {
    const MsfSemaMemberwise *rule = &bind->rules->memberwise;
    const MsfModule *own_mod = bind->universe[0];

    for (int32_t idx = chain_in_module(bind, 0, &own_mod->types_by_name, name);
         idx >= 0;
         idx = own_mod->types_by_name.next[idx]) {
        const ModuleType *mod_type = &own_mod->types.v[idx];
        if (mod_type->extends) {
            continue;
        }

        int all_default = 1;
        for (uint32_t mem_idx = 0; mem_idx < mod_type->nmembers; mem_idx++) {
            const ModuleDecl *mod_decl = &own_mod->members.v[mod_type->members + mem_idx];
            int kind = classify_memberwise_property(rule, module_decl_facts(bind, 0, mod_decl));
            if (kind < 0) {
                return -1;
            }
            if (kind == 1) {
                all_default = 0;
            }
            if (kind == 0) {
                continue;
            }

            MsfSemaTy param_ty = mod_decl->type;
            if (param_ty.kind != MSF_SEMA_TY_NONE && !import_ty(bind, own_mod, &param_ty, 0)) {
                param_ty = ty_none();
            }
            uint32_t label = msf_names_add_from(bind->names, &own_mod->names, mod_decl->name);
            if (label == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return -1;
            }
            MsfSemaParam param = {
                .label = label,
                .flags = kind == 2 ? MSF_SEMA_PARAM_DEFAULT : 0,
                .type = param_ty,
            };
            if (!param_buf_push(params, param, &bind->out->out_of_memory)) {
                return -1;
            }
        }

        if (empty_only) {
            param_buf_clear(params);
            return all_default;
        }
        return 1;
    }
    return 0;
}

int implicit_init(Bind *bind, uint32_t name, ParamBuf *params) {
    int32_t single_type = -1;
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        if (bind->out->types[type_idx].name == name && !bind->out->types[type_idx].extends) {
            single_type = single_type == -1 ? (int32_t)type_idx : -2;
        }
    }
    return implicit_init_of(bind, name, single_type >= 0 ? single_type : -1, params);
}

static bool resolve_memberwise_kind(
    Bind *bind,
    uint32_t name,
    int32_t only_type_idx,
    uint32_t *kind_out
) {
    bool is_final = false;
    if (only_type_idx >= 0 && bind->out->types[only_type_idx].kind != MSF_SEMA_NO_NAME) {
        *kind_out = bind->out->types[only_type_idx].kind;
        return true;
    }
    return kind_of_type(bind, name, kind_out, &is_final);
}

int implicit_init_of(Bind *bind, uint32_t name, int32_t only_type_idx, ParamBuf *params) {
    const MsfSemaMemberwise *rule = &bind->rules->memberwise;
    param_buf_clear(params);
    if ((rule->kinds.n == 0 && rule->empty.n == 0) || rule->stored < 0) {
        return 0;
    }
    if (only_type_idx >= 0) {
        name = bind->out->types[only_type_idx].name;
    }

    uint32_t kind = MSF_SEMA_NO_NAME;
    if (!resolve_memberwise_kind(bind, name, only_type_idx, &kind)) {
        return -1;
    }

    bool empty_only = spelled_name(bind, kind, rule->empty);
    if (!empty_only && !spelled_name(bind, kind, rule->kinds)) {
        return 0;
    }

    InitList own = { 0 };
    collect_own_inits(bind, name, &own);
    bool has_designated = false;
    for (uint32_t idx = 0; idx < own.n; idx++) {
        if (!init_has_fact(&own.v[idx], bind->rules->initializers.convenience)) {
            has_designated = true;
            break;
        }
    }
    init_list_free(&own);
    if (has_designated) {
        return 0;
    }

    if (empty_only) {
        bool local = false;
        if (class_superclass_of(bind, name, &local) != MSF_SEMA_NO_NAME) {
            return -1;
        }
    }

    const MsfSemaResult *out = bind->out;
    const FileDecls *decls_index = file_decls(bind);
    int all_default = 1;
    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->name != name ||
            type->extends ||
            type->scope < 0 ||
            (only_type_idx >= 0 && type_idx != (size_t)only_type_idx)) {
            continue;
        }

        int32_t dhead = decls_index != NULL ? chain(&decls_index->by_scope, (uint32_t)type->scope) : -1;
        for (int32_t decl_idx = dhead;
             decl_idx >= 0;
             decl_idx = decls_index->by_scope.next[decl_idx]) {
            const MsfDecl *decl = &out->decls[decl_idx];
            if (decl->implicit) {
                continue;
            }
            int prop_kind = classify_memberwise_property(rule, decl->facts);
            if (prop_kind < 0) {
                return -1;
            }
            if (prop_kind == 1) {
                all_default = 0;
            }
            if (prop_kind != 0) {
                MsfSemaParam param = {
                    .label = decl->name,
                    .flags = prop_kind == 2 ? MSF_SEMA_PARAM_DEFAULT : 0,
                    .type = memberwise_param_type(bind, decl),
                };
                if (!param_buf_push(params, param, &bind->out->out_of_memory)) {
                    return -1;
                }
            }
        }

        if (empty_only) {
            param_buf_clear(params);
            return all_default;
        }
        return 1;
    }

    if (only_type_idx < 0 && bind->nuniverse != 0) {
        return own_module_memberwise(bind, name, empty_only, params);
    }
    return 0;
}

bool implicit_init_alongside(
    Bind *bind,
    uint32_t name,
    int32_t only_type_idx,
    const MsfSemaParam *params,
    uint32_t param_count
) {
    const MsfSemaMemberwise *rule = &bind->rules->memberwise;
    if (param_count == 0 || rule->alongside.n == 0) {
        return false;
    }
    for (uint32_t idx = 0; idx < param_count; idx++) {
        if ((params[idx].flags & MSF_SEMA_PARAM_DEFAULT) == 0) {
            return false;
        }
    }
    if (only_type_idx >= 0) {
        name = bind->out->types[only_type_idx].name;
    }

    uint32_t kind = MSF_SEMA_NO_NAME;
    return resolve_memberwise_kind(bind, name, only_type_idx, &kind) &&
           spelled_name(bind, kind, rule->alongside);
}


/* ============================================================================
 * CLASS INITIALIZER INHERITANCE QUERIES
 * ============================================================================ */

bool inherits_initializers(Bind *bind, uint32_t name) {
    const MsfSemaInitializers *init_rule = &bind->rules->initializers;
    const MsfSemaMemberwise *stored_rule = &bind->rules->memberwise;
    const MsfSemaResult *out = bind->out;

    const FileDecls *decls_index = file_decls(bind);
    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->name != name || type->extends || type->scope < 0) {
            continue;
        }
        int32_t dhead = decls_index != NULL ? chain(&decls_index->by_scope, (uint32_t)type->scope) : -1;
        for (int32_t decl_idx = dhead;
             decl_idx >= 0;
             decl_idx = decls_index->by_scope.next[decl_idx]) {
            const MsfDecl *decl = &out->decls[decl_idx];
            if (decl->implicit) {
                continue;
            }
            if (init_rule->init >= 0 &&
                msf_sema_facts_has(decl->facts, init_rule->init) &&
                (init_rule->convenience < 0 ||
                 !msf_sema_facts_has(decl->facts, init_rule->convenience))) {
                return false;
            }
            if (stored_rule->stored >= 0 &&
                classify_memberwise_property(stored_rule, decl->facts) == 1) {
                return false;
            }
        }
        return true;
    }
    return true;
}

bool target_is_convenience(Bind *bind, uint32_t target) {
    MsfSemaFactId convenience = bind->rules->initializers.convenience;
    if (target == MSF_SEMA_OUTSIDE || convenience < 0) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        return msf_sema_facts_has(bind->out->decls[target].facts, convenience);
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from == FROM_MODULE) {
        return false;
    }
    MsfSemaFacts facts = module_decl_facts(
        bind,
        from->module,
        module_decl_at(bind->universe[from->module], from->from, from->index)
    );
    return msf_sema_facts_has(facts, convenience);
}

static bool same_init_labels(
    const InitList *first_list,
    const InitEntry *first,
    const InitList *second_list,
    const InitEntry *second
) {
    if (first->nlabels != second->nlabels) {
        return false;
    }
    for (uint32_t idx = 0; idx < first->nlabels; idx++) {
        if (first_list->labels[first->labels_at + idx] !=
            second_list->labels[second->labels_at + idx]) {
            return false;
        }
    }
    return true;
}

static void collect_designated_inits(
    Bind *bind,
    uint32_t name,
    InitList *out_inits,
    bool *local_inout,
    int depth
) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    InitList own = { 0 };
    collect_own_inits(bind, name, &own);
    *out_inits = (InitList) { 0 };

    for (uint32_t idx = 0; idx < own.n; idx++) {
        if (!init_has_fact(&own.v[idx], rule->convenience)) {
            if (!init_list_copy_entry(bind, out_inits, &own, &own.v[idx])) {
                init_list_free(&own);
                return;
            }
        }
    }
    if (out_inits->n != 0 || depth >= MAX_DEPTH || !inherits_initializers(bind, name)) {
        init_list_free(&own);
        return;
    }

    bool super_local = false;
    uint32_t super_name = class_superclass_of(bind, name, &super_local);
    if (super_name != MSF_SEMA_NO_NAME) {
        init_list_free(&own);
        *local_inout &= super_local;
        collect_designated_inits(bind, super_name, out_inits, local_inout, depth + 1);
        return;
    }

    ParamBuf implicit_params = { 0 };
    if (own.n == 0 &&
        implicit_init(bind, name, &implicit_params) == 1 &&
        implicit_params.count == 0) {
        init_list_push(
            bind,
            out_inits,
            (InitEntry) {
                .labels_at = 0,
                .nlabels = 0,
                .facts = { { 0 } },
                .decl = -1,
                .name = MSF_SEMA_NO_NAME,
            }
        );
    }
    param_buf_free(&implicit_params);
    init_list_free(&own);
}

static bool same_init_param_types(
    Bind *bind,
    const InitList *first_list,
    const InitEntry *first,
    const InitList *second_list,
    const InitEntry *second
) {
    for (uint32_t idx = 0; idx < first->nlabels && idx < second->nlabels; idx++) {
        if (same_ty(
                bind,
                first_list->types[first->labels_at + idx],
                second_list->types[second->labels_at + idx]
            ) != SAME_YES) {
            return false;
        }
    }
    return first->nlabels == second->nlabels;
}

bool inherits_convenience_initializers(Bind *bind, uint32_t name) {
    const MsfSemaInitializers *init_rule = &bind->rules->initializers;
    bool super_local = false;
    uint32_t super_name = class_superclass_of(bind, name, &super_local);
    if (super_name == MSF_SEMA_NO_NAME) {
        return true;
    }

    InitList own = { 0 };
    InitList available = { 0 };
    collect_own_inits(bind, name, &own);
    collect_designated_inits(bind, super_name, &available, &super_local, 0);

    bool ok = true;
    for (uint32_t req_idx = 0; req_idx < available.n; req_idx++) {
        bool overridden = false;
        for (uint32_t own_idx = 0; own_idx < own.n && !overridden; own_idx++) {
            overridden = !init_has_fact(&own.v[own_idx], init_rule->convenience) &&
                         same_init_labels(&own, &own.v[own_idx], &available, &available.v[req_idx]);
        }
        if (!overridden) {
            ok = false;
            break;
        }
    }
    init_list_free(&own);
    init_list_free(&available);
    return ok;
}


/* ============================================================================
 * INITIALIZER OVERRIDE, REQUIRED, AND DELEGATION CHECKS
 * ============================================================================ */

static bool body_calls_receiver_member(
    const Bind *bind,
    uint32_t decl_idx,
    uint32_t base_offset,
    uint32_t base_len,
    uint32_t member_offset,
    uint32_t member_len
) {
    const char *text = bind->rules->text;
    if (base_len == 0 || member_len == 0) {
        return false;
    }

    uint32_t *todo = NULL;
    size_t ntodo = 0;
    size_t rtodo = 0;
    bool found = false;

    PUSH(bind->out, todo, ntodo, rtodo, bind->parent[bind->out->decls[decl_idx].node]);
    while (ntodo != 0 && !found) {
        const MsfParserNode *cur_node = node(bind, todo[--ntodo]);
        for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
            PUSH(bind->out, todo, ntodo, rtodo, kid(bind, cur_node, idx));
        }

        if (cur_node->kind == MSF_PARSER_LEAF ||
            cur_node->nkids < 3 ||
            !node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CHAIN)) {
            continue;
        }

        const MsfParserNode *base_node = node(bind, kid(bind, cur_node, 0));
        const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, cur_node, 1))->kind);
        const MsfSemaStep *call = step_rule(bind, node(bind, kid(bind, cur_node, 2))->kind);
        uint32_t name_id = (step != NULL && step->how == MSF_SEMA_STEP_MEMBER)
            ? kid_in(bind, node(bind, kid(bind, cur_node, 1)), step->field)
            : UINT32_MAX;
        if (base_node->kind != MSF_PARSER_LEAF ||
            name_id == UINT32_MAX ||
            call == NULL ||
            (call->how != MSF_SEMA_STEP_CALL && call->how != MSF_SEMA_STEP_TRAILING)) {
            continue;
        }

        const MsfLexerToken *base_tok = &bind->tokens[base_node->first];
        const MsfLexerToken *name_tok = &bind->tokens[node(bind, name_id)->first];
        found = same_bytes(
                    bind->src + base_tok->pos,
                    base_tok->len,
                    text + base_offset,
                    base_len
                ) &&
                same_bytes(
                    bind->src + name_tok->pos,
                    name_tok->len,
                    text + member_offset,
                    member_len
                );
    }

    free(todo);
    return found;
}

static bool initializer_delegates_to_self(const Bind *bind, uint32_t decl_idx) {
    const MsfSemaInitCalls *calls = &bind->rules->init_calls;
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    return body_calls_receiver_member(
        bind,
        decl_idx,
        calls->delegate_base,
        calls->ndelegate_base,
        rule->call_member,
        rule->ncall_member
    );
}

static bool initializer_calls_any_init(const Bind *bind, uint32_t decl_idx) {
    const MsfSemaInitCalls *calls = &bind->rules->init_calls;
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    return body_calls_receiver_member(
               bind,
               decl_idx,
               calls->super_base,
               calls->nsuper_base,
               rule->call_member,
               rule->ncall_member
           ) ||
           initializer_delegates_to_self(bind, decl_idx);
}

static void report_init_diag(
    Bind *bind,
    int16_t diag,
    uint32_t token,
    uint32_t name,
    uint32_t other
) {
    MsfSemaResult *out = bind->out;
    if (diag >= 0) {
        PUSH(
            out,
            out->diags,
            out->ndiags,
            out->diags_cap,
            (MsfSemaDiag) { (uint32_t)diag, token, name, other, MSF_SEMA_NO_NAME }
        );
    }
}

static uint32_t missing_init_token(const Bind *bind, uint32_t last_tok) {
    if (bind->rules->initializers.missing_at != MSF_SEMA_PLACE_NEXT_LINE || last_tok == 0) {
        return last_tok;
    }
    uint32_t prev_line = bind->tokens[last_tok - 1].line;
    if (bind->tokens[last_tok].line != prev_line) {
        return last_tok;
    }
    uint32_t tok_idx = last_tok + 1;
    while (tok_idx < bind->tree->ntokens &&
           bind->tokens[tok_idx].line == prev_line &&
           bind->tokens[tok_idx].len != 0) {
        tok_idx++;
    }
    return tok_idx < bind->tree->ntokens ? tok_idx : last_tok;
}

static bool is_class_declaration(Bind *bind, const MsfSemaType *type) {
    return !type->extends &&
           type->kind != MSF_SEMA_NO_NAME &&
           spelled_name(bind, type->kind, bind->rules->initializers.kinds);
}

typedef struct {
    size_t type_index;
    uint32_t super_name;
    InitList own;
    InitList available;
    bool available_local;
} ClassInits;

static void class_inits_free(ClassInits *class_inits) {
    init_list_free(&class_inits->own);
    init_list_free(&class_inits->available);
}

static bool load_class_inits(Bind *bind, size_t type_idx, ClassInits *out_class) {
    *out_class = (ClassInits) { 0 };
    const MsfSemaType *type = &bind->out->types[type_idx];
    bool local = false;
    out_class->super_name = class_superclass_of(bind, type->name, &local);
    if (out_class->super_name == MSF_SEMA_NO_NAME) {
        return false;
    }

    out_class->type_index = type_idx;
    collect_own_inits(bind, type->name, &out_class->own);
    out_class->available_local = local;
    collect_designated_inits(
        bind,
        out_class->super_name,
        &out_class->available,
        &out_class->available_local,
        0
    );
    return true;
}

static void check_init_overrides(Bind *bind, const ClassInits *class_inits) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    const MsfSemaResult *out = bind->out;
    if (!class_inits->available_local) {
        return;
    }

    for (uint32_t own_idx = 0; own_idx < class_inits->own.n; own_idx++) {
        const InitEntry *own_init = &class_inits->own.v[own_idx];
        if (own_init->decl < 0) {
            continue;
        }

        if (init_has_fact(own_init, rule->override_) &&
            !init_has_fact(own_init, rule->required) &&
            rule->required_override >= 0) {
            for (uint32_t sup_idx = 0; sup_idx < class_inits->available.n; sup_idx++) {
                const InitEntry *sup_init = &class_inits->available.v[sup_idx];
                if (init_has_fact(sup_init, rule->required) &&
                    same_init_labels(&class_inits->own, own_init, &class_inits->available, sup_init) &&
                    same_init_param_types(
                        bind,
                        &class_inits->own,
                        own_init,
                        &class_inits->available,
                        sup_init
                    )) {
                    report_init_diag(
                        bind,
                        rule->required_override,
                        out->decls[own_init->decl].token,
                        own_init->name,
                        MSF_SEMA_NO_NAME
                    );
                    break;
                }
            }
        }

        if (init_has_fact(own_init, rule->override_) || init_has_fact(own_init, rule->required)) {
            continue;
        }

        for (uint32_t sup_idx = 0; sup_idx < class_inits->available.n; sup_idx++) {
            const InitEntry *sup_init = &class_inits->available.v[sup_idx];
            if (same_init_labels(&class_inits->own, own_init, &class_inits->available, sup_init) &&
                same_init_param_types(
                    bind,
                    &class_inits->own,
                    own_init,
                    &class_inits->available,
                    sup_init
                )) {
                report_init_diag(
                    bind,
                    rule->override_needed,
                    out->decls[own_init->decl].token,
                    own_init->name,
                    MSF_SEMA_NO_NAME
                );
                break;
            }
        }
    }
}

static void check_required_inits(Bind *bind, const ClassInits *class_inits) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    uint32_t own_designated = 0;
    for (uint32_t idx = 0; idx < class_inits->own.n; idx++) {
        if (!init_has_fact(&class_inits->own.v[idx], rule->convenience)) {
            own_designated++;
        }
    }
    if (own_designated == 0) {
        return;
    }

    for (uint32_t sup_idx = 0; sup_idx < class_inits->available.n; sup_idx++) {
        const InitEntry *sup_init = &class_inits->available.v[sup_idx];
        if (!init_has_fact(sup_init, rule->required)) {
            continue;
        }

        bool provided = false;
        for (uint32_t own_idx = 0; own_idx < class_inits->own.n && !provided; own_idx++) {
            provided = same_init_labels(
                &class_inits->own,
                &class_inits->own.v[own_idx],
                &class_inits->available,
                sup_init
            );
        }
        if (!provided) {
            uint32_t end_tok = node(bind, bind->type_kept.v[class_inits->type_index].node)->end - 1;
            report_init_diag(
                bind,
                rule->required_missing,
                missing_init_token(bind, end_tok),
                sup_init->name,
                class_inits->super_name
            );
        }
    }
}

static bool decl_takes_exact_params(
    Bind *bind,
    const MsfDecl *decl,
    const MsfSemaParam *params,
    uint32_t param_count
) {
    if (decl->sig == MSF_SEMA_NO_NAME || decl->nsig != param_count) {
        return false;
    }
    for (uint32_t idx = 0; idx < param_count; idx++) {
        const MsfSemaParam *own = &bind->out->sigs[decl->sig + idx];
        if (own->label != params[idx].label || same_ty(bind, own->type, params[idx].type) != SAME_YES) {
            return false;
        }
    }
    return true;
}

static void check_memberwise_redeclared(Bind *bind) {
    const MsfSemaMemberwise *rule = &bind->rules->memberwise;
    const MsfSemaResult *out = bind->out;
    if (rule->redeclared < 0) {
        return;
    }

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        ParamBuf params = { 0 };
        if (type->extends ||
            !spelled_name(bind, type->kind, rule->kinds) ||
            implicit_init_of(bind, type->name, (int32_t)type_idx, &params) != 1) {
            param_buf_free(&params);
            continue;
        }

        const MsfSemaParam *param_data = param_buf_cdata(&params);
        bool all_default = true;
        for (uint32_t idx = 0; idx < params.count; idx++) {
            all_default &= (param_data[idx].flags & MSF_SEMA_PARAM_DEFAULT) != 0;
        }
        bool has_empty = params.count == 0 ||
                         (all_default && spelled_name(bind, type->kind, rule->alongside));

        const FileDecls *decls_index = file_decls(bind);
        for (size_t ext_idx = 0; ext_idx < out->ntypes; ext_idx++) {
            const MsfSemaType *ext = &out->types[ext_idx];
            if (!ext->extends || ext->name != type->name || ext->scope < 0) {
                continue;
            }
            int32_t dhead = decls_index != NULL
                ? chain(&decls_index->by_scope, (uint32_t)ext->scope)
                : -1;
            for (int32_t decl_idx = dhead;
                 decl_idx >= 0;
                 decl_idx = decls_index->by_scope.next[decl_idx]) {
                const MsfDecl *decl = &out->decls[decl_idx];
                if (decl->implicit ||
                    !msf_sema_facts_has(decl->facts, bind->rules->initializers.init)) {
                    continue;
                }
                if (has_empty && decl->sig != MSF_SEMA_NO_NAME && decl->nsig == 0) {
                    report_init_diag(
                        bind,
                        rule->redeclared_empty,
                        decl->token,
                        MSF_SEMA_NO_NAME,
                        MSF_SEMA_NO_NAME
                    );
                } else if (params.count != 0 &&
                           decl_takes_exact_params(bind, decl, param_data, params.count)) {
                    report_init_diag(
                        bind,
                        rule->redeclared,
                        decl->token,
                        name_with_labels(bind, decl),
                        MSF_SEMA_NO_NAME
                    );
                }
            }
        }
        param_buf_free(&params);
    }
}

bool check_initializers(Bind *bind) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    if (rule->init < 0 || !bind->closed) {
        return true;
    }

    check_memberwise_redeclared(bind);
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        ClassInits class_inits;
        if (!is_class_declaration(bind, &bind->out->types[type_idx]) ||
            !load_class_inits(bind, type_idx, &class_inits)) {
            continue;
        }
        check_init_overrides(bind, &class_inits);
        check_required_inits(bind, &class_inits);
        class_inits_free(&class_inits);
    }
    return true;
}

static void check_designated_delegation(Bind *bind, const MsfSemaType *type) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    const MsfSemaResult *out = bind->out;
    if (type->scope < 0) {
        return;
    }

    const FileDecls *decls_index = file_decls(bind);
    int32_t dhead = decls_index != NULL
        ? chain(&decls_index->by_scope, (uint32_t)type->scope)
        : -1;
    for (int32_t decl_idx = dhead;
         decl_idx >= 0;
         decl_idx = decls_index->by_scope.next[decl_idx]) {
        const MsfDecl *decl = &out->decls[decl_idx];
        if (!decl->implicit &&
            msf_sema_facts_has(decl->facts, rule->init) &&
            !(rule->convenience >= 0 && msf_sema_facts_has(decl->facts, rule->convenience)) &&
            bind->parent[decl->node] != UINT32_MAX &&
            initializer_delegates_to_self(bind, (uint32_t)decl_idx)) {
            report_init_diag(
                bind,
                bind->rules->init_calls.delegates,
                decl->token,
                type->name,
                MSF_SEMA_NO_NAME
            );
        }
    }
}

static void check_implicit_super_call(Bind *bind, const ClassInits *class_inits) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    const MsfSemaInitCalls *calls = &bind->rules->init_calls;
    const InitEntry *implicit_super = NULL;

    for (uint32_t idx = 0; idx < class_inits->available.n && implicit_super == NULL; idx++) {
        if (class_inits->available.v[idx].nlabels == 0) {
            implicit_super = &class_inits->available.v[idx];
        }
    }
    if (!class_inits->available_local ||
        implicit_super == NULL ||
        !init_has_fact(implicit_super, calls->throws)) {
        return;
    }

    for (uint32_t idx = 0; idx < class_inits->own.n; idx++) {
        const InitEntry *own_init = &class_inits->own.v[idx];
        if (own_init->decl < 0 ||
            init_has_fact(own_init, rule->convenience) ||
            init_has_fact(own_init, calls->throws) ||
            initializer_calls_any_init(bind, (uint32_t)own_init->decl)) {
            continue;
        }
        report_init_diag(
            bind,
            calls->super_throws,
            bind->out->decls[own_init->decl].token,
            own_init->name,
            MSF_SEMA_NO_NAME
        );
    }
}

bool check_init_calls(Bind *bind) {
    const MsfSemaInitializers *rule = &bind->rules->initializers;
    const MsfSemaInitCalls *calls = &bind->rules->init_calls;
    if (rule->init < 0 || calls->throws < 0 || !bind->closed) {
        return true;
    }

    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        const MsfSemaType *type = &bind->out->types[type_idx];
        if (!is_class_declaration(bind, type)) {
            continue;
        }
        check_designated_delegation(bind, type);
        ClassInits class_inits;
        if (load_class_inits(bind, type_idx, &class_inits)) {
            check_implicit_super_call(bind, &class_inits);
            class_inits_free(&class_inits);
        }
    }
    return true;
}
