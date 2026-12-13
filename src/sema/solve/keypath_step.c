/*
 * keypath_step.c
 *
 * Key-path capability resolution, rootless place diagnostics, method/unsettable
 * member diagnostics, and constraint stepping for `CONSTRAINT_KEYPATH`
 * (`keypath_step`) and `CONSTRAINT_KEYPATH_USE` (`keypath_application`,
 * `keypath_use_step`).
 */

#include "keypath_internal.h"
#include "step_internal.h"


/* ============================================================================
 * CAPABILITY KIND BY CHOSEN MEMBERS AND PLACE
 * ============================================================================ */

static int limited_by_place(Solver *solver, const Constraint *keypath, int kind) {
    Bind *bind = solver->bind;
    const MsfSemaKeyPath *rule = &bind->rules->keypath;
    uint32_t place = keypath_expected_place(solver, keypath);

    if (place == NONE) {
        return kind;
    }

    if (solver->types[place].kind == TYPE_FUNCTION) {
        return rule->function ? PATH_READ_ONLY : kind;
    }

    if (solver->types[place].kind != TYPE_NOMINAL) {
        return kind;
    }

    bool read_only = solver->types[place].name == keypath_type_name(bind, PATH_READ_ONLY) ||
                     spelled_name(bind, solver->types[place].name, rule->erased);

    return read_only ? PATH_READ_ONLY : kind;
}

static uint32_t part_base(const Solver *solver, const Constraint *keypath, uint32_t i) {
    assert(keypath->kind == CONSTRAINT_KEYPATH);
    return i ? solver->call_args[keypath->as.keypath.parts + i - 1].t : keypath->as.keypath.root;
}

static bool part_without_declaration(Solver *solver, const Constraint *keypath, uint32_t i) {
    Bind *bind = solver->bind;
    uint32_t base = part_base(solver, keypath, i);
    uint32_t part = solver->call_args[keypath->as.keypath.parts + i].node;
    const MsfSemaStep *step = keypath_part_step_rule(bind, part);

    return solver->types[follow_bindings(solver, base)].kind == TYPE_TUPLE ||
           (step && step->how != MSF_SEMA_STEP_SUBSCRIPT) ||
           (!step && keypath_itself_leaf(bind, part));
}

static bool part_chains(Solver *solver, const Constraint *keypath, uint32_t i) {
    const MsfSemaStep *step =
        keypath_part_step_rule(solver->bind, solver->call_args[keypath->as.keypath.parts + i].node);

    return step && step->how == MSF_SEMA_STEP_CHAIN;
}

static bool members_kind(Solver *solver, const Constraint *keypath, int *kind) {
    Bind *bind = solver->bind;
    const MsfSemaKeyPath *rule = &bind->rules->keypath;
    const ConstraintArg *members = solver->call_args + keypath->as.keypath.parts;

    *kind = PATH_WRITABLE;
    for (uint32_t i = 0; i < keypath->as.keypath.nparts; i++) {
        MsfSemaFacts facts;

        if (part_chains(solver, keypath, i)) {
            *kind = PATH_READ_ONLY;
            return true;
        }

        if (part_without_declaration(solver, keypath, i)) {
            continue;
        }

        if (!keypath_member_facts(solver, members[i].node, &facts) ||
            !msf_sema_facts_some(facts, rule->members)) {
            return false;
        }

        if (!keypath_member_writable(rule, facts)) {
            *kind = PATH_READ_ONLY;
        } else if (keypath_through_reference(solver, part_base(solver, keypath, i))) {
            *kind = PATH_REFERENCE;
        }
    }

    return true;
}

static bool take_root_from_place(Solver *solver, const Constraint *keypath) {
    uint32_t root = keypath_root_of_place(solver, keypath);

    if (root != NONE) {
        unify(solver, keypath->as.keypath.root, root, 0);
    }

    return solver->types[follow_bindings(solver, keypath->as.keypath.root)].kind != TYPE_VARIABLE;
}

static void report_other_arguments(Solver *solver, const Constraint *keypath, uint32_t made) {
    uint32_t place = follow_bindings(solver, keypath->as.keypath.result);

    if (solver->types[place].kind == TYPE_NOMINAL &&
        solver->types[place].name == solver->types[made].name &&
        converts_to(solver, made, place, -1, 0) == 0) {
        report(solver, -1, keypath->node, made, place);
    }
}


/* ============================================================================
 * ROOTLESS PLACE AND ARITY DIAGNOSTICS
 * ============================================================================ */

static bool variable_awaited(Solver *solver, uint32_t variable) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *other = &solver->constraints[i];

        if (other->done || other->kind == CONSTRAINT_KEYPATH ||
            (other->kind == CONSTRAINT_CONVERT &&
             keypath_pending(solver, other->as.convert.have))) {
            continue;
        }

        uint32_t types[3];
        uint32_t ntypes = constraint_direct_types(other, types);
        for (uint32_t k = 0; k < ntypes; k++) {
            if (mentions(solver, types[k], variable, 0)) {
                return true;
            }
        }

        uint32_t args_at = NONE;
        uint32_t nargs = constraint_call_args(other, &args_at);
        for (uint32_t k = 0; k < nargs && args_at != NONE; k++) {
            if (mentions(solver, solver->call_args[args_at + k].t, variable, 0)) {
                return true;
            }
        }
    }

    return false;
}

static bool tells_place(Solver *solver, const Constraint *other, uint32_t path_type) {
    if (other->kind == CONSTRAINT_CONVERT &&
        follow_bindings(solver, other->as.convert.have) == path_type &&
        follow_bindings(solver, other->as.convert.want) != path_type &&
        solver->types[follow_bindings(solver, other->as.convert.want)].kind == TYPE_VARIABLE) {
        return variable_awaited(solver, other->as.convert.want);
    }

    return true;
}

static bool without_place(Solver *solver, const Constraint *keypath) {
    uint32_t path_type = follow_bindings(solver, keypath->as.keypath.result);

    if (type_is_awaited(solver, &solver->types[path_type])) {
        return true;
    }

    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *other = &solver->constraints[i];

        if (other->kind == CONSTRAINT_KEYPATH) {
            continue;
        }

        uint32_t types[3];
        uint32_t ntypes = constraint_direct_types(other, types);
        bool matches_direct = false;
        for (uint32_t k = 0; k < ntypes && !matches_direct; k++) {
            matches_direct = follow_bindings(solver, types[k]) == path_type;
        }
        if (matches_direct) {
            if (tells_place(solver, other, path_type)) {
                return false;
            }

            continue;
        }

        if (other->kind == CONSTRAINT_CHOICE || other->kind == CONSTRAINT_APPLY ||
            other->kind == CONSTRAINT_OPERATOR) {
            uint32_t args_at = NONE;
            uint32_t nargs = constraint_call_args(other, &args_at);
            for (uint32_t k = 0; k < nargs && args_at != NONE; k++) {
                if (follow_bindings(solver, solver->call_args[args_at + k].t) == path_type) {
                    return false;
                }
            }
        }
    }

    return true;
}

static bool function_of_other_arity(Solver *solver, uint32_t place) {
    const SolverType *type = &solver->types[place];

    return solver->bind->rules->keypath.function && type->kind == TYPE_FUNCTION &&
           type->nargs != ONE_PARAMETER_FUNCTION_ARGUMENTS;
}

static void report_at(Solver *solver, int32_t diag, uint32_t at_node, uint32_t name, uint32_t other) {
    Bind *bind = solver->bind;

    if (diag < 0 || !bind->members_closed) {
        return;
    }

    add_diagnostic(
        bind,
        (MsfSemaDiag){ (uint32_t)diag, node(bind, at_node)->first, name, other, MSF_SEMA_NO_NAME }
    );
}

static void report_other_arity(Solver *solver, const Constraint *keypath, uint32_t place) {
    Bind *bind = solver->bind;

    if (place == NONE || !function_of_other_arity(solver, place)) {
        return;
    }

    MsfSemaTy function;
    uint32_t spelled =
        export_type(solver, place, &function, 0) ? ty_spelled(bind, function, true) : MSF_SEMA_NO_NAME;

    if (spelled != MSF_SEMA_NO_NAME) {
        report_at(solver, bind->rules->keypath.function_arity, keypath->node, spelled, MSF_SEMA_NO_NAME);
    }
}

static int32_t conversion_rule(Solver *solver, const Constraint *keypath) {
    uint32_t path_type = follow_bindings(solver, keypath->as.keypath.result);

    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        if (solver->constraints[i].kind == CONSTRAINT_CONVERT &&
            follow_bindings(solver, solver->constraints[i].as.convert.have) == path_type) {
            return con_rule(solver, &solver->constraints[i]);
        }
    }

    return -1;
}

static int32_t rootless_diag(Solver *solver, const Constraint *keypath) {
    Bind *bind = solver->bind;
    const MsfSemaKeyPath *rule = &bind->rules->keypath;

    if (without_place(solver, keypath)) {
        return rule->rootless;
    }

    uint32_t place = keypath_expected_place(solver, keypath);

    if (place == NONE ||
        (solver->types[place].kind != TYPE_NOMINAL &&
         solver->types[place].kind != TYPE_EXISTENTIAL &&
         !function_of_other_arity(solver, place)) ||
        keypath_root_of_place(solver, keypath) != NONE) {
        return -1;
    }

    uint32_t written = follow_bindings(
        solver,
        opt_get(type_expect(solver, &solver->types[follow_bindings(solver, keypath->as.keypath.result)]))
    );
    bool erased = solver->types[written].kind == TYPE_NOMINAL &&
                  spelled_name(bind, solver->types[written].name, rule->erased);
    int32_t converts = erased ? conversion_rule(solver, keypath) : -1;

    return converts >= 0 && rule->rootless_erased >= 0 &&
                   selects(bind, rule->rootless_in, bind->rules->converts[converts].node)
               ? rule->rootless_erased
               : rule->rootless;
}

static void report_rootless(Solver *solver, const Constraint *keypath) {
    report_at(solver, rootless_diag(solver, keypath), keypath->node, MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME);
}


/* ============================================================================
 * ROOT FINALIZATION AND METHOD / UNSETTABLE MEMBER DIAGNOSTICS
 * ============================================================================ */

static uint32_t applied_to(Solver *solver, const Constraint *keypath) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        if (solver->constraints[i].kind == CONSTRAINT_KEYPATH_USE &&
            follow_bindings(solver, solver->constraints[i].as.keypath_use.path) ==
                follow_bindings(solver, keypath->as.keypath.result)) {
            return solver->constraints[i].as.keypath_use.base;
        }
    }

    return NONE;
}

static uint32_t made_root(Solver *solver, const Constraint *keypath) {
    uint32_t root = follow_bindings(solver, keypath->as.keypath.root);
    const SolverType *type = &solver->types[root];

    if (type->kind != TYPE_DYNAMIC_SELF || type->as.dyn_self.bound == MSF_SEMA_NO_NAME ||
        !dynamic_self(solver->bind, type->as.dyn_self.bound)) {
        return root;
    }

    uint32_t class_bound = type->as.dyn_self.bound;
    uint32_t placed = keypath_root_of_place(solver, keypath);

    if (placed == NONE) {
        placed = applied_to(solver, keypath);
    }

    placed = placed == NONE ? NONE : follow_bindings(solver, placed);
    return placed != NONE && solver->types[placed].kind == TYPE_NOMINAL &&
                   solver->types[placed].name == class_bound
               ? placed
               : root;
}

static uint32_t method_name(Solver *solver, uint32_t leaf) {
    Bind *bind = solver->bind;
    uint32_t target, base;
    ParamBuf params = { 0 };

    if (!keypath_chosen_target(solver, leaf, &target) || target == MSF_SEMA_OUTSIDE ||
        !member_name_leaf(bind, leaf, &base) || !target_signature(bind, target, &params)) {
        param_buf_free(&params);
        return MSF_SEMA_NO_NAME;
    }

    U32Buf labels = { 0 };
    if (!u32_buf_reserve(&labels, params.count, &bind->out->out_of_memory)) {
        param_buf_free(&params);
        return MSF_SEMA_NO_NAME;
    }
    const MsfSemaParam *param_items = param_buf_cdata(&params);
    uint32_t *label_items = u32_buf_data(&labels);
    for (uint32_t i = 0; i < params.count; i++) {
        label_items[i] = param_items[i].label;
    }

    uint32_t result = compound_name(bind, bind->names, base, label_items, params.count);
    u32_buf_free(&labels);
    param_buf_free(&params);
    return result;
}

static uint32_t first_method_member(Solver *solver, const Constraint *keypath) {
    const MsfSemaKeyPath *rule = &solver->bind->rules->keypath;

    for (uint32_t i = 0; i < keypath->as.keypath.nparts; i++) {
        uint32_t leaf = solver->call_args[keypath->as.keypath.parts + i].node;
        MsfSemaFacts facts;

        if (part_without_declaration(solver, keypath, i) ||
            !keypath_member_facts(solver, leaf, &facts) ||
            !msf_sema_facts_some(facts, rule->methods)) {
            continue;
        }

        return i;
    }

    return NONE;
}

static void report_method_member(Solver *solver, const Constraint *keypath) {
    const MsfSemaKeyPath *rule = &solver->bind->rules->keypath;
    uint32_t i = first_method_member(solver, keypath);

    if (i == NONE) {
        return;
    }

    uint32_t leaf = solver->call_args[keypath->as.keypath.parts + i].node;
    uint32_t name = method_name(solver, leaf);

    if (name != MSF_SEMA_NO_NAME) {
        report_at(
            solver, keypath_of_dynamic_member(keypath) ? rule->method_dynamic : rule->method, leaf,
            name, MSF_SEMA_NO_NAME
        );
    }
}

static bool report_unreferenced_member(Solver *solver, const Constraint *keypath) {
    Bind *bind = solver->bind;
    const MsfSemaKeyPath *rule = &bind->rules->keypath;
    const ConstraintArg *members = solver->call_args + keypath->as.keypath.parts;

    for (uint32_t i = 0; i < keypath->as.keypath.nparts; i++) {
        uint32_t base = part_base(solver, keypath, i), name;
        MsfSemaTy base_ty;

        if (part_without_declaration(solver, keypath, i) || keypath_through_reference(solver, base) ||
            !member_name_leaf(bind, members[i].node, &name) ||
            !export_type(solver, base, &base_ty, 0)) {
            continue;
        }

        uint32_t base_text = ty_spelled(bind, base_ty, true);
        if (base_text != MSF_SEMA_NO_NAME) {
            report_at(solver, rule->unsettable_reference, members[i].node, name, base_text);
        }

        return true;
    }

    return false;
}

static bool report_unsettable_member(Solver *solver, const Constraint *keypath, uint32_t place) {
    Bind *bind = solver->bind;
    const MsfSemaKeyPath *rule = &bind->rules->keypath;
    const ConstraintArg *members = solver->call_args + keypath->as.keypath.parts;
    int wanted = key_path_kind(bind, solver->types[place].name), kind;

    if (!keypath_of_dynamic_member(keypath) || wanted <= PATH_READ_ONLY ||
        solver->types[follow_bindings(solver, keypath->as.keypath.result)].guessed ||
        !members_kind(solver, keypath, &kind) || kind >= wanted) {
        return false;
    }

    for (uint32_t i = 0; i < keypath->as.keypath.nparts; i++) {
        MsfSemaFacts facts;
        uint32_t name;

        if (part_without_declaration(solver, keypath, i) ||
            !keypath_member_facts(solver, members[i].node, &facts) ||
            keypath_member_writable(rule, facts) ||
            !member_name_leaf(bind, members[i].node, &name)) {
            continue;
        }

        bool variable = msf_sema_facts_all(facts, rule->writable);
        report_at(
            solver, variable ? rule->unsettable_getonly : rule->unsettable_constant, members[i].node,
            name, MSF_SEMA_NO_NAME
        );
        return true;
    }

    return wanted == PATH_REFERENCE && kind == PATH_WRITABLE &&
           report_unreferenced_member(solver, keypath);
}


/* ============================================================================
 * CONSTRAINT STEPPING (`CONSTRAINT_KEYPATH` AND `CONSTRAINT_KEYPATH_USE`)
 * ============================================================================ */

static StepResult fail(Solver *solver, uint32_t result, StepOutcome outcome) {
    result_not_known(solver, result);
    return step_done(outcome);
}

static StepResult wait_or_fail(Solver *solver, uint32_t result, bool force, StepOutcome outcome) {
    return force ? fail(solver, result, outcome) : step_wait();
}

static bool member_none_has(Solver *solver, const Constraint *keypath) {
    const ConstraintArg *members = solver->call_args + keypath->as.keypath.parts;

    for (uint32_t i = 0; i < keypath->as.keypath.nparts; i++) {
        if (solver->types[follow_bindings(solver, members[i].t)].kind == TYPE_ERROR) {
            return true;
        }
    }

    return false;
}

static bool member_not_chosen(Solver *solver, const Constraint *keypath) {
    const ConstraintArg *members = solver->call_args + keypath->as.keypath.parts;

    for (uint32_t i = 0; i < keypath->as.keypath.nparts; i++) {
        if (!part_without_declaration(solver, keypath, i) && !solver->recorded[members[i].node]) {
            return true;
        }
    }

    return false;
}

StepResult keypath_step(Solver *solver, const Constraint *keypath, bool force) {
    assert(keypath->kind == CONSTRAINT_KEYPATH);
    Bind *bind = solver->bind;
    bool dynamic = keypath_of_dynamic_member(keypath);
    uint32_t result = keypath->as.keypath.result;

    if (solver->types[follow_bindings(solver, keypath->as.keypath.root)].kind == TYPE_VARIABLE &&
        !take_root_from_place(solver, keypath)) {
        if (force) {
            report_rootless(solver, keypath);
            report_other_arity(solver, keypath, keypath_expected_place(solver, keypath));
        }

        return wait_or_fail(solver, result, force, OUTCOME_UNSATISFIED);
    }

    if (member_none_has(solver, keypath)) {
        return fail(solver, result, OUTCOME_UNSATISFIED);
    }

    if (member_not_chosen(solver, keypath)) {
        return wait_or_fail(solver, result, force, OUTCOME_UNKNOWN);
    }

    if (dynamic && !force &&
        !opt_has(node_opt_get(
            &solver->dynamic_target, solver->call_args[keypath->as.keypath.parts].node
        ))) {
        return step_wait();
    }

    int kind = PATH_READ_ONLY;
    bool method = first_method_member(solver, keypath) != NONE;

    if (!method && !dynamic && !members_kind(solver, keypath, &kind)) {
        return fail(solver, result, OUTCOME_UNSATISFIED);
    }

    const SolverType *value = &solver->types[follow_bindings(solver, keypath->as.keypath.value)];
    if (value->kind == TYPE_VARIABLE && (solver->vars[value->as.var.info].awaited || opt_has(solver->vars[value->as.var.info].lit_of)) &&
        !force) {
        return step_wait();
    }

    if (!opt_has(type_expect(solver, &solver->types[follow_bindings(solver, result)])) && !force) {
        return step_wait();
    }

    uint32_t place = keypath_expected_place(solver, keypath);

    if (!dynamic && place != NONE && function_of_other_arity(solver, place)) {
        report_other_arity(solver, keypath, place);
        return fail(solver, result, OUTCOME_UNSATISFIED);
    }

    bool made_by_place = dynamic && place != NONE && solver->types[place].kind == TYPE_NOMINAL &&
                         key_path_name(bind, solver->types[place].name);

    if (method) {
        report_method_member(solver, keypath);

        if (dynamic) {
            return fail(solver, result, OUTCOME_UNSATISFIED);
        }
    } else if (made_by_place && report_unsettable_member(solver, keypath, place)) {
        return fail(solver, result, OUTCOME_UNSATISFIED);
    }

    if (!dynamic) {
        kind = limited_by_place(solver, keypath, kind);
    }

    uint32_t args[KEY_PATH_ARGUMENTS] = { made_root(solver, keypath), keypath->as.keypath.value };
    uint32_t made = make_type(
        solver, TYPE_NOMINAL,
        made_by_place ? solver->types[place].name : keypath_type_name(bind, (uint32_t)kind), args,
        KEY_PATH_ARGUMENTS
    );

    MatchResult unified = unify_checked(solver, result, made, 0);
    if (unified == MATCH_LIMIT) {
        note_limit_at_node(solver->bind, keypath->node);
        return step_done(OUTCOME_LIMIT);
    }
    if (unified == MATCH_FAIL) {
        report_other_arguments(solver, keypath, made);
    }

    return step_done(unified == MATCH_OK && !method ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}

uint32_t keypath_application(
    Solver *solver, uint32_t on, uint32_t args, uint32_t nargs, uint32_t subscript_id
) {
    Bind *bind = solver->bind;
    const MsfSemaKeyPath *rule = &bind->rules->keypath;
    uint32_t label = nargs == 1 ? solver->call_args[args].label : MSF_SEMA_NO_NAME;

    if (rule->node < 0 || label == MSF_SEMA_NO_NAME || label == MSF_SEMA_ANY_LABEL ||
        !spelled_in(bind, rule->applied, label)) {
        return NONE;
    }

    uint32_t value = new_variable(solver);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_KEYPATH_USE,
                              .node = subscript_id,
                              .as.keypath_use = { .path = solver->call_args[args].t,
                                                  .base = on,
                                                  .result = value } }
    );
    return value;
}

static void root_rootless_path(Solver *solver, uint32_t given, uint32_t root) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *path = &solver->constraints[i];

        if (path->kind == CONSTRAINT_KEYPATH && !path->done &&
            follow_bindings(solver, path->as.keypath.result) == given &&
            solver->types[follow_bindings(solver, path->as.keypath.root)].kind == TYPE_VARIABLE) {
            unify(solver, path->as.keypath.root, root, 0);
        }
    }
}

StepResult keypath_use_step(Solver *solver, const Constraint *use, bool force) {
    assert(use->kind == CONSTRAINT_KEYPATH_USE);
    Bind *bind = solver->bind;
    const MsfSemaKeyPath *rule = &bind->rules->keypath;
    uint32_t given = follow_bindings(solver, use->as.keypath_use.path);

    if (solver->types[given].kind == TYPE_VARIABLE && !force) {
        root_rootless_path(solver, given, use->as.keypath_use.base);
        return step_wait();
    }

    const SolverType *type = &solver->types[given];
    bool known = type->kind == TYPE_NOMINAL && type->nargs == KEY_PATH_ARGUMENTS &&
                 key_path_name(bind, type->name) && !spelled_name(bind, type->name, rule->erased);

    if (!known) {
        StepOutcome outcome = type->kind == TYPE_VARIABLE || type->kind == TYPE_ERROR
                                  ? OUTCOME_UNKNOWN
                                  : OUTCOME_UNSATISFIED;
        return fail(solver, use->as.keypath_use.result, outcome);
    }

    MatchResult unified =
        unify_checked(solver, use->as.keypath_use.result, type_arg(solver, given, KEY_PATH_VALUE), 0);
    if (unified == MATCH_LIMIT) {
        note_limit_at_node(solver->bind, use->node);
        return step_done(OUTCOME_LIMIT);
    }
    return step_done(unified == MATCH_OK ? OUTCOME_OK : OUTCOME_UNSATISFIED);
}
