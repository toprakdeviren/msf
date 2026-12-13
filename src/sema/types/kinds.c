/*
 * kinds.c — Nominal type kind/finality queries and compound labeled names.
 *
 * Answers nominal kind (`struct`, `class`, `enum`, `protocol`, `actor`),
 * finality, dynamic `Self` eligibility, nested type paths, and compound
 * declaration names (`f(a:_:)`) uniformly across both the current file
 * (`out->types`) and the imported `MsfModule` universe (`bind->universe`).
 */

#include "internal.h"

/* ============================================================================
 * TYPE PARAMETERS & NESTED TYPE DISAMBIGUATION
 * ============================================================================ */

static bool module_type_has_param(
    const MsfSemaTables *rules,
    const MsfModule *module,
    uint32_t mod_type_name,
    uint32_t mod_param_name
) {
    for (int32_t idx = chain(&module->types_by_name, mod_type_name);
         idx >= 0;
         idx = module->types_by_name.next[idx]) {
        const ModuleType *mod_type = &module->types.v[idx];
        bool is_proto = names_is_protocol_kind(rules, &module->names, mod_type->kind);
        for (uint32_t param_idx = 0;
             !mod_type->extends && !is_proto && param_idx < mod_type->nparams;
             param_idx++) {
            if (module->params.v[mod_type->params + param_idx] == mod_param_name) {
                return true;
            }
        }
        for (uint32_t mem_idx = 0; mem_idx < mod_type->nmembers; mem_idx++) {
            const ModuleDecl *member = &module->members.v[mod_type->members + mem_idx];
            if (member->name == mod_param_name && member->parameter) {
                return true;
            }
        }
    }
    return false;
}

static uint32_t module_name(const Bind *bind, const MsfModule *module, uint32_t name) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    return text ? msf_names_find(&module->names, text, length) : UINT32_MAX;
}

/*
 * Returns true if any non-extension declaration of `type_name` (in the file,
 * the module universe, or the file's own unsealed module during Pass 1) owns
 * a generic parameter or associated type named `param_name`.
 */
bool type_has_param(Bind *bind, uint32_t type_name, uint32_t param_name) {
    const MsfSemaResult *out = bind->out;
    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->name == type_name && !type->extends &&
            !name_is_protocol_kind(bind, type->kind)) {
            for (uint32_t param_idx = 0; param_idx < type->nparams; param_idx++) {
                if (out->params[type->params + param_idx] == param_name) {
                    return true;
                }
            }
        }
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        uint32_t mod_type_name = in_module(bind, mod_idx, type_name);
        uint32_t mod_param_name = in_module(bind, mod_idx, param_name);
        if (mod_type_name != UINT32_MAX && mod_param_name != UINT32_MAX &&
            module_type_has_param(
                bind->rules,
                bind->universe[mod_idx],
                mod_type_name,
                mod_param_name
            )) {
            return true;
        }
    }

    if (bind->nuniverse || !bind->module) {
        return false;
    }
    uint32_t mod_type_name = module_name(bind, bind->module, type_name);
    uint32_t mod_param_name = module_name(bind, bind->module, param_name);
    return mod_type_name != UINT32_MAX && mod_param_name != UINT32_MAX &&
           module_type_has_param(bind->rules, bind->module, mod_type_name, mod_param_name);
}

/*
 * Resolves an unqualified short type name (`RecordPermission`) to a unique
 * nested nominal (`AVAudioSession.RecordPermission`) when no top-level type or
 * alias carries `name` and exactly one nested type ends with `name`.
 */
uint32_t nested_one(Bind *bind, uint32_t name) {
    uint32_t length = 0;
    uint32_t found_name = MSF_SEMA_NO_NAME;
    uint32_t match_count = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    if (!text || memchr(text, '.', length)) {
        return name;
    }

    const FileTypes *ft = file_types(bind);
    if (!ft) {
        return name;
    }
    if (bind->nested_cand && !nested_candidate(bind, name) && !ft->nested) {
        return name;
    }
    if (universe_has_type_or_alias(bind, name) || chain(&ft->by_name, name) >= 0) {
        return name;
    }

    for (int32_t idx = chain(&ft->by_last, name); idx >= 0; idx = ft->by_last.next[idx]) {
        const MsfSemaType *type = &bind->out->types[idx];
        if (!type->extends && type->name != found_name) {
            match_count++;
            found_name = type->name;
        }
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = in_module(bind, mod_idx, name);
        if (mod_name == UINT32_MAX) {
            continue;
        }
        for (int32_t idx = chain(&module->nested_by_last, mod_name);
             idx >= 0;
             idx = module->nested_by_last.next[idx]) {
            uint32_t qualified =
                msf_names_add_from(bind->names, &module->names, module->types.v[idx].name);
            if (qualified != found_name) {
                match_count++;
                found_name = qualified;
            }
        }
    }
    return (match_count == 1) ? found_name : name;
}

bool nested_last(Bind *bind, uint32_t name) {
    const FileTypes *ft = file_types(bind);
    if (ft && chain(&ft->by_last, name) >= 0) {
        return true;
    }
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        if (chain_in_module(bind, mod_idx, &bind->universe[mod_idx]->nested_by_last, name) >= 0) {
            return true;
        }
    }
    return false;
}

/* ============================================================================
 * NOMINAL KIND, FINALITY & PATH QUERIES
 * ============================================================================ */

bool kind_of_type(Bind *bind, uint32_t name, uint32_t *kind_out, bool *final_out) {
    bool found = false;
    const MsfSemaResult *out = bind->out;
    uint32_t name_len = 0;
    const uint8_t *name_text = msf_names_text(bind->names, name, &name_len);
    bool is_qualified = name_text && memchr(name_text, '.', name_len) != NULL;

    if (!is_qualified) {
        uint32_t unique_nested = nested_one(bind, name);
        if (unique_nested != name) {
            return kind_of_type(bind, unique_nested, kind_out, final_out);
        }
        name_text = msf_names_text(bind->names, name, &name_len);
    }

    const FileTypes *ft = file_types(bind);
    for (int32_t idx = ft ? chain(&ft->by_name, name) : -1;
         idx >= 0;
         idx = ft->by_name.next[idx]) {
        const MsfSemaType *type = &out->types[idx];
        if (type->extends) {
            continue;
        }
        if ((type->nested && !is_qualified) || type->kind == MSF_SEMA_NO_NAME ||
            (found && (*kind_out != type->kind || *final_out != type->final))) {
            return false;
        }
        *kind_out = type->kind;
        *final_out = type->final;
        found = true;
    }

    QueuedType hits[64];
    uint32_t hit_count = name_text ? types_seen(bind, name_text, name_len, hits, 64) : 0;
    for (uint32_t hit_idx = 0; hit_idx < hit_count; hit_idx++) {
        const MsfModule *module = bind->universe[hits[hit_idx].module];
        const ModuleType *mod_type = &module->types.v[hits[hit_idx].type];
        if ((mod_type->nested && !is_qualified) || mod_type->kind == MSF_SEMA_NO_NAME) {
            return false;
        }
        uint32_t imported_kind = msf_names_add_from(bind->names, &module->names, mod_type->kind);
        if (imported_kind == UINT32_MAX ||
            (found && (*kind_out != imported_kind || *final_out != mod_type->final))) {
            return false;
        }
        *kind_out = imported_kind;
        *final_out = mod_type->final;
        found = true;
    }
    return found;
}

size_t type_path(Bind *bind, size_t type_index, char *buf, size_t buf_cap) {
    const TypeKept *kept = &bind->type_kept.v[type_index];
    const MsfParserNode *type_node = node(bind, kept->node);
    int32_t rule_idx = msf_sema_chain_first(&bind->rules->by_members, type_node->kind);
    size_t length = 0;
    bool found_enclosing = false;

    for (uint32_t anc = bind->parent[kept->node];
         anc != UINT32_MAX && !found_enclosing;
         anc = bind->parent[anc]) {
        for (size_t earlier = 0; earlier < type_index && !found_enclosing; earlier++) {
            if (bind->type_kept.v[earlier].node == anc) {
                length = type_path(bind, earlier, buf, buf_cap);
                if (length < buf_cap) {
                    buf[length++] = '.';
                }
                found_enclosing = true;
            }
        }
    }

    if (rule_idx < 0) {
        return length;
    }

    uint32_t leaves[8];
    uint32_t name_node = kid_in(bind, type_node, bind->rules->members[rule_idx].name);
    uint32_t leaf_count = name_leaves(bind, name_node, leaves, 8);
    for (uint32_t idx = 0; idx < leaf_count; idx++) {
        const MsfLexerToken *token = &bind->tokens[node(bind, leaves[idx])->first];
        if (idx > 0 && length < buf_cap) {
            buf[length++] = '.';
        }
        for (uint32_t ch = 0; ch < token->len && length < buf_cap; ch++) {
            buf[length++] = (char)bind->src[token->pos + ch];
        }
    }
    return length;
}

/* ============================================================================
 * COMPOUND LABELED DECLARATION NAMES & TARGET OWNERSHIP
 * ============================================================================ */

uint32_t name_with_labels(Bind *bind, const MsfDecl *decl) {
    if (decl->sig == MSF_SEMA_NO_NAME) {
        return decl->name;
    }

    U32Buf labels = {0};
    if (!u32_buf_reserve(&labels, decl->nsig, &bind->out->out_of_memory)) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t *label_data = u32_buf_data(&labels);
    for (uint32_t idx = 0; idx < decl->nsig; idx++) {
        label_data[idx] = bind->out->sigs[decl->sig + idx].label;
    }
    uint32_t result = compound_name(bind, bind->names, decl->name, label_data, decl->nsig);
    u32_buf_free(&labels);
    return result;
}

static uint32_t as_file_name(Bind *bind, const MsfModule *module, uint32_t mod_name) {
    uint32_t imported = msf_names_add_from(bind->names, &module->names, mod_name);
    if (imported == UINT32_MAX) {
        bind->out->out_of_memory = true;
    }
    return imported;
}

uint32_t module_labels_name(Bind *bind, const MsfModule *module, const ModuleDecl *decl) {
    if (decl->sig == MSF_SEMA_NO_NAME) {
        return as_file_name(bind, module, decl->name);
    }

    U32Buf labels = {0};
    if (!u32_buf_reserve(&labels, decl->nsig, &bind->out->out_of_memory)) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t *label_data = u32_buf_data(&labels);
    for (uint32_t idx = 0; idx < decl->nsig; idx++) {
        label_data[idx] = module->sigs.v[decl->sig + idx].label;
    }
    uint32_t result = compound_name(bind, &module->names, decl->name, label_data, decl->nsig);
    u32_buf_free(&labels);
    return result;
}

bool target_in_extension(Bind *bind, uint32_t target) {
    const MsfSemaResult *out = bind->out;
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        uint32_t scope = out->decls[target].scope;
        int32_t type_idx = (scope < out->nscopes) ? bind->scope_kept.v[scope].type_of : -1;
        return type_idx >= 0 && out->types[type_idx].extends;
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from != FROM_MEMBER) {
        return false;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *decl = module_decl_at(module, place->from, place->index);
    return decl->owner != UINT32_MAX && module->types.v[decl->owner].extends;
}

uint32_t target_owner_name(Bind *bind, uint32_t target) {
    const MsfSemaResult *out = bind->out;
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_NO_NAME;
    }
    if (!msf_sema_is_place(target)) {
        uint32_t scope = out->decls[target].scope;
        int32_t type_idx = (scope < out->nscopes) ? bind->scope_kept.v[scope].type_of : -1;
        return (type_idx >= 0) ? out->types[type_idx].name : MSF_SEMA_NO_NAME;
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from != FROM_MEMBER) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *decl = module_decl_at(module, place->from, place->index);
    if (decl->owner == UINT32_MAX) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t owner_name =
        msf_names_add_from(bind->names, &module->names, module->types.v[decl->owner].name);
    return (owner_name == UINT32_MAX) ? MSF_SEMA_NO_NAME : owner_name;
}

uint32_t target_labels_name(Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_NO_NAME;
    }
    if (!msf_sema_is_place(target)) {
        return name_with_labels(bind, &bind->out->decls[target]);
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfModule *module = bind->universe[place->module];
    uint32_t name = module_labels_name(bind, module, module_decl_at(module, place->from, place->index));
    return (name == UINT32_MAX) ? MSF_SEMA_NO_NAME : name;
}

bool owner_kind(Bind *bind, uint32_t target, uint32_t *kind_out) {
    bool is_final = false;
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (!msf_sema_is_place(target)) {
        const MsfDecl *decl = &bind->out->decls[target];
        int32_t type_idx =
            (decl->scope < bind->out->nscopes) ? bind->scope_kept.v[decl->scope].type_of : -1;
        bool is_enclosing_implicit = (decl->implicit && decl->typed == TYPED_ENCLOSING_IMPLICIT);
        return type_idx >= 0 && !is_enclosing_implicit &&
               kind_of_type(bind, bind->out->types[type_idx].name, kind_out, &is_final);
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from != FROM_MEMBER) {
        return false;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *mod_decl = module_decl_at(module, place->from, place->index);
    if (mod_decl->owner == UINT32_MAX) {
        return false;
    }
    uint32_t owner_name = as_file_name(bind, module, module->types.v[mod_decl->owner].name);
    return owner_name != UINT32_MAX && kind_of_type(bind, owner_name, kind_out, &is_final);
}

bool dynamic_self_kind(Bind *bind, uint32_t kind_name) {
    return bind->rules->dynamic_self_matches_itself &&
           spelled_name(bind, kind_name, bind->rules->dynamic_self_kinds);
}

bool dynamic_self(Bind *bind, uint32_t type_name) {
    uint32_t kind_name = MSF_SEMA_NO_NAME;
    bool is_final = false;
    return kind_of_type(bind, type_name, &kind_name, &is_final) && dynamic_self_kind(bind, kind_name);
}
