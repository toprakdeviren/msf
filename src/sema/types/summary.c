/*
 * summary.c — Pass-1 declaration and opaque-parameter type summarization.
 *
 * Summarizes declaration types (`summarize`), light-weight initializer
 * expressions (`expr_summary`), implicit `some P` parameter declarations
 * (`declare_opaque_params`), `typealias` right-hand sides (`alias_written`),
 * and `associatedtype` defaults (`keep_assoc_defaults`) during Pass 1 without
 * requiring cross-file `Chains` (`chains == NULL`), so `MsfModule` exports
 * complete declaration signatures from Pass 1 alone.
 *
 * Companion files:
 *   - `extensions.c`: Pass-2 extension generic parameter & `Self` rewriting.
 *   - `where_clauses.c`: Nominal/declaration `where` conditions & equations.
 */

#include "internal.h"

/* ============================================================================
 * PASS-1 LIGHTWEIGHT INITIALIZER EXPRESSION SUMMARY
 * ============================================================================ */

static MsfSemaTy expr_summary(Bind *bind, uint32_t node_id, int depth) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (depth > TYPE_DEPTH) {
        return ty_none();
    }

    MsfSemaTy written = written_ty(bind, node_id);
    if (written.kind != MSF_SEMA_TY_NONE) {
        return written;
    }

    uint32_t name = MSF_SEMA_NO_NAME;
    if (cur_node->kind == MSF_PARSER_LEAF) {
        return name_leaf(bind, node_id, &name)
                   ? ty_plain(MSF_SEMA_TY_UNRESOLVED_REF, name)
                   : ty_none();
    }

    uint32_t through = through_kid(bind, node_id);
    if (through != UINT32_MAX && through_optional(bind, node_id)) {
        MsfSemaTy inner = expr_summary(bind, through, depth + 1);
        if (inner.kind != MSF_SEMA_TY_NOMINAL &&
            inner.kind != MSF_SEMA_TY_OPTIONAL &&
            inner.kind != MSF_SEMA_TY_TUPLE &&
            inner.kind != MSF_SEMA_TY_FUNCTION &&
            inner.kind != MSF_SEMA_TY_EXISTENTIAL) {
            return ty_none();
        }
        if (inner.kind != MSF_SEMA_TY_OPTIONAL || !bind->rules->through_flat) {
            inner = ty_wrap_optional(bind, inner, false, false);
        }
        return inner;
    }
    unsigned pack_flags = MSF_SEMA_NK_THROUGH_PACK_ELEM | MSF_SEMA_NK_THROUGH_PACK_EXP;
    if (through != UINT32_MAX && !node_has_kind_flag(bind, cur_node->kind, pack_flags)) {
        return expr_summary(bind, through, depth + 1);
    }

    int32_t lit_idx = literal_of(bind, node_id);
    if (lit_idx >= 0 && cur_node->nkids > 0 &&
        bind->rules->literals[lit_idx].elements &&
        bind->rules->literals[lit_idx].element_names.n == 1) {
        MsfSemaTy elem = ty_none();
        bool all_match = true;
        for (uint32_t idx = 0; idx < cur_node->nkids && all_match; idx++) {
            uint32_t kid_id = kid(bind, cur_node, idx);
            if (word_leaf(bind, kid_id)) {
                continue;
            }
            MsfSemaTy cur_ty = expr_summary(bind, kid_id, depth + 1);
            if (cur_ty.kind == MSF_SEMA_TY_NONE) {
                all_match = false;
            } else if (elem.kind == MSF_SEMA_TY_NONE) {
                elem = cur_ty;
            } else if (cur_ty.kind != elem.kind || cur_ty.name != elem.name ||
                       cur_ty.nargs != elem.nargs) {
                all_match = false;
            }
        }
        if (all_match && elem.kind == MSF_SEMA_TY_NOMINAL) {
            MsfSemaTy col = value_named_vocab(bind, bind->rules->literal_text_vocab[lit_idx]);
            if (col.kind != MSF_SEMA_TY_NONE && set_args(bind, &col, &elem, 1)) {
                return col;
            }
        }
    }

    if (node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_APPLY)) {
        if (cur_node->nkids == 2 && node(bind, kid(bind, cur_node, 0))->kind == MSF_PARSER_LEAF) {
            MsfSemaTy inner = expr_summary(bind, kid(bind, cur_node, 1), depth + 1);
            if (inner.kind == MSF_SEMA_TY_NOMINAL && !inner.nargs) {
                return inner;
            }
        }
        if (cur_node->nkids == 3 && node(bind, kid(bind, cur_node, 1))->kind == MSF_PARSER_LEAF) {
            uint32_t op_name = MSF_SEMA_NO_NAME;
            if (name_of(bind, kid(bind, cur_node, 1), &op_name)) {
                MsfSemaTy left_ty = expr_summary(bind, kid(bind, cur_node, 0), depth + 1);
                MsfSemaTy right_ty = expr_summary(bind, kid(bind, cur_node, 2), depth + 1);
                if (left_ty.kind == MSF_SEMA_TY_NOMINAL &&
                    right_ty.kind == MSF_SEMA_TY_NOMINAL &&
                    left_ty.name == right_ty.name &&
                    !left_ty.nargs && !right_ty.nargs) {
                    MsfSemaTy call = ty_plain(MSF_SEMA_TY_UNRESOLVED_CALL, op_name);
                    if (set_args(bind, &call, &left_ty, 1)) {
                        return call;
                    }
                }
            }
        }
    }

    if (!node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CHAIN) || cur_node->nkids != 2) {
        return ty_none();
    }

    uint32_t base_id = kid(bind, cur_node, 0);
    uint32_t step_id = kid(bind, cur_node, 1);
    const MsfSemaStep *step = step_rule(bind, node(bind, step_id)->kind);
    if (step && step->how == MSF_SEMA_STEP_MEMBER && name_leaf(bind, base_id, &name)) {
        uint32_t mem_leaf = kid_in(bind, node(bind, step_id), step->field);
        uint32_t mem_name = MSF_SEMA_NO_NAME;
        if (mem_leaf != UINT32_MAX && name_leaf(bind, mem_leaf, &mem_name)) {
            MsfSemaTy base_ty = ty_plain(MSF_SEMA_TY_UNRESOLVED_REF, name);
            MsfSemaTy ref = ty_plain(MSF_SEMA_TY_UNRESOLVED_REF, mem_name);
            if (set_args(bind, &ref, &base_ty, 1)) {
                return ref;
            }
        }
        return ty_none();
    }

    if (!step || step->how != MSF_SEMA_STEP_CALL) {
        return ty_none();
    }
    if (!name_leaf(bind, base_id, &name)) {
        if (node(bind, base_id)->kind != MSF_PARSER_LEAF && type_rule(bind, base_id)) {
            MsfSemaTy constructed = type_node_ty(bind, NULL, base_id, depth + 1);
            if (constructed.kind == MSF_SEMA_TY_NOMINAL && constructed.nargs > 0) {
                return constructed;
            }
        }
        int32_t base_lit = literal_of(bind, base_id);
        const MsfParserNode *base_node = node(bind, base_id);
        if (base_lit >= 0 && base_node->nkids == 1 &&
            bind->rules->literals[base_lit].elements &&
            bind->rules->literals[base_lit].element_names.n == 1) {
            MsfSemaTy elem = type_node_ty(bind, NULL, kid(bind, base_node, 0), depth + 1);
            MsfSemaTy col = value_named_vocab(bind, bind->rules->literal_text_vocab[base_lit]);
            if (ty_is_resolved(elem) && col.kind != MSF_SEMA_TY_NONE &&
                set_args(bind, &col, &elem, 1)) {
                return col;
            }
        }
        return ty_none();
    }

    if (name == self_name(bind)) {
        MsfSemaTy self_ty = contextual_self_ty(bind, scope_at(bind, node_id, 0));
        if (self_ty.kind != MSF_SEMA_TY_NONE) {
            return self_ty;
        }
        MsfSemaTy around = enclosing_ty(bind, scope_at(bind, node_id, 0));
        if (around.kind != MSF_SEMA_TY_NOMINAL) {
            return ty_none();
        }
        return ty_generic_param(name, around.name);
    }
    return ty_plain(MSF_SEMA_TY_UNRESOLVED_CALL, name);
}

/* ============================================================================
 * SCOPE CONTEXT & PARAMETER REWRITING
 * ============================================================================ */

MsfSemaTy enclosing_ty(const Bind *bind, uint32_t scope_id) {
    for (int32_t cur = (int32_t)scope_id; cur >= 0; cur = bind->out->scopes[cur].parent) {
        const ScopeKept *kept = &bind->scope_kept.v[cur];
        int32_t type_idx = (kept->type_of >= 0) ? kept->type_of : kept->type_around;
        if (type_idx >= 0) {
            return ty_nominal(bind->out->types[type_idx].name);
        }
    }
    return ty_none();
}

bool generic_around(const Bind *bind, uint32_t scope_id) {
    for (int32_t cur = (int32_t)scope_id; cur >= 0; cur = bind->out->scopes[cur].parent) {
        const ScopeKept *kept = &bind->scope_kept.v[cur];
        int32_t type_idx = (kept->type_of >= 0) ? kept->type_of : kept->type_around;
        if (type_idx >= 0) {
            return bind->out->types[type_idx].nparams > 0 &&
                   !type_is_protocol((Bind *)bind, bind->out->types[type_idx].name);
        }
    }
    return false;
}

const MsfSemaTyped *typed_rule(const Bind *bind, const MsfDecl *decl) {
    return (decl->typed >= 0) ? &bind->rules->typeds[decl->typed] : NULL;
}

static int32_t declared_parameter(
    Bind *bind,
    const Chains *params,
    uint32_t type_name,
    uint32_t param_name
) {
    const MsfSemaResult *out = bind->out;
    const FileTypes *ft = file_types(bind);
    for (int32_t idx = ft ? chain(&ft->by_name, type_name) : -1;
         idx >= 0;
         idx = ft->by_name.next[idx]) {
        int32_t own = bind->opened[bind->type_kept.v[idx].node];
        if (out->types[idx].extends || own < 0) {
            continue;
        }
        int32_t found = chain(params, chain_key((uint32_t)own, param_name));
        if (found >= 0) {
            return found;
        }
    }
    return -1;
}

static bool type_parameter(
    Bind *bind,
    const Chains *params,
    uint32_t type_name,
    uint32_t param_name,
    int32_t *decl_out
) {
    *decl_out = declared_parameter(bind, params, type_name, param_name);
    return *decl_out >= 0 || type_has_param(bind, type_name, param_name);
}

static bool extension_parameter(
    Bind *bind,
    const Chains *params,
    int32_t scope_id,
    uint32_t param_name,
    int32_t *decl_out
) {
    const MsfSemaResult *out = bind->out;
    const ScopeKept *kept = &bind->scope_kept.v[scope_id];
    int32_t ext_idx = (kept->type_around >= 0) ? kept->type_around : kept->type_of;
    *decl_out = -1;
    if (ext_idx < 0 || !out->types[ext_idx].extends) {
        return false;
    }
    if (type_parameter(bind, params, out->types[ext_idx].name, param_name, decl_out)) {
        return true;
    }

    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, out->types[ext_idx].name, &length);
    for (uint32_t end = length; text && end-- > 0;) {
        uint32_t outer = (text[end] == '.') ? msf_names_find(bind->names, text, end) : UINT32_MAX;
        if (outer != UINT32_MAX && type_parameter(bind, params, outer, param_name, decl_out)) {
            return true;
        }
    }

    const MsfParserNode *extension = node(bind, bind->type_kept.v[ext_idx].node);
    int32_t rule_idx = msf_sema_chain_first(&bind->rules->by_members, extension->kind);
    uint32_t written = (rule_idx >= 0)
                           ? kid_in(bind, extension, bind->rules->members[rule_idx].name)
                           : UINT32_MAX;
    if (written == UINT32_MAX || node(bind, written)->kind == MSF_PARSER_LEAF) {
        return false;
    }

    const MsfParserNode *qualified = node(bind, written);
    for (uint32_t idx = 0; idx < qualified->nkids; idx++) {
        uint32_t part = kid(bind, qualified, idx);
        uint32_t type_name = MSF_SEMA_NO_NAME;
        if (node(bind, part)->kind != MSF_PARSER_LEAF && node(bind, part)->nkids) {
            part = kid(bind, node(bind, part), 0);
        }
        if (node(bind, part)->kind == MSF_PARSER_LEAF && is_name(bind, part) &&
            name_of(bind, part, &type_name) &&
            type_parameter(bind, params, type_name, param_name, decl_out)) {
            return true;
        }
    }
    return false;
}

bool types_parameter_in_scope(
    Bind *bind,
    const Chains *params,
    int32_t scope_id,
    uint32_t name,
    int32_t *decl_out
) {
    *decl_out = chain(params, chain_key((uint32_t)scope_id, name));
    return *decl_out >= 0 || extension_parameter(bind, params, scope_id, name, decl_out);
}

static uint32_t extract_param_decl_bound(
    const Bind *bind,
    int32_t found_decl,
    uint32_t scope_id,
    uint32_t param_name
) {
    const MsfSemaResult *out = bind->out;
    uint32_t bound = MSF_SEMA_NO_NAME;
    if (found_decl >= 0) {
        MsfSemaTy own = out->decls[found_decl].type;
        if (own.kind == MSF_SEMA_TY_METATYPE && own.nargs == 1) {
            bound = out->tyargs[own.args].bound;
        } else if ((own.kind == MSF_SEMA_TY_NOMINAL || own.kind == MSF_SEMA_TY_EXISTENTIAL) &&
                   own.name != param_name) {
            bound = own.name;
        } else if (own.kind == MSF_SEMA_TY_GENERIC_PARAM) {
            bound = own.bound;
        }
    }
    if (bound == MSF_SEMA_NO_NAME) {
        bound = where_bound((Bind *)bind, scope_id, param_name);
    }
    return bound;
}

bool types_file_declares_type(const Bind *bind, uint32_t name) {
    const FileTypes *ft = file_types((Bind *)bind);
    for (int32_t idx = ft ? chain(&ft->by_name, name) : -1;
         idx >= 0;
         idx = ft->by_name.next[idx]) {
        if (!bind->out->types[idx].extends) {
            return true;
        }
    }
    return false;
}

bool types_split_dotted_head(
    Bind *bind,
    uint32_t name,
    uint8_t copy_buf[512],
    uint32_t *length_out,
    uint32_t *dot_offset_out,
    uint32_t *head_name_out
) {
    uint32_t length = 0;
    const uint8_t *raw = msf_names_text(bind->names, name, &length);
    const uint8_t *dot = raw ? memchr(raw, '.', length) : NULL;
    if (!dot || dot == raw || length > 512) {
        return false;
    }
    memcpy(copy_buf, raw, length);
    uint32_t first_len = (uint32_t)(dot - raw);
    uint32_t head = msf_names_find(bind->names, copy_buf, first_len);
    if (head == UINT32_MAX) {
        return false;
    }
    *length_out = length;
    *dot_offset_out = first_len;
    *head_name_out = head;
    return true;
}

int types_intern_dotted_tail(
    Bind *bind,
    const uint8_t *copy_buf,
    uint32_t length,
    uint32_t start_offset,
    bool reject_overflow,
    uint32_t members[DEP_MAX_PARTS],
    uint32_t *member_count_out
) {
    uint32_t member_count = 0;
    uint32_t pos = start_offset;
    while (pos <= length && (reject_overflow || member_count < DEP_MAX_PARTS)) {
        uint32_t end = pos;
        while (end < length && copy_buf[end] != '.') {
            end++;
        }
        if (end == pos || (reject_overflow && member_count >= DEP_MAX_PARTS)) {
            return 0;
        }
        uint32_t member_id = msf_names_add(bind->names, copy_buf + pos, end - pos);
        if (member_id == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return -1;
        }
        members[member_count++] = member_id;
        pos = end + 1;
    }
    *member_count_out = member_count;
    return 1;
}

MsfSemaTy types_resolve_scope_param_or_self(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t name,
    MsfSemaTy *nominal_self_out
) {
    if (name == self_name(bind)) {
        MsfSemaTy self_ty = contextual_self_ty(bind, scope_id);
        if (self_ty.kind == MSF_SEMA_TY_GENERIC_PARAM ||
            self_ty.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
            return self_ty;
        }
        if (nominal_self_out && self_ty.kind == MSF_SEMA_TY_NOMINAL) {
            *nominal_self_out = self_ty;
        }
        return ty_none();
    }

    for (int32_t cur = (int32_t)scope_id; cur >= 0; cur = bind->out->scopes[cur].parent) {
        int32_t decl_id = -1;
        if (types_parameter_in_scope(bind, params, cur, name, &decl_id)) {
            uint32_t bound = extract_param_decl_bound(bind, decl_id, (uint32_t)cur, name);
            MsfSemaTy root = ty_generic_param(name, bound);
            if (decl_id >= 0) {
                populate_param_identity(bind, (uint32_t)decl_id, &root);
            }
            return root;
        }
    }
    return ty_none();
}

static MsfSemaTy parameter_member_named(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    MsfSemaTy type
) {
    if (type.kind != MSF_SEMA_TY_NOMINAL || type.nargs || type.top) {
        return type;
    }

    uint8_t copy[512];
    uint32_t length = 0;
    uint32_t first_len = 0;
    uint32_t head = UINT32_MAX;
    if (!types_split_dotted_head(bind, type.name, copy, &length, &first_len, &head)) {
        return type;
    }

    MsfSemaTy nominal_self = ty_none();
    MsfSemaTy root =
        types_resolve_scope_param_or_self(bind, params, scope_id, head, &nominal_self);
    if (root.kind == MSF_SEMA_TY_NONE && nominal_self.kind == MSF_SEMA_TY_NONE) {
        return type;
    }

    uint32_t members[DEP_MAX_PARTS];
    uint32_t member_count = 0;
    int tail_res =
        types_intern_dotted_tail(bind, copy, length, first_len + 1, true, members, &member_count);
    if (tail_res < 0) {
        return ty_none();
    }
    if (tail_res == 0) {
        return type;
    }

    if (root.kind == MSF_SEMA_TY_NONE) {
        if (member_count == 1) {
            uint32_t nested = nested_named_once(bind, nominal_self.name, members[0]);
            if (nested != MSF_SEMA_NO_NAME) {
                MsfSemaTy nested_ty = named_ty(bind, MSF_SEMA_TY_NOMINAL, nested);
                nested_ty.guess |= type.guess;
                nested_ty.calls |= type.calls;
                return nested_ty;
            }
        }
        if (!types_file_declares_type(bind, nominal_self.name)) {
            root = ty_generic_param(head, nominal_self.name);
        } else {
            return type;
        }
    }

    MsfSemaTy dep = ty_dependent_chain(bind, root, members, member_count);
    dep.guess |= type.guess;
    dep.calls |= type.calls;
    return dep;
}

typedef struct {
    const Chains *params;
    uint32_t scope;
} ThroughParamCtx;

static MsfSemaTy through_parameters_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    const ThroughParamCtx *pctx = ctx;
    return through_parameters(bind, pctx->params, pctx->scope, child, depth);
}

MsfSemaTy through_parameters(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    MsfSemaTy type,
    int depth
) {
    if (!ty_is_resolved(type) || depth > TYPE_DEPTH) {
        return type;
    }
    if (type.nargs) {
        ThroughParamCtx pctx = {params, scope_id};
        type = ty_map_args(bind, type, depth, TY_MAP_DEFAULT, through_parameters_child, &pctx);
        if (type.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }
    if (type.kind != MSF_SEMA_TY_NOMINAL || type.nargs || type.top) {
        return type;
    }

    MsfSemaTy resolved = types_resolve_scope_param_or_self(bind, params, scope_id, type.name, NULL);
    if (resolved.kind != MSF_SEMA_TY_NONE) {
        if (type.name != self_name(bind)) {
            resolved.pack = type.pack;
        }
        resolved.calls |= type.calls;
        resolved.guess |= type.guess;
        return resolved;
    }
    return parameter_member_named(bind, params, scope_id, type);
}

static bool param_of_fact(const Bind *bind, const MsfDecl *decl, int role) {
    uint32_t parent_id = decl->implicit ? UINT32_MAX : bind->parent[decl->node];
    if (parent_id == UINT32_MAX) {
        return false;
    }
    const MsfParserNode *param_node = node(bind, parent_id);
    for (int32_t idx = msf_sema_chain_first(&bind->rules->by_signature_param, param_node->kind);
         idx >= 0;
         idx = bind->rules->by_signature_param.next[idx]) {
        const MsfSemaSignature *sig = &bind->rules->signatures[idx];
        if (sig->facts[role] >= 0 &&
            msf_sema_facts_has(node_facts_of((Bind *)bind, parent_id), sig->facts[role])) {
            return true;
        }
    }
    return false;
}

bool variadic_param(const Bind *bind, const MsfDecl *decl) {
    return param_of_fact(bind, decl, MSF_SEMA_SIG_VARIADIC);
}

bool collected_param(const Bind *bind, const MsfDecl *decl) {
    return param_of_fact(bind, decl, MSF_SEMA_SIG_COLLECTED);
}

/* ============================================================================
 * RELATIVE NESTED NOMINALS & TYPEALIASES IN LEXICAL SCOPES
 * ============================================================================ */

static bool is_expandable_nested_alias_ty(MsfSemaTy written) {
    return written.kind == MSF_SEMA_TY_NOMINAL ||
           written.kind == MSF_SEMA_TY_DEPENDENT_MEMBER ||
           written.kind == MSF_SEMA_TY_GENERIC_PARAM ||
           written.kind == MSF_SEMA_TY_FUNCTION ||
           written.kind == MSF_SEMA_TY_OPTIONAL ||
           (written.kind == MSF_SEMA_TY_TUPLE && written.nargs > 0);
}

static MsfSemaTy nested_alias_written(Bind *bind, uint32_t owner_name, MsfSemaTy type) {
    if (type.kind != MSF_SEMA_TY_NOMINAL || type.nargs) {
        return ty_none();
    }
    for (size_t idx = 0; idx < bind->out->naliases; idx++) {
        const MsfSemaTypeAlias *alias = &bind->out->aliases[idx];
        if (!alias->nested || alias->owner != owner_name || alias->name != type.name) {
            continue;
        }
        int32_t decl_idx = alias_decl_index(bind->out, alias->token, alias->name);
        if (decl_idx >= 0 && target_has_own_params(bind, (uint32_t)decl_idx)) {
            return ty_none();
        }
        MsfSemaTy written = ty_none();
        if (alias->plain && alias->type != MSF_SEMA_NO_NAME) {
            written = ty_nominal(alias->type);
        } else if (alias->written.kind != MSF_SEMA_TY_NONE) {
            written = alias->written;
        } else if (alias->node < bind->tree->nnodes) {
            written = type_node_ty(bind, NULL, alias->node, 0);
        }
        return is_expandable_nested_alias_ty(written) ? written : ty_none();
    }

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = in_module(bind, mod_idx, type.name);
        uint32_t mod_owner = in_module(bind, mod_idx, owner_name);
        if (mod_name == UINT32_MAX || mod_owner == UINT32_MAX) {
            continue;
        }
        for (int32_t idx = chain(&module->aliases_by_name, mod_name);
             idx >= 0;
             idx = module->aliases_by_name.next[idx]) {
            const MsfSemaTypeAlias *alias = &module->aliases.v[idx];
            if (!alias->nested || alias->owner != mod_owner) {
                continue;
            }
            MsfSemaTy written = (alias->plain && alias->type != MSF_SEMA_NO_NAME)
                                    ? ty_nominal(alias->type)
                                    : alias->written;
            if (written.kind != MSF_SEMA_TY_NONE && import_ty(bind, module, &written, 0) &&
                is_expandable_nested_alias_ty(written)) {
                return written;
            }
        }
    }
    return ty_none();
}

static MsfSemaTy with_outer_parameters(Bind *bind, uint32_t outer_name, MsfSemaTy type) {
    U32Buf params = {0};
    uint32_t parent_count = 0;
    uint32_t count = outer_and_own_params(bind, outer_name, &params, &parent_count);
    if (!count || type.outer || type.kind != MSF_SEMA_TY_NOMINAL) {
        u32_buf_free(&params);
        return type;
    }

    TyBuf args = {0};
    if (!ty_buf_reserve(&args, count + type.nargs, &bind->out->out_of_memory)) {
        u32_buf_free(&params);
        return type;
    }

    const uint32_t *param_items = u32_buf_cdata(&params);
    MsfSemaTy *arg_items = ty_buf_data(&args);
    for (uint32_t idx = 0; idx < count; idx++) {
        arg_items[idx] = ty_generic_param(param_items[idx], MSF_SEMA_NO_NAME);
    }
    for (uint32_t idx = 0; idx < type.nargs; idx++) {
        arg_items[count + idx] = bind->out->tyargs[type.args + idx];
    }

    bool stored = set_args(bind, &type, arg_items, count + type.nargs);
    u32_buf_free(&params);
    ty_buf_free(&args);
    if (!stored) {
        return type;
    }
    type.outer = count;
    return type;
}

static bool declares_parameter(Bind *bind, int32_t scope_id, uint32_t name) {
    int32_t decl_id = -1;
    if (bind->summary_params) {
        return types_parameter_in_scope(bind, bind->summary_params, scope_id, name, &decl_id);
    }
    for (int32_t idx = bind->decl_chains
                           ? chain(bind->decl_chains, chain_key((uint32_t)scope_id, name))
                           : -1;
         idx >= 0;
         idx = bind->out->decls[idx].next) {
        if (bind->out->decls[idx].parameter) {
            return true;
        }
    }
    return false;
}

static uint32_t local_type_in(const Bind *bind, uint32_t scope_id, uint32_t name) {
    for (size_t i = 0; i < bind->local_type_ids.n; i++) {
        uint32_t idx = bind->local_type_ids.v[i];
        if (bind->type_kept.v[idx].local == scope_id && bind->type_kept.v[idx].written == name) {
            return bind->out->types[idx].name;
        }
    }
    return MSF_SEMA_NO_NAME;
}

static MsfSemaTy scoped_nested(Bind *bind, uint32_t scope_id, MsfSemaTy type, int depth);

static MsfSemaTy scoped_nested_child(Bind *bind, MsfSemaTy child, int depth, void *ctx) {
    return scoped_nested(bind, *(const uint32_t *)ctx, child, depth);
}

static MsfSemaTy scoped_nested(Bind *bind, uint32_t scope_id, MsfSemaTy type, int depth) {
    if (!ty_is_resolved(type) || depth > TYPE_DEPTH) {
        return type;
    }
    if (type.nargs) {
        type = ty_map_args(bind, type, depth, TY_MAP_DEFAULT, scoped_nested_child, &scope_id);
        if (type.kind == MSF_SEMA_TY_NONE) {
            return ty_none();
        }
    }
    if (type.kind != MSF_SEMA_TY_NOMINAL || type.top) {
        return type;
    }

    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, type.name, &length);
    if (!text) {
        return type;
    }

    for (int32_t cur = (int32_t)scope_id;
         cur >= 0 && cur < (int32_t)bind->out->nscopes;
         cur = bind->out->scopes[cur].parent) {
        if (declares_parameter(bind, cur, type.name)) {
            return type;
        }
        uint32_t local = bind->local_types ? local_type_in(bind, (uint32_t)cur, type.name)
                                           : MSF_SEMA_NO_NAME;
        if (local != MSF_SEMA_NO_NAME) {
            type.name = local;
            return type;
        }

        const ScopeKept *kept = &bind->scope_kept.v[cur];
        int32_t type_idx = (kept->type_of >= 0) ? kept->type_of : kept->type_around;
        if (type_idx < 0) {
            continue;
        }

        uint32_t owner_name = bind->out->types[type_idx].name;
        MsfSemaTy aliased = nested_alias_written(bind, owner_name, type);
        if (aliased.kind != MSF_SEMA_TY_NONE) {
            return aliased;
        }

        uint32_t owner_len = 0;
        const uint8_t *owner_text = msf_names_text(bind->names, owner_name, &owner_len);
        char buf[512];
        if (!owner_text || owner_len + length + 1 >= sizeof buf) {
            continue;
        }
        memcpy(buf, owner_text, owner_len);
        buf[owner_len] = '.';
        memcpy(buf + owner_len + 1, text, length);

        uint32_t qualified = msf_names_find(bind->names, (const uint8_t *)buf, owner_len + 1 + length);
        if (qualified != UINT32_MAX) {
            const FileTypes *ft = file_types(bind);
            if (ft && chain(&ft->by_name, qualified) >= 0) {
                type.name = qualified;
                return with_outer_parameters(bind, owner_name, type);
            }
        }

        if (type.outer && memchr(text, '.', length)) {
            if (qualified == UINT32_MAX) {
                qualified =
                    msf_names_add(bind->names, (const uint8_t *)buf, owner_len + 1 + length);
            }
            if (qualified == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return ty_none();
            }
            if (type_named(bind, qualified)) {
                type.name = qualified;
                return type;
            }
            text = msf_names_text(bind->names, type.name, &length);
        }

        QueuedType hit;
        if (bind->nuniverse &&
            types_seen(bind, (const uint8_t *)buf, owner_len + 1 + length, &hit, 1) &&
            (qualified = msf_names_add(bind->names, (const uint8_t *)buf, owner_len + 1 + length)) !=
                UINT32_MAX) {
            type.name = qualified;
            return with_outer_parameters(bind, owner_name, type);
        }

        const uint8_t *dot = memchr(text, '.', length);
        if (dot) {
            uint32_t pref_len = owner_len + 1 + (uint32_t)(dot - text);
            uint32_t pref_q = msf_names_find(bind->names, (const uint8_t *)buf, pref_len);
            bool pref_known = false;
            if (pref_q != UINT32_MAX) {
                const FileTypes *ft = file_types(bind);
                pref_known = (ft && chain(&ft->by_name, pref_q) >= 0);
            }
            if (!pref_known && bind->nuniverse) {
                pref_known = types_seen(bind, (const uint8_t *)buf, pref_len, &hit, 1) > 0;
            }
            if (pref_known &&
                (qualified =
                     msf_names_add(bind->names, (const uint8_t *)buf, owner_len + 1 + length)) !=
                    UINT32_MAX) {
                type.name = qualified;
                return with_outer_parameters(bind, owner_name, type);
            }
        }
    }
    return type;
}

MsfSemaTy nested_in_scope(Bind *bind, uint32_t scope_id, MsfSemaTy type) {
    return scoped_nested(bind, scope_id, type, 0);
}

/* ============================================================================
 * PER-DECLARATION SUMMARIES & IMPLICIT SYNC
 * ============================================================================ */

static MsfSemaTy summary_of(Bind *bind, const MsfDecl *decl);

static MsfSemaTy declared_around(Bind *bind, uint32_t node_id) {
    const MsfSemaResult *out = bind->out;
    for (uint32_t anc = bind->parent[node_id]; anc != UINT32_MAX; anc = bind->parent[anc]) {
        for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
            const MsfDecl *around = &out->decls[decl_id];
            if (around->implicit || around->node == UINT32_MAX || around->node == node_id ||
                bind->parent[around->node] != anc) {
                continue;
            }
            MsfSemaTy type = ty_is_resolved(around->type) ? around->type : summary_of(bind, around);
            type.calls = false;
            return type;
        }
    }
    return ty_none();
}

void types_sync_declared_implicits(Bind *bind) {
    MsfSemaResult *out = bind->out;
    for (size_t decl_id = 0; decl_id < out->ndecls && !out->out_of_memory; decl_id++) {
        MsfDecl *decl = &out->decls[decl_id];
        const MsfSemaTyped *rule = typed_rule(bind, decl);
        if (decl->typed != TYPED_DECLARED_IMPLICIT &&
            (!rule || rule->how != MSF_SEMA_TYPED_DECLARED)) {
            continue;
        }
        MsfSemaTy type = declared_around(bind, decl->node);
        if (rule) {
            if (rule->optional >= 0 && msf_sema_facts_has(decl->facts, rule->optional) &&
                type.kind != MSF_SEMA_TY_NONE) {
                bool calls = type.calls;
                type.calls = false;
                type = ty_wrap_optional(bind, type, false, false);
                type.calls = calls;
            }
            type = pattern_element(bind, decl, as_typed(bind, rule, type));
        }
        if (type.kind != MSF_SEMA_TY_NONE) {
            decl->type = type;
        }
    }
}

static MsfSemaTy summary_of(Bind *bind, const MsfDecl *decl) {
    if (decl->typed == TYPED_FROM_IMPLICIT) {
        return implicit_from_ty(bind, NULL, decl, 0);
    }
    if (decl->typed == TYPED_DECLARED_IMPLICIT) {
        return declared_around(bind, decl->node);
    }
    if (decl->typed == TYPED_ENCLOSING_IMPLICIT) {
        return enclosing_ty(bind, decl->scope);
    }
    if (decl->typed == TYPED_SUPERCLASS_IMPLICIT) {
        MsfSemaTy around = enclosing_ty(bind, decl->scope);
        uint32_t super_name = (around.kind == MSF_SEMA_TY_NOMINAL)
                                  ? superclass_named(bind, around.name)
                                  : MSF_SEMA_NO_NAME;
        if (super_name == MSF_SEMA_NO_NAME) {
            return ty_none();
        }
        uint32_t written = superclass_written(bind, around.name);
        MsfSemaTy type = (written == UINT32_MAX)
                             ? ty_nominal(super_name)
                             : type_node_ty(bind, NULL, written, 0);
        return bind->summary_params
                   ? through_parameters(bind, bind->summary_params, decl->scope, type, 0)
                   : type;
    }

    const MsfSemaTyped *rule = typed_rule(bind, decl);
    if (!rule) {
        return ty_none();
    }

    MsfSemaTy type = ty_none();
    switch (rule->how) {
    case MSF_SEMA_TYPED_TYPE: {
        uint32_t scope = scope_at(bind, decl->typed_node, decl->scope);
        type = scoped_nested(bind, scope, type_node_ty(bind, NULL, decl->typed_node, 0), 0);
        type.guess |= variadic_param(bind, decl);
        break;
    }

    case MSF_SEMA_TYPED_EXPR:
        type = rule->nelement ? ty_none() : expr_summary(bind, decl->typed_node, 0);
        break;

    case MSF_SEMA_TYPED_ITSELF: {
        uint32_t type_name = decl->name;
        for (size_t idx = 0; idx < bind->type_kept.n; idx++) {
            if (bind->type_kept.v[idx].node == decl->typed_node && !bind->out->types[idx].extends) {
                type_name = bind->out->types[idx].name;
                break;
            }
        }
        uint32_t bound_name = MSF_SEMA_NO_NAME;
        if (rule->bound) {
            uint32_t bound_holder = kid_in(bind, node(bind, decl->typed_node), rule->bound);
            uint32_t first_kid = UINT32_MAX;
            for (uint32_t idx = 0;
                 bound_holder != UINT32_MAX &&
                 idx < node(bind, bound_holder)->nkids &&
                 first_kid == UINT32_MAX;
                 idx++) {
                uint32_t cand = kid(bind, node(bind, bound_holder), idx);
                if (!word_leaf(bind, cand)) {
                    first_kid = cand;
                }
            }
            uint32_t leaf = UINT32_MAX;
            bool qualified = false;
            uint32_t nm = (first_kid == UINT32_MAX)
                              ? MSF_SEMA_NO_NAME
                              : type_node_name(bind, first_kid, &leaf, &qualified);
            if (nm != MSF_SEMA_NO_NAME && nm != decl->name) {
                bound_name = nm;
            }
        }
        MsfSemaTy inner = decl->parameter ? ty_generic_param(type_name, bound_name)
                                          : ty_nominal(type_name);
        type = ty_wrap_metatype(bind, inner, MSF_SEMA_METATYPE_TYPE);
        break;
    }

    case MSF_SEMA_TYPED_ENCLOSING:
        type = enclosing_ty(bind, decl->scope);
        break;

    case MSF_SEMA_TYPED_SELF: {
        MsfSemaTy around = enclosing_ty(bind, decl->scope);
        uint32_t self_id = self_name(bind);
        if (around.kind == MSF_SEMA_TY_NOMINAL && self_id != MSF_SEMA_NO_NAME) {
            MsfSemaTy ctx_self = contextual_self_ty(bind, decl->scope);
            if (ctx_self.kind == MSF_SEMA_TY_DYNAMIC_SELF ||
                ctx_self.kind == MSF_SEMA_TY_GENERIC_PARAM) {
                type = ctx_self;
            } else if (type_is_protocol(bind, around.name)) {
                type = ty_protocol_self(self_id, around.name);
            } else {
                type = ty_generic_param(self_id, around.name);
            }
        }
        break;
    }

    case MSF_SEMA_TYPED_NAMED:
        type = value_named_id(bind, typed_element_name(bind, rule));
        break;

    case MSF_SEMA_TYPED_DECLARED:
        type = declared_around(bind, decl->node);
        break;
    }

    if (rule->optional >= 0 && msf_sema_facts_has(decl->facts, rule->optional) &&
        type.kind != MSF_SEMA_TY_NONE) {
        bool calls = type.calls;
        type.calls = false;
        type = ty_wrap_optional(bind, type, false, false);
        type.calls = calls;
    }
    return pattern_element(bind, decl, as_typed(bind, rule, type));
}

static void summarize_each(Bind *bind, bool parameters) {
    MsfSemaResult *out = bind->out;
    for (size_t decl_id = 0; decl_id < out->ndecls && !out->out_of_memory; decl_id++) {
        MsfDecl *decl = &out->decls[decl_id];
        bool is_opaque_param =
            decl->implicit && decl->parameter && decl->typed_node != UINT32_MAX;
        if (decl->parameter == parameters && !is_opaque_param) {
            decl->type = summary_of(bind, decl);
        }
    }
}

bool types_parameters_by_scope(const Bind *bind, Chains *params, size_t *param_count_out) {
    const MsfSemaResult *out = bind->out;
    *param_count_out = 0;
    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        *param_count_out += out->decls[decl_id].parameter;
    }
    if (!chains_init(params, *param_count_out, out->ndecls)) {
        chains_free(params);
        return false;
    }
    for (size_t decl_id = out->ndecls; decl_id-- > 0;) {
        if (out->decls[decl_id].parameter) {
            uint64_t key = chain_key(out->decls[decl_id].scope, out->decls[decl_id].name);
            chains_push(params, key, (int32_t)decl_id);
        }
    }
    return true;
}

static void link_type_decls(Bind *bind) {
    MsfSemaResult *out = bind->out;
    int32_t *decl_of = new_array(out->nscopes + 1, sizeof *decl_of);
    if (!decl_of) {
        out->out_of_memory = true;
        return;
    }
    for (size_t scope = 0; scope < out->nscopes; scope++) {
        decl_of[scope] = -1;
    }
    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        int32_t own = out->decls[decl_id].own;
        if (own >= 0 && !out->decls[decl_id].implicit && decl_of[own] < 0) {
            decl_of[own] = (int32_t)decl_id;
        }
    }
    for (size_t idx = 0; idx < out->ntypes; idx++) {
        const MsfSemaType *type = &out->types[idx];
        if (!type->extends && type->own >= 0 && decl_of[type->own] >= 0) {
            out->types[idx].decl = (uint32_t)decl_of[type->own];
        }
    }
    free(decl_of);
}

int32_t own_scope(const Bind *bind, const MsfDecl *decl) {
    if (decl->implicit || decl->node == UINT32_MAX) {
        return -1;
    }
    if (bind->opened[decl->node] >= 0) {
        return bind->opened[decl->node];
    }
    uint32_t around = bind->parent[decl->node];
    int32_t scope_id = (around == UINT32_MAX) ? -1 : bind->opened[around];
    return (scope_id >= 0 && bind->out->scopes[scope_id].parent == (int32_t)decl->scope)
               ? scope_id
               : -1;
}

uint32_t scope_at(const Bind *bind, uint32_t node_id, uint32_t fallback_scope) {
    for (uint32_t cur = node_id; cur != UINT32_MAX; cur = bind->parent[cur]) {
        if (bind->opened[cur] >= 0) {
            return (uint32_t)bind->opened[cur];
        }
    }
    return fallback_scope;
}

bool written_parameter_head(Bind *bind, uint32_t node_id, uint32_t head_leaf) {
    const MsfLexerToken *word = &bind->tokens[node(bind, head_leaf)->first];
    uint32_t name = msf_names_find(bind->names, bind->src + word->pos, word->len);
    if (!bind->summary_params || name == UINT32_MAX || name == self_name(bind)) {
        return false;
    }
    int32_t decl_id = -1;
    for (int32_t cur = (int32_t)scope_at(bind, node_id, 0);
         cur >= 0;
         cur = bind->out->scopes[cur].parent) {
        if (types_parameter_in_scope(bind, bind->summary_params, cur, name, &decl_id)) {
            return true;
        }
    }
    return false;
}

/* ============================================================================
 * DEPENDENT MEMBER AST EXTRACTION, TYPEALIAS RHS & OPAQUE PARAMETERS
 * ============================================================================ */

MsfSemaTy types_dependent_written_node(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t node_id
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind == MSF_PARSER_LEAF) {
        return ty_none();
    }
    const MsfSemaTypeOf *rule = type_rule(bind, node_id);
    if (!rule || (rule->how != MSF_SEMA_TYPE_FIRST && rule->how != MSF_SEMA_TYPE_LAST)) {
        return ty_none();
    }
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        if (word_leaf(bind, kid(bind, cur_node, idx))) {
            return ty_none();
        }
    }

    TypeKids kids = type_kids(bind, cur_node, rule);
    if (kids.arguments != UINT32_MAX) {
        return ty_none();
    }
    if (kids.count == 1) {
        uint32_t sub = (rule->how == MSF_SEMA_TYPE_FIRST) ? kids.first : kids.last;
        if (sub == UINT32_MAX || node(bind, sub)->kind == MSF_PARSER_LEAF) {
            return ty_none();
        }
        MsfSemaTy inner = types_dependent_written_node(bind, params, scope_id, sub);
        return (inner.kind == MSF_SEMA_TY_NONE) ? ty_none() : apply_type_suffixes(bind, inner, &kids);
    }
    if (rule->how != MSF_SEMA_TYPE_LAST || kids.count < 2) {
        return ty_none();
    }

    uint32_t leaves[DEP_MAX_PARTS + 1];
    uint32_t leaf_count = 0;
    TypeKids last_kids = {0};
    bool has_last_kids = false;

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, cur_node, idx);
        const MsfParserNode *kid_node = node(bind, kid_id);
        if (node_has_kind_flag(
                bind,
                kid_node->kind,
                MSF_SEMA_NK_OPTIONAL | MSF_SEMA_NK_METATYPE
            )) {
            continue;
        }
        if (leaf_count >= DEP_MAX_PARTS) {
            return ty_none();
        }
        if (kid_node->kind == MSF_PARSER_LEAF) {
            if (!is_name(bind, kid_id)) {
                return ty_none();
            }
            leaves[leaf_count++] = kid_id;
        } else {
            const MsfSemaTypeOf *kid_rule = type_rule(bind, kid_id);
            if (!kid_rule || kid_rule->how != MSF_SEMA_TYPE_FIRST) {
                return ty_none();
            }
            for (uint32_t sub_idx = 0; sub_idx < kid_node->nkids; sub_idx++) {
                if (word_leaf(bind, kid(bind, kid_node, sub_idx))) {
                    return ty_none();
                }
            }
            TypeKids sub_kids = type_kids(bind, kid_node, kid_rule);
            if (sub_kids.count != 1 || sub_kids.arguments != UINT32_MAX ||
                sub_kids.first == UINT32_MAX ||
                node(bind, sub_kids.first)->kind != MSF_PARSER_LEAF ||
                !is_name(bind, sub_kids.first)) {
                return ty_none();
            }
            if (kid_id != kids.last && sub_kids.nsuffixes > 0) {
                return ty_none();
            }
            leaves[leaf_count++] = sub_kids.first;
            if (kid_id == kids.last && sub_kids.nsuffixes > 0) {
                last_kids = sub_kids;
                has_last_kids = true;
            }
        }
    }
    if (leaf_count < 2) {
        return ty_none();
    }

    const MsfLexerToken *head_tok = &bind->tokens[node(bind, leaves[0])->first];
    uint32_t head_name = msf_names_find(bind->names, bind->src + head_tok->pos, head_tok->len);
    if (head_name == UINT32_MAX) {
        return ty_none();
    }

    MsfSemaTy root = types_resolve_scope_param_or_self(bind, params, scope_id, head_name, NULL);
    if (root.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }

    uint32_t members[DEP_MAX_PARTS];
    for (uint32_t idx = 1; idx < leaf_count; idx++) {
        const MsfLexerToken *mem_tok = &bind->tokens[node(bind, leaves[idx])->first];
        uint32_t mem_id = msf_names_add(bind->names, bind->src + mem_tok->pos, mem_tok->len);
        if (mem_id == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return ty_none();
        }
        members[idx - 1] = mem_id;
    }

    MsfSemaTy dep = ty_dependent_chain(bind, root, members, leaf_count - 1);
    if (has_last_kids) {
        dep = apply_type_suffixes(bind, dep, &last_kids);
    }
    return apply_type_suffixes(bind, dep, &kids);
}

MsfSemaTy types_equated_side(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t node_id
) {
    MsfSemaTy dep = types_dependent_written_node(bind, params, scope_id, node_id);
    if (dep.kind != MSF_SEMA_TY_NONE) {
        return dep;
    }
    MsfSemaTy type = scoped_nested(bind, scope_id, type_node_ty(bind, NULL, node_id, 0), 0);
    return through_parameters(bind, params, scope_id, type, 0);
}

static MsfSemaTy alias_written(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t node_id,
    int depth
) {
    if (node_id == UINT32_MAX || depth > TYPE_DEPTH) {
        return ty_none();
    }

    const MsfSemaTupleOf *tuple = tuple_rule(bind, node(bind, node_id)->kind);
    U32Buf values = {0};
    U32Buf labels = {0};
    uint32_t count = tuple ? tuple_elements(bind, node(bind, node_id), tuple, &values, &labels) : 0;
    if (bind->out->out_of_memory) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return ty_none();
    }
    if (count == 1 && u32_buf_cdata(&labels)[0] == UINT32_MAX) {
        uint32_t only = u32_buf_cdata(&values)[0];
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return alias_written(bind, params, scope_id, only, depth + 1);
    }
    if (count >= 1) {
        TyBuf args = {0};
        if (!ty_buf_reserve(&args, count, &bind->out->out_of_memory)) {
            u32_buf_free(&values);
            u32_buf_free(&labels);
            return ty_none();
        }
        const uint32_t *val_items = u32_buf_cdata(&values);
        const uint32_t *lbl_items = u32_buf_cdata(&labels);
        MsfSemaTy *arg_items = ty_buf_data(&args);
        for (uint32_t idx = 0; idx < count; idx++) {
            arg_items[idx] = alias_written(bind, params, scope_id, val_items[idx], depth + 1);
            if (arg_items[idx].kind == MSF_SEMA_TY_NONE) {
                u32_buf_free(&values);
                u32_buf_free(&labels);
                ty_buf_free(&args);
                return ty_none();
            }
        }
        MsfSemaTy tuple_type = ty_plain(MSF_SEMA_TY_TUPLE, tuple_labels_name(bind, lbl_items, count));
        bool stored = tuple_type.name != UINT32_MAX && set_args(bind, &tuple_type, arg_items, count);
        u32_buf_free(&values);
        u32_buf_free(&labels);
        ty_buf_free(&args);
        return stored ? tuple_type : ty_none();
    }
    u32_buf_free(&values);
    u32_buf_free(&labels);

    MsfSemaTy type = types_equated_side(bind, params, scope_id, node_id);
    uint32_t length = 0;
    const uint8_t *text =
        (type.kind == MSF_SEMA_TY_NOMINAL) ? msf_names_text(bind->names, type.name, &length) : NULL;
    if (text && !type.nargs && !memchr(text, '.', length)) {
        uint32_t leaves[DEP_MAX_PARTS + 1];
        uint32_t leaf_count = name_leaves(bind, node_id, leaves, DEP_MAX_PARTS + 1);
        if (leaf_count >= 2 && leaf_count <= DEP_MAX_PARTS) {
            uint32_t from = 0;
            const MsfLexerToken *first_tok = &bind->tokens[node(bind, leaves[0])->first];
            if (leaf_count >= 3) {
                const char *mod_txt = (const char *)bind->src + first_tok->pos;
                if (bind->module && bind->module->name &&
                    strlen(bind->module->name) == first_tok->len &&
                    memcmp(bind->module->name, mod_txt, first_tok->len) == 0) {
                    from = 1;
                }
                for (size_t idx = 0; !from && idx < bind->noutside; idx++) {
                    if (bind->outside[idx]->name &&
                        strlen(bind->outside[idx]->name) == first_tok->len &&
                        memcmp(bind->outside[idx]->name, mod_txt, first_tok->len) == 0) {
                        from = 1;
                    }
                }
                for (size_t idx = 0; !from && idx < bind->nspelled_modules; idx++) {
                    if (strlen(bind->spelled_modules[idx]) == first_tok->len &&
                        memcmp(bind->spelled_modules[idx], mod_txt, first_tok->len) == 0) {
                        from = 1;
                    }
                }
            }
            if (leaf_count - from >= 2) {
                const MsfLexerToken *root_tok = &bind->tokens[node(bind, leaves[from])->first];
                uint32_t root_name =
                    msf_names_add(bind->names, bind->src + root_tok->pos, root_tok->len);
                if (root_name != UINT32_MAX) {
                    MsfSemaTy root = ty_nominal(root_name);
                    uint32_t members[DEP_MAX_PARTS];
                    uint32_t member_count = 0;
                    for (uint32_t idx = from + 1; idx < leaf_count; idx++) {
                        const MsfLexerToken *mem_tok =
                            &bind->tokens[node(bind, leaves[idx])->first];
                        uint32_t mem_id =
                            msf_names_add(bind->names, bind->src + mem_tok->pos, mem_tok->len);
                        if (mem_id == UINT32_MAX) {
                            bind->out->out_of_memory = true;
                            return ty_none();
                        }
                        members[member_count++] = mem_id;
                    }
                    return ty_dependent_chain(bind, root, members, member_count);
                }
            }
        }
    }
    return type;
}

static void summarize_unnamed_params(Bind *bind, const Chains *params) {
    const MsfSemaTables *rules = bind->rules;
    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        for (int32_t idx = msf_sema_chain_first(&rules->by_signature, cur_node->kind);
             idx >= 0;
             idx = rules->by_signature.next[idx]) {
            const MsfSemaSignature *rule = &rules->signatures[idx];
            uint32_t list_id = kid_in(bind, cur_node, rule->params);
            for (uint32_t p_idx = 0;
                 list_id != UINT32_MAX && p_idx < node(bind, list_id)->nkids;
                 p_idx++) {
                uint32_t kid_id = kid(bind, node(bind, list_id), p_idx);
                const MsfParserNode *param_node = node(bind, kid_id);
                uint32_t written =
                    (param_node->kind == rule->param)
                        ? written_type_of(bind, rule, param_node)
                        : ((rule->any && !word_leaf(bind, kid_id)) ? kid_id : UINT32_MAX);
                if (written == UINT32_MAX) {
                    continue;
                }

                uint32_t param_scope = scope_at(bind, written, 0);
                MsfSemaTy dep = types_dependent_written_node(bind, params, param_scope, written);
                MsfSemaTy type =
                    (dep.kind != MSF_SEMA_TY_NONE)
                        ? dep
                        : through_parameters(
                              bind,
                              params,
                              param_scope,
                              type_node_ty(bind, NULL, written, 0),
                              0
                          );
                if (has_parameter(bind, type, 0)) {
                    PUSH(
                        bind->out,
                        bind->unnamed_params.v,
                        bind->unnamed_params.n,
                        bind->unnamed_params.cap,
                        ((UnnamedParam){written, type})
                    );
                }
            }
        }
    }
}

static void keep_assoc_defaults(Bind *bind, const Chains *params) {
    MsfSemaResult *out = bind->out;
    for (size_t decl_id = 0; decl_id < out->ndecls && !out->out_of_memory; decl_id++) {
        const MsfDecl *decl = &out->decls[decl_id];
        const MsfSemaTyped *rule = typed_rule(bind, decl);
        uint32_t def_node =
            (rule && rule->default_field && decl->typed_node != UINT32_MAX)
                ? kid_in(bind, node(bind, decl->typed_node), rule->default_field)
                : UINT32_MAX;
        if (def_node == UINT32_MAX) {
            continue;
        }
        MsfSemaTy type = alias_written(bind, params, scope_at(bind, def_node, 0), def_node, 0);
        if (type.kind != MSF_SEMA_TY_NONE) {
            PUSH(
                out,
                out->assoc_defaults,
                out->nassoc_defaults,
                bind->assoc_defaults_cap,
                ((MsfSemaAssocDefault){(uint32_t)decl_id, type})
            );
        }
    }
}

static uint32_t opaque_word_token(Bind *bind, uint32_t node_id) {
    const MsfSemaTypeOf *rule = type_rule(bind, node_id);
    if (!rule || !rule->opaque.n) {
        return UINT32_MAX;
    }
    const MsfParserNode *cur_node = node(bind, node_id);
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, kid_id) &&
            spelled_as(bind, &bind->tokens[node(bind, kid_id)->first], rule->opaque)) {
            return node(bind, kid_id)->first;
        }
    }
    return UINT32_MAX;
}

static uint32_t opaque_param_shown(
    Bind *bind,
    MsfSemaTy inner,
    const uint32_t *bounds,
    uint32_t bound_count
) {
    Writer writer = {0};
    write_mark(bind->rules, &writer, MSF_SEMA_MARK_OPAQUE);

    if (inner.kind == MSF_SEMA_TY_NOMINAL ||
        (inner.kind == MSF_SEMA_TY_EXISTENTIAL && inner.nargs > 0)) {
        char inner_buf[256];
        MsfSemaTy plain = inner;
        if (plain.kind == MSF_SEMA_TY_EXISTENTIAL && plain.nargs == 1) {
            plain = bind->out->tyargs[plain.args];
        }
        size_t len = (plain.kind == MSF_SEMA_TY_NOMINAL)
                         ? msf_sema_ty_spelled(
                               bind->rules,
                               bind->names,
                               bind->out->tyargs,
                               NULL,
                               plain,
                               inner_buf,
                               sizeof inner_buf
                           )
                         : 0;
        if (len > 0 && len < sizeof inner_buf) {
            write_bytes(&writer, inner_buf, len);
            return written_name(bind, &writer);
        }
    }

    if (bound_count > 0) {
        for (uint32_t idx = 0; idx < bound_count; idx++) {
            uint32_t bound_len = 0;
            const uint8_t *bound_text = msf_sema_name_shown(bind->names, bounds[idx], &bound_len);
            if (!bound_text) {
                free(writer.text);
                return MSF_SEMA_NO_NAME;
            }
            if (idx > 0) {
                write_bytes(&writer, " & ", 3);
            }
            write_bytes(&writer, bound_text, bound_len);
        }
        return written_name(bind, &writer);
    }

    free(writer.text);
    return MSF_SEMA_NO_NAME;
}

static void scan_opaque_param_type(Bind *bind, uint32_t node_id, uint32_t own_scope_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind == MSF_PARSER_LEAF) {
        return;
    }
    const MsfSemaTypeOf *rule = type_rule(bind, node_id);
    if (rule && rule->how == MSF_SEMA_TYPE_FUNCTION) {
        return;
    }

    uint32_t tok = opaque_word_token(bind, node_id);
    if (tok != UINT32_MAX) {
        MsfSemaTy raw = type_node_ty(bind, NULL, node_id, 0);
        MsfSemaTy inner = msf_sema_ty_peel_optionals(bind->out->tyargs, raw, NULL, NULL);
        if (inner.kind == MSF_SEMA_TY_OPAQUE && inner.nargs == 1) {
            inner = bind->out->tyargs[inner.args];
        }
        inner = scoped_nested(bind, own_scope_id, inner, 0);

        uint32_t bounds[8];
        uint32_t bound_count = each_type_names(bind, node_id, bounds, 8);
        uint32_t bound = (inner.kind == MSF_SEMA_TY_NOMINAL)
                             ? inner.name
                             : ((bound_count == 1) ? bounds[0] : MSF_SEMA_NO_NAME);
        uint32_t shown = opaque_param_shown(bind, inner, bounds, bound_count);
        uint32_t param_name =
            (shown == MSF_SEMA_NO_NAME) ? MSF_SEMA_NO_NAME : local_identity(bind, shown, tok);
        if (param_name == MSF_SEMA_NO_NAME) {
            return;
        }

        MsfSemaTy param_ty = ty_generic_param(param_name, bound);
        param_ty.implicit_some = true;
        uint32_t decl_idx = (uint32_t)bind->out->ndecls;
        if (!bind->out->out_of_memory) {
            add_decl(
                bind,
                (MsfDecl){
                    .name = param_name,
                    .token = tok,
                    .node = node_id,
                    .typed = -1,
                    .typed_node = node_id,
                    .type = inner,
                    .scope = own_scope_id,
                    .sig = MSF_SEMA_NO_NAME,
                    .own = -1,
                    .implicit = true,
                    .parameter = true,
                }
            );
        }
        if (decl_idx < bind->out->ndecls) {
            populate_param_identity(bind, decl_idx, &param_ty);
        }
        PUSH(
            bind->out,
            bind->opaque_params.v,
            bind->opaque_params.n,
            bind->opaque_params.cap,
            ((UnnamedParam){node_id, param_ty})
        );
        return;
    }

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        scan_opaque_param_type(bind, kid(bind, cur_node, idx), own_scope_id);
    }
}

static void declare_opaque_params(Bind *bind) {
    MsfSemaResult *out = bind->out;
    size_t initial_decls = out->ndecls;
    for (size_t decl_id = 0; decl_id < initial_decls && !out->out_of_memory; decl_id++) {
        if (out->decls[decl_id].implicit || bind->parent[out->decls[decl_id].node] == UINT32_MAX) {
            continue;
        }
        int32_t own = own_scope(bind, &out->decls[decl_id]);
        if (own < 0) {
            continue;
        }

        const MsfParserNode *parent_node = node(bind, bind->parent[out->decls[decl_id].node]);
        const MsfSemaSignature *rule = NULL;
        for (int32_t idx = msf_sema_chain_first(&bind->rules->by_signature, parent_node->kind);
             idx >= 0 && !rule;
             idx = bind->rules->by_signature.next[idx]) {
            if (bind->rules->signatures[idx].opaque) {
                rule = &bind->rules->signatures[idx];
            }
        }
        if (!rule) {
            continue;
        }

        uint32_t list_id = kid_in(bind, parent_node, rule->params);
        for (uint32_t p_idx = 0;
             list_id != UINT32_MAX && p_idx < node(bind, list_id)->nkids && !out->out_of_memory;
             p_idx++) {
            const MsfParserNode *param_node = node(bind, kid(bind, node(bind, list_id), p_idx));
            if (param_node->kind != rule->param) {
                continue;
            }
            for (uint32_t k_idx = 0; k_idx < param_node->nkids; k_idx++) {
                uint32_t kid_id = kid(bind, param_node, k_idx);
                if (node(bind, kid_id)->kind != MSF_PARSER_LEAF && type_rule(bind, kid_id)) {
                    scan_opaque_param_type(bind, kid_id, (uint32_t)own);
                    break;
                }
            }
        }
    }
}

/* ============================================================================
 * PASS-1 SUMMARIZATION ENTRY POINT
 * ============================================================================ */

void summarize(Bind *bind) {
    MsfSemaResult *out = bind->out;
    declare_opaque_params(bind);
    summarize_each(bind, true);

    Chains params = {0};
    size_t param_count = 0;
    if (!types_parameters_by_scope(bind, &params, &param_count)) {
        out->out_of_memory = true;
        return;
    }

    bind->summary_params = &params;
    summarize_each(bind, false);
    keep_assoc_defaults(bind, &params);

    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        out->decls[decl_id].own = own_scope(bind, &out->decls[decl_id]);
    }
    link_type_decls(bind);

    for (size_t idx = 0; idx < out->naliases; idx++) {
        MsfSemaTypeAlias *alias = &out->aliases[idx];
        if (!alias->plain && alias->node != UINT32_MAX) {
            alias->written =
                alias_written(bind, &params, scope_at(bind, alias->node, 0), alias->node, 0);
        }
    }

    for (size_t decl_id = 0; decl_id < out->ndecls; decl_id++) {
        MsfDecl *decl = &out->decls[decl_id];
        const MsfSemaTyped *rule = typed_rule(bind, decl);
        if (!rule || rule->parameter || rule->how != MSF_SEMA_TYPED_TYPE) {
            continue;
        }
        uint32_t decl_scope = scope_at(bind, decl->typed_node, decl->scope);
        MsfSemaTy type = decl->type;
        bool calls = type.calls;
        type.calls = false;

        MsfSemaTy dep = types_dependent_written_node(bind, &params, decl_scope, decl->typed_node);
        if (dep.kind != MSF_SEMA_TY_NONE) {
            dep.guess |= type.guess;
            dep.calls = calls;
            decl->type = pattern_element(bind, decl, as_typed(bind, rule, dep));
        } else if (param_count || self_name(bind) != MSF_SEMA_NO_NAME) {
            type = through_parameters(bind, &params, decl_scope, type, 0);
            type.calls = calls;
            decl->type = type;
        }
    }

    if (param_count || self_name(bind) != MSF_SEMA_NO_NAME) {
        summarize_unnamed_params(bind, &params);
    }
    types_collect_equates(bind, &params);

    bind->summary_params = NULL;
    chains_free(&params);
    types_sync_declared_implicits(bind);
    collect_primary_equates(bind);
}
