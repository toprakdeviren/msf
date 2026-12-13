/*
 * report_calls.c
 *
 * Call, member, operator, ambiguity, and forced-unwrap solver diagnostics (`report_on_value`,
 * `dynamic_self_class`, `report_member`, `call_of`, `report_mismatch`, `report_unfit_operand`,
 * `report_binary_operands`, `report_unmet_operand`, `next_step_kind`, `ambiguous_call`,
 * `report_ambiguous`, `optional_pattern`, `report_forced`).
 *
 * Core question: when a member lookup, call, operator, or force-unwrap fails or is ambiguous,
 * which diagnostic is reported? Shared helpers live in `report.c`.
 */
#include "internal.h"

/* ── A member none has ────────────────────────────────────────────────── */

/*
 * The step a member constraint is of, and its rule: a member's name leaf is in its step (`a.b`), a
 * subscript's node is the step itself (`a[i]`); *step_id is set to that step. NULL when it is none,
 * or one the rule's `except` leaves out (a member's name; an argument's label of a subscript).
 */
static const MsfSemaStep *member_step_rule(Solver *solver, const Constraint *member, uint32_t *step_id) {
    assert(member->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    const MsfParserNode *at = node(bind, member->node);
    const MsfSemaStep *subscript = at->kind == MSF_PARSER_LEAF ? NULL : step_rule(bind, at->kind);
    if (subscript && subscript->how == MSF_SEMA_STEP_SUBSCRIPT) {
        const ConstraintArg *args = solver->call_args + member->as.member.args;
        for (uint32_t i = 0; i < member->as.member.nargs; i++) {
            if (args[i].label != MSF_SEMA_NO_NAME && args[i].label != MSF_SEMA_ANY_LABEL &&
                spelled_in(bind, subscript->except, args[i].label)) {
                return NULL;
            }
        }
        *step_id = member->node;
        return subscript;
    }

    *step_id = bind->parent[member->node];
    const MsfSemaStep *step = keypath_member_rule(bind, *step_id);
    if (!step) {
        step = step_rule(bind, node(bind, *step_id)->kind);
    }
    return step && step->how == MSF_SEMA_STEP_MEMBER &&
                   !spelled_in(bind, step->except, member->as.member.name)
               ? step
               : NULL;
}


/* A dynamic member's name (`dynamic` of the step) that the root of the key path its subscript takes
   has not: the step's `dynamic` diag at the name ({name} the name, {other} the type with the
   subscript, {third} the root). */
static void report_no_dynamic_member(Solver *solver, const Constraint *member, const MsfSemaStep *step) {
    assert(member->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    MsfSemaTy subscripted, root;
    if (step->dynamic_diag < 0 || !export_type(solver, member->as.member.dynamic_owner, &subscripted, 0) ||
        !export_type(solver, member->as.member.base, &root, 0)) {
        return;
    }
    uint32_t subscripted_text = ty_spelled(bind, subscripted, true);
    uint32_t root_text = ty_spelled(bind, root, true);
    if (subscripted_text != MSF_SEMA_NO_NAME && root_text != MSF_SEMA_NO_NAME) {
        add_diagnostic(
            bind, (MsfSemaDiag){ (uint32_t)step->dynamic_diag, node(bind, member->node)->first,
                                 member->as.member.name, subscripted_text, root_text }
        );
    }
}


/*
 * A member named on a value (`s.shared`) all of whose `count` candidates have the step's `onvalue`
 * fact (a static one): its `onvalue` diag at the start of what it is named on (in a key path: at
 * its name), {name} the member, {other} the value's type. Tests members_closed, not guessed; a
 * subscript (no name of its own) is not one.
 */
void report_on_value(
    Solver *solver, const Constraint *member, const uint32_t *candidates, uint32_t count
) {
    assert(member->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    uint32_t step_id, name;
    if (member->node == NONE || !count || !bind->members_closed ||
        bind->parent[member->node] == UINT32_MAX || node(bind, member->node)->kind != MSF_PARSER_LEAF ||
        !member_name_leaf(bind, member->node, &name)) {
        return;
    }
    const MsfSemaStep *step = member_step_rule(solver, member, &step_id);
    if (!step || step->how != MSF_SEMA_STEP_MEMBER || step->onvalue < 0 || step->onvalue_diag < 0) {
        return;
    }
    for (uint32_t k = 0; k < count; k++) {
        MsfSemaFacts facts;
        if (candidates[k] == MSF_SEMA_OUTSIDE || !facts_of_target(bind, candidates[k], &facts) ||
            !msf_sema_facts_has(facts, (unsigned)step->onvalue)) {
            return;
        }
    }

    MsfSemaTy base;
    uint32_t base_text = export_type(solver, follow_bindings(solver, member->as.member.base), &base, 0)
                             ? ty_spelled(bind, base, true)
                             : MSF_SEMA_NO_NAME;
    bool in_path = keypath_member_rule(bind, step_id) != NULL; /* `\S.shared`: at its name */
    uint32_t chain = bind->parent[step_id];
    uint32_t at = in_path || chain == UINT32_MAX ? node(bind, member->node)->first
                                                 : node(bind, chain)->first; /* `s.shared`: at s */
    if (base_text != MSF_SEMA_NO_NAME) {
        add_diagnostic(
            bind, (MsfSemaDiag){ (uint32_t)step->onvalue_diag, at, name, base_text, MSF_SEMA_NO_NAME }
        );
    }
}


/* The class a type is the dynamic `Self` of (`Self` of a class's members: a type parameter whose
   constraint is the class); MSF_SEMA_NO_NAME: it is not that. */
uint32_t dynamic_self_class(Solver *solver, uint32_t type) {
    const SolverType *of = &solver->types[follow_bindings(solver, type)];
    return of->kind == TYPE_DYNAMIC_SELF && of->as.dyn_self.bound != MSF_SEMA_NO_NAME &&
                   dynamic_self(solver->bind, of->as.dyn_self.bound)
               ? of->as.dyn_self.bound
               : MSF_SEMA_NO_NAME;
}


/* The `reports` diag of the `contextual` rule when the leaf is the name of a contextual node
   (`.nosuch`); -1: not one, or the rule says none. */
static int16_t contextual_reports(Bind *bind, uint32_t leaf) {
    uint32_t around = bind->parent[leaf];
    if (bind->rules->contextual_reports < 0 || around == UINT32_MAX ||
        contextual_leaf(bind, around) != leaf) {
        return -1;
    }
    return bind->rules->contextual_reports;
}


/* Are all members of the nominal type named `declared` known: a type of a kind, declared once, not
   one the fact `open` makes open (`@dynamicMemberLookup`)? */
static bool members_all_known(Bind *bind, uint32_t declared, MsfSemaFactId open) {
    uint32_t kind;
    bool final;
    return declared != MSF_SEMA_NO_NAME && kind_of_type(bind, declared, &kind, &final) &&
           declared_once(bind, declared) && !type_declared_with(bind, declared, open, 0);
}


/* `.nosuch`: a contextual node's name that the type its place expects has not (`on`, that type's
   metatype, of a nominal type whose members are all known): `diag` at the name, {name} the name,
   {other} the type. */
static void
report_contextual_member(Solver *solver, const Constraint *member, uint32_t on, int16_t diag) {
    Bind *bind = solver->bind;
    if (solver->types[on].kind != TYPE_METATYPE) {
        return;
    }
    uint32_t type = follow_bindings(solver, type_arg(solver, on, 0));
    MsfSemaTy have;
    if (solver->types[type].kind != TYPE_NOMINAL ||
        !members_all_known(bind, solver->types[type].name, -1) || !export_type(solver, type, &have, 0)) {
        return;
    }
    uint32_t have_text = ty_spelled(bind, have, true);
    if (have_text != MSF_SEMA_NO_NAME) {
        add_diagnostic(
            bind, (MsfSemaDiag){ (uint32_t)diag, node(bind, member->node)->first,
                                 member->as.member.name, have_text, MSF_SEMA_NO_NAME }
        );
    }
}


/*
 * `o.count`, o a `String?`: a member found on no candidate of an optional value's type but on what
 * it wraps. The step's `unwrap` diag at the last token of the base (the token before the step's),
 * {name} the member, {other} the optional, {third} what it wraps; nothing when the wrapped type
 * has no such member or its lookup is open.
 */
static void report_member_of_wrapped(
    Solver *solver, const Constraint *member, const MsfSemaStep *step, uint32_t step_id, uint32_t base
) {
    Bind *bind = solver->bind;
    uint32_t wrapped = follow_bindings(solver, type_arg(solver, base, 0));
    U32Buf targets = { 0 };
    bool open, meta;
    MsfSemaTy have, wrapped_ty;
    uint32_t found = members_on(
        solver, wrapped, member->as.member.name, member->node, &targets, &open, &meta
    );
    u32_buf_free(&targets);
    if (!found || open || !export_type(solver, base, &have, 0) ||
        !export_type(solver, wrapped, &wrapped_ty, 0) || !node(bind, step_id)->first) {
        return;
    }
    uint32_t have_text = ty_spelled(bind, have, true);
    uint32_t wrapped_text = ty_spelled(bind, wrapped_ty, true);
    if (have_text != MSF_SEMA_NO_NAME && wrapped_text != MSF_SEMA_NO_NAME) {
        add_diagnostic(
            bind, (MsfSemaDiag){ (uint32_t)step->unwrap, node(bind, step_id)->first - 1,
                                 member->as.member.name, have_text, wrapped_text }
        );
    }
}


/*
 * A member found on none of its base's candidates: the step's `no_member` diag (on a type:
 * `type_no_member`), at the name (in a key path: at its backslash), {name} the member, {other}
 * the base's type. Only when all its members are known: a nominal type declared once (not one the
 * step's `unless` makes open), a class's `Self` (its class's members), or a type parameter of the
 * file (parameter_seen_at: its constraints' members, which members_on said are not open). Not an
 * associated type (`Base.Index`), nor a protocol's `Self` (its extension's `where` may add some).
 * A key path's member on an optional (`\S.o.x`) gets swiftc's own message, not the step's: none.
 */
static void report_no_member(
    Solver *solver,
    const Constraint *member,
    const MsfSemaStep *step,
    uint32_t step_id,
    uint32_t base,
    bool on_type
) {
    Bind *bind = solver->bind;
    bool in_path = keypath_member_rule(bind, step_id) != NULL;
    if (in_path && solver->types[base].kind == TYPE_OPTIONAL) {
        return;
    }
    int16_t diag = on_type ? step->type_no_member : step->no_member;
    uint32_t declared = dynamic_self_class(solver, base);
    if (declared == MSF_SEMA_NO_NAME && solver->types[base].kind == TYPE_NOMINAL) {
        declared = solver->types[base].name;
    }
    MsfSemaTy have;
    bool known = export_type(solver, base, &have, 0);
    bool parameter = known && declared == MSF_SEMA_NO_NAME &&
                     solver->types[base].kind == TYPE_PARAMETER && !have.nargs &&
                     parameter_seen_at(bind, have.name, member->node);
    if (diag < 0 || !known || (!parameter && !members_all_known(bind, declared, step->unless))) {
        return;
    }
    uint32_t have_text = ty_spelled(bind, have, true);
    if (have_text != MSF_SEMA_NO_NAME) {
        add_diagnostic(
            bind, (MsfSemaDiag){ (uint32_t)diag, node(bind, in_path ? step_id : member->node)->first,
                                 member->as.member.name, have_text, MSF_SEMA_NO_NAME }
        );
    }
}


/*
 * A member found on none of its base's candidates (all known). By what the member is: a contextual
 * node's name (`.nosuch`: report_contextual_member, the `contextual` rule's `reports`); a dynamic
 * member (report_no_dynamic_member, on a nominal type declared once); a member of an optional
 * value, when the step has `unwrap` (report_member_of_wrapped: said only when what the optional
 * wraps has it); else report_no_member. Tests members_closed and guessed (the base's).
 */
void report_member(Solver *solver, const Constraint *member) {
    assert(member->kind == CONSTRAINT_MEMBER);
    Bind *bind = solver->bind;
    if (member->node == NONE || !bind->members_closed || bind->parent[member->node] == UINT32_MAX) {
        return;
    }
    uint32_t step_id = member->node;
    const MsfSemaStep *step = member_step_rule(solver, member, &step_id);
    int16_t contextual = step ? -1 : contextual_reports(bind, member->node);
    if (!step && contextual < 0) {
        return;
    }
    uint32_t base = follow_bindings(solver, member->as.member.base);
    if (solver->types[base].guessed) {
        return; /* a guessed choice's result: not sure what it is */
    }

    if (!step) {
        report_contextual_member(solver, member, base, contextual);
        return;
    }
    if (member->as.member.dynamic) {
        if (solver->types[base].kind == TYPE_NOMINAL && declared_once(bind, solver->types[base].name)) {
            report_no_dynamic_member(solver, member, step);
        }
        return;
    }

    bool on_type = solver->types[base].kind == TYPE_METATYPE;
    if (on_type) {
        base = follow_bindings(solver, type_arg(solver, base, 0));
    }
    if (solver->types[base].kind == TYPE_OPTIONAL && !on_type && step->unwrap >= 0) {
        report_member_of_wrapped(solver, member, step, step_id, base);
        return;
    }
    report_no_member(solver, member, step, step_id, base, on_type);
}


/* ── A call none takes ────────────────────────────────────────────────── */

/* The node at or around `at` that is a kid of a chain (a step); UINT32_MAX when no chain is
   around it. */
static uint32_t chain_kid_of(Bind *bind, uint32_t at) {
    uint32_t step_id = at;
    while (bind->parent[step_id] != UINT32_MAX &&
           !node_has_kind_flag(bind, node(bind, bind->parent[step_id])->kind, MSF_SEMA_NK_CHAIN)) {
        step_id = bind->parent[step_id];
    }
    return bind->parent[step_id] == UINT32_MAX ? UINT32_MAX : step_id;
}


/*
 * The call a choice's node is called by, as written, into *call: the arguments of the chain's
 * step after the one the node is in (`f(x)`, `a.f(x)`, `.f(x)`), or of the step it is (`a[i]`).
 * False when there is no such call, or what is given is not sure (CallArgs.unsure).
 */
bool call_of(Solver *solver, uint32_t at, CallArgs *call) {
    Bind *bind = solver->bind;
    uint32_t step_id = chain_kid_of(bind, at);
    if (step_id == UINT32_MAX) {
        return false;
    }
    const MsfParserNode *chain = node(bind, bind->parent[step_id]);
    uint32_t index = 0;
    while (index < chain->nkids && kid(bind, chain, index) != step_id) {
        index++;
    }
    const MsfSemaStep *step =
        node(bind, step_id)->kind == MSF_PARSER_LEAF ? NULL : step_rule(bind, node(bind, step_id)->kind);
    bool subscript = step && step->how == MSF_SEMA_STEP_SUBSCRIPT;
    if (!call_args(bind, chain, subscript ? index : index + 1, call) || call->unsure) {
        call_args_free(call);
        return false;
    }
    return true;
}


/*
 * The call's candidates that count, into targets: each in order but those another takes the
 * place of (a conformer's initializer over its protocol's requirement of it: candidate_supersedes);
 * how many.
 */
static uint32_t unsuperseded_targets(Solver *solver, const Constraint *choice, U32Buf *targets) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    u32_buf_clear(targets);
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        uint32_t target = solver->candidates[choice->as.choice.candidates + k];
        bool hidden = false;
        for (uint32_t other = 0; other < choice->as.choice.ncandidates && !hidden; other++) {
            uint32_t over = solver->candidates[choice->as.choice.candidates + other];
            hidden = other != k && over != MSF_SEMA_OUTSIDE && target != MSF_SEMA_OUTSIDE &&
                     candidate_supersedes(bind, over, target);
        }
        if (!hidden && !u32_buf_push(targets, target, &solver->out_of_memory)) {
            break;
        }
    }
    return targets->count;
}


/* Why a target does not take the call, and the diagnostic its signature gives it. */
typedef struct {
    Takes why;
    MsfSemaDiag diag;
    bool said;
    bool cheapest;
} CandidateFailure;

DEFINE_INLINE_BUF(FailureBuf, failure_buf, CandidateFailure, FAILURES_INLINE, 32)

static bool shared_mismatch_diag(
    Bind *bind,
    const CallArgs *call,
    const uint32_t *targets,
    uint32_t count,
    bool member,
    MsfSemaDiag *diag,
    bool *fits
) {
    ParamBuf params = { 0 };
    FailureBuf failure_buf = { 0 };
    *fits = false;
    if (!failure_buf_reserve(&failure_buf, count, &bind->out->out_of_memory)) {
        return false;
    }
    CandidateFailure *failures = failure_buf_data(&failure_buf);
    bool any_takes = false, any_cheapest = false, any_costlier = false;
    for (uint32_t k = 0; k < count; k++) {
        if (targets[k] == MSF_SEMA_OUTSIDE || !target_signature(bind, targets[k], &params)) {
            *fits = true;
            param_buf_free(&params);
            failure_buf_free(&failure_buf);
            return false;
        }
        const MsfSemaParam *param_items = param_buf_cdata(&params);
        CandidateFailure *failure = &failures[k];
        failure->cheapest = false;
        failure->why = takes(bind, param_items, params.count, call);
        failure->said = call_mismatch_diag(
            bind, call, param_items, params.count, failure->why, member, &failure->diag,
            &failure->cheapest
        );
        any_takes |= failure->why.why == TAKES;
        any_cheapest |= failure->cheapest;
        any_costlier |= !failure->cheapest;
    }
    param_buf_free(&params);

    bool only_cheapest = any_cheapest && any_costlier && !any_takes;
    bool same = true, first = true;
    int why_first = TAKES;
    for (uint32_t k = 0; k < count; k++) {
        const CandidateFailure *failure = &failures[k];
        if (only_cheapest && !failure->cheapest) {
            continue;
        }
        *fits |= failure->why.why == TAKES || (!first && failure->why.why != why_first);
        why_first = first ? failure->why.why : why_first;
        if (!failure->said) {
            same = false;
        } else if (first) {
            *diag = failure->diag;
        } else {
            same &= failure->diag.diag == diag->diag && failure->diag.token == diag->token &&
                    failure->diag.name == diag->name && failure->diag.other == diag->other;
        }
        first = false;
    }
    failure_buf_free(&failure_buf);
    return same && count;
}


/*
 * A call of a type (`T(…)`, its base the metatype `base`) whose candidates do not take it, when the
 * type has an implicit memberwise initializer (implicit_init) beside them: the rules' `memberwise
 * … diag d` at the call, none of the two taking it. True when it is such a call (d said, or the
 * rules have none); false when the type has no one implicit initializer.
 */
static bool report_memberwise(Solver *solver, const Constraint *choice, uint32_t base) {
    Bind *bind = solver->bind;
    uint32_t type = follow_bindings(solver, type_arg(solver, base, 0));
    ParamBuf implicit = { 0 };
    int16_t diag = bind->rules->memberwise.diag;
    bool has = solver->types[type].kind == TYPE_NOMINAL &&
               implicit_init(bind, solver->types[type].name, &implicit) == 1;
    param_buf_free(&implicit);
    if (!has) {
        return false;
    }
    if (diag >= 0) {
        add_diagnostic(
            bind, (MsfSemaDiag){ (uint32_t)diag, node(bind, choice->node)->first, MSF_SEMA_NO_NAME,
                                 MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME }
        );
    }
    return true;
}


/*
 * A call none of whose candidates (all known) takes its arguments. A call of a type with an
 * implicit initializer: report_memberwise. One candidate that counts (unsuperseded_targets): its
 * signature's `mismatch` line, by why it does not take them (calls.c report_call). Several: their
 * shared diagnostic (shared_mismatch_diag), else `mismatch several` (calls.c report_several), only
 * when what is given is known or no candidate's labels take it. Nothing for an operator's choice,
 * an open one, one with no node or candidates, a call not sure (call_of), or a candidate not known
 * (outside the file's, no signature). Whether the members are known is tested by calls.c
 * (call_mismatch_diag, report_several), not for the memberwise diagnostic; guessed by none.
 */
static uint32_t pack_var_spelled(Solver *solver, uint32_t var) {
    Bind *bind = solver->bind;
    for (uint32_t i = 0; i < solver->ncallee; i++) {
        if (follow_bindings(solver, solver->callee[i].type) == var) {
            MsfSemaTy param = ty_generic_param(solver->callee[i].name, MSF_SEMA_NO_NAME);
            param.pack = true;
            return ty_spelled(bind, param, true);
        }
    }
    MsfSemaTy exported;
    return export_type(solver, var, &exported, 0) ? ty_spelled(bind, exported, true) : MSF_SEMA_NO_NAME;
}

static bool report_call_pack_shape(
    Solver *solver, const Constraint *choice, uint32_t target, uint32_t base
) {
    Bind *bind = solver->bind;
    int16_t diag = bind->rules->pack_shape_diag;
    if (diag < 0 || target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        return false;
    }
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    uint32_t fn = follow_bindings(
        solver, target_type(solver, target, base, true, choice->node, &params)
    );
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    uint32_t first_var = NONE, second_var = NONE;
    bool mismatch = solver->types[fn].kind == TYPE_FUNCTION &&
                    match_args(
                        solver, param_buf_cdata(&params), params.count, args, choice->as.choice.nargs,
                        &param_of, choice->as.choice.is_operator
                    ) &&
                    pack_call_shape_mismatch(
                        solver, fn, param_buf_cdata(&params), params.count, args,
                        choice->as.choice.nargs, u32_buf_cdata(&param_of), &first_var, &second_var
                    );
    if (mismatch) {
        uint32_t first_text = pack_var_spelled(solver, first_var);
        uint32_t second_text = pack_var_spelled(solver, second_var);
        if (first_text != MSF_SEMA_NO_NAME && second_text != MSF_SEMA_NO_NAME) {
            add_diagnostic(
                bind, (MsfSemaDiag){ (uint32_t)diag, node(bind, choice->node)->first, first_text,
                                     second_text, MSF_SEMA_NO_NAME }
            );
        }
    }
    u32_buf_free(&param_of);
    param_buf_free(&params);
    solver_trial_discard(solver, &trial);
    return mismatch;
}

void report_mismatch(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    if (choice->as.choice.is_operator || choice->as.choice.open || choice->node == NONE ||
        !choice->as.choice.ncandidates) {
        return;
    }
    CallArgs call = { 0 };
    if (!call_of(solver, choice->node, &call)) {
        return;
    }

    ParamBuf params = { 0 };
    U32Buf targets = { 0 };
    bool member = choice->as.choice.base != NONE;
    uint32_t name = choice->as.choice.name;
    uint32_t base = member ? follow_bindings(solver, choice->as.choice.base) : NONE;
    bool on_type = base != NONE && solver->types[base].kind == TYPE_METATYPE;
    /* `T(…)`: T */
    uint32_t called = on_type ? follow_bindings(solver, type_arg(solver, base, 0)) : NONE;
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        uint32_t target = solver->candidates[choice->as.choice.candidates + k];
        if (implicit_init_target(solver, target, called)) {
            continue; /* its implicit one: report_memberwise */
        }
        if (target == MSF_SEMA_OUTSIDE || !target_signature(bind, target, &params)) {
            goto done; /* one not known: it may take them */
        }
    }
    if (base != NONE && solver->types[base].kind == TYPE_METATYPE && init_name(bind, name) &&
        report_memberwise(solver, choice, base)) {
        goto done;
    }

    uint32_t live = unsuperseded_targets(solver, choice, &targets);
    const uint32_t *target_items = u32_buf_cdata(&targets);
    /* the others take its place: its signature alone */
    if (live == 1 && choice->as.choice.ncandidates > 1 &&
        (target_items[0] == MSF_SEMA_OUTSIDE || !target_signature(bind, target_items[0], &params))) {
        goto done;
    }
    if (live == 1) {
        const MsfSemaParam *param_items = param_buf_cdata(&params);
        Takes why = takes(bind, param_items, params.count, &call);
        if (why.why == TAKES) {
            report_call_pack_shape(solver, choice, target_items[0], base);
        } else {
            report_call(bind, &call, param_items, params.count, why, member);
        }
        goto done;
    }

    MsfSemaDiag diag;
    bool fits;
    bool all_say_one = shared_mismatch_diag(bind, &call, target_items, live, member, &diag, &fits);
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    for (uint32_t i = 0; fits && i < choice->as.choice.nargs; i++) {
        uint32_t type = follow_bindings(solver, args[i].t);
        if (solver->types[type].kind == TYPE_VARIABLE || solver->types[type].kind == TYPE_ERROR) {
            goto done; /* an argument not known: what is called may take it */
        }
    }
    if (all_say_one) {
        add_diagnostic(bind, diag);
    } else if (name != MSF_SEMA_NO_NAME || name_of(bind, choice->node, &name)) {
        report_several(bind, &call, name, target_items, live, node(bind, choice->node)->first);
    }

done:
    u32_buf_free(&targets);
    param_buf_free(&params);
    call_args_free(&call);
}


/* ── An operator none takes ───────────────────────────────────────────── */

/* Which diagnostic of a `converts … operands` rule a reporter needs (operands_rule). */
typedef enum { OPERANDS_DIAG, OPERANDS_UNFIT, OPERANDS_UNMET } OperandsDiag;

/* The first `converts … operands` rule of the kind of the apply the choice (an operator's) is in,
   among those with the diagnostic `which` (≥ 0); NULL none, or a choice with no node. */
static const MsfSemaConverts *operands_rule(Bind *bind, const Constraint *choice, OperandsDiag which) {
    uint32_t apply = choice->node == NONE ? UINT32_MAX : bind->parent[choice->node];
    if (apply == UINT32_MAX) {
        return NULL;
    }
    for (int32_t k = msf_sema_chain_first(&bind->rules->by_converts, node(bind, apply)->kind);
         k >= 0; k = bind->rules->by_converts.next[k]) {
        const MsfSemaConverts *rule = &bind->rules->converts[k];
        int16_t diag = which == OPERANDS_UNFIT   ? rule->unfit
                       : which == OPERANDS_UNMET ? rule->unmet
                                                 : rule->diag;
        if (rule->operands && diag >= 0) {
            return rule;
        }
    }
    return NULL;
}


/*
 * An operator whose only candidates are a literal operand's own type's (`by_literal`) and none of
 * them takes the operands: one operand a literal, the other a value of a generic type declared once
 * (its arguments known) the literal cannot be (`converts … operands … unfit d`): d at that operand,
 * {name} its type, {other} the literal's own. Tests members_closed and guessed (the other
 * operand's).
 */
void report_unfit_operand(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    const MsfSemaConverts *rule = operands_rule(bind, choice, OPERANDS_UNFIT);
    if (!rule || choice->as.choice.open || choice->as.choice.nargs != 2 || !bind->members_closed) {
        return;
    }
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    for (uint32_t side = 0; side < 2; side++) {
        uint32_t literal = follow_bindings(solver, args[side].t),
                 other = follow_bindings(solver, args[1 - side].t);
        const SolverType *literal_type = &solver->types[literal], *other_type = &solver->types[other];
        MsfSemaTy have;
        if (literal_type->kind != TYPE_VARIABLE || !opt_has(solver->vars[literal_type->as.var.info].lit_of) ||
            other_type->kind != TYPE_NOMINAL || other_type->guessed || args[1 - side].node == NONE ||
            opt_has(other_type->as.nominal.lit_of) || !export_type(solver, other, &have, 0) ||
            have.kind != MSF_SEMA_TY_NOMINAL || !have.nargs ||
            !declared_once(bind, have.name) || literal_may_take(solver, literal, other)) {
            continue;
        }
        uint32_t own = literal_type_name(
            bind, &bind->rules->literals[opt_get(type_lit_of(solver, literal_type))]
        );
        uint32_t have_text = ty_spelled(bind, have, true);
        uint32_t want_text = own == MSF_SEMA_NO_NAME
                                 ? MSF_SEMA_NO_NAME
                                 : ty_spelled(bind, ty_nominal(own), true);
        if (have_text == MSF_SEMA_NO_NAME || want_text == MSF_SEMA_NO_NAME) {
            return;
        }
        add_diagnostic(
            bind, (MsfSemaDiag){ (uint32_t)rule->unfit, node(bind, args[1 - side].node)->first,
                                 have_text, want_text, MSF_SEMA_NO_NAME }
        );
        return;
    }
}


/*
 * Is there a CONSTRAINT_LITERAL_DEFAULT of the node among the constraints being solved
 * (next_solving)? Then the node's type is its literal's default, which tells nothing sure (`1 +
 * 2.5`: the `1` became Int, the other's literal may make it Double). A literal of a component
 * already solved is not seen.
 */
static bool literal_by_default(Solver *solver, uint32_t at) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        if (solver->constraints[i].kind == CONSTRAINT_LITERAL_DEFAULT &&
            solver->constraints[i].node == at) {
            return true;
        }
    }
    return false;
}


/*
 * Is the operand type the result of a choice among candidates (a call, an operator: `abs(-1)`, `(1
 * + 2)`), among the constraints being solved (next_solving)? Which candidate the solver took may
 * differ from the compiler's, so its result tells nothing sure.
 */
static bool result_of_choice(Solver *solver, uint32_t operand) {
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *other = &solver->constraints[i];
        bool choice = other->kind == CONSTRAINT_OPERATOR || other->kind == CONSTRAINT_APPLY ||
                      (other->kind == CONSTRAINT_CHOICE &&
                       (other->as.choice.call || other->as.choice.is_operator)) ||
                      (other->kind == CONSTRAINT_MEMBER && other->as.member.call);
        if (choice && constraint_result(other) == operand) {
            return true;
        }
    }
    return false;
}


/*
 * The type of an operand (`side`) for `converts … operands`, into *out: a value's, when it is sure
 * (operand_type_sure; not a guessed choice's result, a literal's default, nor a choice's result); a
 * literal's own type when the other operand's sure nominal type cannot be the literal's (`i <
 * "s"`). False: not sure, or the operand has no node.
 */
static bool sure_operand_type(Solver *solver, const Constraint *choice, uint32_t side, MsfSemaTy *out) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    uint32_t operand = follow_bindings(solver, args[side].t),
             other = follow_bindings(solver, args[1 - side].t);
    const SolverType *operand_type = &solver->types[operand];
    if (operand_type->guessed || args[side].node == NONE) {
        return false;
    }
    if (operand_type->kind != TYPE_VARIABLE || !opt_has(solver->vars[operand_type->as.var.info].lit_of)) {
        uint32_t value = operand;
        if (opt_has(type_lit_of(solver, &solver->types[other]))) {
            /* In a mismatch with a literal, test the wrapped type but report the full operand. */
            while (solver->types[value].kind == TYPE_OPTIONAL) {
                value = follow_bindings(solver, type_arg(solver, value, 0));
            }
        }
        return !solver->types[value].guessed && !literal_by_default(solver, args[side].node) &&
               !result_of_choice(solver, args[side].t) && operand_type_sure(solver, value) &&
               export_type(solver, operand, out, 0);
    }
    while (solver->types[other].kind == TYPE_OPTIONAL) {
        other = follow_bindings(solver, type_arg(solver, other, 0));
    }
    if (solver->types[other].kind != TYPE_NOMINAL || solver->types[other].guessed ||
        literal_may_take(solver, operand, other)) {
        return false;
    }
    uint32_t own = literal_type_name(
        bind, &bind->rules->literals[opt_get(type_lit_of(solver, operand_type))]
    );
    if (own == MSF_SEMA_NO_NAME) {
        return false;
    }
    *out = ty_nominal(own);
    return true;
}


/*
 * An operator no candidate of which takes its two operands (`converts … operands reports d`: `i +
 * d`, `i < "s"`): each operand of a plain value type (a literal's: its own, when the other's cannot
 * be it), the two different and not both of the rule's `except` (two that convert to each other):
 * d at the operator, {name} it, {other} and {third} the operands' types. Not when the choice is
 * open (its candidates may be more) or under a `skip … deep` node. Tests members_closed; guessed
 * through sure_operand_type.
 */
void report_binary_operands(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    const MsfSemaConverts *rule = operands_rule(bind, choice, OPERANDS_DIAG);
    if (!rule || choice->as.choice.open || choice->as.choice.nargs != 2 || !bind->members_closed ||
        !outside_deep_skip(bind, choice->node)) {
        return;
    }
    MsfSemaTy operands[2];
    for (uint32_t side = 0; side < 2; side++) {
        if (!sure_operand_type(solver, choice, side, &operands[side]) ||
            !type_is_plain(bind, rule, operands[side], 0)) {
            return;
        }
    }
    if (same_ty(bind, operands[0], operands[1]) != SAME_NO ||
        (operands[0].kind == MSF_SEMA_TY_NOMINAL && !operands[0].nargs &&
         operands[1].kind == MSF_SEMA_TY_NOMINAL && !operands[1].nargs &&
         spelled_in(bind, rule->except, operands[0].name) &&
         spelled_in(bind, rule->except, operands[1].name))) {
        return;
    }
    uint32_t first = ty_spelled(bind, operands[0], true), second = ty_spelled(bind, operands[1], true);
    if (first == MSF_SEMA_NO_NAME || second == MSF_SEMA_NO_NAME ||
        choice->as.choice.name == MSF_SEMA_NO_NAME) {
        return;
    }
    add_diagnostic(
        bind, (MsfSemaDiag){ (uint32_t)rule->diag, node(bind, choice->node)->first,
                             choice->as.choice.name, first, second }
    );
}


/*
 * An operator none of whose candidates takes its operands, though some would but for what the
 * extension they are members of requires (`converts … operands … unmet d`: `a == b` of two `K?`, K
 * no Equatable): d at the operator, {name} it, {other} the type that does not meet the
 * requirement, {third} the protocol. Only operands whose types are sure (known, no guessed choice's
 * result, no literal's default, no choice's result), and a requirement a plain nominal type of no
 * arguments surely does not meet (a type parameter's, a generic type's: not known). Tests
 * members_closed; not under a `skip … deep` node.
 */
void report_unmet_operand(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    const MsfSemaConverts *rule = operands_rule(bind, choice, OPERANDS_UNMET);
    if (!rule || choice->as.choice.open || !bind->members_closed ||
        !outside_deep_skip(bind, choice->node) || choice->as.choice.name == MSF_SEMA_NO_NAME) {
        return;
    }
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
        uint32_t operand = follow_bindings(solver, args[i].t);
        if (solver->types[operand].kind == TYPE_VARIABLE || solver->types[operand].kind == TYPE_ERROR ||
            solver->types[operand].guessed || args[i].node == NONE ||
            literal_by_default(solver, args[i].node) || result_of_choice(solver, args[i].t)) {
            return;
        }
    }
    uint32_t type, protocol;
    MsfSemaTy unmet;
    if (!unmet_requirement(solver, choice, &type, &protocol) ||
        solver->types[type].kind != TYPE_NOMINAL || solver->types[type].nargs ||
        !export_type(solver, type, &unmet, 0)) {
        return;
    }
    uint32_t text = ty_spelled(bind, unmet, true);
    if (text == MSF_SEMA_NO_NAME) {
        return;
    }
    add_diagnostic(
        bind, (MsfSemaDiag){ (uint32_t)rule->unmet, node(bind, choice->node)->first,
                             choice->as.choice.name, text, protocol }
    );
}


/* ── An ambiguous call ────────────────────────────────────────────────── */

/* The kind of the chain's step right after the one the node `at` is in (`f(1)`: its call); -1
   none. */
int32_t next_step_kind(Bind *bind, uint32_t at) {
    uint32_t step_id = chain_kid_of(bind, at);
    if (step_id == UINT32_MAX) {
        return -1;
    }
    const MsfParserNode *chain = node(bind, bind->parent[step_id]);
    for (uint32_t i = 0; i + 1 < chain->nkids; i++) {
        if (kid(bind, chain, i) == step_id) {
            return (int32_t)node(bind, kid(bind, chain, i + 1))->kind;
        }
    }
    return -1;
}


/* A candidate's result as declared (`func f() -> Int`: Int), into *result; false: not a
   function's. */
static bool candidate_result(Solver *solver, uint32_t target, MsfSemaTy *result) {
    *result = ty_of_target(solver->bind, solver->chains, target, 1);
    if (!result->calls) {
        return false;
    }
    result->calls = false;
    return true;
}


/*
 * Are the candidates the file's functions (`converts … ambiguous`: "a call of the file's
 * functions"), taking the same parameters (labels, types as written), of different results (`->
 * Int`, `-> Double`)? False too when one is not known.
 */
static bool differ_only_in_results(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    ParamBuf first = { 0 }, other = { 0 };
    MsfSemaTy first_result, result;
    bool results_differ = false;
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        uint32_t target = solver->candidates[choice->as.choice.candidates + k];
        ParamBuf *params = k ? &other : &first;
        if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target) ||
            !target_signature(bind, target, params) ||
            !candidate_result(solver, target, k ? &result : &first_result)) {
            results_differ = false;
            break;
        }
        if (!k) {
            continue;
        }
        SameTy same_result = same_ty(bind, first_result, result);
        if (same_result == SAME_UNKNOWN || other.count != first.count) {
            results_differ = false;
            break;
        }
        results_differ |= same_result == SAME_NO;
        const MsfSemaParam *first_items = param_buf_cdata(&first);
        const MsfSemaParam *other_items = param_buf_cdata(&other);
        bool same_params = true;
        for (uint32_t i = 0; i < first.count; i++) {
            if (first_items[i].label != other_items[i].label ||
                same_ty(bind, first_items[i].type, other_items[i].type) != SAME_YES) {
                same_params = false;
                break;
            }
        }
        if (!same_params) {
            results_differ = false;
            break;
        }
    }
    param_buf_free(&first);
    param_buf_free(&other);
    return results_differ;
}


static int32_t candidate_module_id(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return -2;
    }
    if (msf_sema_is_place(target)) {
        uint32_t idx = msf_sema_place_index(target);
        return idx < bind->place_from.n ? (int32_t)bind->place_from.v[idx].module : -2;
    }
    return -1;
}

/*
 * Is a forced tied call a settled ambiguity: base (if any) is known and not guessed, every
 * argument has a settled non-closure type, and either:
 *   (a) every candidate is a file-local declaration, or
 *   (b) tied fitting candidates have no unknown-type measures, come from at least two distinct
 *       modules, and are either free calls or extensions on the same owner type (e.g. two imported
 *       modules defining the same top-level function or extension member).
 */
static bool settled_ambiguity(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    bool any_result_fits
) {
    if (!choice->as.choice.call || choice->as.choice.open || choice->as.choice.ncandidates < 2) {
        return false;
    }
    if (choice->as.choice.base != NONE) {
        const SolverType *bt = &solver->types[follow_bindings(solver, choice->as.choice.base)];
        if (bt->kind == TYPE_VARIABLE || bt->kind == TYPE_ERROR || bt->guessed) {
            return false;
        }
    }
    uint32_t literal_args = 0;
    const ConstraintArg *args = solver->call_args + choice->as.choice.args;
    for (uint32_t i = 0; i < choice->as.choice.nargs; i++) {
        const SolverType *at = &solver->types[follow_bindings(solver, args[i].t)];
        bool is_literal_var =
            at->kind == TYPE_VARIABLE && opt_has(solver->vars[at->as.var.info].lit_of);
        bool unsettled_var = at->kind == TYPE_VARIABLE && !is_literal_var;
        if (unsettled_var || at->kind == TYPE_ERROR || at->kind == TYPE_FUNCTION ||
            at->kind == TYPE_PARAMETER || at->guessed) {
            return false;
        }
        literal_args += is_literal_var;
    }

    bool all_local = true;
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        uint32_t target = solver->candidates[choice->as.choice.candidates + k];
        if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target)) {
            all_local = false;
            break;
        }
    }
    if (all_local) {
        return true;
    }
    if (!trials) {
        return false;
    }

    const Bind *bind = solver->bind;
    int32_t first_mod = -2;
    bool distinct_modules = false;
    uint32_t first_owner = MSF_SEMA_NO_NAME;
    bool same_owner = true;
    uint32_t nfitting = 0;
    for (uint32_t k = 0; k < choice->as.choice.ncandidates; k++) {
        if (!trials[k].fits || (any_result_fits && !trials[k].result_fits)) {
            continue;
        }
        if (trials[k].measures[MSF_SEMA_BY_UNKNOWN] > literal_args) {
            return false;
        }
        uint32_t target = solver->candidates[choice->as.choice.candidates + k];
        int32_t mod = candidate_module_id(bind, target);
        if (mod == -2) {
            return false;
        }
        if (nfitting == 0) {
            first_mod = mod;
            first_owner = trials[k].owner_name;
        } else {
            if (mod != first_mod) {
                distinct_modules = true;
            }
            if (trials[k].owner_name != first_owner) {
                same_owner = false;
            }
        }
        nfitting++;
    }
    return nfitting >= 2 && distinct_modules &&
           (choice->as.choice.base == NONE || same_owner);
}


/*
 * The `converts KIND ambiguous` rule of the call the choice is of (KIND the call's step's).
 */
static const MsfSemaConverts *ambiguous_diag_rule(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    if (!choice->as.choice.call || choice->node == NONE || choice->as.choice.open) {
        return NULL;
    }
    int32_t call_kind = next_step_kind(bind, choice->node);
    for (int32_t k = msf_sema_chain_first(&bind->rules->by_converts, call_kind);
         k >= 0; k = bind->rules->by_converts.next[k]) {
        if (bind->rules->converts[k].ambiguous) {
            return &bind->rules->converts[k];
        }
    }
    return NULL;
}


/* Is the call ambiguous as a rule says? choose.c makes such a forced choice
   CHOICE_AMBIGUOUS: none of its candidates. */
bool ambiguous_call(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    bool any_result_fits
) {
    const MsfSemaConverts *rule = ambiguous_diag_rule(solver, choice);
    if (!rule) {
        return false;
    }
    if (solver->types[follow_bindings(solver, choice->as.choice.result)].kind == TYPE_VARIABLE &&
        differ_only_in_results(solver, choice)) {
        return true;
    }
    return settled_ambiguity(solver, choice, trials, any_result_fits);
}


/* An ambiguous call: the rule's diagnostic at the call's name ({name} it). */
void report_ambiguous(Solver *solver, const Constraint *choice) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    Bind *bind = solver->bind;
    const MsfSemaConverts *rule = ambiguous_diag_rule(solver, choice);
    uint32_t name = choice->as.choice.name;
    if (!rule || rule->diag < 0 || !bind->members_closed ||
        (name == MSF_SEMA_NO_NAME && !name_of(bind, choice->node, &name))) {
        return;
    }
    add_diagnostic(
        bind, (MsfSemaDiag){ (uint32_t)rule->diag, node(bind, choice->node)->first, name,
                             MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME }
    );
}


/* ── A force of no optional ───────────────────────────────────────────── */

/*
 * Is the step a pattern's `?` (`case let z?`, `case 0?`): what it matches is optional, and what
 * its base says (z, 0) is what it wraps? Its chain's base is a name the chain declares there, or
 * the chain is the kid a place matches the subject against (`expects … match`: a `case` label's)
 * and the step is its last.
 */
bool optional_pattern(Bind *bind, uint32_t step_id) {
    uint32_t chain = bind->parent[step_id];
    if (chain == UINT32_MAX || !node(bind, chain)->nkids) {
        return false;
    }
    const MsfParserNode *chain_node = node(bind, chain);
    uint32_t base = kid(bind, chain_node, 0), place = bind->parent[chain];
    for (size_t d = 0; node(bind, base)->kind == MSF_PARSER_LEAF && d < bind->out->ndecls; d++) {
        if (!bind->out->decls[d].implicit && bind->out->decls[d].node == base) {
            return true;
        }
    }
    if (place == UINT32_MAX || kid(bind, chain_node, chain_node->nkids - 1) != step_id) {
        return false;
    }
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_expects, node(bind, place)->kind);
         r >= 0; r = bind->rules->by_expects.next[r]) {
        const MsfSemaExpects *expects = &bind->rules->expects[r];
        if (expects->nmatch &&
            (expects->kids || kid_in(bind, node(bind, place), expects->where) == chain)) {
            return true;
        }
    }
    return false;
}


/*
 * `x!` of a value of no optional type (`converts Force forced reports d values 'struct' 'enum'`): d
 * at the step, {name} its type, when the type is plain (type_is_plain) or a type parameter (no
 * optional, what it stands for not known in its body: `t!` of `t: T`). A step of a key path
 * (`\S.x!`): the `keypath` rule's `plain` diag, at the path's start. Not a pattern's `?`
 * (optional_pattern). Tests members_closed and guessed.
 */
void report_forced(Solver *solver, uint32_t step_id, uint32_t value) {
    Bind *bind = solver->bind;
    if (step_id == NONE || !bind->members_closed || optional_pattern(bind, step_id) ||
        solver->types[follow_bindings(solver, value)].guessed) {
        return;
    }
    const MsfSemaConverts *rule = NULL;
    for (int32_t k = msf_sema_chain_first(&bind->rules->by_converts, node(bind, step_id)->kind);
         k >= 0 && !rule; k = bind->rules->by_converts.next[k]) {
        if (bind->rules->converts[k].forced) {
            rule = &bind->rules->converts[k];
        }
    }
    MsfSemaTy type;
    if (!rule || rule->diag < 0 || !export_type(solver, value, &type, 0) ||
        msf_sema_ty_is_optional(type) ||
        (!ty_is_parameter_like(type) && !type_is_plain(bind, rule, type, 0))) {
        return;
    }
    uint32_t text = ty_spelled(bind, type, true);
    if (text == MSF_SEMA_NO_NAME) {
        return;
    }
    said_why(bind, rule->where, rule->nwhere);
    uint32_t path = bind->parent[step_id];
    bool of_path = bind->rules->keypath.plain >= 0 && path != UINT32_MAX &&
                   (int32_t)node(bind, path)->kind == bind->rules->keypath.node;
    add_diagnostic(
        bind, (MsfSemaDiag){ (uint32_t)(of_path ? bind->rules->keypath.plain : rule->diag),
                             node(bind, of_path ? path : step_id)->first, text, MSF_SEMA_NO_NAME,
                             MSF_SEMA_NO_NAME }
    );
}


