/*
 * calls.c
 *
 * Call-site argument extraction (`call_args`), structural parameter-to-argument matching
 * (`target_signature`, `module_signature`, `call_args_to_params`, `args_to_params`, `takes`),
 * and call-mismatch diagnostic construction (`call_mismatch_diag`, `report_call`,
 * `report_several`).
 *
 * Invariants:
 *   - Extracts labeled and unlabeled arguments, trailing closures, variadic runs, and defaulted
 *     parameters strictly from `.scope` `call`, `trailing`, and `signature` rules.
 *   - Maps argument positions to parameter indices purely by label/arity shape (including SE-0286
 *     forward trailing-closure scanning); type conversion and overload ranking belong to `solve/`.
 */

#include "internal.h"


/* ============================================================
 * CALL RULES AND ARGUMENT EXTRACTION
 * ============================================================ */

const MsfSemaCall *call_rule_of(const Bind *bind, int32_t kind) {
    int32_t rule = msf_sema_chain_first(&bind->rules->by_call, kind);
    return rule < 0 ? NULL : &bind->rules->calls[rule];
}


const MsfSemaTrailing *trailing_rule_of(const Bind *bind, int32_t kind) {
    int32_t rule = msf_sema_chain_first(&bind->rules->by_trailing, kind);
    return rule < 0 ? NULL : &bind->rules->trailings[rule];
}


static void push_call_arg(Bind *bind, CallArgs *args, CallArg arg) {
    if (!call_arg_buf_push(&args->items, arg, &bind->out->out_of_memory)) {
        args->unsure = true;
    }
}


/*
 * Extracts the interned label name from `field` of `parent_node`: accepts both identifier leaves
 * and keyword leaves (`in:`, `default:`), returning `MSF_SEMA_NO_NAME` for `_` or absent labels.
 */
uint32_t label_in(Bind *bind, const MsfParserNode *parent_node, uint16_t field) {
    uint32_t leaf = kid_in(bind, parent_node, field);
    if (leaf == UINT32_MAX || node(bind, leaf)->kind != MSF_PARSER_LEAF) {
        return MSF_SEMA_NO_NAME;
    }

    uint32_t name = MSF_SEMA_NO_NAME;
    if (is_name(bind, leaf)) {
        return name_of(bind, leaf, &name) ? name : MSF_SEMA_NO_NAME;
    }

    const MsfLexerToken *token = &bind->tokens[node(bind, leaf)->first];
    if (spelled_as(bind, token, bind->rules->names_except)) {
        return MSF_SEMA_NO_NAME;
    }

    name = msf_names_add(bind->names, bind->src + token->pos, token->len);
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    return name;
}


/*
 * Walks backwards from trailing-closure step `step_index` to the leading parenthesized call step
 * (`f(x) { ... } y: { ... }`), or returns `step_index` when it starts its own call (`f { ... }`).
 */
uint32_t call_first_step(const Bind *bind, const MsfParserNode *chain_node, uint32_t step_index) {
    while (step_index > 1 && step_index < chain_node->nkids) {
        const MsfSemaStep *here = step_rule(bind, node(bind, kid(bind, chain_node, step_index))->kind);
        const MsfSemaStep *before = step_rule(
            bind,
            node(bind, kid(bind, chain_node, step_index - 1))->kind
        );

        bool attaches_to_previous =
            here != NULL &&
            here->how == MSF_SEMA_STEP_TRAILING &&
            before != NULL &&
            (before->how == MSF_SEMA_STEP_CALL || before->how == MSF_SEMA_STEP_TRAILING);

        if (!attaches_to_previous) {
            break;
        }
        step_index--;
    }

    return step_index;
}


/* Returns the trailing-closure step right after `first_step` when attached to it, else `first_step`. */
uint32_t call_last_step(const Bind *bind, const MsfParserNode *chain_node, uint32_t first_step) {
    if (first_step + 1 >= chain_node->nkids) {
        return first_step;
    }

    const MsfSemaStep *here = step_rule(bind, node(bind, kid(bind, chain_node, first_step))->kind);
    const MsfSemaStep *after = step_rule(
        bind,
        node(bind, kid(bind, chain_node, first_step + 1))->kind
    );

    bool has_attached_trailing =
        here != NULL &&
        here->how == MSF_SEMA_STEP_CALL &&
        after != NULL &&
        after->how == MSF_SEMA_STEP_TRAILING;

    return has_attached_trailing ? first_step + 1 : first_step;
}


bool call_args(Bind *bind, const MsfParserNode *chain_node, uint32_t step_index, CallArgs *args) {
    call_arg_buf_clear(&args->items);
    args->unsure = false;
    args->trailing = false;
    args->forward = false;
    args->rule = NULL;

    if (step_index >= chain_node->nkids) {
        return false;
    }

    const MsfParserNode *step_node = node(bind, kid(bind, chain_node, step_index));
    args->rule = call_rule_of(bind, step_node->kind);

    if (args->rule != NULL) {
        args->open = step_node->first;
        args->close = step_node->end > step_node->first ? step_node->end - 1 : step_node->first;

        for (uint32_t j = 0; j < step_node->nkids; j++) {
            uint32_t arg_id = kid(bind, step_node, j);
            const MsfParserNode *arg_node = node(bind, arg_id);

            if (arg_node->kind == MSF_PARSER_LEAF && arg_node->word) {
                continue;
            }

            if (arg_node->kind != args->rule->arg) {
                CallArg unlabeled = {
                    .label = MSF_SEMA_NO_NAME,
                    .at = arg_node->first,
                    .value_at = arg_node->first,
                    .trailing = false,
                    .node = arg_id
                };
                push_call_arg(bind, args, unlabeled);
                continue;
            }

            uint32_t value_id = arg_node->nkids != 0 ? kid(bind, arg_node, arg_node->nkids - 1) : arg_id;
            CallArg labeled = {
                .label = label_in(bind, arg_node, args->rule->label),
                .at = arg_node->first,
                .value_at = node(bind, value_id)->first,
                .trailing = false,
                .node = value_id
            };
            push_call_arg(bind, args, labeled);
        }

        step_node = step_index + 1 < chain_node->nkids
            ? node(bind, kid(bind, chain_node, step_index + 1))
            : NULL;

        uint32_t ancestor = bind->parent[(uint32_t)(chain_node - bind->tree->nodes)];
        while (ancestor != UINT32_MAX &&
               selects(bind, args->rule->within, node(bind, ancestor)->kind)) {
            ancestor = bind->parent[ancestor];
        }

        /* Enum-case pattern matching (`case .u(let r, _)`) allows unlabeled arguments for any label. */
        if (ancestor != UINT32_MAX &&
            selects(bind, args->rule->unlabeled, node(bind, ancestor)->kind)) {
            CallArg *items = call_args_data(args);
            uint32_t count = call_args_count(args);
            for (uint32_t j = 0; j < count; j++) {
                if (items[j].label == MSF_SEMA_NO_NAME) {
                    items[j].label = MSF_SEMA_ANY_LABEL;
                }
            }
        }
    }

    const MsfSemaTrailing *trailing_rule = step_node != NULL
        ? trailing_rule_of(bind, step_node->kind)
        : NULL;
    if (args->rule == NULL && trailing_rule == NULL) {
        return false;
    }

    args->forward = trailing_rule != NULL && trailing_rule->forward;
    if (args->rule == NULL) {
        args->open = step_node->first;
        args->close = step_node->end > step_node->first ? step_node->end - 1 : step_node->first;
    }

    if (trailing_rule != NULL) {
        for (uint32_t j = 0; j < step_node->nkids; j++) {
            uint32_t closure_id = kid(bind, step_node, j);
            const MsfParserNode *closure_node = node(bind, closure_id);
            if (closure_node->kind == MSF_PARSER_LEAF && closure_node->word) {
                continue;
            }

            args->trailing = true;
            uint32_t label = closure_node->kind == trailing_rule->labeled
                ? label_in(bind, closure_node, trailing_rule->label)
                : MSF_SEMA_NO_NAME;

            CallArg trailing_arg = {
                .label = label,
                .at = closure_node->first,
                .value_at = closure_node->first,
                .trailing = true,
                .node = closure_id
            };
            push_call_arg(bind, args, trailing_arg);
        }
    }

    return true;
}


/* ============================================================
 * PARAMETER-TO-ARGUMENT MATCHING
 * ============================================================ */

static bool param_takes_trailing_function(const MsfSemaTy *tyargs, const MsfSemaParam *param) {
    if ((param->flags & MSF_SEMA_PARAM_FUNCTION) != 0) {
        return true;
    }
    if (tyargs == NULL) {
        return false;
    }

    MsfSemaTy current = param->type;
    int depth = 0;
    while (current.kind == MSF_SEMA_TY_OPTIONAL && current.nargs == 1 && depth++ < 8) {
        current = tyargs[current.args];
    }

    return current.kind == MSF_SEMA_TY_FUNCTION;
}


bool args_to_params(
    const MsfSemaTy *tyargs,
    const MsfSemaParam *params,
    uint32_t param_count,
    const uint32_t *labels,
    const bool *trailing,
    uint32_t arg_count,
    bool forward,
    uint32_t *param_of
) {
    uint32_t arg_idx = 0;

    for (uint32_t param_idx = 0; param_idx < param_count; param_idx++) {
        bool took_argument = false;

        while (arg_idx < arg_count) {
            bool unlabeled_trailing = trailing[arg_idx] && labels[arg_idx] == MSF_SEMA_NO_NAME;
            bool variadic_continuation = took_argument && labels[arg_idx] == MSF_SEMA_NO_NAME;
            bool label_matches =
                labels[arg_idx] == params[param_idx].label ||
                labels[arg_idx] == MSF_SEMA_ANY_LABEL ||
                variadic_continuation;
            bool takes_argument = label_matches && !unlabeled_trailing;

            if (unlabeled_trailing) {
                bool later_param_requires_arg = false;
                for (uint32_t k = param_idx + 1; k < param_count && !later_param_requires_arg; k++) {
                    uint8_t optional_mask = MSF_SEMA_PARAM_DEFAULT | MSF_SEMA_PARAM_VARIADIC;
                    later_param_requires_arg = (params[k].flags & optional_mask) == 0;
                }

                if (forward) {
                    bool skip_defaulted =
                        (params[param_idx].flags & MSF_SEMA_PARAM_DEFAULT) != 0 &&
                        later_param_requires_arg;
                    takes_argument =
                        param_takes_trailing_function(tyargs, &params[param_idx]) &&
                        !skip_defaulted;
                } else {
                    takes_argument = param_idx + 1 == param_count;
                }
            }

            if (!takes_argument) {
                break;
            }

            param_of[arg_idx++] = param_idx;
            took_argument = true;

            if ((params[param_idx].flags & MSF_SEMA_PARAM_VARIADIC) == 0 || unlabeled_trailing) {
                break;
            }
        }

        uint8_t optional_mask = MSF_SEMA_PARAM_DEFAULT | MSF_SEMA_PARAM_VARIADIC;
        if (!took_argument && (params[param_idx].flags & optional_mask) == 0) {
            return false;
        }
    }

    return arg_idx == arg_count;
}


bool call_args_to_params(
    Bind *bind,
    const MsfSemaTy *parameter_tyargs,
    const MsfSemaParam *params,
    uint32_t param_count,
    const CallArgs *args,
    U32Buf *param_of
) {
    if (param_of != NULL) {
        u32_buf_clear(param_of);
    }

    U32Buf labels = { 0 };
    U32Buf scratch = { 0 };
    BoolBuf trailing = { 0 };
    uint32_t arg_count = call_args_count(args);
    U32Buf *dst = param_of != NULL ? param_of : &scratch;

    if (!u32_buf_reserve(&labels, arg_count, &bind->out->out_of_memory) ||
        !bool_buf_reserve(&trailing, arg_count, &bind->out->out_of_memory) ||
        !u32_buf_reserve(dst, arg_count, &bind->out->out_of_memory)) {
        u32_buf_free(&labels);
        bool_buf_free(&trailing);
        u32_buf_free(&scratch);
        return false;
    }

    const CallArg *arg_items = call_args_cdata(args);
    uint32_t *label_data = u32_buf_data(&labels);
    bool *trailing_data = bool_buf_data(&trailing);

    for (uint32_t i = 0; i < arg_count; i++) {
        label_data[i] = arg_items[i].label;
        trailing_data[i] = arg_items[i].trailing;
    }

    bool ok = args_to_params(
        parameter_tyargs,
        params,
        param_count,
        label_data,
        trailing_data,
        arg_count,
        args->forward,
        u32_buf_data(dst)
    );
    if (ok && param_of != NULL) {
        param_of->count = arg_count;
    }

    u32_buf_free(&labels);
    bool_buf_free(&trailing);
    u32_buf_free(&scratch);
    return ok;
}


/* Diagnoses why `params[0..param_count)` cannot accept `args`. */
Takes takes(
    Bind *bind,
    const MsfSemaParam *params,
    uint32_t param_count,
    const CallArgs *args
) {
    const CallArg *arg_items = call_args_cdata(args);
    uint32_t arg_count = call_args_count(args);
    uint32_t non_trailing_count = 0;

    for (uint32_t k = 0; k < arg_count; k++) {
        if (!arg_items[k].trailing) {
            non_trailing_count++;
        }
    }

    if (param_count == 0 && non_trailing_count != 0) {
        for (uint32_t k = 0; k < arg_count; k++) {
            if (!arg_items[k].trailing) {
                return (Takes) { TAKES_NOTHING, k, 0 };
            }
        }
    }

    if (non_trailing_count == arg_count && arg_count > 1) {
        U32Buf matched_at = { 0 };
        BoolBuf used = { 0 };

        if (u32_buf_reserve(&matched_at, arg_count, &bind->out->out_of_memory) &&
            bool_buf_reserve(&used, param_count, &bind->out->out_of_memory)) {
            uint32_t *at_data = u32_buf_data(&matched_at);
            bool *used_data = bool_buf_data(&used);
            if (param_count != 0) {
                memset(used_data, 0, param_count * sizeof *used_data);
            }

            bool all_labeled_match = true;
            for (uint32_t k = 0; k < arg_count && all_labeled_match; k++) {
                uint32_t i = 0;
                while (i < param_count &&
                       (arg_items[k].label == MSF_SEMA_NO_NAME ||
                        params[i].label != arg_items[k].label ||
                        used_data[i] ||
                        (params[i].flags & MSF_SEMA_PARAM_VARIADIC) != 0)) {
                    i++;
                }
                all_labeled_match = i < param_count;
                if (all_labeled_match) {
                    at_data[k] = i;
                    used_data[i] = true;
                }
            }

            for (uint32_t k = 1; k < arg_count && all_labeled_match; k++) {
                if (at_data[k] < at_data[k - 1]) {
                    u32_buf_free(&matched_at);
                    bool_buf_free(&used);
                    return (Takes) { OUT_OF_ORDER, k, k - 1 };
                }
            }
        }

        u32_buf_free(&matched_at);
        bool_buf_free(&used);
    }

    uint32_t arg_idx = 0;
    uint32_t skipped_default = UINT32_MAX;

    for (uint32_t param_idx = 0; param_idx < param_count; param_idx++) {
        const CallArg *current = arg_idx < arg_count ? &arg_items[arg_idx] : NULL;

        if (current != NULL &&
            current->trailing &&
            current->label == MSF_SEMA_NO_NAME &&
            !args->forward) {
            arg_idx++;
            continue;
        }

        if (current != NULL && current->trailing && current->label == MSF_SEMA_NO_NAME) {
            bool later_requires_arg = false;
            for (uint32_t k = param_idx + 1; k < param_count && !later_requires_arg; k++) {
                uint8_t optional_mask = MSF_SEMA_PARAM_DEFAULT | MSF_SEMA_PARAM_VARIADIC;
                later_requires_arg = (params[k].flags & optional_mask) == 0;
            }
            if ((params[param_idx].flags & MSF_SEMA_PARAM_DEFAULT) != 0 && later_requires_arg) {
                continue;
            }
            arg_idx++;
            continue;
        }

        if (current != NULL && current->label == params[param_idx].label) {
            arg_idx++;
            skipped_default = UINT32_MAX;
            while ((params[param_idx].flags & MSF_SEMA_PARAM_VARIADIC) != 0 &&
                   arg_idx < arg_count &&
                   !arg_items[arg_idx].trailing &&
                   arg_items[arg_idx].label == MSF_SEMA_NO_NAME) {
                arg_idx++;
            }
            continue;
        }

        if ((params[param_idx].flags & (MSF_SEMA_PARAM_DEFAULT | MSF_SEMA_PARAM_VARIADIC)) != 0) {
            if (skipped_default == UINT32_MAX &&
                (params[param_idx].flags & MSF_SEMA_PARAM_VARIADIC) == 0) {
                skipped_default = param_idx;
            }
            continue;
        }

        bool same_plain_arity = arg_count == param_count && !args->trailing;
        for (uint32_t k = 0; k < param_count && same_plain_arity; k++) {
            same_plain_arity = (params[k].flags & MSF_SEMA_PARAM_VARIADIC) == 0;
        }
        if (same_plain_arity) {
            return (Takes) { LABELS_DIFFER, param_idx, 0 };
        }

        if (current != NULL &&
            !current->trailing &&
            arg_idx + 1 < arg_count &&
            arg_items[arg_idx + 1].label == params[param_idx].label &&
            params[param_idx].label != MSF_SEMA_NO_NAME) {
            if (skipped_default != UINT32_MAX) {
                return (Takes) { RELABELED, arg_idx, skipped_default };
            }
            return (Takes) { EXTRA_ONE, arg_idx, 0 };
        }

        return (Takes) { MISSING_ONE, param_idx, arg_idx };
    }

    if (arg_idx < arg_count &&
        skipped_default != UINT32_MAX &&
        !arg_items[arg_idx].trailing &&
        arg_idx + 1 == arg_count) {
        return (Takes) { RELABELED, arg_idx, skipped_default };
    }
    if (arg_idx < arg_count) {
        return (Takes) { EXTRA_ONE, arg_idx, 0 };
    }

    return (Takes) { TAKES, 0, 0 };
}


/* ============================================================
 * TARGET AND MODULE SIGNATURES
 * ============================================================ */

bool target_signature(Bind *bind, uint32_t target, ParamBuf *params_out) {
    param_buf_clear(params_out);
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }

    if (!msf_sema_is_place(target)) {
        const MsfDecl *decl = &bind->out->decls[target];
        if (decl->sig == MSF_SEMA_NO_NAME) {
            return false;
        }
        if (!param_buf_reserve(params_out, decl->nsig, &bind->out->out_of_memory)) {
            return false;
        }

        MsfSemaParam *params = param_buf_data(params_out);
        if (decl->nsig != 0) {
            memcpy(params, &bind->out->sigs[decl->sig], decl->nsig * sizeof *params);
        }
        params_out->count = decl->nsig;

        for (uint32_t k = 0; k < decl->nsig; k++) {
            params[k].type = nested_in_scope(bind, decl->scope, params[k].type);
        }
        return true;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    if (from->from == FROM_MODULE) {
        return false;
    }

    const MsfModule *module = bind->universe[from->module];
    return module_signature(bind, module, module_decl_at(module, from->from, from->index), params_out);
}


bool module_signature(
    Bind *bind,
    const MsfModule *module,
    const ModuleDecl *decl,
    ParamBuf *params_out
) {
    param_buf_clear(params_out);
    if (decl->sig == MSF_SEMA_NO_NAME) {
        return false;
    }
    if (!param_buf_reserve(params_out, decl->nsig, &bind->out->out_of_memory)) {
        return false;
    }

    MsfSemaParam *params = param_buf_data(params_out);
    for (uint32_t k = 0; k < decl->nsig; k++) {
        params[k] = module->sigs.v[decl->sig + k];

        if (params[k].label != MSF_SEMA_NO_NAME) {
            params[k].label = msf_names_add_from(bind->names, &module->names, params[k].label);
            if (params[k].label == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return false;
            }
        }

        if (params[k].attribute != 0) {
            uint32_t attr_name = msf_names_add_from(
                bind->names,
                &module->names,
                params[k].attribute - 1
            );
            if (attr_name == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return false;
            }
            params[k].attribute = attr_name + 1;
        }

        if (params[k].type.kind != MSF_SEMA_TY_NONE) {
            if (!import_ty(bind, module, &params[k].type, 0)) {
                return false;
            }
            params[k].type = qualify_owner_nested(bind, module, decl->owner, params[k].type, 0);
            params[k].type = upgrade_protocol_value(bind, params[k].type);
        }
    }

    params_out->count = decl->nsig;
    return true;
}


/* ============================================================
 * CALL MISMATCH DIAGNOSTICS
 * ============================================================ */

static uint32_t format_labels_name(Bind *bind, const uint32_t *labels, uint32_t count) {
    Writer writer = { 0 };
    labels_written(bind->rules, &writer, bind->names, labels, count);
    return written_name(bind, &writer);
}


static uint32_t format_params_name(
    Bind *bind,
    const MsfSemaParam *params,
    const uint32_t *indices,
    uint32_t count
) {
    Writer writer = { 0 };

    for (uint32_t m = 0; m < count; m++) {
        uint32_t idx = indices[m];
        if (m != 0) {
            write_mark(bind->rules, &writer, MSF_SEMA_MARK_ITEMS);
        }

        if (params[idx].label == MSF_SEMA_NO_NAME) {
            char digits[12];
            int length = snprintf(digits, sizeof digits, "%u", idx + 1);
            write_mark(bind->rules, &writer, MSF_SEMA_MARK_NUMBERED);
            write_bytes(&writer, digits, (size_t)length);
        } else {
            write_mark(bind->rules, &writer, MSF_SEMA_MARK_QUOTED_OPEN);
            write_label(bind->rules, &writer, bind->names, params[idx].label);
            write_mark(bind->rules, &writer, MSF_SEMA_MARK_QUOTED_CLOSE);
        }
    }

    return written_name(bind, &writer);
}


static bool call_has_hidden_label(const Bind *bind, const CallArgs *args) {
    const CallArg *arg_items = call_args_cdata(args);
    uint32_t count = call_args_count(args);

    for (uint32_t i = 0; i < count; i++) {
        if (arg_items[i].label == MSF_SEMA_NO_NAME || arg_items[i].label == MSF_SEMA_ANY_LABEL) {
            continue;
        }

        uint32_t length = 0;
        const uint8_t *text = msf_names_text(bind->names, arg_items[i].label, &length);
        for (uint32_t k = 0; text != NULL && k < args->rule->hidden.n; k++) {
            const uint32_t *spelling = &bind->rules->spellings[2 * (args->rule->hidden.at + k)];
            if (length >= spelling[1] &&
                same_bytes(text, spelling[1], bind->rules->text + spelling[0], spelling[1])) {
                return true;
            }
        }
    }

    return false;
}


bool call_mismatch_diag(
    Bind *bind,
    const CallArgs *args,
    const MsfSemaParam *params,
    uint32_t param_count,
    Takes mismatch,
    bool is_member,
    MsfSemaDiag *diag,
    bool *cheapest
) {
    bool world_closed = is_member ? bind->members_closed : bind->closed;
    if (args->rule == NULL ||
        args->unsure ||
        args->trailing ||
        !world_closed ||
        call_has_hidden_label(bind, args)) {
        return false;
    }

    const CallArg *arg_items = call_args_cdata(args);
    uint32_t arg_count = call_args_count(args);
    uint32_t when_mask = arg_count == 1 ? MSF_SEMA_MISMATCH_ALONE : 0;
    uint32_t name = MSF_SEMA_NO_NAME;
    uint32_t other = MSF_SEMA_NO_NAME;
    uint32_t anchor_token = args->open;

    if (mismatch.why == LABELS_DIFFER || mismatch.why == RELABELED) {
        U32Buf have = { 0 };
        U32Buf want = { 0 };
        U32Buf missing_labels = { 0 };
        U32Buf extra_labels = { 0 };

        if (!u32_buf_reserve(&have, arg_count, &bind->out->out_of_memory) ||
            !u32_buf_reserve(&want, arg_count, &bind->out->out_of_memory) ||
            !u32_buf_reserve(&missing_labels, arg_count, &bind->out->out_of_memory) ||
            !u32_buf_reserve(&extra_labels, arg_count, &bind->out->out_of_memory)) {
            u32_buf_free(&have);
            u32_buf_free(&want);
            u32_buf_free(&missing_labels);
            u32_buf_free(&extra_labels);
            return false;
        }

        uint32_t *have_data = u32_buf_data(&have);
        uint32_t *want_data = u32_buf_data(&want);
        uint32_t *missing_data = u32_buf_data(&missing_labels);
        uint32_t *extra_data = u32_buf_data(&extra_labels);
        uint32_t nmissing = 0;
        uint32_t nextra = 0;
        uint32_t nrenamed = 0;

        if (mismatch.why == RELABELED) {
            param_count = arg_count;
        }

        for (uint32_t i = 0; i < arg_count; i++) {
            have_data[i] = arg_items[i].label;
            want_data[i] = mismatch.why == RELABELED
                ? (i == mismatch.at ? params[mismatch.other].label : have_data[i])
                : params[i].label;

            if (have_data[i] == want_data[i]) {
                continue;
            }
            if (have_data[i] == MSF_SEMA_NO_NAME) {
                if (nmissing == 0) {
                    anchor_token = arg_items[i].value_at;
                }
                missing_data[nmissing++] = want_data[i];
            } else if (want_data[i] == MSF_SEMA_NO_NAME) {
                extra_data[nextra++] = have_data[i];
            } else {
                nrenamed++;
            }
        }

        uint32_t ndiffer = nmissing + nextra + nrenamed;
        when_mask |= MSF_SEMA_MISMATCH_DIFFER | (ndiffer == 1 ? MSF_SEMA_MISMATCH_ONE : 0);

        if (nmissing == ndiffer) {
            when_mask |= MSF_SEMA_MISMATCH_LEFT;
            name = format_labels_name(bind, missing_data, nmissing);
        } else if (nextra == ndiffer) {
            when_mask |= MSF_SEMA_MISMATCH_DROPPED;
            name = format_labels_name(bind, extra_data, nextra);
        } else {
            name = format_labels_name(bind, have_data, arg_count);
            other = format_labels_name(bind, want_data, param_count);
            if (name == MSF_SEMA_NO_NAME || other == MSF_SEMA_NO_NAME) {
                u32_buf_free(&have);
                u32_buf_free(&want);
                u32_buf_free(&missing_labels);
                u32_buf_free(&extra_labels);
                return false;
            }
        }

        u32_buf_free(&have);
        u32_buf_free(&want);
        u32_buf_free(&missing_labels);
        u32_buf_free(&extra_labels);
    } else if (mismatch.why == MISSING_ONE) {
        when_mask |= MSF_SEMA_MISMATCH_MISSING |
                     (params[mismatch.at].label != MSF_SEMA_NO_NAME ? MSF_SEMA_MISMATCH_LABELED : 0);

        U32Buf missing = { 0 };
        for (uint32_t k = mismatch.at; k < param_count; k++) {
            uint8_t optional_mask = MSF_SEMA_PARAM_DEFAULT | MSF_SEMA_PARAM_VARIADIC;
            if ((params[k].flags & optional_mask) != 0 ||
                (k > mismatch.at && params[k].label == MSF_SEMA_NO_NAME)) {
                continue;
            }

            bool provided_later = false;
            for (uint32_t m = mismatch.other;
                 m < arg_count && k > mismatch.at && !provided_later;
                 m++) {
                provided_later = arg_items[m].label == params[k].label;
            }

            if (!provided_later && !u32_buf_push(&missing, k, &bind->out->out_of_memory)) {
                u32_buf_free(&missing);
                return false;
            }
        }

        if (missing.count > 1) {
            when_mask |= MSF_SEMA_MISMATCH_MANY;
        }
        name = missing.count > 1
            ? format_params_name(bind, params, u32_buf_cdata(&missing), missing.count)
            : format_params_name(bind, params, &mismatch.at, 1);
        u32_buf_free(&missing);

        if (name == MSF_SEMA_NO_NAME) {
            return false;
        }
        anchor_token = mismatch.other < arg_count ? arg_items[mismatch.other].at : args->close;
    } else if (mismatch.why == OUT_OF_ORDER) {
        when_mask |= MSF_SEMA_MISMATCH_ORDER;
        name = arg_items[mismatch.at].label;
        other = arg_items[mismatch.other].label;
        anchor_token = arg_items[mismatch.at].at;
    } else if (mismatch.why == TAKES_NOTHING) {
        when_mask |= MSF_SEMA_MISMATCH_NOTHING;
        anchor_token = arg_items[mismatch.at].value_at;
    } else if (mismatch.why == EXTRA_ONE) {
        when_mask |= MSF_SEMA_MISMATCH_EXTRA |
                     (arg_items[mismatch.at].label != MSF_SEMA_NO_NAME ? MSF_SEMA_MISMATCH_LABELED : 0);
        name = arg_items[mismatch.at].label;
        anchor_token = arg_items[mismatch.at].value_at;
    } else {
        return false;
    }

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_when_topic, MSF_SEMA_WHEN_MISMATCH);
         r >= 0;
         r = bind->rules->by_when_topic.next[r]) {
        const MsfSemaWhen *when_rule = &bind->rules->whens[r];
        if ((when_mask & when_rule->words) != when_rule->words) {
            continue;
        }

        when_fired(bind, when_rule);
        uint32_t token = when_rule->at == MSF_SEMA_AT_ARGUMENT
            ? anchor_token
            : (when_rule->at == MSF_SEMA_AT_CLOSE ? args->close : args->open);

        *diag = (MsfSemaDiag) {
            (uint32_t)when_rule->result,
            token,
            name,
            other,
            MSF_SEMA_NO_NAME
        };
        if (cheapest != NULL) {
            *cheapest = when_rule->cheapest;
        }
        return true;
    }

    return false;
}


void report_call(
    Bind *bind,
    const CallArgs *args,
    const MsfSemaParam *params,
    uint32_t param_count,
    Takes mismatch,
    bool is_member
) {
    MsfSemaDiag diag;
    MsfSemaResult *out = bind->out;

    if (call_mismatch_diag(bind, args, params, param_count, mismatch, is_member, &diag, NULL)) {
        PUSH(out, out->diags, out->ndiags, out->diags_cap, diag);
    }
}


void report_several(
    Bind *bind,
    const CallArgs *args,
    uint32_t name,
    const uint32_t *targets,
    uint32_t target_count,
    uint32_t callee
) {
    MsfSemaResult *out = bind->out;
    if (args->rule == NULL ||
        args->trailing ||
        !bind->closed ||
        args->open == 0 ||
        call_has_hidden_label(bind, args)) {
        return;
    }

    uint32_t when_mask = MSF_SEMA_MISMATCH_SEVERAL | MSF_SEMA_MISMATCH_OUTERMOST;
    for (uint32_t k = 0; k < target_count; k++) {
        uint32_t target = targets[k];
        if (target == MSF_SEMA_OUTSIDE) {
            return;
        }

        bool is_outermost = msf_sema_is_place(target)
            ? bind->place_from.v[msf_sema_place_index(target)].from == FROM_TOP
            : out->decls[target].scope == 0;
        if (!is_outermost) {
            when_mask &= ~(uint32_t)MSF_SEMA_MISMATCH_OUTERMOST;
        }
    }

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_when_topic, MSF_SEMA_WHEN_MISMATCH);
         r >= 0;
         r = bind->rules->by_when_topic.next[r]) {
        const MsfSemaWhen *when_rule = &bind->rules->whens[r];
        if ((when_rule->words & MSF_SEMA_MISMATCH_SEVERAL) == 0 ||
            (when_mask & when_rule->words) != when_rule->words) {
            continue;
        }

        when_fired(bind, when_rule);
        uint32_t token = when_rule->at == MSF_SEMA_AT_CALLEE ? callee : args->open;
        MsfSemaDiag diag = {
            (uint32_t)when_rule->result,
            token,
            name,
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME
        };
        PUSH(out, out->diags, out->ndiags, out->diags_cap, diag);
        return;
    }
}
