/*
 * dynamics.c
 *
 * A member no type declares, looked up through the type's subscript instead (a member step's
 * rule with a `dynamic` clause: `step Member … dynamic`).
 *
 * dynamic_member is asked by the member step (step.c) when `a.b` found no member b. When a's
 * type is declared with the rule's `unless` fact and b is not a name the rule excepts, the member
 * constraint becomes, in place, a choice among the subscripts of a's type: a call with one
 * argument, labeled as the rule says. The argument is
 *
 *   - a key path to the member on the subscript's root (`\.b`, keypath_of_member), when one of
 *     the subscripts takes a key path under that label. The subscripts are first narrowed to
 *     those whose root may have the member (roots_with_member), then to those of the narrowest
 *     key path kind the member's own path is (paths_of_member_kind);
 *   - else a literal of the rule's node kind, the name's text (literal_variable).
 *
 * The member's type is then the chosen subscript's result.
 *
 * To learn a subscript's parameters, its type is made (target_type) and let go after the question
 * (undo_trial). What undo_trial does not cover stays: the last candidate's parameters
 * (Solver.callee_*), and names added to the name table.
 *
 * This file does not choose among the subscripts (choose.c does, when the member step steps the
 * rewritten constraint again), nor report a member that none has (report.c).
 */
#include "internal.h"


/*
 * The values paths_of_member_kind keeps for a candidate besides a key path kind (key_path_kind:
 * 0 read-only, 1 writable, 2 written through a reference).
 */
enum {
    PATH_KIND_UNKNOWN = -1, /* no key path under the label, or its kind or the member's not known */
    PATH_KIND_UNMET = -2 /* its key path is of a kind the member's own path is not */
};


/* The member step rule whose name `leaf` is, when the rule has a `dynamic` clause; NULL: none. */
static const MsfSemaStep *dynamic_rule(Bind *bind, uint32_t leaf) {
    if (leaf == NONE || bind->parent[leaf] == UINT32_MAX) {
        return NULL;
    }
    uint32_t step_node = bind->parent[leaf];
    const MsfSemaStep *rule = keypath_member_rule(bind, step_node);
    if (!rule) {
        rule = step_rule(bind, node(bind, step_node)->kind);
    }
    return rule && rule->how == MSF_SEMA_STEP_MEMBER && rule->dynamic_literal >= 0 && rule->unless >= 0
               ? rule
               : NULL;
}


/*
 * The name subscripts are members by (the first `step … subscript` rule's); MSF_SEMA_NO_NAME: no
 * such rule.
 */
static uint32_t subscript_name(Bind *bind) {
    return vocab_name(bind, bind->rules->vocab_subscript_member);
}


/* The index of the first literal rule of the node kind (`literal String …`); -1: none. */
static int32_t literal_of_node(Bind *bind, int16_t node_kind) {
    return msf_sema_chain_first(&bind->rules->by_literal_node, node_kind);
}


/*
 * The function type a call of the candidate on `base` has (target_type, `at` the member's node),
 * its signature's parameters into params. Run inside a `SolverTrial` that the caller discards.
 */
static uint32_t candidate_function(
    Solver *solver,
    uint32_t target,
    uint32_t base,
    uint32_t at,
    ParamBuf *params
) {
    return follow_bindings(solver, target_type(solver, target, base, true, at, params));
}


/* Is k a parameter both of the candidate's signature (nparams) and of its function type `fn`? */
static bool is_parameter_of(Solver *solver, uint32_t fn, uint32_t nparams, uint32_t k) {
    return solver->types[fn].kind == TYPE_FUNCTION && k < nparams && k + 1 < solver->types[fn].nargs;
}


/*
 * The type of the function's parameter k when it is labeled `label` and is a nominal type (as a
 * key path type is: `KeyPath<Root, Value>`); NULL otherwise.
 */
static const SolverType *labeled_nominal_parameter(
    Solver *solver,
    uint32_t fn,
    const MsfSemaParam *params,
    uint32_t k,
    uint32_t label
) {
    const SolverType *parameter = &solver->types[follow_bindings(solver, type_arg(solver, fn, k))];
    return params[k].label == label && parameter->kind == TYPE_NOMINAL ? parameter : NULL;
}


/*
 * The root of the key path type that is the function's parameter k: its first argument
 * (`KeyPath<Root, Value>`: Root).
 */
static uint32_t key_path_root(Solver *solver, uint32_t fn, uint32_t k) {
    uint32_t path = follow_bindings(solver, type_arg(solver, fn, k));
    return follow_bindings(solver, type_arg(solver, path, 0));
}


/*
 * Does one of the subscripts (targets[], members of `base`) take a key path under the label? The
 * types made to ask are let go.
 */
static bool takes_key_path(
    Solver *solver,
    uint32_t base,
    uint32_t at,
    const uint32_t *targets,
    uint32_t count,
    uint32_t label
) {
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        return false;
    }
    bool found = false;
    ParamBuf params = { 0 };
    for (uint32_t i = 0; i < count && !found; i++) {
        uint32_t fn = candidate_function(solver, targets[i], base, at, &params);
        const MsfSemaParam *param_items = param_buf_cdata(&params);
        for (uint32_t k = 0; is_parameter_of(solver, fn, params.count, k); k++) {
            const SolverType *parameter =
                labeled_nominal_parameter(solver, fn, param_items, k, label);
            found |= parameter && key_path_name(solver->bind, parameter->name);
        }
    }
    param_buf_free(&params);
    solver_trial_discard(solver, &trial);
    return found;
}


/*
 * The subscripts (targets[], members of `base`) whose key path under the label has a root that
 * may have a member named `name`, kept in targets[]; how many. With `subscript(dynamicMember:
 * KeyPath<A, T>)` and `subscript(dynamicMember: KeyPath<B, T>)`, `l.y` keeps B's, which has y.
 *
 * A subscript whose root is not known yet, or whose members are not all known (open), is kept.
 * One that takes no key path under the label is kept unless `only_paths`. The types made to ask
 * are let go.
 */
static uint32_t roots_with_member(
    Solver *solver,
    uint32_t base,
    uint32_t at,
    uint32_t *targets,
    uint32_t count,
    uint32_t label,
    uint32_t name,
    bool only_paths
) {
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        return count;
    }
    uint32_t kept = 0;
    ParamBuf params = { 0 };
    for (uint32_t i = 0; i < count; i++) {
        uint32_t fn = candidate_function(solver, targets[i], base, at, &params);
        const MsfSemaParam *param_items = param_buf_cdata(&params);
        bool has = !only_paths;
        for (uint32_t k = 0; is_parameter_of(solver, fn, params.count, k); k++) {
            const SolverType *parameter =
                labeled_nominal_parameter(solver, fn, param_items, k, label);
            if (!parameter || !key_path_name(solver->bind, parameter->name) || !parameter->nargs) {
                continue;
            }

            uint32_t root = key_path_root(solver, fn, k);
            if (solver->types[root].kind != TYPE_NOMINAL) {
                continue; /* not known: kept */
            }

            U32Buf found = { 0 };
            bool open = false, on_type = false;
            has = members_on(solver, root, name, NONE, &found, &open, &on_type) > 0 || open;
            u32_buf_free(&found);
            break;
        }

        if (has) {
            targets[kept++] = targets[i];
        }
    }
    param_buf_free(&params);
    solver_trial_discard(solver, &trial);
    return kept;
}


/*
 * Of the subscripts (targets[]) that take a key path under the label, those whose key path type
 * the member's own path is (a writable one is a read-only one too: `\.ad` of a `var`) and, of
 * them, those of the narrowest kind (as swiftc's more specialized: `WritableKeyPath` over
 * `KeyPath`), kept in targets[]; how many.
 *
 * The narrowest is the highest key_path_kind: the order of the rule's `keypath … types` is the
 * order of specialization. When any subscript's kind is not known (PATH_KIND_UNKNOWN), or none
 * fits, all count are kept. The types made to ask are let go.
 */
DEFINE_INLINE_BUF(PathKindBuf, path_kind_buf, int, KINDS_INLINE, 32)

static uint32_t paths_of_member_kind(
    Solver *solver,
    uint32_t base,
    uint32_t at,
    uint32_t *targets,
    uint32_t count,
    uint32_t label,
    uint32_t name
) {
    PathKindBuf kind_buf = { 0 };
    if (!path_kind_buf_reserve(&kind_buf, count, &solver->out_of_memory)) {
        return count;
    }
    int *kinds = path_kind_buf_data(&kind_buf);
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        path_kind_buf_free(&kind_buf);
        return count;
    }
    int best = PATH_KIND_UNKNOWN;
    bool known = true;
    ParamBuf params = { 0 };
    for (uint32_t i = 0; i < count && known; i++) {
        uint32_t fn = candidate_function(solver, targets[i], base, at, &params);
        const MsfSemaParam *param_items = param_buf_cdata(&params);
        kinds[i] = PATH_KIND_UNKNOWN;
        for (uint32_t k = 0; is_parameter_of(solver, fn, params.count, k); k++) {
            const SolverType *parameter =
                labeled_nominal_parameter(solver, fn, param_items, k, label);
            if (!parameter || !parameter->nargs) {
                continue;
            }
            uint32_t parameter_name = parameter->name;
            int own = member_path_kind(solver, key_path_root(solver, fn, k), name);
            int taken = key_path_kind(solver->bind, parameter_name);
            known = own >= 0 && taken >= 0;
            kinds[i] = taken <= own ? taken : PATH_KIND_UNMET;
        }

        known &= kinds[i] != PATH_KIND_UNKNOWN;
        if (known && kinds[i] > best) {
            best = kinds[i];
        }
    }
    param_buf_free(&params);
    solver_trial_discard(solver, &trial);

    if (!known || best < 0) {
        path_kind_buf_free(&kind_buf);
        return count;
    }
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (kinds[i] == best) {
            targets[kept++] = targets[i];
        }
    }
    path_kind_buf_free(&kind_buf);
    return kept;
}


/*
 * The member's subscripts that take a key path under the label (candidates[], *count of them),
 * narrowed for the member: to those whose root has the name (first only the ones that take a key
 * path, when the rule says `paths`), then to the narrowest path kind. When no root has it, all
 * are kept: the key path's own diagnostic says why. Does one of those kept take a key path? No:
 * the argument is the literal.
 */
static bool narrow_key_path_subscripts(
    Solver *solver,
    const Constraint *member,
    const MsfSemaStep *rule,
    uint32_t *candidates,
    uint32_t *count,
    uint32_t label
) {
    assert(member->kind == CONSTRAINT_MEMBER);
    uint32_t paths = rule->dynamic_paths
                         ? roots_with_member(
                               solver, member->as.member.base, member->node, candidates, *count,
                               label, member->as.member.name, true
                           )
                         : 0;
    uint32_t kept =
        paths ? paths
              : roots_with_member(
                    solver, member->as.member.base, member->node, candidates, *count, label,
                    member->as.member.name, false
                );
    *count = kept ? kept : *count;
    if (*count > 1) {
        *count = paths_of_member_kind(
            solver, member->as.member.base, member->node, candidates, *count, label,
            member->as.member.name
        );
    }
    return takes_key_path(solver, member->as.member.base, member->node, candidates, *count, label);
}


/*
 * `a.b` where no member b was found (`member`, the constraint at member_index): when the member
 * step's rule has a `dynamic` clause, a's type (or the type a names) is declared with the rule's
 * `unless` fact, b is not a name the rule excepts and a's type has subscripts, the constraint is
 * rewritten in place as a call of those subscripts (CONSTRAINT_CHOICE), true. False: it is left
 * as it was.
 *
 * `member` must be a copy, not a pointer into solver->constraints: making the argument adds
 * constraints, which may move them, before it is read. The constraint keeps its index and changes
 * its kind; add_constraint does not see it, so none of its marks are made for the new argument,
 * and the stores' results are not checked for memory running out.
 */
bool dynamic_member(Solver *solver, uint32_t member_index, const Constraint *member) {
    assert(member->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    const MsfSemaStep *rule = dynamic_rule(bind, member->node);
    uint32_t base = follow_bindings(solver, member->as.member.base);
    if (!rule || member->as.member.name == MSF_SEMA_NO_NAME ||
        spelled_in(bind, rule->except, member->as.member.name)) {
        return false;
    }
    if (solver->types[base].kind == TYPE_METATYPE) {
        base = follow_bindings(solver, type_arg(solver, base, 0));
    }

    uint32_t subscript = subscript_name(bind);
    int32_t literal = literal_of_node(bind, rule->dynamic_literal);
    if (solver->types[base].kind != TYPE_NOMINAL || subscript == MSF_SEMA_NO_NAME || literal < 0 ||
        !type_declared_with(bind, solver->types[base].name, rule->unless, 0)) {
        return false;
    }

    U32Buf candidates = { 0 };
    bool open, on_type;
    uint32_t count =
        members_on(solver, member->as.member.base, subscript, member->node, &candidates, &open, &on_type);
    if (!count || solver->out_of_memory) {
        u32_buf_free(&candidates);
        return false;
    }

    uint32_t *cand_items = u32_buf_data(&candidates);
    uint32_t label = vocab_name(
        bind, bind->rules->step_dynamic_label_vocab[rule - bind->rules->steps]
    );
    bool by_path = takes_key_path(solver, member->as.member.base, member->node, cand_items, count, label);
    if (by_path) {
        by_path = narrow_key_path_subscripts(solver, member, rule, cand_items, &count, label);
    }

    /* By a key path, the name is looked up on the path's root; the subscript is what the leaf
       refers to. */
    ConstraintArg argument = {
        .t = by_path ? keypath_of_member(solver, member->node, member->as.member.name, base)
                     : literal_variable(solver, member->node, literal),
        .label = label,
        .trailing = false,
        .node = NONE,
        .forward = false
    };
    uint32_t args_at = store_arguments(solver, &argument, 1);
    uint32_t cands_at = store_candidates(solver, cand_items, NULL, count);
    u32_buf_free(&candidates);
    if (solver->out_of_memory) {
        return false;
    }
    solver_replace_constraint(
        solver,
        member_index,
        (Constraint){ .kind = CONSTRAINT_CHOICE,
                      .node = member->node,
                      .as.choice = { .base = member->as.member.base,
                                     .result = member->as.member.result,
                                     .name = subscript,
                                     .args = args_at,
                                     .nargs = 1,
                                     .candidates = cands_at,
                                     .ncandidates = count,
                                     .call = true,
                                     .open = open } }
    );
    return !solver->out_of_memory;
}
