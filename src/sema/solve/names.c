/*
 * names.c
 *
 * Call argument matching (`match_args`, `call_arguments`), reference overload
 * choice construction (`add_reference_choice`), numbered closure parameters
 * (`$0`, `$1`), bare name expression typing (`name_type`), and contextual
 * member leaf extraction (`contextual_leaf`).
 *
 * Callee generic parameter maps live in target_params.c; candidate solver-type
 * construction (`target_type`) lives in target_type.c.
 */

#include "internal.h"


/* ============================================================================
 * CALL ARGUMENT MATCHING AND STORAGE
 * ============================================================================ */

bool match_args(
    Solver *solver,
    const MsfSemaParam *params,
    uint32_t nparams,
    const ConstraintArg *args,
    uint32_t nargs,
    U32Buf *param_of,
    bool positional
) {
    if (param_of) {
        u32_buf_clear(param_of);
    }
    U32Buf scratch = { 0 };
    U32Buf *dst = param_of ? param_of : &scratch;
    if (!u32_buf_reserve(dst, nargs, &solver->out_of_memory)) {
        u32_buf_free(&scratch);
        return false;
    }
    uint32_t *dst_items = u32_buf_data(dst);
    if (positional) {
        if (nargs != nparams) {
            u32_buf_free(&scratch);
            return false;
        }
        for (uint32_t i = 0; i < nargs; i++) {
            dst_items[i] = i;
        }
        if (param_of) {
            param_of->count = nargs;
        }
        u32_buf_free(&scratch);
        return true;
    }

    U32Buf labels = { 0 };
    BoolBuf trailing = { 0 };
    if (!u32_buf_reserve(&labels, nargs, &solver->out_of_memory) ||
        !bool_buf_reserve(&trailing, nargs, &solver->out_of_memory)) {
        u32_buf_free(&labels);
        bool_buf_free(&trailing);
        u32_buf_free(&scratch);
        return false;
    }
    uint32_t *label_items = u32_buf_data(&labels);
    bool *trailing_items = bool_buf_data(&trailing);
    bool forward = false;
    for (uint32_t i = 0; i < nargs; i++) {
        label_items[i] = args[i].label;
        trailing_items[i] = args[i].trailing;
        forward |= args[i].forward;
    }
    bool ok = args_to_params(
        solver->bind->out->tyargs, params, nparams, label_items, trailing_items, nargs, forward,
        dst_items
    );
    if (ok && param_of) {
        param_of->count = nargs;
    }
    u32_buf_free(&labels);
    bool_buf_free(&trailing);
    u32_buf_free(&scratch);
    return ok;
}

uint32_t call_arguments(Solver *solver, const CallArgs *call, int depth, uint32_t *count) {
    ConstraintArgBuf args = { 0 };
    const CallArg *call_items = call_args_cdata(call);
    uint32_t arg_count = call_args_count(call);
    *count = 0;
    for (uint32_t i = 0; i < arg_count; i++) {
        if (!constraint_arg_buf_push(
                &args,
                (ConstraintArg){ .t = visit(solver, call_items[i].node, depth + 1),
                                 .label = call_items[i].label,
                                 .trailing = call_items[i].trailing,
                                 .node = call_items[i].node,
                                 .forward = call_items[i].trailing && call->forward },
                &solver->out_of_memory
            )) {
            constraint_arg_buf_free(&args);
            return 0;
        }
    }
    uint32_t at = store_arguments(solver, constraint_arg_buf_cdata(&args), args.count);
    *count = solver->out_of_memory ? 0 : args.count;
    constraint_arg_buf_free(&args);
    return at;
}


/* ============================================================================
 * REFERENCE OVERLOAD CHOICES AND NUMBERED CLOSURE PARAMETERS
 * ============================================================================ */

static void unify_metatyped_result(
    Solver *solver,
    const MsfSemaRef *ref,
    bool call,
    uint32_t args,
    uint32_t nargs,
    uint32_t result
) {
    Bind *bind = solver->bind;
    if (call && nargs == 1 &&
        vocab_equals_name(bind, bind->rules->vocab_metatyped, ref->name)) {
        uint32_t of = solver->call_args[args].t;
        unify(solver, result, make_type(solver, TYPE_METATYPE, 0, &of, 1), 0);
    }
}

void add_reference_choice(
    Solver *solver,
    const MsfSemaRef *ref,
    uint32_t base,
    bool call,
    uint32_t args,
    uint32_t nargs,
    uint32_t result,
    uint32_t node_id
) {
    const uint32_t *targets = solver->bind->out->targets + ref->first;
    U32Buf candidates = { 0 };
    for (uint32_t k = 0; k < ref->count; k++) {
        if (targets[k] != MSF_SEMA_OUTSIDE &&
            !u32_buf_push(&candidates, targets[k], &solver->out_of_memory)) {
            break;
        }
    }
    if (!candidates.count || solver->out_of_memory) {
        u32_buf_free(&candidates);
        result_not_known(solver, result);
        return;
    }

    uint32_t stored = store_candidates(solver, u32_buf_cdata(&candidates), NULL, candidates.count);
    uint32_t count = candidates.count;
    u32_buf_free(&candidates);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_CHOICE,
                              .node = node_id,
                              .as.choice = { .base = base,
                                             .result = result,
                                             .name = MSF_SEMA_NO_NAME,
                                             .args = args,
                                             .nargs = nargs,
                                             .candidates = stored,
                                             .ncandidates = count,
                                             .call = call } }
    );
    unify_metatyped_result(solver, ref, call, args, nargs, result);
}

bool numbered_token(Solver *solver, const MsfLexerToken *word, uint32_t *index) {
    return numbered_index(
        solver->bind, solver->numbered, solver->bind->src + word->pos, word->len, index
    );
}

uint32_t numbered_param_type(Solver *solver, uint32_t closure, uint32_t index) {
    if (closure >= solver->bind->tree->nnodes) {
        return NONE;
    }
    OptIndex closure_fn = node_opt_get(&solver->closure_t, closure);
    uint32_t fn = opt_has(closure_fn) ? follow_bindings(solver, opt_get(closure_fn)) : NONE;
    if (fn != NONE && solver->types[fn].kind == TYPE_FUNCTION && index + 1 < solver->types[fn].nargs) {
        return type_arg(solver, fn, index);
    }
    return NONE;
}

static uint32_t numbered_param(Solver *solver, uint32_t closure, uint32_t index) {
    uint32_t param = numbered_param_type(solver, closure, index);
    return param != NONE ? param : solver->error_type;
}


/* ============================================================================
 * BARE NAME EXPRESSION TYPING AND CONTEXTUAL LEAVES
 * ============================================================================ */

static uint32_t use_type(Solver *solver, uint32_t decl_id, int depth) {
    Bind *bind = solver->bind;
    uint32_t type = decl_type(solver, decl_id, depth);
    const MsfSemaTyped *rule = typed_rule(bind, &bind->out->decls[decl_id]);
    if (rule && (rule->how == MSF_SEMA_TYPED_EXPR || rule->how == MSF_SEMA_TYPED_MATCHED)) {
        mark_awaited(solver, type, opt_some(bind->out->decls[decl_id].typed_node), 0);
    }
    uint32_t resolved = follow_bindings(solver, type);
    if (solver->types[resolved].kind == TYPE_PACK_EXPANSION && solver->types[resolved].nargs == 1) {
        uint32_t pat = follow_bindings(solver, type_arg(solver, resolved, 0));
        if (solver->types[pat].kind == TYPE_PARAMETER) {
            SOLVER_SET_TYPE_BOOL(solver, pat, as.param.pack, true);
        }
        return pat;
    }
    return type;
}

static uint32_t implicit_self_base(Solver *solver, uint32_t leaf, int depth) {
    uint32_t implicit = enclosing_implicit(solver->bind, solver->chains, leaf);
    return implicit == UINT32_MAX ? NONE
                                  : follow_bindings(solver, decl_type(solver, implicit, depth + 1));
}

static uint32_t implicit_self_type(Solver *solver, uint32_t leaf, int depth) {
    uint32_t type = implicit_self_base(solver, leaf, depth);
    return type != NONE && solver->types[type].kind == TYPE_METATYPE
               ? follow_bindings(solver, type_arg(solver, type, 0))
               : type;
}

static bool typed_by_own_parameter(Bind *bind, uint32_t target, uint32_t owner) {
    if (msf_sema_is_place(target)) {
        return false;
    }
    MsfSemaTy type = bind->out->decls[target].type;
    if (type.kind != MSF_SEMA_TY_GENERIC_PARAM || type.calls || type.nargs) {
        return false;
    }
    U32Buf names = { 0 };
    uint32_t count = params_of(bind, owner, &names);
    const uint32_t *name_items = u32_buf_cdata(&names);
    bool found = false;
    for (uint32_t i = 0; i < count; i++) {
        if (name_items[i] == type.name) {
            found = true;
            break;
        }
    }
    u32_buf_free(&names);
    return found;
}

static bool members_only(const Bind *bind, const MsfSemaRef *ref) {
    bool any = false;
    for (uint32_t k = 0; k < ref->count; k++) {
        uint32_t target = bind->out->targets[ref->first + k];
        if (target != MSF_SEMA_OUTSIDE && !member_target(bind, target)) {
            return false;
        }
        any |= target != MSF_SEMA_OUTSIDE;
    }
    return any;
}

static uint32_t member_of_generic_self(Solver *solver, uint32_t leaf, uint32_t target, uint32_t self) {
    if (self == NONE || solver->types[self].kind != TYPE_NOMINAL) {
        return NONE;
    }
    uint32_t owner = target_owner_name(solver->bind, target);
    if (owner != MSF_SEMA_NO_NAME && owner != solver->types[self].name) {
        if (type_is_protocol(solver->bind, owner)) {
            return target_type(solver, target, self, false, leaf, NULL);
        }
        U32Buf owner_params = { 0 };
        uint32_t nowner = params_of(solver->bind, owner, &owner_params);
        u32_buf_free(&owner_params);
        if (nowner) {
            self = superclass_at_owner(solver, self, owner, nowner);
        }
    }
    if (self == NONE || solver->types[self].kind != TYPE_NOMINAL || !solver->types[self].nargs) {
        return NONE;
    }
    if (!typed_by_own_parameter(solver->bind, target, solver->types[self].name) &&
        (msf_sema_is_place(target) ||
         !has_parameter(solver->bind, solver->bind->out->decls[target].type, 0))) {
        return NONE;
    }
    return target_type(solver, target, self, false, leaf, NULL);
}

static bool file_declaration_type(
    Solver *solver, uint32_t leaf, uint32_t target, int depth, uint32_t *type
) {
    Bind *bind = solver->bind;
    if (msf_sema_is_place(target)) {
        return false;
    }

    uint32_t index;
    const MsfLexerToken *word = &bind->tokens[node(bind, leaf)->first];
    if (bind->out->decls[target].implicit && numbered_token(solver, word, &index)) {
        *type = numbered_param(solver, bind->out->decls[target].node, index);
        return true;
    }
    if (bind->out->decls[target].parameter) {
        *type = parameter_metatype(solver, target);
        return true;
    }
    const MsfSemaTyped *rule = typed_rule(bind, &bind->out->decls[target]);
    if (rule && rule->calls) {
        return false;
    }

    uint32_t self = member_target(bind, target) ? implicit_self_type(solver, leaf, depth) : NONE;
    if (bind->decisions && member_target(bind, target)) {
        note_member_use(solver, leaf, target, self);
    }
    uint32_t member = member_of_generic_self(solver, leaf, target, self);
    *type = member != NONE ? member : use_type(solver, target, depth + 1);
    return true;
}

uint32_t name_type(Solver *solver, uint32_t leaf, bool call, uint32_t args, uint32_t nargs, int depth) {
    Bind *bind = solver->bind;
    MsfSemaRef ref;
    if (!ref_at(bind, node(bind, leaf)->first, &ref) || !ref.count) {
        return solver->error_type;
    }

    if (ref.count == 1 && !call) {
        uint32_t target = bind->out->targets[ref.first];
        uint32_t type;
        if (target == MSF_SEMA_OUTSIDE) {
            return solver->error_type;
        }
        if (file_declaration_type(solver, leaf, target, depth, &type)) {
            return type;
        }
    }

    uint32_t result = new_variable(solver);
    uint32_t base = members_only(bind, &ref) ? implicit_self_base(solver, leaf, depth) : NONE;
    add_reference_choice(solver, &ref, base, call, args, nargs, result, leaf);
    return result;
}

uint32_t contextual_leaf(Bind *bind, uint32_t node_id) {
    const MsfParserNode *contextual = node(bind, node_id);
    uint32_t name;
    if (contextual->kind == MSF_PARSER_LEAF ||
        !node_has_kind_flag(bind, contextual->kind, MSF_SEMA_NK_CONTEXTUAL)) {
        return UINT32_MAX;
    }
    for (uint32_t i = contextual->nkids; i-- > 0;) {
        uint32_t leaf = kid(bind, contextual, i);
        if (node(bind, leaf)->kind == MSF_PARSER_LEAF &&
            (member_name_leaf(bind, leaf, &name) ||
             (name_of(bind, leaf, &name) && init_name(bind, name)))) {
            return leaf;
        }
    }
    return UINT32_MAX;
}
