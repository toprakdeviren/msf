/*
 * chains.c
 *
 * Constraint generation for postfix chains (`a.b(c)[d]!?.e`): resolving the
 * chain base (module-qualified members, called names/initializers, implicit
 * `.member` heads, `Type?.none`, or arbitrary base expressions) and folding
 * each `step` rule (`member`, `call`, `trailing`, `subscript`, `unwrap`,
 * `chain`, `operator`) into type variables and solver constraints.
 *
 * Type-naming leaves and bare generics live in chain_types.c; prefix/infix/cast
 * apply expressions live in applies.c.
 */

#include "internal.h"


/* ============================================================================
 * CALL STEP ARGUMENT COLLECTION
 * ============================================================================ */

static bool arguments_at(
    Solver *solver, const MsfParserNode *chain, uint32_t at, int depth, uint32_t *args, uint32_t *nargs
) {
    CallArgs call = { 0 };
    *args = *nargs = 0;

    if (!call_args(solver->bind, chain, at, &call) || call.unsure) {
        call_args_free(&call);
        return false;
    }

    *args = call_arguments(solver, &call, depth, nargs);
    call_args_free(&call);
    return true;
}

static bool step_calls(Bind *bind, const MsfParserNode *chain, uint32_t at, bool trailing) {
    if (at >= chain->nkids) {
        return false;
    }

    const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, chain, at))->kind);
    return step &&
           (step->how == MSF_SEMA_STEP_CALL || (trailing && step->how == MSF_SEMA_STEP_TRAILING));
}

static bool call_at(
    Solver *solver,
    const MsfParserNode *chain,
    uint32_t at,
    bool trailing,
    int depth,
    uint32_t *args,
    uint32_t *nargs
) {
    *args = *nargs = 0;
    return step_calls(solver->bind, chain, at, trailing) &&
           arguments_at(solver, chain, at, depth, args, nargs);
}


/* ============================================================================
 * CHAIN BASES
 * ============================================================================ */

static uint32_t call_metatype_initializer(
    Solver *solver, uint32_t leaf, uint32_t meta, uint32_t args, uint32_t nargs
) {
    uint32_t made = new_variable(solver);
    if (!literal_coerced(solver, meta, args, nargs, made)) {
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                                  .node = leaf,
                                  .as.member = { .base = meta,
                                                 .result = made,
                                                 .name = initializer_name(solver->bind),
                                                 .args = args,
                                                 .nargs = nargs,
                                                 .call = true } }
        );
    }
    return made;
}

static uint32_t
called_name_type(Solver *solver, uint32_t leaf, uint32_t args, uint32_t nargs, int depth) {
    uint32_t type = named_type(solver, leaf);
    if (type == NONE) {
        return name_type(solver, leaf, true, args, nargs, depth);
    }
    type = bare_generic(solver, type);
    solver_set_of_node(solver, leaf, opt_some(type));
    return call_metatype_initializer(solver, leaf, type, args, nargs);
}

bool member_name_leaf(Bind *bind, uint32_t leaf, uint32_t *name) {
    if (name_leaf(bind, leaf, name)) {
        return true;
    }

    const MsfLexerToken *word = leaf_token_of_kind(bind, leaf, bind->rules->names_declared);
    return word && !spelled_as(bind, word, bind->rules->names_refer) && name_of(bind, leaf, name) &&
           !init_name(bind, *name);
}

static uint32_t implicit_member_type(
    Solver *solver, uint32_t chain_id, uint32_t leaf, uint32_t *next, uint32_t *place, int depth
) {
    Bind *bind = solver->bind;
    const MsfParserNode *chain = node(bind, chain_id);
    uint32_t name, args, nargs;

    if (leaf == UINT32_MAX ||
        (!member_name_leaf(bind, leaf, &name) &&
         !(name_of(bind, leaf, &name) && init_name(bind, name)))) {
        return solver->error_type;
    }

    bool called = call_at(solver, chain, 1, false, depth, &args, &nargs);
    if (called) {
        *next = call_last_step(bind, chain, 1) + 1;
    }

    uint32_t member = new_variable(solver);
    bool terminal_optional = *next < chain->nkids;

    for (uint32_t k = *next; terminal_optional && k < chain->nkids; k++) {
        terminal_optional = optional_pattern(bind, kid(bind, chain, k));
    }

    *place = (*next == chain->nkids || terminal_optional) ? member : new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_IMPLICIT_MEMBER,
                              .node = leaf,
                              .as.implicit_member = { .place = *place,
                                                      .result = member,
                                                      .name = name,
                                                      .args = args,
                                                      .nargs = nargs,
                                                      .call = called } }
    );
    solver_set_of_node(solver, chain_id, opt_some(*place));
    return member;
}

static uint32_t
module_member_type(Solver *solver, const MsfParserNode *chain, uint32_t *next, int depth) {
    Bind *bind = solver->bind;
    uint32_t module = chain->nkids > 1 ? module_named(bind, kid(bind, chain, 0)) : NONE;
    uint32_t step_id = module == NONE ? NONE : kid(bind, chain, 1);
    uint32_t leaf = UINT32_MAX, args = 0, nargs = 0;
    size_t mark = 0;
    MsfSemaRef found = { 0 };
    if (module == NONE ||
        !lookup_module_top_member(bind, module, step_id, false, &leaf, &found, &mark)) {
        return NONE;
    }
    MsfSemaResult *out = bind->out;
    uint32_t name = found.name;
    uint32_t single = 0;
    bool one_meta = targets_name_one_metatype(solver, &found, &single, NULL);
    bool called = call_at(solver, chain, 2, true, depth, &args, &nargs);

    *next = called ? call_last_step(bind, chain, 2) + 1 : 2;

    if (one_meta) {
        uint32_t meta = chain_declared_metatype(solver, single, found.scope, leaf);
        bool has_args = false;
        uint32_t applied =
            meta == NONE ? NONE : apply_written_type_args(solver, meta, node(bind, step_id), &has_args);

        if (meta != NONE && (!has_args || applied != NONE)) {
            out->ntargets = mark;
            record(solver, leaf, name, single, false, false, false);
            meta = has_args ? applied : (called ? bare_generic(solver, meta) : meta);
            solver_set_of_node(solver, step_id, opt_some(meta));

            if (!called) {
                return meta;
            }
            uint32_t made = call_metatype_initializer(solver, leaf, meta, args, nargs);
            solver_set_of_node(solver, kid(bind, chain, 2), opt_some(made));
            return made;
        }
    }

    uint32_t result = new_variable(solver);
    add_reference_choice(solver, &found, NONE, called, args, nargs, result, leaf);
    out->ntargets = mark;

    if (called) {
        solver_set_of_node(solver, kid(bind, chain, 2), opt_some(result));
    }

    return result;
}

static bool optional_step_at(Bind *bind, const MsfParserNode *chain, uint32_t at) {
    if (at >= chain->nkids) {
        return false;
    }

    const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, chain, at))->kind);
    return step && step->how == MSF_SEMA_STEP_CHAIN;
}

static uint32_t chain_base_type(Solver *solver, uint32_t chain_id, uint32_t *next, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *chain = node(bind, chain_id);
    uint32_t base = kid(bind, chain, 0), args, nargs;
    const MsfSemaStep *base_step = step_rule(bind, node(bind, base)->kind);
    uint32_t type = module_member_type(solver, chain, next, depth);

    if (type != NONE) {
        return type;
    }

    if (node(bind, base)->kind == MSF_PARSER_LEAF &&
        call_at(solver, chain, 1, true, depth, &args, &nargs)) {
        type = called_name_type(solver, base, args, nargs, depth);
        solver_set_of_node(solver, kid(bind, chain, 1), opt_some(type));
        *next = call_last_step(bind, chain, 1) + 1;
        return type;
    }

    uint32_t contextual = contextual_leaf(bind, base);
    if ((base_step && base_step->how == MSF_SEMA_STEP_MEMBER) || contextual != UINT32_MAX) {
        uint32_t leaf =
            contextual != UINT32_MAX ? contextual : kid_in(bind, node(bind, base), base_step->field);
        uint32_t place = NONE;

        type = implicit_member_type(solver, chain_id, leaf, next, &place, depth);
        if (type == solver->error_type) {
            *next = chain->nkids;
            return type;
        }
        if (*next == chain->nkids) {
            return place;
        }
        return type;
    }

    if (node(bind, base)->kind == MSF_PARSER_LEAF && optional_step_at(bind, chain, 1)) {
        type = named_type(solver, base);
        if (type != NONE) {
            solver_set_of_node(solver, base, opt_some(type));
            return type;
        }
    }

    return visit(solver, base, depth + 1);
}


/* ============================================================================
 * WRITTEN GENERIC ARGUMENTS AND NESTED NOMINAL STEPS
 * ============================================================================ */

bool tuple_index_leaf(Bind *bind, uint32_t leaf, uint32_t *index) {
    const MsfLexerToken *word = &bind->tokens[node(bind, leaf)->first];

    if (!word->len || literal_of(bind, leaf) < 0) {
        return false;
    }

    uint32_t value = 0;
    for (uint32_t at = 0; at < word->len; at++) {
        uint8_t ch = bind->src[word->pos + at];
        if (ch < '0' || ch > '9') {
            return false;
        }
        uint32_t digit = (uint32_t)(ch - '0');
        if (value > (UINT32_MAX - digit) / 10u) {
            return false;
        }
        value = value * 10u + digit;
    }

    *index = value;
    return true;
}

static uint32_t tuple_element_type(Solver *solver, uint32_t on, uint32_t leaf) {
    uint32_t index;
    if (!tuple_index_leaf(solver->bind, leaf, &index)) {
        return NONE;
    }

    uint32_t element = new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                              .node = leaf,
                              .as.member = { .base = on,
                                             .result = element,
                                             .name = MSF_SEMA_NO_NAME,
                                             .tuple_index = index } }
    );
    return element;
}

static bool read_step_type_args(Solver *solver, const MsfParserNode *step, U32Buf *types) {
    Bind *bind = solver->bind;
    uint32_t arguments = UINT32_MAX;

    for (uint32_t i = 0; i < step->nkids && arguments == UINT32_MAX; i++) {
        if (node_has_kind_flag(bind, node(bind, kid(bind, step, i))->kind, MSF_SEMA_NK_ARGUMENTS)) {
            arguments = kid(bind, step, i);
        }
    }

    if (arguments == UINT32_MAX) {
        return false;
    }

    const MsfParserNode *written = node(bind, arguments);
    for (uint32_t i = 0; i < written->nkids; i++) {
        uint32_t argument = kid(bind, written, i);
        if (word_leaf(bind, argument)) {
            continue;
        }

        MsfSemaTy type = type_node_ty(bind, solver->chains, argument, 0);
        if (type.kind == MSF_SEMA_TY_NONE ||
            !u32_buf_push(types, instantiate_written(solver, type, argument), &solver->out_of_memory)) {
            types->count = 0;
            return true;
        }
    }

    return true;
}

uint32_t apply_written_type_args(
    Solver *solver, uint32_t type, const MsfParserNode *step, bool *has_args
) {
    Bind *bind = solver->bind;
    U32Buf types = { 0 };
    bool found = read_step_type_args(solver, step, &types);

    if (has_args) {
        *has_args = found;
    }
    if (!found) {
        u32_buf_free(&types);
        return type;
    }
    if (!types.count) {
        u32_buf_free(&types);
        return NONE;
    }

    uint32_t base = follow_bindings(solver, type);
    bool is_meta = solver->types[base].kind == TYPE_METATYPE;
    uint8_t mk = is_meta ? solver->types[base].as.metatype.metatype_kind : MSF_SEMA_METATYPE_TYPE;
    uint32_t inner = is_meta ? follow_bindings(solver, type_arg(solver, base, 0)) : base;

    if (solver->types[inner].kind != TYPE_NOMINAL || solver->types[inner].nargs) {
        u32_buf_free(&types);
        return NONE;
    }

    OptIndex written_idx = solver->types[inner].written;
    uint32_t outer_kept = 0;
    U32Buf all_params = { 0 };
    uint32_t outer_n = 0;
    uint32_t step_id = (uint32_t)(step - bind->tree->nodes);
    uint32_t total_n = enclosing_outer_generic_params(
        bind, solver->types[inner].name, types.count, step_id, &all_params, &outer_n
    );
    if (total_n && u32_buf_reserve(&types, total_n, &solver->out_of_memory)) {
        uint32_t *items = u32_buf_data(&types);
        const uint32_t *pitems = u32_buf_cdata(&all_params);
        memmove(items + outer_n, items, types.count * sizeof *items);
        for (uint32_t idx = 0; idx < outer_n; idx++) {
            items[idx] = instantiate_written(
                solver, ty_generic_param(pitems[idx], MSF_SEMA_NO_NAME), step_id
            );
        }
        types.count = total_n;
        outer_kept = outer_n;
    }
    u32_buf_free(&all_params);

    uint32_t made =
        solver->types[inner].name == optional_type_name(bind) && types.count == 1
            ? make_optional(solver, u32_buf_cdata(&types)[0])
            : make_type(solver, TYPE_NOMINAL, solver->types[inner].name, u32_buf_cdata(&types), types.count);

    u32_buf_free(&types);
    if (solver->types[made].kind == TYPE_NOMINAL) {
        if (opt_has(written_idx)) {
            solver->types[made].written = written_idx;
        }
        if (outer_kept > 0) {
            solver->types[made].as.nominal.outer = outer_kept;
        }
    }
    return is_meta ? make_metatype(solver, made, mk) : made;
}

uint32_t nested_member_nominal(
    Solver *solver, uint32_t on, uint32_t member_name, const uint32_t *own_args, uint32_t nown_args
) {
    Bind *bind = solver->bind;
    uint32_t base = follow_bindings(solver, on);
    uint32_t owner =
        solver->types[base].kind == TYPE_METATYPE ? follow_bindings(solver, type_arg(solver, base, 0)) : base;
    uint32_t owner_name = solver->types[owner].kind == TYPE_NOMINAL    ? solver->types[owner].name
                          : solver->types[owner].kind == TYPE_OPTIONAL ? optional_type_name(bind)
                                                                       : MSF_SEMA_NO_NAME;
    if (owner_name == MSF_SEMA_NO_NAME) {
        return NONE;
    }
    uint32_t dotted = dotted_name(bind, owner_name, member_name);
    if (dotted == MSF_SEMA_NO_NAME || !nominal_named(bind, dotted)) {
        return NONE;
    }
    uint32_t owner_nargs = solver->types[owner].nargs;
    uint32_t keep_outer =
        owner_nargs > 0 &&
                context_params_of(bind, dotted, owner_nargs + nown_args, NULL) ==
                    owner_nargs + nown_args
            ? owner_nargs
            : 0;
    if (keep_outer + nown_args == 0) {
        return make_type(solver, TYPE_NOMINAL, dotted, NULL, 0);
    }
    U32Buf all_types = { 0 };
    if (!u32_buf_reserve(&all_types, keep_outer + nown_args, &solver->out_of_memory)) {
        return NONE;
    }
    for (uint32_t idx = 0; idx < keep_outer; idx++) {
        u32_buf_push(&all_types, type_arg(solver, owner, idx), &solver->out_of_memory);
    }
    for (uint32_t idx = 0; idx < nown_args; idx++) {
        u32_buf_push(&all_types, own_args[idx], &solver->out_of_memory);
    }
    uint32_t made =
        make_type(solver, TYPE_NOMINAL, dotted, u32_buf_cdata(&all_types), all_types.count);
    u32_buf_free(&all_types);
    if (keep_outer > 0 && solver->types[made].kind == TYPE_NOMINAL) {
        solver->types[made].as.nominal.outer = (uint16_t)keep_outer;
    }
    return made;
}

uint32_t member_type_written(Solver *solver, const MsfParserNode *step, uint32_t on, uint32_t name) {
    U32Buf own_types = { 0 };
    if (!read_step_type_args(solver, step, &own_types) || !own_types.count) {
        u32_buf_free(&own_types);
        return NONE;
    }
    uint32_t made =
        nested_member_nominal(solver, on, name, u32_buf_cdata(&own_types), own_types.count);
    u32_buf_free(&own_types);
    return made;
}


/* ============================================================================
 * POSTFIX CHAIN STEPS AND `chain_type`
 * ============================================================================ */

static uint32_t member_step(
    Solver *solver,
    const MsfParserNode *chain,
    uint32_t *at,
    const MsfSemaStep *step,
    uint32_t on,
    int depth
) {
    Bind *bind = solver->bind;
    uint32_t step_id = kid(bind, chain, *at);
    uint32_t leaf = kid_in(bind, node(bind, step_id), step->field), name, args, nargs;

    if (leaf != UINT32_MAX && step->itself.n &&
        spelled_as(bind, &bind->tokens[node(bind, leaf)->first], step->itself)) {
        uint32_t resolved = follow_bindings(solver, on);
        if (solver->types[resolved].kind == TYPE_METATYPE && solver->types[resolved].nargs == 1) {
            uint32_t inner = follow_bindings(solver, type_arg(solver, resolved, 0));
            if (solver->types[inner].kind == TYPE_EXISTENTIAL ||
                (solver->types[inner].kind == TYPE_NOMINAL &&
                 type_is_protocol(bind, solver->types[inner].name))) {
                return wrap_metatype_target(solver, inner, MSF_SEMA_METATYPE_PROTOCOL);
            }
        }
        return on;
    }

    if (leaf != UINT32_MAX && bind->rules->metatype_words.n &&
        spelled_as(bind, &bind->tokens[node(bind, leaf)->first], bind->rules->metatype_words) &&
        !call_at(solver, chain, *at + 1, true, depth, &args, &nargs)) {
        uint32_t resolved = follow_bindings(solver, on);

        if (solver->types[resolved].kind == TYPE_METATYPE && solver->types[resolved].nargs == 1) {
            uint8_t mk = token_is_protocol_metatype(bind, &bind->tokens[node(bind, leaf)->first])
                             ? MSF_SEMA_METATYPE_PROTOCOL
                             : MSF_SEMA_METATYPE_TYPE;
            uint32_t meta_ty = wrap_metatype_target(solver, type_arg(solver, resolved, 0), mk);
            return make_metatype(solver, meta_ty, MSF_SEMA_METATYPE_TYPE);
        }
    }

    bool initializers = leaf != UINT32_MAX && !name_leaf(bind, leaf, &name) &&
                        name_of(bind, leaf, &name) && init_name(bind, name);

    if (leaf == UINT32_MAX || (!initializers && !member_name_leaf(bind, leaf, &name))) {
        uint32_t element = leaf == UINT32_MAX ? NONE : tuple_element_type(solver, on, leaf);
        return element == NONE ? solver->error_type : element;
    }

    bool called = call_at(solver, chain, *at + 1, true, depth, &args, &nargs);
    uint32_t member = new_variable(solver);

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                              .node = leaf,
                              .as.member = { .base = on,
                                             .result = member,
                                             .name = name,
                                             .args = args,
                                             .nargs = nargs,
                                             .call = called } }
    );

    uint32_t written = solver->types[follow_bindings(solver, on)].kind == TYPE_METATYPE
                           ? member_type_written(solver, node(bind, step_id), on, name)
                           : NONE;
    if (written != NONE) {
        unify(
            solver, member, called ? written : make_metatype(solver, written, MSF_SEMA_METATYPE_TYPE), 0
        );
    }

    if (called) {
        solver_set_of_node(solver, step_id, OPT_NONE);
        *at = call_last_step(bind, chain, *at + 1);
    }

    return member;
}

static uint32_t
call_step(Solver *solver, const MsfParserNode *chain, uint32_t at, uint32_t callee, int depth) {
    uint32_t step_id = kid(solver->bind, chain, at), args, nargs;
    arguments_at(solver, chain, at, depth, &args, &nargs);

    uint32_t result = new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_APPLY,
                              .node = step_id,
                              .as.apply = { .callee = callee,
                                            .result = result,
                                            .args = args,
                                            .nargs = nargs } }
    );
    return result;
}

uint32_t subscript_step(
    Solver *solver,
    const MsfParserNode *chain,
    uint32_t at,
    const MsfSemaStep *step,
    uint32_t on,
    int depth
) {
    Bind *bind = solver->bind;
    uint32_t args, nargs;
    arguments_at(solver, chain, at, depth, &args, &nargs);

    uint32_t applied = keypath_application(solver, on, args, nargs, kid(bind, chain, at));
    if (applied != NONE) {
        return applied;
    }

    uint32_t element = new_variable(solver);
    uint32_t name = vocab_name(bind, bind->rules->step_name_vocab[step - bind->rules->steps]);

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                              .node = kid(bind, chain, at),
                              .as.member = { .base = on,
                                             .result = element,
                                             .name = name,
                                             .args = args,
                                             .nargs = nargs,
                                             .call = true } }
    );
    return element;
}

static uint32_t unwrap_step(
    Solver *solver, uint32_t step_id, const MsfSemaStep *step, uint32_t on, bool *optional_chain
) {
    uint32_t known = follow_bindings(solver, on);

    if (step->how == MSF_SEMA_STEP_CHAIN && solver->types[known].kind == TYPE_METATYPE) {
        uint32_t inner = type_arg(solver, known, 0);
        uint32_t wrapped = make_optional(solver, inner);
        return make_metatype(solver, wrapped, MSF_SEMA_METATYPE_TYPE);
    }

    uint32_t unwrapped = new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_UNWRAP,
                              .node = step_id,
                              .as.unwrap = { .wrapped = on, .result = unwrapped } }
    );
    *optional_chain |= step->how == MSF_SEMA_STEP_CHAIN;
    return unwrapped;
}

static uint32_t postfix_step(Solver *solver, uint32_t step_id, uint32_t before, uint32_t on) {
    Bind *bind = solver->bind;
    const MsfParserNode *step = node(bind, step_id);
    uint32_t op = step->kind == MSF_PARSER_LEAF ? step_id
                  : step->nkids                 ? kid(bind, step, 0)
                                                : UINT32_MAX;
    uint32_t name;
    if (op == UINT32_MAX || !name_of(bind, op, &name)) {
        return solver->error_type;
    }

    ConstraintArg operand = { .t = on, .label = MSF_SEMA_NO_NAME, .node = before };
    uint32_t result = new_variable(solver);

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_OPERATOR,
                              .node = op,
                              .as.op = { .result = result,
                                         .name = name,
                                         .args = store_arguments(solver, &operand, 1),
                                         .nargs = 1 } }
    );
    return result;
}

uint32_t chain_optional_whole(Solver *solver, uint32_t value, uint32_t whole_node) {
    uint32_t optional = new_variable(solver);

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_UNWRAP,
                              .node = whole_node,
                              .as.unwrap = { .wrapped = optional,
                                             .result = value,
                                             .mode = WHOLE_OF_VALUE } }
    );
    return optional;
}

uint32_t chain_type(Solver *solver, uint32_t chain_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *chain = node(bind, chain_id);

    if (!chain->nkids) {
        return solver->error_type;
    }

    uint32_t next = 1;
    uint32_t type = chain_base_type(solver, chain_id, &next, depth);
    bool optional_chain = false;

    for (uint32_t at = next; at < chain->nkids; at++) {
        const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, chain, at))->kind);
        if (!step) {
            type = solver->error_type;
            continue;
        }

        uint32_t before = kid(bind, chain, at - 1);
        if (at > 1 && !opt_has(solver->of_node[before])) {
            solver_set_of_node(solver, before, opt_some(type));
        }

        switch (step->how) {
        case MSF_SEMA_STEP_MEMBER:
            type = member_step(solver, chain, &at, step, type, depth);
            break;
        case MSF_SEMA_STEP_CALL:
        case MSF_SEMA_STEP_TRAILING:
            type = call_step(solver, chain, at, type, depth);
            at = call_last_step(bind, chain, at);
            break;
        case MSF_SEMA_STEP_SUBSCRIPT:
            type = subscript_step(solver, chain, at, step, type, depth);
            break;
        case MSF_SEMA_STEP_UNWRAP:
        case MSF_SEMA_STEP_CHAIN:
            type = unwrap_step(solver, kid(bind, chain, at), step, type, &optional_chain);
            break;
        case MSF_SEMA_STEP_OPERATOR:
            type = postfix_step(solver, kid(bind, chain, at), before, type);
            break;
        }
    }

    if (optional_chain) {
        return chain_optional_whole(solver, type, chain_id);
    }

    return type;
}
