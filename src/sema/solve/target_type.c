/*
 * target_type.c
 *
 * Candidate declaration and signature instantiation into solver types
 * (`target_type`): building function types for called/unapplied signatures,
 * currying unapplied instance methods accessed on metatypes, attaching
 * declared effects/thrown types/pack marks, and emitting `CONSTRAINT_EQUAL`
 * requirements for called generic candidates.
 */

#include "internal.h"


/* ============================================================================
 * CANDIDATE EFFECTS, THROWN ERRORS, CURRYING, AND PACK MARKS
 * ============================================================================ */

static bool solved_here(Solver *solver, uint32_t target) {
    Bind *bind = solver->bind;
    if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target)) {
        return false;
    }
    const MsfDecl *decl = &bind->out->decls[target];
    if (decl->implicit) {
        uint32_t len, index;
        const uint8_t *text = msf_names_text(bind->names, decl->name, &len);
        return solver->numbered && text && numbered_index(bind, solver->numbered, text, len, &index);
    }
    const MsfSemaTyped *rule = typed_rule(bind, decl);
    if (!rule) {
        return decl->type.kind == MSF_SEMA_TY_NONE && decl->sig == MSF_SEMA_NO_NAME;
    }
    return rule->how == MSF_SEMA_TYPED_EXPR || rule->how == MSF_SEMA_TYPED_MATCHED;
}

static int curried_fact(const Bind *bind) {
    int32_t idx = bind->rules->curried_step_rule;
    return idx >= 0 ? bind->rules->steps[idx].curried : -1;
}

static uint32_t curried_through_type(Solver *solver, uint32_t target, uint32_t base, uint32_t member) {
    int fact = curried_fact(solver->bind);
    MsfSemaFacts facts;
    if (fact < 0 || base == NONE || !facts_of_target(solver->bind, target, &facts) ||
        !msf_sema_facts_has(facts, fact)) {
        return member;
    }
    uint32_t parts[2] = { base, member };
    uint32_t function = make_type(solver, TYPE_FUNCTION, 0, parts, 2);
    if (function != solver->error_type) {
        solver->types[function].as.fn.curried = true;
    }
    return function;
}

static void declared_effects(Solver *solver, uint32_t target, uint32_t fn) {
    const MsfSemaTables *rules = solver->bind->rules;
    MsfSemaFacts facts;
    if (!facts_of_target(solver->bind, target, &facts)) {
        return;
    }
    bool typed = rules->typedthrow.typed >= 0 && msf_sema_facts_has(facts, rules->typedthrow.typed);
    if (msf_sema_is_place(target) && typed) {
        return;
    }
    if (solver->types[fn].kind != TYPE_FUNCTION) {
        return;
    }
    for (uint32_t e = 0; e < rules->neffects; e++) {
        if (msf_sema_facts_some(facts, rules->effects[e].declared)) {
            solver->types[fn].as.fn.effects |= (uint8_t)(1u << e);
        }
    }
    solver->types[fn].as.fn.effects_known = true;
}

static void declared_thrown(Solver *solver, uint32_t target, uint32_t fn, TypeParamMap *type_params) {
    MsfSemaTy thrown = target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target)
                           ? ty_none()
                           : decl_thrown_ty(solver->bind, solver->chains, target);
    if (solver->types[fn].kind == TYPE_FUNCTION && ty_is_resolved(thrown)) {
        uint32_t made = instantiate_type(solver, thrown, type_params, 0);
        solver->types[fn].as.fn.thrown = opt_some(made);
    }
}

static void mark_pack_parameters(Solver *solver, uint32_t target, const TypeParamMap *type_params) {
    const uint32_t *names = type_param_names(type_params);
    const uint32_t *types = type_param_types(type_params);
    for (uint32_t i = 0; i < type_params->count; i++) {
        uint32_t resolved = follow_bindings(solver, types[i]);
        if (solver->types[resolved].kind == TYPE_VARIABLE &&
            target_unmodeled_parameter(solver, target, names[i])) {
            SOLVER_SET_VAR_BOOL(solver, resolved, pack, true);
        }
    }
}

static void
mark_parameter_words(Solver *solver, uint32_t fn, const MsfSemaParam *params, uint32_t nparams) {
    set_fn_param_flags_from_params(solver, fn, params, nparams);
}


/* ============================================================================
 * VALUE AND SIGNATURE SOLVER-TYPE BUILDERS
 * ============================================================================ */

static uint32_t function_value_type(
    Solver *solver,
    uint32_t target,
    MsfSemaTy said,
    TypeParamMap *type_params,
    ParamBuf *params
) {
    Bind *bind = solver->bind;
    for (uint32_t i = 0; i + 1 + said.thrown < said.nargs; i++) {
        if (!param_buf_push(
                params,
                (MsfSemaParam){ .label = MSF_SEMA_NO_NAME, .type = bind->out->tyargs[said.args + i] },
                &solver->out_of_memory
            )) {
            return solver->error_type;
        }
    }
    type_params->fresh = false;
    uint32_t value = instantiate_type(solver, said, type_params, 0);
    note_hidden_by(solver, value, target);
    return value;
}

static uint32_t file_value_type(Solver *solver, uint32_t target, bool call, ParamBuf *params) {
    Bind *bind = solver->bind;
    const MsfDecl *decl = &bind->out->decls[target];
    uint32_t value = NONE;
    if (decl->implicit && solver->numbered) {
        uint32_t len, index;
        const uint8_t *text = msf_names_text(bind->names, decl->name, &len);
        if (text && numbered_index(bind, solver->numbered, text, len, &index)) {
            uint32_t param = numbered_param_type(solver, decl->node, index);
            value = param != NONE ? param : solver->error_type;
        }
    }
    if (value == NONE) {
        value = decl_type(solver, target, 1);
    }
    uint32_t function = follow_bindings(solver, value);
    if (call && solver->types[function].kind == TYPE_FUNCTION) {
        for (uint32_t i = 0; i + 1 < solver->types[function].nargs; i++) {
            if (!param_buf_push(
                    params, (MsfSemaParam){ .label = MSF_SEMA_NO_NAME, .type = ty_none() },
                    &solver->out_of_memory
                )) {
                return solver->error_type;
            }
        }
    }
    return value;
}

static uint32_t candidate_value_type(
    Solver *solver,
    uint32_t target,
    MsfSemaTy said,
    uint32_t owner,
    TypeParamMap *type_params
) {
    said = alias_named_type(solver->bind, target, said);
    uint32_t applied = target_owner_applied(solver, said, owner, type_params);
    uint32_t value = applied != NONE ? applied : instantiate_type(solver, said, type_params, 0);
    note_hidden_by(solver, value, target);
    keep_callee_parameters(solver, type_params, type_params->count);
    return value;
}

static uint32_t signature_function_type(
    Solver *solver,
    uint32_t target,
    MsfSemaTy said,
    uint32_t base,
    TypeParamMap *type_params,
    const MsfSemaParam *params,
    uint32_t nparams
) {
    U32Buf parts = { 0 };
    if (!u32_buf_reserve(&parts, nparams + 1, &solver->out_of_memory)) {
        return solver->error_type;
    }
    uint32_t *part_items = u32_buf_data(&parts);
    for (uint32_t i = 0; i < nparams; i++) {
        MsfSemaTy parameter = params[i].type;
        if (params[i].flags & MSF_SEMA_PARAM_COLLECTED) {
            parameter.guess = false;
        }
        part_items[i] = instantiate_type(solver, parameter, type_params, 0);
    }
    part_items[nparams] = target_call_result(solver, said, base, type_params);
    note_hidden_by(solver, part_items[nparams], target);

    mark_pack_parameters(solver, target, type_params);
    uint32_t shape = signature_shape(solver->bind, params, nparams);
    uint32_t fn = make_type(
        solver, TYPE_FUNCTION, shape == MSF_SEMA_NO_NAME ? 0 : shape, part_items, nparams + 1
    );
    u32_buf_free(&parts);
    mark_parameter_words(solver, fn, params, nparams);
    declared_effects(solver, target, fn);
    declared_thrown(solver, target, fn, type_params);
    return fn;
}


/* ============================================================================
 * CANDIDATE SAME-TYPE REQUIREMENTS AND PATTERN CASE CONTEXT
 * ============================================================================ */

static void require_equates(
    Solver *solver, const MsfSemaEquate *equates, uint32_t nequates, TypeParamMap *type_params
) {
    for (uint32_t i = 0; i < nequates; i++) {
        require_equal(
            solver, instantiate_part(solver, equates[i].left, type_params, 0),
            instantiate_part(solver, equates[i].right, type_params, 0)
        );
    }
}

static bool side_mentions_own_parameter(
    Solver *solver, MsfSemaTy side, const TypeParamMap *type_params, int depth
) {
    if (depth > 8) {
        return false;
    }
    if ((side.kind == MSF_SEMA_TY_GENERIC_PARAM || side.kind == MSF_SEMA_TY_NOMINAL) &&
        !side.nargs && !side.top && declared_by_candidate(solver, type_params, side.name)) {
        return true;
    }
    for (uint32_t i = 0; i < side.nargs; i++) {
        if (side_mentions_own_parameter(
                solver, solver->bind->out->tyargs[side.args + i], type_params, depth + 1
            )) {
            return true;
        }
    }
    return false;
}

static void require_candidate_equates(
    Solver *solver,
    uint32_t target,
    bool call,
    bool on_value,
    bool through_type,
    TypeParamMap *type_params
) {
    Bind *bind = solver->bind;
    EquateBuf equates = { 0 };
    uint32_t nequates = solver->guessing || !call ? 0 : target_own_equates(bind, target, &equates);
    if (!on_value) {
        require_equates(solver, equate_buf_cdata(&equates), nequates, type_params);
    } else {
        const MsfSemaEquate *items = equate_buf_cdata(&equates);
        for (uint32_t i = 0; i < nequates; i++) {
            if (side_mentions_own_parameter(solver, items[i].left, type_params, 0) ||
                side_mentions_own_parameter(solver, items[i].right, type_params, 0)) {
                require_equates(solver, &items[i], 1, type_params);
            }
        }
    }

    nequates = solver->guessing || !call || !through_type
                   ? 0
                   : target_equates(bind, target, &equates);
    require_equates(solver, equate_buf_cdata(&equates), nequates, type_params);
    equate_buf_free(&equates);
}

static bool unapplied_case_pattern(Bind *bind, uint32_t target, uint32_t at) {
    MsfSemaFacts facts;
    if (at == NONE || bind->rules->exhaustive.element < 0 ||
        !facts_of_target(bind, target, &facts) ||
        !msf_sema_facts_has(facts, (unsigned)bind->rules->exhaustive.element)) {
        return false;
    }

    for (uint32_t child = at, up = bind->parent[at], depth = 0; up != UINT32_MAX && depth < 16;
         depth++, child = up, up = bind->parent[up]) {
        const MsfParserNode *up_node = node(bind, up);
        if (up_node->kind == MSF_PARSER_LEAF) {
            return false;
        }
        for (int32_t r = msf_sema_chain_first(&bind->rules->by_expects, up_node->kind); r >= 0;
             r = bind->rules->by_expects.next[r]) {
            const MsfSemaExpects *expects = &bind->rules->expects[r];
            if (expects->nmatch) {
                return expects->kids || (expects->where && node(bind, child)->field == expects->where);
            }
        }
        if (node_has_kind_flag(bind, up_node->kind, MSF_SEMA_NK_CONTEXTUAL) ||
            tuple_rule(bind, up_node->kind) != NULL) {
            continue;
        }
        if (node_has_kind_flag(bind, up_node->kind, MSF_SEMA_NK_BINDING_MATCHED) &&
            only_kid(bind, up_node) == child) {
            continue;
        }
        if (node_has_kind_flag(bind, up_node->kind, MSF_SEMA_NK_CHAIN) && up_node->nkids >= 2) {
            if (child == kid(bind, up_node, 0)) {
                bool all_chain = true;
                for (uint32_t k = 1; k < up_node->nkids && all_chain; k++) {
                    const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, up_node, k))->kind);
                    all_chain = step && step->how == MSF_SEMA_STEP_CHAIN;
                }
                if (all_chain) {
                    continue;
                }
            } else {
                const MsfSemaStep *child_step = step_rule(bind, node(bind, child)->kind);
                if (child_step && child_step->how == MSF_SEMA_STEP_MEMBER) {
                    continue;
                }
                if (up_node->nkids == 2 && child == kid(bind, up_node, 1) && child_step &&
                    child_step->how == MSF_SEMA_STEP_CALL &&
                    node_has_kind_flag(
                        bind, node(bind, kid(bind, up_node, 0))->kind, MSF_SEMA_NK_CONTEXTUAL
                    )) {
                    continue;
                }
            }
            return false;
        }
        const MsfSemaStep *up_step = step_rule(bind, up_node->kind);
        if (up_step && up_step->how == MSF_SEMA_STEP_CALL) {
            continue;
        }
        const MsfSemaCall *call_rule =
            bind->parent[up] != UINT32_MAX ? call_rule_of(bind, node(bind, bind->parent[up])->kind)
                                           : NULL;
        if (call_rule && call_rule->arg == (int16_t)up_node->kind) {
            continue;
        }
        return false;
    }
    return false;
}


/* ============================================================================
 * PUBLIC ENTRY: `target_type`
 * ============================================================================ */

uint32_t target_type(
    Solver *solver,
    uint32_t target,
    uint32_t base,
    bool call,
    uint32_t at,
    ParamBuf *params
) {
    Bind *bind = solver->bind;
    solver->ncallee = 0;
    ParamBuf local_params = { 0 };
    ParamBuf *pbuf = params ? params : &local_params;
    param_buf_clear(pbuf);

    bool through_type =
        base != NONE && solver->types[follow_bindings(solver, base)].kind == TYPE_METATYPE;
    bool on_value = base != NONE && !through_type;
    base = target_callee_base(solver, base);
    TypeParamMap type_params = target_callee_map(solver, base, target);
    type_params.at = opt_from(at);
    target_hide_own_parameters(solver, target, &type_params);

    uint32_t twin = call || target == MSF_SEMA_OUTSIDE ? NONE : twin_type(solver, target, &type_params);
    if (twin != NONE) {
        keep_callee_parameters(solver, &type_params, type_params.count);
        type_param_map_free(&type_params);
        param_buf_free(&local_params);
        return twin;
    }

    MsfSemaTy said = ty_of_target(bind, solver->chains, target, 1);
    uint32_t generic_name;
    if (msf_sema_is_place(target) && generic_target(bind, target) && at != NONE &&
        name_leaf(bind, at, &generic_name)) {
        uint32_t bound =
            (said.kind == MSF_SEMA_TY_NOMINAL || said.kind == MSF_SEMA_TY_EXISTENTIAL) &&
                    !said.calls && said.name != generic_name
                ? said.name
                : (said.kind == MSF_SEMA_TY_GENERIC_PARAM ? said.bound : MSF_SEMA_NO_NAME);
        said = ty_wrap_metatype(bind, ty_generic_param(generic_name, bound), MSF_SEMA_METATYPE_TYPE);
    }
    said.calls = false;
    bool implicit = call && implicit_init_target(solver, target, base);
    if (implicit) {
        said = ty_generic_param(self_name(bind), MSF_SEMA_NO_NAME);
    } else if (call && through_type && base != NONE && target != MSF_SEMA_OUTSIDE) {
        uint32_t dyn_cls = dynamic_self_class(solver, base);
        MsfSemaTy inner = said;
        bool is_opt = inner.kind == MSF_SEMA_TY_OPTIONAL && inner.nargs == 1;
        if (is_opt) {
            inner = bind->out->tyargs[inner.args];
        }
        if (dyn_cls != MSF_SEMA_NO_NAME && inner.kind == MSF_SEMA_TY_NOMINAL && !inner.nargs &&
            inner.name == dyn_cls) {
            uint32_t tname = MSF_SEMA_NO_NAME;
            if (!msf_sema_is_place(target)) {
                tname = bind->out->decls[target].name;
            } else {
                const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
                const MsfModule *module = bind->universe[from->module];
                if (from->from != FROM_MODULE) {
                    tname = msf_names_add_from(
                        bind->names, &module->names,
                        module_decl_at(module, from->from, from->index)->name
                    );
                }
            }
            if (tname != MSF_SEMA_NO_NAME && init_name(bind, tname)) {
                MsfSemaTy self_ty = ty_generic_param(self_name(bind), MSF_SEMA_NO_NAME);
                said = is_opt ? ty_wrap_optional(bind, self_ty, said.iuo, said.explicit_optional)
                              : self_ty;
            }
        }
    }
    bool signature = implicit ? implicit_init(bind, solver->types[base].name, pbuf) == 1
                              : target_signature(bind, target, pbuf);
    if (signature && !call && !implicit && unapplied_case_pattern(bind, target, at)) {
        signature = false;
    }

    if (!signature && msf_sema_ty_is_function(said) && said.nargs && call) {
        uint32_t result = function_value_type(solver, target, said, &type_params, pbuf);
        type_param_map_free(&type_params);
        param_buf_free(&local_params);
        return result;
    }

    uint32_t owner = target_owner_name(bind, target);
    bool generic = owner != MSF_SEMA_NO_NAME && params_of(bind, owner, NULL) > 0;
    if (!signature && solved_here(solver, target) && !generic) {
        uint32_t result = file_value_type(solver, target, call, pbuf);
        type_param_map_free(&type_params);
        param_buf_free(&local_params);
        return result;
    }
    MsfSemaTy solved;
    if (!signature && solved_here(solver, target) &&
        export_type(solver, decl_type(solver, target, 1), &solved, 0)) {
        uint32_t result = instantiate_type(solver, solved, &type_params, 0);
        type_param_map_free(&type_params);
        param_buf_free(&local_params);
        return result;
    }
    if (!signature) {
        uint32_t result = candidate_value_type(solver, target, said, owner, &type_params);
        type_param_map_free(&type_params);
        param_buf_free(&local_params);
        return result;
    }

    const MsfSemaParam *param_items = param_buf_cdata(pbuf);
    uint32_t fn = signature_function_type(
        solver, target, said, base, &type_params, param_items, pbuf->count
    );
    require_candidate_equates(solver, target, call, on_value, through_type, &type_params);

    uint32_t named = type_params.count;
    if (!implicit) {
        target_add_unnamed_own_parameters(solver, target, &type_params, param_items, pbuf->count);
    }
    keep_callee_parameters(solver, &type_params, named);
    type_param_map_free(&type_params);
    param_buf_free(&local_params);
    return through_type && !call ? curried_through_type(solver, target, base, fn) : fn;
}
