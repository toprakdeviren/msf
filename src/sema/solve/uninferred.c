/*
 * uninferred.c
 *
 * A call's type parameter that nothing infers (`let a = f()` of `f<T>() -> T`), reported by the
 * spec's `converts … uninferred` rule (in the spec's words: a parameter nothing tells).
 *
 * The work is done at three times of the solve:
 *
 *   - note_found, when a call's candidate is chosen (step.c choice_step): the type parameters its
 *     type left to the call (new variables of its map) that its result has, or that its signature
 *     never names, are kept in Solver.found. They are read from the callee register
 *     (Solver.callee_*) that the chosen candidate's target_type has just filled.
 *   - ripen_uninferred, when only the uses of declarations' values are left in a component
 *     (step.c, the last forcing phase): each parameter kept is checked once, while the
 *     component's own constraints are the ones seen, and marked `ripe` when nothing infers it.
 *   - report_uninferred, once all is solved (solve.c): a parameter found ripe, or one that
 *     nothing infers now, is reported once per call and parameter.
 *
 * A parameter is reported when its variable is still unbound, the call's arguments are known, no
 * constraint but the call's own has it, and the value of a declaration with no written type has
 * it (unless its signature never names it): nothing else could infer it. Not every variable left
 * unknown is reported: the solver leaves some for what it does not model, and a place it does not
 * know of (a default value, an annotated binding) infers them.
 *
 * The file owns Solver.found and its flags (checked, ripe, told). The rule's node kind, its
 * `unless` fact, `contested` and its diagnostic are the spec's; which token the diagnostic is at
 * (report_token) is decided here.
 */
#include "internal.h"


/*
 * How deep the walks of this file go into a type's arguments (`[[T]]?`). Real types stay far
 * below it; it only stops a walk that a cyclic binding would make endless.
 */
enum { TYPE_DEPTH_LIMIT = 8 };


/*
 * Does the type, resolved, have the variable inside it? Past TYPE_DEPTH_LIMIT the answer is no.
 * (choose.c mentions_variable, an occurs check, answers yes there.)
 */
bool mentions(Solver *solver, uint32_t type, uint32_t variable, int depth) {
    type = follow_bindings(solver, type);
    if (type == NONE) {
        return false;
    }
    if (type == variable) {
        return true;
    }
    if (depth > TYPE_DEPTH_LIMIT) {
        return false;
    }
    for (uint32_t i = 0; i < solver->types[type].nargs; i++) {
        if (mentions(solver, type_arg(solver, type, i), variable, depth + 1)) {
            return true;
        }
    }
    return false;
}


/*
 * Is the type known through and through, with no variable, no error and no function anywhere in
 * it? (step.c fully_known allows functions.) Past TYPE_DEPTH_LIMIT: no.
 */
static bool known_without_functions(Solver *solver, uint32_t type, int depth) {
    type = follow_bindings(solver, type);
    const SolverType *resolved = &solver->types[type];
    if (resolved->kind == TYPE_VARIABLE || resolved->kind == TYPE_ERROR ||
        resolved->kind == TYPE_FUNCTION || depth > TYPE_DEPTH_LIMIT) {
        return false;
    }
    for (uint32_t i = 0; i < resolved->nargs; i++) {
        if (!known_without_functions(solver, type_arg(solver, type, i), depth + 1)) {
            return false;
        }
    }
    return true;
}


/*
 * The variable of the callee's type parameter that the dotted parameter name is a member of
 * (`T.B.A`: T's): the first parameter of the callee register whose name, followed by a dot, begins
 * it. NONE when there is none. (It reads the names' text: names are not split into parts yet.)
 */
static uint32_t member_base(Solver *solver, uint32_t name) {
    uint32_t length, base_length;
    const uint8_t *text = msf_names_text(solver->bind->names, name, &length);
    for (uint32_t j = 0; text && j < solver->ncallee; j++) {
        const uint8_t *base = msf_names_text(solver->bind->names, solver->callee[j].name, &base_length);
        if (base && base_length < length && text[base_length] == '.' &&
            same_bytes(text, base_length, base, base_length)) {
            return solver->callee[j].type;
        }
    }
    return NONE;
}


/*
 * Keeps the type parameters a chosen call's candidate left to the call (Solver.found), for
 * report_uninferred: each one of the callee register (Solver.callee_*, as the chosen's
 * target_type has just filled it) whose variable is still unbound and either is in the call's
 * `result` or is never named by the candidate's signature. `choice_index` is the call's
 * constraint, `target` the candidate chosen, `node_id` the call's name (NONE: nothing is kept),
 * `several` whether more than one candidate took the call. The register holds at most 16
 * parameters (TypeParamMap's room); nothing here knows whether a candidate had more.
 */
void note_found(
    Solver *solver,
    uint32_t choice_index,
    uint32_t target,
    uint32_t node_id,
    uint32_t result,
    bool several
) {
    if (node_id == NONE) {
        return;
    }
    for (uint32_t i = 0; i < solver->ncallee; i++) {
        uint32_t variable = follow_bindings(solver, solver->callee[i].type);
        bool unnamed = i >= solver->callee_named;
        if (solver->types[variable].kind != TYPE_VARIABLE ||
            solver->vars[solver->types[variable].as.var.info].pack ||
            (!unnamed && !mentions(solver, result, variable, 0))) {
            continue;
        }
        PUSH(
            solver, solver->found, solver->nfound, solver->found_cap,
            ((CallTypeParameter){ .node = node_id,
                                  .choice = choice_index,
                                  .target = target,
                                  .name = solver->callee[i].name,
                                  .type = variable,
                                  .base = member_base(solver, solver->callee[i].name),
                                  .own = solver->callee[i].own,
                                  .unnamed = unnamed,
                                  .several = several })
        );
    }
}


/* Is the node inside the declaration's value (the node `value`, a declaration's `typed_node`)? */
static bool inside_value(Bind *bind, uint32_t node_id, uint32_t value) {
    return node(bind, node_id)->first >= node(bind, value)->first &&
           node(bind, node_id)->first < node(bind, value)->end;
}


/*
 * Does a constraint other than the call's own (`choice_index`) have the variable, among those of
 * the declaration's value (`value`; NONE: among all)? A constraint of another statement (`let a =
 * f(); print(a)`) does not infer it, as each statement is solved on its own; one with no node of
 * its own (a guess's) is not known to be of another, so it counts. Equalities do not count. The
 * constraints seen are next_solving's: the component being solved, or all of them when none is.
 */
static bool used_elsewhere(Solver *solver, uint32_t choice_index, uint32_t variable, uint32_t value) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *constraint = &solver->constraints[i];
        bool of_value = value == NONE || constraint->node == NONE ||
                        inside_value(solver->bind, constraint->node, value);
        if (i != choice_index && constraint->kind != CONSTRAINT_EQUAL && of_value) {
            uint32_t types[3];
            uint32_t ntypes = constraint_direct_types(constraint, types);
            for (uint32_t k = 0; k < ntypes; k++) {
                if (mentions(solver, types[k], variable, 0)) {
                    return true;
                }
            }
        }
    }
    return false;
}


/*
 * The value (`typed_node`) of the declaration whose type is its value's (`typed … expr`: no
 * written type) that has the call's name leaf in it and whose type has the variable; NONE when
 * there is none.
 */
static uint32_t declared_value(Solver *solver, uint32_t leaf, uint32_t variable) {
    Bind *bind = solver->bind;
    for (size_t d = 0; d < bind->out->ndecls; d++) {
        const MsfDecl *decl = &bind->out->decls[d];
        const MsfSemaTyped *rule = decl->implicit ? NULL : typed_rule(bind, decl);
        if (!rule || rule->how != MSF_SEMA_TYPED_EXPR || decl->typed_node == UINT32_MAX ||
            !opt_has(solver->of_node[decl->typed_node]) || !inside_value(bind, leaf, decl->typed_node)) {
            continue;
        }
        if (mentions(solver, opt_get(solver->of_node[decl->typed_node]), variable, 0)) {
            return decl->typed_node;
        }
    }
    return NONE;
}


/*
 * The chain step the node is in: the node itself, or its ancestor whose parent is a chain (a node
 * of a `chains` kind). When the node is in no chain, its topmost ancestor (whose parent is
 * UINT32_MAX).
 */
static uint32_t chain_step_of(Bind *bind, uint32_t id) {
    uint32_t step_id = id;
    while (bind->parent[step_id] != UINT32_MAX &&
           !node_has_kind_flag(bind, node(bind, bind->parent[step_id])->kind, MSF_SEMA_NK_CHAIN)) {
        step_id = bind->parent[step_id];
    }
    return step_id;
}


/*
 * The node kind of the chain step that uses the name at the leaf: the step after it (`f(1)`: its
 * call), or, when the name ends the chain (`Optional.none`), the step it is in. -1 when the leaf
 * is in no chain.
 */
static int32_t using_step_kind(Bind *bind, uint32_t leaf) {
    int32_t after = next_step_kind(bind, leaf);
    if (after >= 0) {
        return after;
    }
    uint32_t step_id = chain_step_of(bind, leaf);
    return bind->parent[step_id] == UINT32_MAX ? -1 : (int32_t)node(bind, step_id)->kind;
}


/*
 * The `uninferred` rule for the call whose name is at the leaf: the first `converts … uninferred`
 * rule of the node kind of the step that uses it (using_step_kind); NULL when there is none.
 */
static const MsfSemaConverts *uninferred_rule(Bind *bind, uint32_t leaf) {
    int32_t use_kind = using_step_kind(bind, leaf);
    for (int32_t k = msf_sema_chain_first(&bind->rules->by_converts, use_kind); k >= 0;
         k = bind->rules->by_converts.next[k]) {
        if (bind->rules->converts[k].uninferred) {
            return &bind->rules->converts[k];
        }
    }
    return NULL;
}


/*
 * The token the diagnostic of an uninferred parameter is at: the call's name. For a parameter of
 * the type the callee is a member of (not the callee's own, and the callee no initializer:
 * `Foo.make()` of `Foo<T>`), it is where the type is named, the chain's first leaf, when the call
 * is the chain's first step after it.
 */
static uint32_t report_token(Solver *solver, const CallTypeParameter *found) {
    Bind *bind = solver->bind;
    uint32_t step_id = chain_step_of(bind, found->node);
    if (found->own || init_name(bind, constraint_name(&solver->constraints[found->choice])) ||
        bind->parent[step_id] == UINT32_MAX) {
        return node(bind, found->node)->first;
    }
    const MsfParserNode *chain = node(bind, bind->parent[step_id]);
    if (chain->nkids > 1 && kid(bind, chain, 1) == step_id &&
        node(bind, kid(bind, chain, 0))->kind == MSF_PARSER_LEAF) {
        return node(bind, kid(bind, chain, 0))->first;
    }
    return node(bind, found->node)->first;
}


/*
 * Was the same parameter of the same call kept before Solver.found[index] (the call chosen
 * again)?
 */
static bool recorded_before(const Solver *solver, uint32_t index) {
    const CallTypeParameter *found = &solver->found[index];
    for (uint32_t i = 0; i < index; i++) {
        if (solver->found[i].node == found->node && solver->found[i].name == found->name) {
            return true;
        }
    }
    return false;
}


/*
 * Was a parameter of the same call as Solver.found[index] reported before it? (`contested`: a
 * call several candidates take reports its first parameter only.)
 */
static bool call_reported_before(const Solver *solver, uint32_t index) {
    for (uint32_t i = 0; i < index; i++) {
        if (solver->found[i].told && solver->found[i].node == solver->found[index].node) {
            return true;
        }
    }
    return false;
}


/*
 * Does the candidate the call chose have the rule's `unless` fact: the call infers its parameter
 * itself (`type(of:)`'s result)?
 */
static bool
unless_fact_holds(Solver *solver, const CallTypeParameter *found, const MsfSemaConverts *rule) {
    MsfSemaFacts facts;
    return rule->unless >= 0 && facts_of_target(solver->bind, found->target, &facts) &&
           msf_sema_facts_has(facts, rule->unless);
}


/*
 * The rule that says the call's parameter is inferred by nothing, as the constraints are now: its
 * variable unbound, the call's arguments known, the rule's diagnostic there, the candidate
 * without the rule's `unless` fact, and the value of a declaration with no written type the only
 * one to have the variable (any value, for a parameter the signature never names). NULL when it
 * may be inferred. A member of a parameter opened from an existential (`T.B.A` of a T opened from
 * an `any Q`) is erased to what bounds it, not inferred by the call: NULL. The members of the
 * file's modules must all be known (Bind.members_closed); else NULL.
 */
static const MsfSemaConverts *rule_if_uninferred(Solver *solver, const CallTypeParameter *found) {
    Bind *bind = solver->bind;
    const MsfSemaConverts *rule = bind->members_closed ? uninferred_rule(bind, found->node) : NULL;
    const Constraint *choice = &solver->constraints[found->choice];
    uint32_t variable = follow_bindings(solver, found->type);
    bool known = solver->types[variable].kind == TYPE_VARIABLE && rule && rule->diag >= 0;
    uint32_t args_at = NONE;
    uint32_t nargs = constraint_call_args(choice, &args_at);
    for (uint32_t i = 0; known && i < nargs; i++) {
        known = known_without_functions(solver, solver->call_args[args_at + i].t, 0);
    }

    uint32_t base = found->base == NONE ? NONE : follow_bindings(solver, found->base);
    if (base != NONE && solver->types[base].kind == TYPE_NOMINAL &&
        type_is_protocol(bind, solver->types[base].name)) {
        return NULL; /* `T.B.A` of a T opened from an `any Q` (`decomposeQ(q)`): erased to what bounds
                        it, not inferred by the call */
    }

    uint32_t value = known && !found->unnamed ? declared_value(solver, found->node, variable) : NONE;
    if (!known || unless_fact_holds(solver, found, rule) || (!found->unnamed && value == NONE) ||
        used_elsewhere(solver, found->choice, variable, value)) {
        return NULL;
    }
    return rule;
}


/*
 * Checks each parameter kept that is not checked yet, once (CallTypeParameter.checked), while only
 * the uses of declarations' values are left in the component being solved: it is `ripe` when
 * nothing infers it now (rule_if_uninferred). A use of the value infers nothing of it (each
 * statement is solved alone), though it may bind the variable later.
 */
void ripen_uninferred(Solver *solver) {
    for (uint32_t index = 0; index < solver->nfound; index++) {
        CallTypeParameter *found = &solver->found[index];
        if (found->checked) {
            continue;
        }
        found->checked = true;
        found->ripe = rule_if_uninferred(solver, found) != NULL;
    }
}


/*
 * Reports, once all is solved, each parameter kept that was found ripe or that nothing infers now
 * (`converts … uninferred`, its MSF_WHY explanation too): once per call and parameter, and, for a
 * `contested` rule, once per call that several candidates took. A ripe parameter's rule is the one
 * rule_if_uninferred found then, its diagnostic checked there. Sets CallTypeParameter.told.
 */
void report_uninferred(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    for (uint32_t index = 0; index < solver->nfound; index++) {
        CallTypeParameter *found = &solver->found[index];
        const MsfSemaConverts *rule =
            found->ripe ? uninferred_rule(bind, found->node) : rule_if_uninferred(solver, found);
        if (!rule || recorded_before(solver, index) ||
            (rule->contested && found->several && call_reported_before(solver, index))) {
            continue;
        }
        found->told = true;
        said_why(bind, rule->where, rule->nwhere);
        PUSH(
            out, out->diags, out->ndiags, out->diags_cap,
            ((MsfSemaDiag){ .diag = (uint32_t)rule->diag,
                            .token = report_token(solver, found),
                            .name = found->name,
                            .other = MSF_SEMA_NO_NAME,
                            .third = MSF_SEMA_NO_NAME })
        );
    }
}
