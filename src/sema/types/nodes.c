/*
 * nodes.c — Syntax-tree type nodes (`type` / `tuple` rules) -> `MsfSemaTy`.
 *
 * Converts syntax-tree type annotations into structural `MsfSemaTy` values
 * (`type_node_ty`, `type_node_name`, `type_start`), covering nominal
 * applications, `[T]`/`[K: V]` shorthand, function and closure-head types,
 * protocol compositions (`P & Q`, `~Copyable`), `any`/`some` wrappers,
 * `@Sendable`/`@isolated(any)`/`@convention(...)` attributes, and `each`/`repeat`
 * parameter packs.
 */

#include "internal.h"

/* ============================================================================
 * WRITTEN PARAMETER START & FUNCTION TYPE CONSTRUCTION
 * ============================================================================ */

uint32_t type_start(Bind *bind, uint32_t node_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    const MsfSemaTypeOf *rule =
        (cur_node->kind == MSF_PARSER_LEAF) ? NULL : type_rule(bind, node_id);
    if (!rule || rule->how != MSF_SEMA_TYPE_LAST) {
        return cur_node->first;
    }

    TypeKids kids = type_kids(bind, cur_node, rule);
    if (kids.last == UINT32_MAX) {
        return cur_node->first;
    }

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, cur_node, idx);
        if (kid_id == kids.last) {
            break;
        }
        const MsfParserNode *kid_node = node(bind, kid_id);
        if (!word_leaf(bind, kid_id) &&
            (kid_node->kind == MSF_PARSER_LEAF || type_rule(bind, kid_id) ||
             tuple_rule(bind, kid_node->kind))) {
            return cur_node->first;
        }
    }
    return node(bind, kids.last)->first;
}

static uint8_t written_effects(const Bind *bind, uint32_t from_tok, uint32_t to_tok) {
    uint8_t effects = 0;
    for (uint32_t eff_idx = 0; eff_idx < bind->rules->neffects; eff_idx++) {
        for (uint32_t tok_idx = from_tok; tok_idx < to_tok; tok_idx++) {
            if (spelled_as(bind, &bind->tokens[tok_idx], bind->rules->effects[eff_idx].words)) {
                effects |= (uint8_t)(1u << eff_idx);
            }
        }
    }
    return effects;
}

/*
 * Matches a specifier word against a `write` mark trimmed of trailing
 * whitespace (`'any '` -> `'any'`).
 */
static bool word_matches_mark_word(const Bind *bind, const MsfLexerToken *token, int mark) {
    MsfSemaList spelling_list = bind->rules->marks[mark];
    if (!spelling_list.n) {
        return false;
    }

    const uint32_t *spelling = &bind->rules->spellings[2 * spelling_list.at];
    const char *text = bind->rules->text + spelling[0];
    uint32_t length = mark == MSF_SEMA_MARK_EXISTENTIAL
        ? bind->rules->existential_mark_trimmed_len
        : spelling[1];
    if (mark != MSF_SEMA_MARK_EXISTENTIAL) {
        while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '\t')) {
            length--;
        }
    }
    return length > 0 && same_bytes(bind->src + token->pos, token->len, text, length);
}

DEFINE_INLINE_BUF(ParamWordsBuf, param_words_buf, ParamWords, PARAM_WORDS_INLINE, 16)

static MsfSemaTy function_ty(
    Bind *bind,
    const Chains *chains,
    const MsfSemaTypeOf *rule,
    const uint32_t *params,
    const uint32_t *ends,
    uint32_t param_count,
    uint32_t effects_from,
    uint32_t effects_to,
    MsfSemaTy result,
    uint32_t thrown_node,
    int depth
) {
    if (!ty_is_resolved(result)) {
        return ty_none();
    }

    TyBuf args = {0};
    ParamWordsBuf words_buf = {0};
    uint32_t needed = param_count + 1 + ((thrown_node != UINT32_MAX) ? 1u : 0u);
    if (!ty_buf_reserve(&args, needed, &bind->out->out_of_memory) ||
        !param_words_buf_reserve(&words_buf, param_count, &bind->out->out_of_memory)) {
        param_words_buf_free(&words_buf);
        ty_buf_free(&args);
        return ty_none();
    }

    ParamWords *words = param_words_buf_data(&words_buf);
    MsfSemaTy *arg_items = ty_buf_data(&args);
    for (uint32_t idx = 0; idx < param_count; idx++) {
        if (params[idx] == UINT32_MAX) {
            param_words_buf_free(&words_buf);
            ty_buf_free(&args);
            return ty_none();
        }
        arg_items[idx] = type_node_ty(bind, chains, params[idx], depth + 1);
        if (!ty_is_resolved(arg_items[idx])) {
            param_words_buf_free(&words_buf);
            ty_buf_free(&args);
            return ty_none();
        }

        arg_items[idx].param_flags = 0;
        const MsfParserNode *param_node = node(bind, params[idx]);
        uint32_t start_tok = type_start(bind, params[idx]);
        for (uint32_t tok = param_node->first; tok < start_tok; tok++) {
            if (spelled_as(bind, &bind->tokens[tok], rule->marks)) {
                arg_items[idx].param_flags |= MSF_SEMA_TY_PARAM_MARKED;
            }
        }
        for (uint32_t tok = param_node->end; tok < ends[idx]; tok++) {
            if (bind->tokens[tok].len > 0) {
                arg_items[idx].param_flags |= MSF_SEMA_TY_PARAM_TAIL;
                break;
            }
        }
        words[idx] = (ParamWords){param_node->first, start_tok, param_node->end, ends[idx]};
    }

    MsfSemaTy fn_type = ty_plain(MSF_SEMA_TY_FUNCTION, function_shape(bind, words, param_count));
    param_words_buf_free(&words_buf);
    if (fn_type.name == MSF_SEMA_NO_NAME) {
        ty_buf_free(&args);
        return ty_none();
    }

    fn_type.effects = written_effects(bind, effects_from, effects_to);
    fn_type.effects_known = true;
    result.param_flags = 0;
    arg_items[param_count] = result;
    uint32_t arg_total = param_count + 1;

    if (thrown_node != UINT32_MAX) {
        arg_items[arg_total] = type_node_ty(bind, chains, thrown_node, depth + 1);
        if (ty_is_resolved(arg_items[arg_total])) {
            arg_items[arg_total].param_flags = 0;
            fn_type.thrown = true;
            arg_total++;
        }
    }

    bool stored = set_args(bind, &fn_type, arg_items, arg_total);
    ty_buf_free(&args);
    return stored ? fn_type : ty_none();
}

static MsfSemaTy function_type_ty(
    Bind *bind,
    const Chains *chains,
    const MsfSemaTypeOf *rule,
    const MsfParserNode *fn_node,
    int depth
) {
    if (fn_node->nkids < 2) {
        return ty_none();
    }

    const MsfParserNode *params_node = node(bind, kid(bind, fn_node, 0));
    const MsfParserNode *result_node = node(bind, kid(bind, fn_node, fn_node->nkids - 1));
    const MsfSemaTupleOf *tuple = tuple_rule(bind, params_node->kind);
    if (!tuple || result_node->first <= params_node->end) {
        return ty_none();
    }

    U32Buf values = {0};
    U32Buf labels = {0};
    U32Buf ends = {0};
    uint32_t param_count = tuple_elements(bind, params_node, tuple, &values, &labels);
    if (bind->out->out_of_memory || !u32_buf_reserve(&ends, param_count, &bind->out->out_of_memory)) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        u32_buf_free(&ends);
        return ty_none();
    }

    const uint32_t *val_items = u32_buf_cdata(&values);
    uint32_t *end_items = u32_buf_data(&ends);
    for (uint32_t idx = 0; idx < param_count; idx++) {
        uint32_t val_id = val_items[idx];
        uint32_t parent_id = (val_id == UINT32_MAX) ? UINT32_MAX : bind->parent[val_id];
        if (val_id == UINT32_MAX) {
            end_items[idx] = 0;
        } else if (parent_id != UINT32_MAX && node(bind, parent_id) != params_node) {
            end_items[idx] = node(bind, parent_id)->end;
        } else {
            end_items[idx] = node(bind, val_id)->end;
        }
    }

    MsfSemaTy result = type_node_ty(bind, chains, kid(bind, fn_node, fn_node->nkids - 1), depth + 1);
    MsfSemaTy fn_type = function_ty(
        bind,
        chains,
        rule,
        val_items,
        end_items,
        param_count,
        params_node->end,
        result_node->first - 1,
        result,
        thrown_kid(bind, fn_node),
        depth
    );
    u32_buf_free(&values);
    u32_buf_free(&labels);
    u32_buf_free(&ends);
    return fn_type;
}

static MsfSemaTy closure_head_ty(
    Bind *bind,
    const Chains *chains,
    const MsfParserNode *head_node,
    const MsfSemaTypeOf *rule,
    int depth
) {
    U32Buf params = {0};
    U32Buf ends = {0};
    uint32_t start_tok = head_node->first;
    uint32_t stop_tok = head_node->end - 1;
    uint32_t result_id = UINT32_MAX;
    uint32_t thrown_id = thrown_kid(bind, head_node);

    for (uint32_t idx = 0; idx < head_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, head_node, idx);
        const MsfParserNode *kid_node = node(bind, kid_id);
        if (kid_id == thrown_id) {
            continue;
        } else if (kid_node->kind == rule->params) {
            uint32_t type_id = UINT32_MAX;
            for (int32_t typed_idx = msf_sema_chain_first(&bind->rules->by_typed, kid_node->kind);
                 typed_idx >= 0 && type_id == UINT32_MAX;
                 typed_idx = bind->rules->by_typed.next[typed_idx]) {
                if (bind->rules->typeds[typed_idx].how == MSF_SEMA_TYPED_TYPE) {
                    type_id = kid_in(bind, kid_node, bind->rules->typeds[typed_idx].field);
                }
            }
            if (!u32_buf_push(&params, type_id, &bind->out->out_of_memory) ||
                !u32_buf_push(&ends, kid_node->end, &bind->out->out_of_memory)) {
                u32_buf_free(&params);
                u32_buf_free(&ends);
                return ty_none();
            }
            start_tok = kid_node->end + 1;
        } else if (kid_node->kind == MSF_PARSER_LEAF && !word_leaf(bind, kid_id)) {
            u32_buf_free(&params);
            u32_buf_free(&ends);
            return ty_none();
        } else if (kid_node->kind != MSF_PARSER_LEAF && type_rule(bind, kid_id)) {
            result_id = kid_id;
            stop_tok = kid_node->first - 1;
        } else if (kid_node->kind != MSF_PARSER_LEAF && !params.count && idx == 0) {
            start_tok = kid_node->end;
        }
    }

    uint32_t param_count = params.count;
    if (!param_count) {
        if (start_tok + 2 > stop_tok) {
            u32_buf_free(&params);
            u32_buf_free(&ends);
            return ty_none();
        }
        start_tok += 2;
    }
    if (!rule->nunwritten_result) {
        u32_buf_free(&params);
        u32_buf_free(&ends);
        return ty_none();
    }

    MsfSemaTy result = (result_id != UINT32_MAX)
                           ? type_node_ty(bind, chains, result_id, depth + 1)
                           : value_named_vocab(bind, bind->rules->vocab_unwritten_result);
    MsfSemaTy fn_type = function_ty(
        bind,
        chains,
        rule,
        u32_buf_cdata(&params),
        u32_buf_cdata(&ends),
        param_count,
        start_tok,
        stop_tok,
        result,
        thrown_id,
        depth
    );
    u32_buf_free(&params);
    u32_buf_free(&ends);
    return fn_type;
}

/* ============================================================================
 * OUTER GENERIC ARGUMENTS & PROTOCOL COMPOSITIONS
 * ============================================================================ */

static uint32_t outer_arguments(
    Bind *bind,
    const Chains *chains,
    const MsfParserNode *type_node,
    uint32_t last_kid,
    uint32_t name,
    TyBuf *args,
    int depth
) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    if (!text || !memchr(text, '.', length)) {
        return 0;
    }

    for (uint32_t idx = 0; idx < type_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, type_node, idx);
        if (kid_id == last_kid) {
            break;
        }
        if (node(bind, kid_id)->kind == MSF_PARSER_LEAF ||
            node_has_kind_flag(bind, node(bind, kid_id)->kind, MSF_SEMA_NK_ARGUMENTS)) {
            continue;
        }
        MsfSemaTy outer = type_node_ty(bind, chains, kid_id, depth + 1);
        bool carries_args = outer.kind == MSF_SEMA_TY_NOMINAL ||
                            (outer.kind == MSF_SEMA_TY_OPTIONAL && outer.explicit_optional);
        for (uint32_t arg_idx = 0; carries_args && arg_idx < outer.nargs; arg_idx++) {
            if (!ty_buf_push(
                    args,
                    bind->out->tyargs[outer.args + arg_idx],
                    &bind->out->out_of_memory
                )) {
                return 0;
            }
        }
    }
    return args->count;
}

/*
 * Builds structural compositions (`P & Q`, `any P & Q`, `KeyPath<R, V> &
 * Sendable`, `T & ~Copyable`), keeping all non-inverse member types in an
 * `MSF_SEMA_TY_EXISTENTIAL` (or unwrapping a single remaining member such as
 * `Int & ~Copyable`). When a non-protocol nominal class/keypath is composed
 * purely with `rule->inert` marker protocols, preserves the primary nominal.
 */
static MsfSemaTy composition_ty(
    Bind *bind,
    const Chains *chains,
    uint32_t node_id,
    const MsfSemaTypeOf *rule,
    int depth
) {
    const MsfParserNode *comp_node = node(bind, node_id);
    TyBuf members = {0};
    TyBuf non_inert = {0};
    bool saw_suppressed = false;

    for (uint32_t idx = 0; idx < comp_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, comp_node, idx);
        if (word_leaf(bind, kid_id)) {
            continue;
        }
        if (names_no_type(bind, kid_id)) {
            saw_suppressed = true;
            continue;
        }

        MsfSemaTy member = type_node_ty(bind, chains, kid_id, depth + 1);
        if (!ty_is_resolved(member)) {
            ty_buf_free(&members);
            ty_buf_free(&non_inert);
            return ty_none();
        }
        if (!ty_buf_push(&members, member, &bind->out->out_of_memory)) {
            ty_buf_free(&members);
            ty_buf_free(&non_inert);
            return ty_none();
        }

        uint32_t leaf = UINT32_MAX;
        bool qualified = false;
        uint32_t member_name = type_node_name(bind, kid_id, &leaf, &qualified);
        bool is_inert = rule->inert.n &&
                        member_name != MSF_SEMA_NO_NAME &&
                        spelled_in(bind, rule->inert, member_name);
        if (!is_inert && !ty_buf_push(&non_inert, member, &bind->out->out_of_memory)) {
            ty_buf_free(&members);
            ty_buf_free(&non_inert);
            return ty_none();
        }
    }

    MsfSemaTy result = ty_none();
    if (members.count == 0 && saw_suppressed && bind->rules->tops.n > 0) {
        uint32_t top_name = spelling_name(bind, bind->rules->tops, 0);
        if (top_name != MSF_SEMA_NO_NAME) {
            result = ty_make_existential(bind, NULL, 0, top_name);
        }
    } else if (members.count == 1) {
        result = ty_buf_cdata(&members)[0];
    } else if (non_inert.count == 1 &&
               ty_buf_cdata(&non_inert)[0].kind == MSF_SEMA_TY_NOMINAL &&
               chains &&
               !type_is_protocol(bind, ty_buf_cdata(&non_inert)[0].name)) {
        result = ty_buf_cdata(&non_inert)[0];
    } else if (members.count >= 2) {
        result = ty_make_existential(bind, ty_buf_cdata(&members), members.count, MSF_SEMA_NO_NAME);
    }

    ty_buf_free(&members);
    ty_buf_free(&non_inert);
    return result;
}

/* ============================================================================
 * GENERAL TYPE NODE EVALUATION & ATTRIBUTE DECORATION
 * ============================================================================ */

MsfSemaTy type_node_ty(Bind *bind, const Chains *chains, uint32_t node_id, int depth) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (depth > EXPR_DEPTH) {
        bind->cuts++;
        return ty_none();
    }
    if (cur_node->kind == MSF_PARSER_LEAF) {
        return type_leaf_ty(bind, chains, node_id, depth);
    }

    const MsfSemaTupleOf *tuple = tuple_rule(bind, cur_node->kind);
    if (tuple) {
        return tuple_ty(bind, chains, node_id, tuple, true, depth);
    }

    const MsfSemaTypeOf *rule = type_rule(bind, node_id);
    if (!rule || rule->how == MSF_SEMA_TYPE_NONE) {
        return ty_none();
    }
    if (rule->how == MSF_SEMA_TYPE_EACH) {
        return composition_ty(bind, chains, node_id, rule, depth);
    }

    for (uint32_t idx = 0; rule->test.n && idx < cur_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, kid_id) &&
            spelled_as(bind, &bind->tokens[node(bind, kid_id)->first], rule->test)) {
            uint32_t rule_idx = (uint32_t)(rule - bind->rules->type_ofs);
            return value_named_vocab(bind, bind->rules->type_of_test_vocab[rule_idx]);
        }
    }

    if (rule->how == MSF_SEMA_TYPE_FUNCTION) {
        return (rule->params >= 0)
                   ? closure_head_ty(bind, chains, cur_node, rule, depth)
                   : function_type_ty(bind, chains, rule, cur_node, depth);
    }

    TypeKids kids = type_kids(bind, cur_node, rule);
    if (bind->opaque_params.n) {
        for (size_t idx = 0; idx < bind->opaque_params.n; idx++) {
            if (bind->opaque_params.v[idx].node == node_id) {
                return apply_type_suffixes(bind, bind->opaque_params.v[idx].type, &kids);
            }
        }
    }

    uint32_t count = kids.count;
    uint32_t first = kids.first;
    uint32_t last = kids.last;
    uint32_t arguments = kids.arguments;
    MsfSemaTy type = ty_none();
    TyBuf args = {0};

    if (rule->how == MSF_SEMA_TYPE_NAMED) {
        if (count == 0 || count > rule->names.n) {
            return ty_none();
        }
        type = value_named_id(bind, spelling_name(bind, rule->names, count - 1));
        for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
            uint32_t kid_id = kid(bind, cur_node, idx);
            unsigned suffix_flags = MSF_SEMA_NK_OPTIONAL | MSF_SEMA_NK_METATYPE;
            if (!word_leaf(bind, kid_id) &&
                !node_has_kind_flag(bind, node(bind, kid_id)->kind, suffix_flags)) {
                if (!ty_buf_push(
                        &args,
                        type_node_ty(bind, chains, kid_id, depth + 1),
                        &bind->out->out_of_memory
                    )) {
                    ty_buf_free(&args);
                    return ty_none();
                }
            }
        }
    } else {
        uint32_t target_kid = (rule->how == MSF_SEMA_TYPE_FIRST) ? first : last;
        if (target_kid == UINT32_MAX) {
            return ty_none();
        }
        type = type_node_ty(bind, chains, target_kid, depth + 1);
        if (chains && rule->how == MSF_SEMA_TYPE_LAST && count > 1) {
            type = qualified_ty(bind, chains, cur_node, rule, type, depth);
        } else if (!chains && rule->how == MSF_SEMA_TYPE_LAST && count > 1 &&
                   type.kind == MSF_SEMA_TY_NOMINAL) {
            bool top = type.top;
            type.name = summary_nested(bind, node_id, type.name, &top);
            type.top = top;
        }

        if (rule->how == MSF_SEMA_TYPE_LAST && count > 1 && type.kind == MSF_SEMA_TY_NOMINAL) {
            type.outer = outer_arguments(bind, chains, cur_node, last, type.name, &args, depth);
        }

        const MsfParserNode *arg_node = (arguments == UINT32_MAX) ? NULL : node(bind, arguments);
        for (uint32_t idx = 0; arg_node && idx < arg_node->nkids; idx++) {
            if (!ty_buf_push(
                    &args,
                    type_node_ty(bind, chains, kid(bind, arg_node, idx), depth + 1),
                    &bind->out->out_of_memory
                )) {
                ty_buf_free(&args);
                return ty_none();
            }
        }

        uint32_t total_args = args.count;
        uint32_t nom_name = (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs == 1)
                                ? bind->out->tyargs[type.args].name
                                : type.name;
        uint32_t own_args = arg_node ? arg_node->nkids : 0;
        if (chains && total_args && total_args > own_args &&
            context_params_of(bind, nom_name, total_args, NULL) != total_args) {
            MsfSemaTy *arg_items = ty_buf_data(&args);
            memmove(arg_items, arg_items + total_args - own_args, own_args * sizeof *arg_items);
            args.count = own_args;
            type.outer = 0;
        }
    }

    if (type.kind == MSF_SEMA_TY_NONE) {
        ty_buf_free(&args);
        if (!kids.nsuffixes ||
            (kids.suffixes[0] != TYPE_SUFFIX_META_TYPE &&
             kids.suffixes[0] != TYPE_SUFFIX_META_PROTOCOL) ||
            !bind->rules->tops.n) {
            return ty_none();
        }
        MsfSemaTy base = value_named_id(bind, spelling_name(bind, bind->rules->tops, 0));
        base = ty_make_existential(bind, NULL, 0, base.name);
        uint8_t meta_kind = (kids.suffixes[0] == TYPE_SUFFIX_META_PROTOCOL)
                                ? MSF_SEMA_METATYPE_PROTOCOL
                                : MSF_SEMA_METATYPE_TYPE;
        MsfSemaTy unknown = ty_wrap_metatype(bind, base, meta_kind);
        unknown.guess = true;
        TypeKids rest = kids;
        rest.nsuffixes--;
        memmove(rest.suffixes, rest.suffixes + 1, rest.nsuffixes * sizeof *rest.suffixes);
        return apply_type_suffixes(bind, unknown, &rest);
    }

    if (args.count) {
        if (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs == 1) {
            MsfSemaTy inner = bind->out->tyargs[type.args];
            if (!inner.nargs) {
                if (!set_args(bind, &inner, ty_buf_cdata(&args), args.count)) {
                    ty_buf_free(&args);
                    return ty_none();
                }
                type = ty_make_existential(bind, &inner, 1, MSF_SEMA_NO_NAME);
            }
        } else if (type.kind == MSF_SEMA_TY_NOMINAL && !type.nargs) {
            if (chains && count == 1 && !type.outer) {
                U32Buf all_params = {0};
                uint32_t outer_n = 0;
                uint32_t total_n = enclosing_outer_generic_params(
                    bind,
                    type.name,
                    args.count,
                    node_id,
                    &all_params,
                    &outer_n
                );
                if (total_n && ty_buf_reserve(&args, total_n, &bind->out->out_of_memory)) {
                    MsfSemaTy *items = ty_buf_data(&args);
                    const uint32_t *param_items = u32_buf_cdata(&all_params);
                    memmove(items + outer_n, items, args.count * sizeof *items);
                    for (uint32_t idx = 0; idx < outer_n; idx++) {
                        items[idx] = ty_generic_param(param_items[idx], MSF_SEMA_NO_NAME);
                    }
                    args.count = total_n;
                    type.outer = outer_n;
                }
                u32_buf_free(&all_params);
            }

            if (args.count == 1 && !type.outer && type.name == optional_type_name(bind)) {
                type = ty_wrap_optional(bind, ty_buf_cdata(&args)[0], false, true);
            } else if (!set_args(bind, &type, ty_buf_cdata(&args), args.count)) {
                ty_buf_free(&args);
                return ty_none();
            }
        }
    }
    ty_buf_free(&args);
    if (type.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }

    bool has_any = false;
    bool has_some = false;
    bool has_each = false;
    bool has_repeat = false;
    bool concurrent = false;
    bool isolated = false;
    uint8_t convention = MSF_SEMA_CONVENTION_DEFAULT;
    uint32_t isolated_attr = 0;

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t kid_id = kid(bind, cur_node, idx);
        const MsfParserNode *kid_node = node(bind, kid_id);
        if (rule->concurrent >= 0 && kid_node->kind == rule->concurrent &&
            kid_node->end > kid_node->first) {
            const MsfLexerToken *named_tok = &bind->tokens[kid_node->end - 1];
            bool matched_conv = false;

            if (rule->convention_words.n >= 2 && kid_node->nkids >= 2) {
                uint32_t first_kid = kid(bind, kid_node, 0);
                const uint32_t *conv_sp = &bind->rules->spellings[2 * rule->convention_words.at];
                if (word_leaf(bind, first_kid)) {
                    const MsfLexerToken *tok0 = &bind->tokens[node(bind, first_kid)->first];
                    if (same_bytes(
                            bind->src + tok0->pos,
                            tok0->len,
                            bind->rules->text + conv_sp[0],
                            conv_sp[1]
                        )) {
                        matched_conv = true;
                        for (uint32_t attr_idx = 1; attr_idx < kid_node->nkids; attr_idx++) {
                            uint32_t arg_kid = kid(bind, kid_node, attr_idx);
                            if (!word_leaf(bind, arg_kid)) {
                                continue;
                            }
                            const MsfLexerToken *arg_tok =
                                &bind->tokens[node(bind, arg_kid)->first];
                            for (uint32_t mode = 1; mode < rule->convention_words.n; mode++) {
                                const uint32_t *mode_sp =
                                    &bind->rules->spellings[2 * (rule->convention_words.at + mode)];
                                if (same_bytes(
                                        bind->src + arg_tok->pos,
                                        arg_tok->len,
                                        bind->rules->text + mode_sp[0],
                                        mode_sp[1]
                                    )) {
                                    convention = (uint8_t)mode;
                                    break;
                                }
                            }
                        }
                    }
                }
            }

            if (!matched_conv) {
                if (spelled_as(bind, named_tok, rule->concurrent_words)) {
                    concurrent = true;
                } else if (rule->isolated_fact >= 0) {
                    uint32_t attr_name = attribute_target_name(bind, kid_id);
                    if (attr_name != MSF_SEMA_NO_NAME) {
                        MsfSemaFacts iso_fact = msf_sema_fact((unsigned)rule->isolated_fact);
                        if (named_target_has_facts(bind, attr_name, iso_fact)) {
                            isolated = true;
                        } else if (!bind->nuniverse) {
                            isolated_attr = attr_name + 1;
                        }
                    }
                }
            }
        }

        if (!word_leaf(bind, kid_id)) {
            continue;
        }
        const MsfLexerToken *word_tok = &bind->tokens[kid_node->first];
        if (word_matches_mark_word(bind, word_tok, MSF_SEMA_MARK_EXISTENTIAL)) {
            has_any = true;
        }
        if (rule->opaque.n && spelled_as(bind, word_tok, rule->opaque)) {
            has_some = true;
        }
        if (rule->pack.n >= 1) {
            const uint32_t *each_sp = &bind->rules->spellings[2 * rule->pack.at];
            if (same_bytes(
                    bind->src + word_tok->pos,
                    word_tok->len,
                    bind->rules->text + each_sp[0],
                    each_sp[1]
                )) {
                has_each = true;
            }
            for (uint32_t pack_idx = 1; pack_idx < rule->pack.n; pack_idx++) {
                const uint32_t *rep_sp = &bind->rules->spellings[2 * (rule->pack.at + pack_idx)];
                if (same_bytes(
                        bind->src + word_tok->pos,
                        word_tok->len,
                        bind->rules->text + rep_sp[0],
                        rep_sp[1]
                    )) {
                    has_repeat = true;
                }
            }
        }
    }

    type = apply_type_suffixes(bind, type, &kids);
    if (type.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }

    if ((concurrent || isolated || isolated_attr || convention != MSF_SEMA_CONVENTION_DEFAULT) &&
        type.kind == MSF_SEMA_TY_FUNCTION) {
        type.concurrent |= concurrent;
        type.isolated |= isolated;
        if (convention != MSF_SEMA_CONVENTION_DEFAULT) {
            type.convention = convention;
        }
        if (!type.isolated && isolated_attr) {
            type.isolated_attr = isolated_attr;
        }
    }

    if (has_each) {
        type.pack = true;
        type.written = 0;
    }
    if (has_repeat) {
        type = ty_wrap_pack_expansion(bind, type);
    } else if (has_some) {
        type = ty_wrap_opaque(bind, type, 0);
    } else if (has_any) {
        if (type.kind == MSF_SEMA_TY_NOMINAL && (!chains || type_is_protocol(bind, type.name))) {
            type = ty_make_existential(bind, &type, 1, MSF_SEMA_NO_NAME);
        } else if (type.kind == MSF_SEMA_TY_METATYPE && type.nargs == 1) {
            bool was_guess = type.guess;
            MsfSemaTy inner = bind->out->tyargs[type.args];
            if (inner.kind == MSF_SEMA_TY_NOMINAL) {
                inner = ty_make_existential(bind, &inner, 1, MSF_SEMA_NO_NAME);
            }
            type = ty_wrap_metatype(bind, inner, MSF_SEMA_METATYPE_TYPE);
            type.guess = was_guess;
        }
    }
    return type;
}

/* ============================================================================
 * WRITTEN HEAD NAME & THROWN ERROR TYPE EXTRACTION
 * ============================================================================ */

static uint32_t node_type_name(
    Bind *bind, uint32_t node_id, uint32_t *leaf_out, bool *qualified_out, bool bare_pack
) {
    *leaf_out = UINT32_MAX;
    *qualified_out = false;
    if (node_id == UINT32_MAX) {
        return MSF_SEMA_NO_NAME;
    }

    size_t saved_tyargs = bind->out->ntyargs;
    MsfSemaTy type = type_node_ty(bind, NULL, node_id, 0);
    if (bind->out->out_of_memory) {
        bind->out->ntyargs = saved_tyargs;
        return MSF_SEMA_NO_NAME;
    }

    uint32_t result_name = MSF_SEMA_NO_NAME;
    if (bare_pack && msf_sema_ty_is_pack_expansion(type)) {
        /* A bound on a compound expansion pattern does not constrain the pack itself. */
        MsfSemaTy pattern = msf_sema_ty_inner(bind->out->tyargs, type);
        if ((pattern.kind == MSF_SEMA_TY_NOMINAL || pattern.kind == MSF_SEMA_TY_GENERIC_PARAM) &&
            pattern.pack && !pattern.top && pattern.nargs == 0) {
            result_name = pattern.name;
        }
    } else if (type.kind == MSF_SEMA_TY_OPTIONAL) {
        result_name = optional_type_name(bind);
    } else if (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs == 1) {
        result_name = bind->out->tyargs[type.args].name;
    } else if (type.kind == MSF_SEMA_TY_EXISTENTIAL && type.nargs == 0) {
        result_name = type.name;
    } else if (type.kind == MSF_SEMA_TY_OPAQUE && type.nargs == 1) {
        MsfSemaTy inner = bind->out->tyargs[type.args];
        if (inner.kind == MSF_SEMA_TY_NOMINAL) {
            result_name = inner.name;
        } else if (inner.kind == MSF_SEMA_TY_EXISTENTIAL && inner.nargs == 1) {
            result_name = bind->out->tyargs[inner.args].name;
        }
    } else if (type.kind == MSF_SEMA_TY_NOMINAL || type.kind == MSF_SEMA_TY_GENERIC_PARAM ||
               type.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        result_name = type.name;
    }
    bind->out->ntyargs = saved_tyargs;
    if (result_name == MSF_SEMA_NO_NAME) {
        return MSF_SEMA_NO_NAME;
    }

    for (uint32_t cur_id = node_id; cur_id != UINT32_MAX;) {
        if (node(bind, cur_id)->kind == MSF_PARSER_LEAF) {
            *leaf_out = cur_id;
            break;
        }
        const MsfSemaTypeOf *rule = type_rule(bind, cur_id);
        if (!rule || rule->how == MSF_SEMA_TYPE_NAMED || rule->how == MSF_SEMA_TYPE_FUNCTION ||
            rule->how == MSF_SEMA_TYPE_EACH) {
            break;
        }
        TypeKids kids = type_kids(bind, node(bind, cur_id), rule);
        uint32_t next_id = (rule->how == MSF_SEMA_TYPE_FIRST) ? kids.first : kids.last;
        for (uint32_t idx = 0;
             next_id != kids.first && idx < node(bind, cur_id)->nkids && !*qualified_out;
             idx++) {
            uint32_t kid_id = kid(bind, node(bind, cur_id), idx);
            if (kid_id == next_id) {
                break;
            }
            *qualified_out = (node(bind, kid_id)->kind == MSF_PARSER_LEAF)
                                 ? is_name(bind, kid_id)
                                 : (type_rule(bind, kid_id) != NULL);
        }
        cur_id = next_id;
    }
    return result_name;
}

uint32_t type_node_name(Bind *bind, uint32_t node_id, uint32_t *leaf, bool *qualified) {
    return node_type_name(bind, node_id, leaf, qualified, false);
}

uint32_t bound_subject_name(Bind *bind, uint32_t node_id) {
    uint32_t leaf;
    bool qualified;
    uint32_t name = node_type_name(bind, node_id, &leaf, &qualified, true);
    return qualified ? MSF_SEMA_NO_NAME : name;
}

MsfSemaTy decl_thrown_ty(Bind *bind, const Chains *chains, uint32_t decl_id) {
    const MsfSemaTables *rules = bind->rules;
    uint32_t holder = bind->parent[bind->out->decls[decl_id].node];
    if (rules->typedthrow.diag < 0 || holder == UINT32_MAX ||
        !node_has_kind_flag(bind, node(bind, holder)->kind, MSF_SEMA_NK_TYPEDTHROW)) {
        return ty_none();
    }

    uint32_t field_node = thrown_kid(bind, node(bind, holder));
    if (field_node != UINT32_MAX) {
        return type_node_ty(bind, chains, field_node, 0);
    }
    if (!msf_sema_facts_has(bind->out->decls[decl_id].facts, rules->typedthrow.throws)) {
        return ty_none();
    }

    MsfSemaTy any_error = value_named_vocab(bind, rules->vocab_typedthrow_any);
    return chains ? upgrade_protocol_value(bind, any_error) : any_error;
}
