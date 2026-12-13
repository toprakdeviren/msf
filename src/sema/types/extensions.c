/*
 * extensions.c — Pass-2 extension generic parameter and `Self` rewriting.
 *
 * Once the module universe (`bind->universe`) is linked in Pass 2, an
 * `extension Box` or `extension Collection` in the current file learns the
 * generic parameters and protocol associated types of the extended type
 * (which may live in another file or imported module). `refresh_extension_params`
 * rewrites bare nominal references in extension member declarations, signatures,
 * and `where` equations into `MSF_SEMA_TY_GENERIC_PARAM`,
 * `MSF_SEMA_TY_DYNAMIC_SELF`, or `MSF_SEMA_TY_DEPENDENT_MEMBER`, and upgrades
 * bare protocol value types into `MSF_SEMA_TY_EXISTENTIAL`.
 */

#include "internal.h"

/* ============================================================================
 * EXTENSION PARAMETER & PROTOCOL ASSOCIATED-TYPE REWRITING
 * ============================================================================ */

static bool name_in_list(const uint32_t *names, uint32_t count, uint32_t name) {
    for (uint32_t idx = 0; idx < count; idx++) {
        if (names[idx] == name) {
            return true;
        }
    }
    return false;
}

static bool scope_declares_param(
    const Bind *bind,
    const Chains *chains,
    uint32_t from_scope,
    uint32_t stop_scope,
    uint32_t name
) {
    const MsfSemaResult *out = bind->out;
    for (int32_t cur = (int32_t)from_scope; cur >= 0; cur = out->scopes[cur].parent) {
        for (int32_t decl_id = chain(chains, chain_key((uint32_t)cur, name));
             decl_id >= 0;
             decl_id = out->decls[decl_id].next) {
            if (out->decls[decl_id].parameter) {
                return true;
            }
        }
        if ((uint32_t)cur == stop_scope) {
            break;
        }
    }
    return false;
}

typedef struct {
    const Chains *chains;
    uint32_t scope;
    uint32_t ext_scope;
    uint32_t ext_name;
    uint32_t next_params;
    bool is_proto;
    const uint32_t *ext_params;
} RewriteExtCtx;

static MsfSemaTy rewrite_ext_ty(
    Bind *bind,
    const Chains *chains,
    uint32_t scope_id,
    uint32_t ext_scope,
    uint32_t ext_name,
    bool is_proto,
    const uint32_t *ext_params,
    uint32_t ext_param_count,
    MsfSemaTy type,
    int depth
);

static MsfSemaTy rewrite_ext_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    const RewriteExtCtx *rctx = ctx;
    return rewrite_ext_ty(
        bind,
        rctx->chains,
        rctx->scope,
        rctx->ext_scope,
        rctx->ext_name,
        rctx->is_proto,
        rctx->ext_params,
        rctx->next_params,
        child,
        depth
    );
}

static MsfSemaTy rewrite_ext_ty(
    Bind *bind,
    const Chains *chains,
    uint32_t scope_id,
    uint32_t ext_scope,
    uint32_t ext_name,
    bool is_proto,
    const uint32_t *ext_params,
    uint32_t ext_param_count,
    MsfSemaTy type,
    int depth
) {
    if (depth > TYPE_DEPTH || !ty_is_resolved(type)) {
        return type;
    }
    if (type.nargs) {
        RewriteExtCtx rctx = {
            chains,
            scope_id,
            ext_scope,
            ext_name,
            ext_param_count,
            is_proto,
            ext_params,
        };
        type = ty_map_args(bind, type, depth, TY_MAP_DEFAULT, rewrite_ext_child, &rctx);
        if (type.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }

    if (type.kind != MSF_SEMA_TY_NOMINAL || type.nargs || type.top || type.calls) {
        return type;
    }
    if (scope_declares_param(bind, chains, scope_id, ext_scope, type.name)) {
        return type;
    }

    if (type.name == self_name(bind)) {
        if (is_proto) {
            MsfSemaTy proto_self = ty_protocol_self(type.name, ext_name);
            proto_self.guess |= type.guess;
            return proto_self;
        }
        if (dynamic_self(bind, ext_name)) {
            MsfSemaTy dyn_self = ty_dynamic_self(type.name, ext_name);
            dyn_self.guess |= type.guess;
            return dyn_self;
        }
        if (!ext_param_count && ext_name != MSF_SEMA_NO_NAME) {
            MsfSemaTy concrete_self = named_ty(bind, MSF_SEMA_TY_NOMINAL, ext_name);
            concrete_self.guess |= type.guess;
            return concrete_self;
        }
        return type;
    }

    if (!is_proto) {
        if (name_in_list(ext_params, ext_param_count, type.name)) {
            MsfSemaTy gp = ty_generic_param(type.name, where_bound(bind, scope_id, type.name));
            gp.pack = type.pack;
            gp.guess = type.guess;
            return gp;
        }

        uint8_t copy[512];
        uint32_t length = 0;
        uint32_t first_len = 0;
        uint32_t head = UINT32_MAX;
        if (types_split_dotted_head(bind, type.name, copy, &length, &first_len, &head) &&
            name_in_list(ext_params, ext_param_count, head) &&
            !scope_declares_param(bind, chains, scope_id, ext_scope, head)) {
            MsfSemaTy root = ty_generic_param(head, where_bound(bind, scope_id, head));
            uint32_t members[DEP_MAX_PARTS];
            uint32_t member_count = 0;
            int tail_res = types_intern_dotted_tail(
                bind,
                copy,
                length,
                first_len + 1,
                false,
                members,
                &member_count
            );
            if (tail_res < 0) {
                return ty_none();
            }
            if (tail_res == 0) {
                return type;
            }
            return ty_dependent_chain(bind, root, members, member_count);
        }
        return type;
    }

    if (types_file_declares_type(bind, type.name)) {
        return type;
    }

    uint8_t copy[512];
    uint32_t length = 0;
    uint32_t first_len = 0;
    uint32_t head = UINT32_MAX;
    if (types_split_dotted_head(bind, type.name, copy, &length, &first_len, &head)) {
        uint32_t self_id = self_name(bind);
        if (head == self_id || associated_of(bind, chains, ext_name, head)) {
            MsfSemaTy root = ty_protocol_self(self_id, ext_name);
            if (head != self_id) {
                uint32_t head_bound = MSF_SEMA_NO_NAME;
                uint32_t head_decl = assoc_decl_in(bind, chains, ext_name, head, &head_bound);
                root = ty_make_dependent(bind, root, head, head_bound, ext_name, head_decl);
            }
            uint32_t members[DEP_MAX_PARTS];
            uint32_t member_count = 0;
            int tail_res = types_intern_dotted_tail(
                bind,
                copy,
                length,
                first_len + 1,
                false,
                members,
                &member_count
            );
            if (tail_res < 0) {
                return ty_none();
            }
            if (tail_res == 0) {
                return type;
            }
            return ty_dependent_chain(bind, root, members, member_count);
        }
        return type;
    }

    if (associated_of(bind, chains, ext_name, type.name)) {
        uint32_t self_id = self_name(bind);
        if (self_id != MSF_SEMA_NO_NAME) {
            uint32_t bound = MSF_SEMA_NO_NAME;
            uint32_t assoc_decl = assoc_decl_in(bind, chains, ext_name, type.name, &bound);
            return ty_make_dependent(
                bind,
                ty_protocol_self(self_id, ext_name),
                type.name,
                bound,
                ext_name,
                assoc_decl
            );
        }
    }
    return type;
}

/* ============================================================================
 * ENCLOSING EXTENSION DISCOVERY & SUMMARY REFRESH
 * ============================================================================ */

static int32_t enclosing_extension(const Bind *bind, uint32_t scope_id, uint32_t *ext_scope_out) {
    for (int32_t cur = (int32_t)scope_id; cur >= 0; cur = bind->out->scopes[cur].parent) {
        const ScopeKept *kept = &bind->scope_kept.v[cur];
        int32_t type_idx = (kept->type_of >= 0) ? kept->type_of : kept->type_around;
        if (type_idx >= 0 && bind->out->types[type_idx].extends) {
            *ext_scope_out = (uint32_t)cur;
            return type_idx;
        }
    }
    return -1;
}

static uint32_t extension_param_names(
    Bind *bind,
    uint32_t ext_name,
    bool *is_proto_out,
    U32Buf *ext_params
) {
    u32_buf_clear(ext_params);
    *is_proto_out = type_is_protocol(bind, ext_name);
    if (*is_proto_out) {
        return 0;
    }

    params_of(bind, ext_name, ext_params);
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, ext_name, &length);
    U32Buf outer_params = {0};
    for (uint32_t dot = length; text && dot-- > 0;) {
        if (text[dot] == '.') {
            uint32_t outer = msf_names_find(bind->names, text, dot);
            uint32_t outer_count =
                (outer == UINT32_MAX) ? 0 : params_of(bind, outer, &outer_params);
            const uint32_t *outer_items = u32_buf_cdata(&outer_params);
            for (uint32_t idx = 0; idx < outer_count; idx++) {
                if (!name_in_list(
                        u32_buf_cdata(ext_params),
                        ext_params->count,
                        outer_items[idx]
                    )) {
                    if (!u32_buf_push(
                            ext_params,
                            outer_items[idx],
                            &bind->out->out_of_memory
                        )) {
                        break;
                    }
                }
            }
        }
    }
    u32_buf_free(&outer_params);
    return ext_params->count;
}

static MsfSemaTy refresh_ty_in_scope(
    Bind *bind,
    const Chains *chains,
    uint32_t scope_id,
    bool in_ext,
    uint32_t ext_scope,
    uint32_t ext_name,
    bool is_proto,
    const uint32_t *ext_params,
    uint32_t ext_param_count,
    MsfSemaTy type
) {
    if (!ty_is_resolved(type)) {
        return type;
    }
    bool calls = type.calls;
    type.calls = false;
    type = nested_in_scope(bind, scope_id, type);
    if (in_ext) {
        type = rewrite_ext_ty(
            bind,
            chains,
            scope_id,
            ext_scope,
            ext_name,
            is_proto,
            ext_params,
            ext_param_count,
            type,
            0
        );
    }
    type = upgrade_protocol_value(bind, type);
    if (type.kind != MSF_SEMA_TY_NONE) {
        type.calls = calls;
    }
    return type;
}

void refresh_extension_params(Bind *bind, const Chains *chains) {
    MsfSemaResult *out = bind->out;
    if (!bind->nuniverse) {
        return;
    }

    bool any_ext = false;
    for (size_t idx = 0; idx < out->ntypes && !any_ext; idx++) {
        any_ext = out->types[idx].extends;
    }

    U32Buf ext_params = {0};
    for (size_t eq_idx = 0; eq_idx < out->nequates && !out->out_of_memory; eq_idx++) {
        MsfSemaEquate *equate = &out->equates[eq_idx];
        uint32_t ext_scope = 0;
        uint32_t ext_name = MSF_SEMA_NO_NAME;
        uint32_t ext_param_count = 0;
        bool is_proto = false;
        int32_t ext_idx = any_ext ? enclosing_extension(bind, equate->scope, &ext_scope) : -1;
        if (ext_idx >= 0) {
            ext_name = out->types[ext_idx].name;
            ext_param_count = extension_param_names(bind, ext_name, &is_proto, &ext_params);
        }
        const uint32_t *param_items = u32_buf_cdata(&ext_params);
        equate->left = refresh_ty_in_scope(
            bind,
            chains,
            equate->scope,
            ext_idx >= 0,
            ext_scope,
            ext_name,
            is_proto,
            param_items,
            ext_param_count,
            equate->left
        );
        equate->right = refresh_ty_in_scope(
            bind,
            chains,
            equate->scope,
            ext_idx >= 0,
            ext_scope,
            ext_name,
            is_proto,
            param_items,
            ext_param_count,
            equate->right
        );
    }

    for (size_t decl_id = 0; decl_id < out->ndecls && !out->out_of_memory; decl_id++) {
        MsfDecl *decl = &out->decls[decl_id];
        bool is_opaque_param =
            decl->parameter && decl->implicit && decl->typed_node != UINT32_MAX;
        if (decl->parameter && !is_opaque_param) {
            continue;
        }

        uint32_t ext_scope = 0;
        int32_t ext_idx = any_ext ? enclosing_extension(bind, decl->scope, &ext_scope) : -1;
        uint32_t ext_name = (ext_idx >= 0) ? out->types[ext_idx].name : MSF_SEMA_NO_NAME;
        bool is_proto = false;
        uint32_t ext_param_count =
            (ext_idx >= 0) ? extension_param_names(bind, ext_name, &is_proto, &ext_params) : 0;
        const uint32_t *param_items = u32_buf_cdata(&ext_params);
        uint32_t decl_scope = (decl->own >= 0) ? (uint32_t)decl->own : decl->scope;
        const MsfSemaTyped *rule = typed_rule(bind, decl);

        if (ext_idx >= 0 && (is_opaque_param || (rule && rule->how == MSF_SEMA_TYPED_TYPE))) {
            decl->type = refresh_ty_in_scope(
                bind,
                chains,
                decl_scope,
                true,
                ext_scope,
                ext_name,
                is_proto,
                param_items,
                ext_param_count,
                decl->type
            );
        } else if (!decl->parameter && decl->typed != TYPED_ENCLOSING_IMPLICIT &&
                   ty_is_resolved(decl->type)) {
            decl->type = upgrade_protocol_value(bind, decl->type);
        }

        if (decl->sig != MSF_SEMA_NO_NAME) {
            for (uint32_t sig_idx = 0;
                 sig_idx < decl->nsig && !out->out_of_memory;
                 sig_idx++) {
                MsfSemaParam *param = &out->sigs[decl->sig + sig_idx];
                if (ext_idx >= 0) {
                    param->type = refresh_ty_in_scope(
                        bind,
                        chains,
                        decl_scope,
                        true,
                        ext_scope,
                        ext_name,
                        is_proto,
                        param_items,
                        ext_param_count,
                        param->type
                    );
                } else if (ty_is_resolved(param->type)) {
                    param->type = upgrade_protocol_value(bind, param->type);
                }
            }
        }
    }

    u32_buf_free(&ext_params);
    types_sync_declared_implicits(bind);
}
