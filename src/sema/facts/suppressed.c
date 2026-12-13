/*
 * suppressed.c
 *
 * Suppressed capability checks (`check_suppressions` for `.scope` `suppression` rules, e.g.
 * `~Copyable`): verifies that generic nominal types that do not suppress an implicit capability
 * themselves do not hold stored properties or enum case payloads typed by a generic parameter
 * that suppresses that capability.
 */

#include "internal.h"


typedef struct {
    const MsfSemaSuppression *rule;
    size_t type_idx;
} SuppressedCheckCtx;

static bool capability_adopted_on_type(Bind *bind, size_t type_idx, MsfSemaList word) {
    const MsfSemaResult *out = bind->out;
    uint32_t target_name = out->types[type_idx].name;

    for (size_t other_idx = 0; other_idx < out->ntypes; other_idx++) {
        const MsfSemaType *other = &out->types[other_idx];
        if (other->name != target_name) {
            continue;
        }
        for (uint32_t inh_idx = 0; inh_idx < other->ninherits; inh_idx++) {
            if (spelled_in(bind, word, out->inherits[other->inherits + inh_idx])) {
                return true;
            }
        }
    }
    return false;
}

static bool type_suppresses_capability(
    Bind *bind,
    size_t type_idx,
    const MsfSemaSuppression *rule
) {
    uint32_t field_id = kid_in(
        bind,
        node(bind, bind->type_kept.v[type_idx].node),
        rule->holder_field
    );
    const MsfParserNode *field_node = field_id == UINT32_MAX ? NULL : node(bind, field_id);
    for (uint32_t idx = 0;
         field_node != NULL && field_node->kind != MSF_PARSER_LEAF && idx < field_node->nkids;
         idx++) {
        if (bound_suppresses(bind, kid(bind, field_node, idx), rule->word)) {
            return true;
        }
    }
    return capability_adopted_on_type(bind, type_idx, rule->word);
}

static bool parameter_suppresses_capability(
    Bind *bind,
    size_t type_idx,
    uint32_t param_name,
    MsfSemaList word
) {
    int32_t own_scope = bind->opened[bind->type_kept.v[type_idx].node];
    if (own_scope < 0) {
        return false;
    }

    for (size_t decl_idx = 0; decl_idx < bind->out->ndecls; decl_idx++) {
        const MsfDecl *decl = &bind->out->decls[decl_idx];
        if (decl->parameter &&
            decl->scope == (uint32_t)own_scope &&
            decl->name == param_name &&
            decl->typed_node != UINT32_MAX &&
            decl->typed_node != decl->node &&
            decl->typed_node != bind->parent[decl->node] &&
            bound_suppresses(bind, decl->typed_node, word)) {
            return true;
        }
    }
    return where_suppresses(bind, (uint32_t)own_scope, param_name, word);
}

static bool is_written_as_suppressed_param(
    Bind *bind,
    size_t type_idx,
    uint32_t written_node,
    MsfSemaList word
) {
    const MsfSemaType *type = &bind->out->types[type_idx];
    size_t saved_args = bind->out->ntyargs;
    MsfSemaTy ty = type_node_ty(bind, NULL, written_node, 0);
    ty = msf_sema_ty_peel_optionals(bind->out->tyargs, ty, NULL, NULL);
    bind->out->ntyargs = saved_args;

    if (ty.kind != MSF_SEMA_TY_NOMINAL || ty.nargs != 0 || ty.calls) {
        return false;
    }
    for (uint32_t idx = 0; idx < type->nparams; idx++) {
        if (bind->out->params[type->params + idx] == ty.name) {
            return parameter_suppresses_capability(bind, type_idx, ty.name, word);
        }
    }
    return false;
}

static void report_suppressed_member(
    Bind *bind,
    const SuppressedCheckCtx *ctx,
    const MsfDecl *member_decl,
    uint32_t written_node
) {
    const MsfLexerToken *first_tok = &bind->tokens[node(bind, written_node)->first];
    const MsfLexerToken *last_tok = &bind->tokens[node(bind, written_node)->end - 1];
    uint32_t text_name = msf_names_add(
        bind->names,
        bind->src + first_tok->pos,
        (uint32_t)(last_tok->pos + last_tok->len - first_tok->pos)
    );
    if (text_name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return;
    }

    PUSH(
        bind->out,
        bind->out->diags,
        bind->out->ndiags,
        bind->out->diags_cap,
        (MsfSemaDiag) {
            (uint32_t)ctx->rule->diag,
            member_decl->token,
            name_with_labels(bind, member_decl),
            bind->out->types[ctx->type_idx].name,
            text_name,
        }
    );
}

static bool check_stored_suppressions(Bind *bind, const SuppressedCheckCtx *ctx) {
    const MsfSemaMemberTypes *rule_types = &bind->rules->membertypes;
    U32Buf holders = { 0 };
    uint32_t count = member_holders(
        bind,
        bind->type_kept.v[ctx->type_idx].node,
        rule_types->in,
        rule_types->facts,
        rule_types->but,
        &holders
    );
    const uint32_t *holder_items = u32_buf_cdata(&holders);
    bool reported = false;

    int32_t member_scope = bind->out->types[ctx->type_idx].scope;
    const FileDecls *fd = (count != 0 && member_scope >= 0) ? file_decls(bind) : NULL;

    for (uint32_t idx = 0; idx < count && !reported; idx++) {
        uint32_t written_id = kid_in(bind, node(bind, holder_items[idx]), rule_types->by);
        if (written_id == UINT32_MAX ||
            !is_written_as_suppressed_param(bind, ctx->type_idx, written_id, ctx->rule->word)) {
            continue;
        }
        for (int32_t decl_id = fd != NULL ? chain(&fd->by_scope, (uint32_t)member_scope) : -1;
             decl_id >= 0;
             decl_id = fd->by_scope.next[decl_id]) {
            if (!bind->out->decls[decl_id].implicit &&
                bound_by(bind, holder_items[idx], bind->out->decls[decl_id].node)) {
                const MsfParserNode *annotation = node(bind, written_id);
                uint32_t shown_id = annotation->kind == MSF_PARSER_LEAF
                    ? written_id
                    : kid(bind, annotation, annotation->nkids - 1);
                report_suppressed_member(bind, ctx, &bind->out->decls[decl_id], shown_id);
                reported = true;
                break;
            }
        }
    }

    u32_buf_free(&holders);
    return reported;
}

static bool check_case_suppression(Bind *bind, const MsfParserNode *element, void *raw_ctx) {
    const SuppressedCheckCtx *ctx = raw_ctx;
    const MsfSemaMemberTypes *rule_types = &bind->rules->membertypes;
    uint32_t params_id = kid_in(bind, element, rule_types->params_field);
    const MsfParserNode *tuple = params_id == UINT32_MAX ? NULL : node(bind, params_id);
    const MsfSemaTupleOf *rule = tuple != NULL ? tuple_rule(bind, tuple->kind) : NULL;
    if (rule == NULL) {
        return true;
    }

    U32Buf values = { 0 };
    U32Buf labels = { 0 };
    uint32_t count = tuple_elements(bind, tuple, rule, &values, &labels);
    const uint32_t *val_items = u32_buf_cdata(&values);
    const uint32_t *lbl_items = u32_buf_cdata(&labels);
    uint32_t elem_id = (uint32_t)(element - bind->tree->nodes);
    bool keep_going = true;

    for (uint32_t idx = 0; idx < count && keep_going; idx++) {
        if (val_items[idx] == UINT32_MAX ||
            !is_written_as_suppressed_param(bind, ctx->type_idx, val_items[idx], ctx->rule->word)) {
            continue;
        }
        for (size_t decl_idx = 0; decl_idx < bind->out->ndecls; decl_idx++) {
            if (!bind->out->decls[decl_idx].implicit &&
                bind->parent[bind->out->decls[decl_idx].node] == elem_id) {
                bool is_single_unlabeled = count == 1 && lbl_items[0] == UINT32_MAX;
                report_suppressed_member(
                    bind,
                    ctx,
                    &bind->out->decls[decl_idx],
                    is_single_unlabeled ? val_items[idx] : params_id
                );
                keep_going = false;
                break;
            }
        }
    }

    u32_buf_free(&values);
    u32_buf_free(&labels);
    return keep_going;
}

bool check_suppressions(Bind *bind) {
    for (uint32_t rule_idx = 0; rule_idx < bind->rules->nsuppressions; rule_idx++) {
        const MsfSemaSuppression *rule = &bind->rules->suppressions[rule_idx];
        for (size_t type_idx = 0;
             type_idx < bind->out->ntypes && type_idx < bind->type_kept.n;
             type_idx++) {
            const MsfSemaType *type = &bind->out->types[type_idx];
            SuppressedCheckCtx ctx = { rule, type_idx };
            if (type->extends ||
                type->nparams == 0 ||
                type->kind == MSF_SEMA_NO_NAME ||
                !spelled_in(bind, rule->kinds, type->kind) ||
                type_suppresses_capability(bind, type_idx, rule)) {
                continue;
            }
            if (!check_stored_suppressions(bind, &ctx) &&
                bind->rules->membertypes.element >= 0) {
                each_element(
                    bind,
                    type_idx,
                    bind->rules->membertypes.element,
                    check_case_suppression,
                    &ctx
                );
            }
        }
    }
    return !bind->out->out_of_memory;
}
