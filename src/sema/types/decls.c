/*
 * decls.c — Lazy cycle-safe declaration types, parameter arity, and substitutions.
 *
 * Computes per-declaration structural types (`ty_of_decl`, `function_value_ty`),
 * nominal generic parameter arity (`params_of`, `context_params_of`,
 * `outer_and_own_params`), and structural generic argument substitution
 * (`substitution_of`, `ty_map_args`, `put_arguments`).
 *
 * Invariants:
 *   - Memoizes declaration types in `bind->decl_memo` (`NOT_TYPED`, `TYPING`,
 *     `TYPED`), catching circular value declarations via `bind->typing` and
 *     recording `note_cycle` without infinite recursion.
 */

#include "internal.h"

/* ============================================================================
 * IMPLICIT & COLLECTION DECLARATION TYPES
 * ============================================================================ */

static MsfSemaTy collection_of(Bind *bind, MsfSemaTy elem_type) {
    if (!bind->rules->nnamed_type_ofs) {
        return ty_none();
    }
    const MsfSemaTypeOf *rule = &bind->rules->type_ofs[bind->rules->named_type_ofs[0]];
    MsfSemaTy collection = value_named_id(bind, spelling_name(bind, rule->names, 0));
    if (collection.kind != MSF_SEMA_TY_NONE && set_args(bind, &collection, &elem_type, 1)) {
        return collection;
    }
    return ty_none();
}

/* Stops at the first ancestor carrying any facts (the nearest enclosing declaration) so a
   member's implicit `self` does not inherit type-level facts from an outer type declaration. */
static bool node_or_declaration_has(Bind *bind, uint32_t node_id, unsigned fact_id) {
    for (int step = 0; step < 4 && node_id != UINT32_MAX; step++, node_id = bind->parent[node_id]) {
        MsfSemaFacts facts = node_facts_of(bind, node_id);
        if (msf_sema_facts_any(facts)) {
            return msf_sema_facts_has(facts, (int)fact_id);
        }
    }
    return false;
}

static bool implicit_is_type(Bind *bind, const MsfDecl *decl) {
    for (int32_t idx = msf_sema_chain_first(&bind->rules->by_implicit, node(bind, decl->node)->kind);
         idx >= 0;
         idx = bind->rules->by_implicit.next[idx]) {
        const MsfSemaImplicit *rule = &bind->rules->implicits[idx];
        if (rule->enclosing && rule->metatype >= 0 &&
            vocab_equals_name(bind, bind->rules->implicit_text_vocab[idx], decl->name) &&
            node_or_declaration_has(bind, decl->node, (unsigned)rule->metatype)) {
            return true;
        }
    }
    return false;
}

MsfSemaTy implicit_from_ty(Bind *bind, const Chains *chains, const MsfDecl *decl, int depth) {
    if (decl->typed_node >= bind->rules->nimplicits || decl->node == UINT32_MAX) {
        return ty_none();
    }

    const MsfSemaImplicit *rule = &bind->rules->implicits[decl->typed_node];
    if (rule->from_field) {
        for (uint32_t anc = decl->node; anc != UINT32_MAX; anc = bind->parent[anc]) {
            if (!rule->from_around.n || selects(bind, rule->from_around, node(bind, anc)->kind)) {
                uint32_t field_node = kid_in(bind, node(bind, anc), rule->from_field);
                if (field_node != UINT32_MAX) {
                    return type_node_ty(bind, chains, field_node, depth + 1);
                }
                if (rule->from_around.n) {
                    break;
                }
            }
        }
    }

    if (!rule->nfallback) {
        return ty_none();
    }
    uint32_t rule_idx = (uint32_t)(rule - bind->rules->implicits);
    MsfSemaTy fallback = value_named_vocab(bind, bind->rules->implicit_fallback_vocab[rule_idx]);
    return chains ? upgrade_protocol_value(bind, fallback) : fallback;
}

/* ============================================================================
 * LAZY CYCLE-SAFE DECLARATION TYPING
 * ============================================================================ */

MsfSemaTy ty_of_decl(Bind *bind, const Chains *chains, uint32_t decl_id, int depth) {
    if (!bind->decl_memo) {
        return bind->out->decls[decl_id].type;
    }

    TyMemo *memo = &bind->decl_memo[decl_id];
    if (memo->state == TYPED) {
        return memo->ty;
    }
    if (memo->state == TYPING) {
        note_cycle(bind, decl_id);
        return ty_none();
    }
    if (depth > EXPR_DEPTH || (memo->cut_below && depth + 1 >= memo->cut_below)) {
        bind->cuts++;
        return ty_none();
    }

    uint32_t cuts_before = bind->cuts;
    memo->state = TYPING;
    PUSH(bind->out, bind->typing.v, bind->typing.n, bind->typing.cap, decl_id);

    const MsfDecl *decl = &bind->out->decls[decl_id];
    const MsfSemaTyped *rule = typed_rule(bind, decl);
    MsfSemaTy type = decl->type;
    bool unsolved = rule &&
                    (rule->how == MSF_SEMA_TYPED_MATCHED || rule->how == MSF_SEMA_TYPED_EXPR) &&
                    !bind->out->expr_tys;

    if (rule && rule->how == MSF_SEMA_TYPED_MATCHED) {
        type = solved_ty(bind, decl->node);
    } else if (rule && rule->how == MSF_SEMA_TYPED_EXPR) {
        type = as_typed(bind, rule, solved_ty(bind, decl->typed_node));
        if (rule->optional >= 0 && msf_sema_facts_has(decl->facts, (unsigned)rule->optional) &&
            type.kind != MSF_SEMA_TY_NONE) {
            type = ty_wrap_optional(bind, type, false, false);
        }
        if (rule->nelement) {
            uint32_t elem_name = typed_element_name(bind, rule);
            type = elem_name == MSF_SEMA_NO_NAME
                       ? ty_none()
                       : member_type_named(bind, type, elem_name);
        }
        type = pattern_element(bind, decl, type);
    } else if (rule && rule->how == MSF_SEMA_TYPED_TYPE) {
        type = as_typed(bind, rule, type_node_ty(bind, chains, decl->typed_node, depth + 1));
        if (collected_param(bind, decl)) {
            type = collection_of(bind, type);
        } else {
            type.guess |= variadic_param(bind, decl);
        }
        type = pattern_element(bind, decl, type);
    } else if (ty_is_resolved(type) && !decl->parameter && decl->typed != TYPED_ENCLOSING_IMPLICIT) {
        type = upgrade_protocol_value(bind, type);
    }

    if (decl->typed == TYPED_FROM_IMPLICIT) {
        type = implicit_from_ty(bind, chains, decl, depth);
    }
    if (decl->typed == TYPED_ENCLOSING_IMPLICIT) {
        type = self_of_protocol(bind, type);
    }
    if (decl->typed == TYPED_ENCLOSING_IMPLICIT && implicit_is_type(bind, decl) &&
        ty_is_resolved(type)) {
        type = ty_wrap_metatype(bind, type, MSF_SEMA_METATYPE_TYPE);
    }
    if (decl->typed == TYPED_SUPERCLASS_IMPLICIT && type.kind == MSF_SEMA_TY_NONE) {
        MsfSemaTy around = enclosing_ty(bind, decl->scope);
        uint32_t super_name = (around.kind == MSF_SEMA_TY_NOMINAL)
                                  ? superclass_named(bind, around.name)
                                  : MSF_SEMA_NO_NAME;
        if (super_name != MSF_SEMA_NO_NAME) {
            uint32_t written = superclass_written(bind, around.name);
            type = (written == UINT32_MAX)
                       ? ty_nominal(super_name)
                       : type_node_ty(bind, chains, written, depth + 1);
        }
    }

    if (bind->typing.n) {
        bind->typing.n--;
    }

    if (unsolved) {
        *memo = (TyMemo){ty_none(), NOT_TYPED, 0};
    } else if (bind->cuts == cuts_before) {
        *memo = (TyMemo){type, TYPED, 0};
        if (type.nargs > 0) {
            tyargs_pin(bind);
        }
    } else {
        *memo = (TyMemo){ty_none(), NOT_TYPED, (uint8_t)(depth + 1)};
    }
    return type;
}

uint32_t enclosing_implicit(Bind *bind, const Chains *chains, uint32_t leaf_id) {
    const MsfSemaResult *out = bind->out;
    MsfSemaList names = bind->rules->enclosing_implicit_names;
    for (uint32_t idx = 0; idx < names.n; idx++) {
        uint32_t name = spelling_name(bind, names, idx);
        for (int32_t scope = (int32_t)scope_at(bind, leaf_id, UINT32_MAX);
             scope >= 0;
             scope = out->scopes[scope].parent) {
            for (int32_t decl_id = chain(chains, chain_key((uint32_t)scope, name));
                 decl_id >= 0;
                 decl_id = out->decls[decl_id].next) {
                if (out->decls[decl_id].implicit &&
                    out->decls[decl_id].typed == TYPED_ENCLOSING_IMPLICIT) {
                    return (uint32_t)decl_id;
                }
            }
        }
    }
    return UINT32_MAX;
}

bool member_target(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (msf_sema_is_place(target)) {
        return bind->place_from.v[msf_sema_place_index(target)].from == FROM_MEMBER;
    }
    uint32_t scope = bind->out->decls[target].scope;
    return scope < bind->out->nscopes && bind->scope_kept.v[scope].type_of >= 0;
}

MsfSemaTy decl_ty(Bind *bind, uint32_t decl_id) {
    if (!bind->decl_chains || !bind->decl_memo) {
        return ty_none();
    }
    return ty_of_decl(bind, bind->decl_chains, decl_id, 0);
}

MsfSemaTy function_value_ty(Bind *bind, uint32_t decl_id) {
    ParamBuf params = {0};
    MsfSemaTy result = decl_ty(bind, decl_id);
    const MsfSemaTables *rules = bind->rules;
    MsfSemaFacts facts = bind->out->decls[decl_id].facts;

    if (!result.calls || !target_signature(bind, decl_id, &params) ||
        (rules->typedthrow.typed >= 0 &&
         msf_sema_facts_has(facts, (unsigned)rules->typedthrow.typed))) {
        param_buf_free(&params);
        return ty_none();
    }
    result.calls = false;

    if ((result.kind == MSF_SEMA_TY_NOMINAL && !result.nargs &&
         params_of(bind, result.name, NULL) > 0) ||
        has_parameter(bind, result, 0)) {
        param_buf_free(&params);
        return ty_none();
    }

    const MsfSemaParam *param_data = param_buf_cdata(&params);
    uint32_t param_count = params.count;
    TyBuf parts = {0};
    if (!ty_buf_reserve(&parts, param_count + 1, &bind->out->out_of_memory)) {
        param_buf_free(&params);
        return ty_none();
    }

    MsfSemaTy *part_items = ty_buf_data(&parts);
    for (uint32_t idx = 0; idx < param_count; idx++) {
        part_items[idx] = param_data[idx].type;
        unsigned unsupported_flags =
            MSF_SEMA_PARAM_BYNAME | MSF_SEMA_PARAM_COLLECTED | MSF_SEMA_PARAM_VARIADIC;
        if (!ty_is_resolved(part_items[idx]) || part_items[idx].guess || part_items[idx].calls ||
            has_parameter(bind, part_items[idx], 0) ||
            (param_data[idx].flags & unsupported_flags)) {
            ty_buf_free(&parts);
            param_buf_free(&params);
            return ty_none();
        }
        part_items[idx].param_flags =
            (param_data[idx].flags & MSF_SEMA_PARAM_INOUT) ? MSF_SEMA_TY_PARAM_MARKED : 0;
    }

    result.param_flags = 0;
    part_items[param_count] = result;
    uint32_t shape = signature_shape(bind, param_data, param_count);
    if (shape == 0) {
        shape = plain_function_shape(bind);
    }
    if (shape == MSF_SEMA_NO_NAME) {
        ty_buf_free(&parts);
        param_buf_free(&params);
        return ty_none();
    }

    MsfSemaTy fn_type = ty_plain(MSF_SEMA_TY_FUNCTION, shape);
    fn_type.effects_known = true;
    for (uint32_t eff_idx = 0; eff_idx < rules->neffects; eff_idx++) {
        if (msf_sema_facts_some(facts, rules->effects[eff_idx].declared)) {
            fn_type.effects |= (uint8_t)(1u << eff_idx);
        }
    }

    bool stored = set_args(bind, &fn_type, part_items, param_count + 1);
    ty_buf_free(&parts);
    param_buf_free(&params);
    return stored ? fn_type : ty_none();
}

bool decl_conforms(Bind *bind, uint32_t decl_id, const MsfSemaFact *rule, uint32_t *type_name_out) {
    if (!bind->decl_chains || !bind->decl_memo) {
        return false;
    }
    MsfSemaTy type = ty_of_decl(bind, bind->decl_chains, decl_id, 0);
    if (!ty_is_resolved(type) || type.guess || type.calls || ty_is_parameter_like(type) ||
        type.kind == MSF_SEMA_TY_METATYPE) {
        return false;
    }
    if (!type_conforms_list(
            bind,
            type,
            rule->conforms,
            rule->conforms_unless,
            rule->conforms_structural
        )) {
        return false;
    }
    uint32_t spelled = ty_spelled(bind, type, false);
    if (spelled == MSF_SEMA_NO_NAME) {
        return false;
    }
    *type_name_out = spelled;
    return true;
}

bool type_declared_with(Bind *bind, uint32_t name, MsfSemaFactId fact, int depth) {
    if (fact < 0 || name == UINT32_MAX || depth > 8) {
        return false;
    }

    const MsfSemaResult *out = bind->out;
    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        if (out->decls[decl_id].name == name && !out->decls[decl_id].implicit &&
            msf_sema_facts_has(out->decls[decl_id].facts, fact)) {
            return true;
        }
    }
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        for (int32_t idx = chain_in_module(bind, mod_idx, &module->top_by_name, name);
             idx >= 0;
             idx = module->top_by_name.next[idx]) {
            if (msf_sema_facts_has(module->top.v[idx].facts, fact)) {
                return true;
            }
        }
    }

    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        for (uint32_t inh_idx = 0; type->name == name && inh_idx < type->ninherits; inh_idx++) {
            uint32_t inherited = out->inherits[type->inherits + inh_idx];
            if (inherited != name && type_declared_with(bind, inherited, fact, depth + 1)) {
                return true;
            }
        }
    }
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        for (int32_t idx = chain_in_module(bind, mod_idx, &module->types_by_name, name);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            for (uint32_t inh_idx = 0; inh_idx < mod_type->ninherits; inh_idx++) {
                uint32_t raw_inh = module->inherits.v[mod_type->inherits + inh_idx];
                uint32_t inherited = msf_names_add_from(bind->names, &module->names, raw_inh);
                if (inherited != UINT32_MAX && inherited != name &&
                    type_declared_with(bind, inherited, fact, depth + 1)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* ============================================================================
 * GENERIC PARAMETER ARITY & OUTER CONTEXT PARAMETERS
 * ============================================================================ */

static uint32_t raw_params_of(Bind *bind, uint32_t name, U32Buf *params) {
    if (params) {
        u32_buf_clear(params);
    }

    const MsfSemaResult *out = bind->out;
    const FileTypes *ft = file_types(bind);
    for (int32_t idx = ft ? chain(&ft->by_name, name) : -1;
         idx >= 0;
         idx = ft->by_name.next[idx]) {
        const MsfSemaType *type = &out->types[idx];
        if (type->extends || !type->nparams) {
            continue;
        }
        if (params) {
            if (!u32_buf_reserve(params, type->nparams, &bind->out->out_of_memory)) {
                return 0;
            }
            memcpy(
                u32_buf_data(params),
                &out->params[type->params],
                type->nparams * sizeof(uint32_t)
            );
            params->count = type->nparams;
        }
        return type->nparams;
    }

    uint32_t length = 0;
    const uint8_t *named = msf_names_text(bind->names, name, &length);
    uint8_t text[256];
    if (!named || length > sizeof text) {
        return 0;
    }
    memcpy(text, named, length);

    QueuedType hits[64];
    uint32_t hit_count = types_seen(bind, text, length, hits, 64);
    for (uint32_t hit_idx = 0; hit_idx < hit_count; hit_idx++) {
        const MsfModule *module = bind->universe[hits[hit_idx].module];
        const ModuleType *mod_type = &module->types.v[hits[hit_idx].type];
        uint32_t own_len = 0;
        const uint8_t *own = msf_names_text(&module->names, mod_type->name, &own_len);
        if (!mod_type->nparams || !own || !type_text_is(own, own_len, text, length)) {
            continue;
        }
        if (params) {
            if (!u32_buf_reserve(params, mod_type->nparams, &bind->out->out_of_memory)) {
                return 0;
            }
            uint32_t *dst = u32_buf_data(params);
            for (uint32_t param_idx = 0; param_idx < mod_type->nparams; param_idx++) {
                uint32_t raw_param = module->params.v[mod_type->params + param_idx];
                dst[param_idx] = msf_names_add_from(bind->names, &module->names, raw_param);
                if (dst[param_idx] == UINT32_MAX) {
                    bind->out->out_of_memory = true;
                    params->count = 0;
                    return 0;
                }
            }
            params->count = mod_type->nparams;
        }
        return mod_type->nparams;
    }
    return 0;
}

uint32_t params_of(Bind *bind, uint32_t name, U32Buf *params) {
    if (params) {
        u32_buf_clear(params);
    }
    return type_is_protocol(bind, name) ? 0 : raw_params_of(bind, name, params);
}

uint32_t primary_params_of(Bind *bind, uint32_t name, U32Buf *params) {
    if (params) {
        u32_buf_clear(params);
    }
    return type_is_protocol(bind, name) ? raw_params_of(bind, name, params) : 0;
}

uint32_t context_params_of(Bind *bind, uint32_t name, uint32_t arg_count, U32Buf *params) {
    if (params) {
        u32_buf_clear(params);
    }

    U32Buf own = {0};
    uint32_t own_count = params_of(bind, name, params ? &own : NULL);
    if (arg_count <= own_count) {
        if (params && own_count) {
            if (!u32_buf_reserve(params, own_count, &bind->out->out_of_memory)) {
                u32_buf_free(&own);
                return 0;
            }
            memcpy(u32_buf_data(params), u32_buf_cdata(&own), own_count * sizeof(uint32_t));
            params->count = own_count;
        }
        u32_buf_free(&own);
        return own_count;
    }

    uint32_t outer_name = find_dotted_outer(bind, name);
    uint32_t outer_count =
        (outer_name == UINT32_MAX)
            ? 0
            : context_params_of(bind, outer_name, arg_count - own_count, params);
    if (outer_count + own_count != arg_count) {
        if (params) {
            u32_buf_clear(params);
            if (own_count && u32_buf_reserve(params, own_count, &bind->out->out_of_memory)) {
                memcpy(u32_buf_data(params), u32_buf_cdata(&own), own_count * sizeof(uint32_t));
                params->count = own_count;
            } else if (own_count) {
                u32_buf_free(&own);
                return 0;
            }
        }
        u32_buf_free(&own);
        return own_count;
    }

    if (params && own_count) {
        if (!u32_buf_reserve(params, outer_count + own_count, &bind->out->out_of_memory)) {
            u32_buf_clear(params);
            u32_buf_free(&own);
            return 0;
        }
        memcpy(
            u32_buf_data(params) + outer_count,
            u32_buf_cdata(&own),
            own_count * sizeof(uint32_t)
        );
        params->count = outer_count + own_count;
    }
    u32_buf_free(&own);
    return outer_count + own_count;
}

uint32_t outer_and_own_params(
    Bind *bind,
    uint32_t name,
    U32Buf *params,
    uint32_t *outer_count_out
) {
    u32_buf_clear(params);
    U32Buf own = {0};
    uint32_t own_count = params_of(bind, name, &own);
    uint32_t outer_count = 0;
    uint32_t outer_name = find_dotted_outer(bind, name);

    if (outer_name != UINT32_MAX) {
        uint32_t nested_outer = 0;
        outer_count = outer_and_own_params(bind, outer_name, params, &nested_outer);
    }

    if (own_count) {
        if (!u32_buf_reserve(params, outer_count + own_count, &bind->out->out_of_memory)) {
            u32_buf_clear(params);
            u32_buf_free(&own);
            *outer_count_out = 0;
            return 0;
        }
        memcpy(
            u32_buf_data(params) + outer_count,
            u32_buf_cdata(&own),
            own_count * sizeof(uint32_t)
        );
        params->count = outer_count + own_count;
    }

    u32_buf_free(&own);
    *outer_count_out = outer_count;
    return outer_count + own_count;
}

uint32_t outer_args_of(Bind *bind, uint32_t name, uint32_t arg_count) {
    uint32_t own_count = params_of(bind, name, NULL);
    if (arg_count > own_count && context_params_of(bind, name, arg_count, NULL) == arg_count) {
        return arg_count - own_count;
    }
    return 0;
}

uint32_t enclosing_outer_generic_params(
    Bind *bind,
    uint32_t type_name,
    uint32_t own_arg_count,
    uint32_t site_node,
    U32Buf *out_params,
    uint32_t *out_outer_count
) {
    *out_outer_count = 0;
    if (type_name == optional_type_name(bind)) {
        return 0;
    }

    uint32_t outer_count = 0;
    uint32_t total_count = outer_and_own_params(bind, type_name, out_params, &outer_count);
    if (!outer_count || own_arg_count != total_count - outer_count) {
        return 0;
    }

    uint32_t type_len = 0;
    const uint8_t *type_text = msf_names_text(bind->names, type_name, &type_len);
    for (int32_t cur_scope = (int32_t)scope_at(bind, site_node, 0);
         cur_scope >= 0;
         cur_scope = bind->out->scopes[cur_scope].parent) {
        MsfSemaTy enc = enclosing_ty(bind, (uint32_t)cur_scope);
        if (enc.kind != MSF_SEMA_TY_NOMINAL) {
            continue;
        }
        uint32_t enc_len = 0;
        const uint8_t *enc_text = msf_names_text(bind->names, enc.name, &enc_len);
        if (type_text && enc_text && type_len > enc_len && type_text[enc_len] == '.' &&
            memcmp(type_text, enc_text, enc_len) == 0) {
            *out_outer_count = outer_count;
            return total_count;
        }
    }
    return 0;
}

/* ============================================================================
 * STRUCTURAL SUBSTITUTION & ARGUMENT MAPPING
 * ============================================================================ */

Substitution substitution_of(Bind *bind, const MsfSemaTy *base) {
    Substitution sub = {0};
    if (base->calls) {
        return sub;
    }

    if (base->kind == MSF_SEMA_TY_OPTIONAL && base->nargs == 1) {
        uint32_t optional = optional_type_name(bind);
        U32Buf opt_params = {0};
        if (optional != UINT32_MAX && params_of(bind, optional, &opt_params) >= 1) {
            MsfSemaTy wrapped = bind->out->tyargs[base->args];
            substitution_push(
                &sub,
                u32_buf_cdata(&opt_params)[0],
                wrapped,
                &bind->out->out_of_memory
            );
        }
        u32_buf_free(&opt_params);
        return sub;
    }

    MsfSemaTy nom = *base;
    if (nom.kind == MSF_SEMA_TY_EXISTENTIAL && nom.nargs == 1) {
        nom = bind->out->tyargs[nom.args];
    }
    if (nom.kind != MSF_SEMA_TY_NOMINAL || !nom.nargs) {
        return sub;
    }

    U32Buf names = {0};
    uint32_t param_count = type_is_protocol(bind, nom.name)
                               ? primary_params_of(bind, nom.name, &names)
                               : context_params_of(bind, nom.name, nom.nargs, &names);
    uint32_t count = (param_count < nom.nargs) ? param_count : nom.nargs;
    const uint32_t *name_items = u32_buf_cdata(&names);

    for (uint32_t idx = 0; idx < count; idx++) {
        if (!substitution_push(
                &sub,
                name_items[idx],
                bind->out->tyargs[nom.args + idx],
                &bind->out->out_of_memory
            )) {
            break;
        }
    }
    u32_buf_free(&names);
    return sub;
}

MsfSemaTy ty_map_args(
    Bind *bind,
    MsfSemaTy type,
    int depth,
    unsigned opts,
    TyMapFn fn,
    void *ctx
) {
    if (!type.nargs) {
        return type;
    }

    TyBuf args = {0};
    uint32_t count = type.nargs;
    if (!ty_buf_reserve(&args, count, &bind->out->out_of_memory)) {
        return (opts & TY_MAP_RETURN_ORIG_OOM) ? type : ty_none();
    }

    MsfSemaTy *arg_items = ty_buf_data(&args);
    bool changed = false;
    for (uint32_t idx = 0; idx < count; idx++) {
        MsfSemaTy orig = bind->out->tyargs[type.args + idx];
        uint8_t flags = orig.param_flags;
        arg_items[idx] = fn(bind, orig, depth + 1, ctx);
        if ((opts & TY_MAP_FAIL_ON_NONE) && arg_items[idx].kind == MSF_SEMA_TY_NONE) {
            ty_buf_free(&args);
            return ty_none();
        }
        arg_items[idx].param_flags = flags;
        changed |= (memcmp(&orig, &arg_items[idx], sizeof orig) != 0);
    }

    if (type.kind == MSF_SEMA_TY_OPTIONAL && count == 1 &&
        ((opts & TY_MAP_REWRAP_ALWAYS) || (changed && (opts & TY_MAP_REWRAP_OPT)))) {
        bool calls = type.calls;
        uint8_t param_flags = type.param_flags;
        MsfSemaTy made = ty_wrap_optional(bind, arg_items[0], type.iuo, type.explicit_optional);
        if (opts & TY_MAP_REWRAP_OPT) {
            made.calls = calls;
            made.param_flags = param_flags;
        }
        ty_buf_free(&args);
        return made;
    }

    bool stored = !changed || set_args(bind, &type, arg_items, count);
    ty_buf_free(&args);
    if (!stored && !(opts & TY_MAP_RETURN_ORIG_OOM)) {
        return ty_none();
    }
    return type;
}

static MsfSemaTy put_arguments_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    return put_arguments(bind, (const Substitution *)ctx, child, depth);
}

MsfSemaTy put_arguments(Bind *bind, const Substitution *sub, MsfSemaTy type, int depth) {
    uint32_t count = substitution_count(sub);
    if (!count || depth > TYPE_DEPTH || !ty_is_resolved(type)) {
        return type;
    }

    const uint32_t *names = substitution_names(sub);
    const MsfSemaTy *sub_args = substitution_cargs(sub);

    if (type.kind == MSF_SEMA_TY_DEPENDENT_MEMBER && type.nargs == 1) {
        MsfSemaTy base = put_arguments(bind, sub, bind->out->tyargs[type.args], depth + 1);
        if (base.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
        if (!ty_is_parameter_like(base) && bind->decl_chains) {
            MsfSemaTy resolved = member_type_named(bind, base, type.name);
            if (resolved.kind != MSF_SEMA_TY_NONE) {
                resolved.calls |= type.calls;
                resolved.param_flags = type.param_flags;
                return resolved;
            }
        }
        MsfSemaTy dep = ty_make_dependent(
            bind,
            base,
            type.name,
            type.bound,
            type.assoc_protocol,
            type.assoc_decl
        );
        dep.calls |= type.calls;
        dep.param_flags = type.param_flags;
        return dep;
    }

    bool can_substitute_leaf =
        type.kind == MSF_SEMA_TY_GENERIC_PARAM ||
        type.kind == MSF_SEMA_TY_DYNAMIC_SELF ||
        (type.kind == MSF_SEMA_TY_NOMINAL && !type.nargs && !type.top);
    if (can_substitute_leaf) {
        for (uint32_t idx = 0; idx < count; idx++) {
            bool trivial_identity =
                sub_args[idx].kind == MSF_SEMA_TY_GENERIC_PARAM &&
                sub_args[idx].name == type.name &&
                sub_args[idx].bound == MSF_SEMA_NO_NAME;
            if (type.name == names[idx] && sub_args[idx].kind != MSF_SEMA_TY_NONE &&
                !trivial_identity) {
                MsfSemaTy arg = sub_args[idx];
                arg.calls |= type.calls;
                arg.param_flags = type.param_flags;
                return arg;
            }
        }
    }

    return ty_map_args(bind, type, depth, TY_MAP_REWRAP_OPT, put_arguments_child, (void *)sub);
}
