/*
 * decisions.c
 *
 * What the solution decided, kept for a compiler's back end (MSF_SEMA_DECISIONS: sema.h
 * MsfSemaDecision). Each choice among candidates is noted when choice_step makes it for good: the
 * candidate chosen (or none, and why), how sure it is, the map of the chosen's type parameters,
 * where each argument goes and the type each parameter takes. The types are the solver's then,
 * variables maybe. Once all is solved, keep_decisions turns the notes into the result's records
 * (MsfSemaResult.decisions, .substitutions, .arguments, .call_params), sorted by node, with a
 * record for each choice never made (MSF_SEMA_UNDECIDED).
 *
 *   note_decision     a choice made (choice_step), as choose made it
 *   note_initializer  a call of a type's implicit initializer, which has no candidate of its own
 *   decision_unsure   what the arguments' types were when the choice's result was made
 *   note_member_use   a member a bare name refers to with no choice (`p` in a method)
 *   keep_decisions    the records, once all is solved
 *
 * The notes (Solver.raw_*) are made outside of any trial: undo_trial takes back the types, the
 * pool and the constraints a candidate tried made, not these tables, so only a choice made for
 * good may be noted. note_decision reads the map of the chosen's type parameters from
 * Solver.callee_*, which the last target_type wrote: choose makes the chosen's type last, and
 * choice_step notes the decision before anything makes another type. conversions.c reads the
 * notes too (keep_conversions: the conversion of a chosen member's base), and free_decisions frees
 * its tables with these.
 *
 * Two questions the choosing asks live here, because the records answer them too: declares_type
 * (a type's declaration standing for its implicit initializer: MsfSemaDecision.initializer) and
 * witnessed_on (a protocol's requirement found on a concrete type, kept as the type's witness: the
 * rules' `witnessed`). Which candidate is best is choose.c's; what the witness is,
 * requirement_witness's (types/witness.c).
 */

#include "internal.h"


/*
 * How a choice came out (choose's Choice), as the result says it (MSF_SEMA_DECIDED_…). CHOICE_ONE
 * is DECIDED_ONE; CHOICE_WAIT is never noted (choice_step leaves a waiting choice for later), and
 * would be DECIDED_ONE too.
 */
static uint8_t decided_how(Choice outcome) {
    switch (outcome) {
    case CHOICE_TIE:
        return MSF_SEMA_DECIDED_TIE;
    case CHOICE_RECOVERY:
        return MSF_SEMA_DECIDED_RECOVERY;
    case CHOICE_AMBIGUOUS:
        return MSF_SEMA_DECIDED_AMBIGUOUS;
    case CHOICE_NONE:
        return MSF_SEMA_DECIDED_NONE;
    case CHOICE_LIMIT:
        return MSF_SEMA_UNDECIDED;
    default:
        return MSF_SEMA_DECIDED_ONE;
    }
}


/*
 * Whether the target is a type's own declaration (`struct S`, of type S.Type), the file's or
 * another file's, standing in a call for the type's implicit initializer (the memberwise one
 * target_type makes). MSF_SEMA_OUTSIDE is not.
 */
bool declares_type(Solver *solver, uint32_t target) {
    Bind *bind = solver->bind;

    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }

    if (!msf_sema_is_place(target)) {
        const MsfDecl *decl = &bind->out->decls[target];
        const MsfSemaTyped *rule = typed_rule(bind, decl);

        return !decl->implicit && rule && rule->how == MSF_SEMA_TYPED_ITSELF &&
               msf_sema_ty_is_metatype(decl->type);
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];

    return from->from != FROM_MODULE &&
           msf_sema_ty_is_metatype(
               module_decl_at(bind->universe[from->module], from->from, from->index)->type
           );
}


/*
 * A parameter of the chosen as its type made it (params[k] of the function type `chosen_type`):
 * its label and flags, the type it takes there (argument_place), and its type as declared.
 *
 * One that takes many as written (`Int...`: MSF_SEMA_PARAM_COLLECTED) has no place the call
 * checks when argument_place gives the error type: its place is left NONE, and keep_call_params
 * makes it of the declared type and the decision's map once all is solved. The declared type's
 * `guess` mark is cleared, so that it is made as the type written (`Int`; the summary marks a
 * parameter that takes many: not what it is, an array of it). It is cleared for every parameter
 * here; target_type clears it for a collected one only.
 */
static RawParam
raw_param(Solver *solver, uint32_t chosen_type, const MsfSemaParam *params, uint32_t k) {
    RawParam param = { params[k].label, params[k].flags, argument_place(solver, chosen_type, params, k),
                       params[k].type };

    param.declared.guess = false;

    if ((params[k].flags & MSF_SEMA_PARAM_COLLECTED) &&
        solver->types[follow_bindings(solver, param.place)].kind == TYPE_ERROR) {
        param.place = NONE;
    }

    return param;
}


/*
 * The type the chosen candidate is a member of, as found (candidate_base); NONE: none. An
 * initializer looked up on a value's type (`self.init(x)`: as.choice.on_value) is kept on that
 * type, not its metatype (a dynamic Self's class: RawDecision.dynamic_self, made that Self once
 * all is solved).
 */
static uint32_t decision_base(Solver *solver, const Constraint *choice, uint32_t chosen) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    uint32_t base = candidate_base(solver, choice, chosen);

    if (choice->as.choice.on_value && base != NONE &&
        solver->types[follow_bindings(solver, base)].kind == TYPE_METATYPE) {
        base = type_arg(solver, follow_bindings(solver, base), 0);
    }

    return base;
}


/*
 * Where each argument of the call goes, into Solver.raw_args: its node, label and trailing mark,
 * and the parameter param_of[i] names when it is one of the nparams; else, or with param_of NULL,
 * none (UINT32_MAX, as MsfSemaArgument.param says it).
 */
static void
note_call_arguments(Solver *solver, const Constraint *call, const uint32_t *param_of, uint32_t nparams) {
    uint32_t args_at = NONE;
    uint32_t nargs = constraint_call_args(call, &args_at);

    for (uint32_t i = 0; i < nargs; i++) {
        const ConstraintArg *argument = &solver->call_args[args_at + i];
        uint32_t param = param_of ? param_of[i] : UINT32_MAX;

        PUSH(
            solver, solver->raw_args, solver->nraw_args, solver->raw_args_cap,
            ((RawArg){ argument->node, argument->label, param < nparams ? param : UINT32_MAX,
                       argument->trailing })
        );
    }
}


/*
 * Keeps a decision whose records were pushed since it was started (its subs, args and params:
 * where the tables stood then): their counts are what the tables grew by. Its index in
 * Solver.raw_decisions; NONE when memory has run out (the solver fails then).
 */
static uint32_t push_decision(Solver *solver, RawDecision decision) {
    decision.nsubs = solver->nraw_subs - decision.subs;
    decision.nargs = solver->nraw_args - decision.args;
    decision.nparams = solver->nraw_params - decision.params;

    PUSH(solver, solver->raw_decisions, solver->nraw_decisions, solver->raw_decisions_cap, decision);
    if (solver->out_of_memory) {
        return NONE;
    }
    uint32_t idx = solver->nraw_decisions - 1;
    if ((!decision.initializer || decision.dynamic_self) &&
        decision.how != MSF_SEMA_DECIDED_RECOVERY && decision.how != MSF_SEMA_DECIDED_NONE &&
        decision.how != MSF_SEMA_DECIDED_AMBIGUOUS) {
        record_base_conversion(
            solver, decision.node, decision.target, decision.base, &solver->raw_decisions[idx]
        );
    }
    return idx;
}


/*
 * Classifies a decision's candidate target so MSF_SEMA_TARGET_NONE and MSF_SEMA_TARGET_OUTSIDE
 * stay distinct even though both carry UINT32_MAX in `target`.
 */
static uint8_t decision_target_kind(bool has_target, uint32_t target) {
    if (!has_target) {
        return MSF_SEMA_TARGET_NONE;
    }
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_TARGET_OUTSIDE;
    }
    if (msf_sema_is_place(target)) {
        return MSF_SEMA_TARGET_PLACE;
    }
    return MSF_SEMA_TARGET_DECL;
}


/*
 * Notes a choice made for good (choice_step): `chosen` the index of the candidate chosen among
 * the choice's (NONE: none, and `outcome` says why), its type `chosen_type`, and, of a call, its
 * parameters and where each argument goes (param_of). The map of its type parameters is read from
 * Solver.callee_* (the chosen's type was the last made). Its index in Solver.raw_decisions, for
 * decision_unsure; NONE: not kept (no MSF_SEMA_DECISIONS, or memory ran out).
 */
uint32_t note_decision(
    Solver *solver,
    uint32_t choice_index,
    const Constraint *choice,
    uint32_t chosen,
    Choice outcome,
    bool several,
    uint32_t chosen_type,
    const uint32_t *param_of,
    const MsfSemaParam *params,
    uint32_t nparams
) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    if (solver->probing_closure) {
        return NONE;
    }
    uint32_t target = chosen == NONE ? NONE : solver->candidates[choice->as.choice.candidates + chosen];
    uint8_t target_kind = decision_target_kind(chosen != NONE, target);
    RawDecision decision = { .constraint = choice_index,
                             .node = choice->node,
                             .target = target,
                             .how = decided_how(outcome),
                             .target_kind = target_kind,
                             .several = several,
                             .call = choice->as.choice.call,
                             .fn = chosen == NONE ? NONE : chosen_type,
                             .base = chosen == NONE ? NONE : decision_base(solver, choice, chosen),
                             .dynamic_self = choice->as.choice.on_value == ON_DYNAMIC_SELF,
                             .subs = solver->nraw_subs,
                             .args = solver->nraw_args,
                             .params = solver->nraw_params };

    decision.on_guess = choice->as.choice.base != NONE &&
                        solver->types[follow_bindings(solver, choice->as.choice.base)].guessed;
    decision.initializer = choice->as.choice.call &&
                           (target_kind == MSF_SEMA_TARGET_DECL || target_kind == MSF_SEMA_TARGET_PLACE) &&
                           declares_type(solver, target);

    if (chosen != NONE) {
        /* Type parameters, parameters, and arguments are all dynamic; records are never cut. */
        decision.cut = false;

        /* Only commit candidate-specific generic substitutions for definite winners (CHOICE_ONE). */
        if (outcome == CHOICE_ONE) {
            for (uint32_t i = 0; i < solver->ncallee; i++) {
                PUSH(
                    solver, solver->raw_subs, solver->nraw_subs, solver->raw_subs_cap,
                    ((RawSub){ solver->callee[i].name, solver->callee[i].type, solver->callee[i].own })
                );
            }
        }

        for (uint32_t k = 0; choice->as.choice.call && k < nparams; k++) {
            RawParam param = raw_param(solver, chosen_type, params, k);
            if (param.declared.nargs > 0) {
                tyargs_pin(solver->bind);
            }
            PUSH(solver, solver->raw_params, solver->nraw_params, solver->raw_params_cap, param);
        }
    }

    if (choice->as.choice.call) {
        note_call_arguments(solver, choice, chosen != NONE ? param_of : NULL, nparams);
    }

    return push_decision(solver, decision);
}


/*
 * Notes a call of a type's implicit initializer (step.c implicit_initializer: it has no candidate
 * of its own to choose) as a decision: the type's declaration (target; NONE: not the file's), the
 * type made (the decision's type), the type's map (type_params: its parameters as the call puts
 * them), the parameters (their places made once all is solved, of their declared types and the
 * map) and where each argument goes. Its index in Solver.raw_decisions; NONE: not kept.
 */
uint32_t note_initializer(
    Solver *solver,
    uint32_t call_index,
    const Constraint *call,
    uint32_t target,
    uint32_t type,
    const TypeParamMap *type_params,
    const MsfSemaParam *params,
    uint32_t nparams,
    const uint32_t *param_of
) {
    if (solver->probing_closure) {
        return NONE;
    }
    RawDecision decision = { .constraint = call_index,
                             .node = call->node,
                             .target = target,
                             .how = MSF_SEMA_DECIDED_ONE,
                             .target_kind = decision_target_kind(target != NONE, target),
                             .call = true,
                             .initializer = true,
                             .fn = type,
                             .base = call->as.member.on_value == ON_DYNAMIC_SELF ? type : NONE,
                             .dynamic_self = call->as.member.on_value == ON_DYNAMIC_SELF,
                             .subs = solver->nraw_subs,
                             .args = solver->nraw_args,
                             .params = solver->nraw_params };

    decision.cut = false;

    const uint32_t *names = type_param_names(type_params);
    const uint32_t *types = type_param_types(type_params);
    for (uint32_t i = 0; i < type_params->count; i++) {
        PUSH(
            solver, solver->raw_subs, solver->nraw_subs, solver->raw_subs_cap,
            ((RawSub){ names[i], types[i], false })
        );
    }

    for (uint32_t k = 0; k < nparams; k++) {
        RawParam param = { params[k].label, params[k].flags, NONE, params[k].type };

        param.declared.guess = false; /* (as raw_param's) */
        if (param.declared.nargs > 0) {
            tyargs_pin(solver->bind);
        }
        PUSH(solver, solver->raw_params, solver->nraw_params, solver->raw_params_cap, param);
    }

    note_call_arguments(solver, call, param_of, nparams);

    return push_decision(solver, decision);
}


/*
 * Notes a member a bare name refers to with no choice among candidates (`p` in a method: one
 * declaration of the file), with the type its implicit self is (base), for the conversion of that
 * base (conversions.c). Nothing without MSF_SEMA_DECISIONS, or with no base (NONE).
 */
void note_member_use(Solver *solver, uint32_t node, uint32_t target, uint32_t base) {
    if (solver->probing_closure) {
        return;
    }
    if (solver->bind->decisions && base != NONE) {
        PUSH(
            solver, solver->raw_members, solver->nraw_members, solver->raw_members_cap,
            ((RawMember){ node, target, base })
        );
        if (!solver->out_of_memory) {
            record_base_conversion(solver, node, target, base, NULL);
        }
    }
}


/*
 * Marks a decision noted (its index from note_decision; NONE or out of range: nothing) as made on
 * a guess or with an argument not known yet, as choice_step saw its arguments when it made the
 * result. The marks only add.
 */
void decision_unsure(Solver *solver, uint32_t decision, bool on_guess, bool unsure) {
    if (decision == NONE || decision >= solver->nraw_decisions) {
        return;
    }

    solver->raw_decisions[decision].on_guess |= on_guess;
    solver->raw_decisions[decision].unsure |= unsure;
}


/* ============================================================
 * THE RECORDS, ONCE ALL IS SOLVED
 * ============================================================ */

/*
 * A type of the solver's as the result keeps it, into *out. False, *out none: no type (NONE), or
 * not known through (export_type: a variable left).
 */
static bool final_ty(Solver *solver, uint32_t type, MsfSemaTy *out) {
    *out = ty_none();

    if (type == NONE || !export_type(solver, type, out, 0)) {
        *out = ty_none();
        return false;
    }

    return true;
}


/* The first token of a decision's node; UINT32_MAX: no node (NONE), or not one of the tree's. */
static uint32_t node_token(const Bind *bind, uint32_t node_id) {
    return node_id != NONE && node_id < bind->tree->nnodes ? node(bind, node_id)->first : UINT32_MAX;
}


/*
 * Sorts the decisions by node, those of one node in the order they were made: a stable merge
 * sort, `scratch` with room for n.
 */
static void sort_by_node(MsfSemaDecision *decisions, size_t n, MsfSemaDecision *scratch) {
    if (n < 2) {
        return;
    }

    size_t half = n / 2;

    sort_by_node(decisions, half, scratch);
    sort_by_node(decisions + half, n - half, scratch);

    size_t left = 0, right = half, merged = 0;

    while (left < half || right < n) {
        bool take_left = right >= n || (left < half && decisions[left].node <= decisions[right].node);

        scratch[merged++] = take_left ? decisions[left++] : decisions[right++];
    }

    memcpy(decisions, scratch, n * sizeof *decisions);
}


/*
 * Whether a module's member is a protocol's requirement: a member (not a type parameter) of a
 * protocol's own declaration, not of an extension of it. The protocol's name is added to the
 * file's names to ask; when memory runs out there, the answer is no.
 */
static bool is_protocol_requirement(Bind *bind, const MsfModule *module, const ModuleDecl *member) {
    if (member->owner == UINT32_MAX || member->parameter) {
        return false;
    }

    const ModuleType *owner = &module->types.v[member->owner];

    if (owner->extends) {
        return false;
    }

    uint32_t name = msf_names_add_from(bind->names, &module->names, owner->name);
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return false;
    }

    return type_is_protocol(bind, name);
}


/*
 * Whether the target, found on `base`, is a protocol's requirement found on a concrete type, which
 * the rules make stand for the type's witness of it (`witnessed`, but not with a fact of
 * `witnessed_but`): a member declared outside the file (a place: not NONE, not MSF_SEMA_OUTSIDE)
 * that a protocol declares, on a nominal type that is no protocol (a static one's: on the type
 * itself). *type_name, when not NULL: that type's name.
 */
bool witnessed_on(Solver *solver, uint32_t target, uint32_t base, uint32_t *type_name) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;

    if (!rules->witnessed || !msf_sema_is_place(target) || base == NONE) {
        return false;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];

    if (from->from != FROM_MEMBER) {
        return false;
    }

    const MsfModule *module = bind->universe[from->module];
    const ModuleDecl *member = &module->members.v[from->index];

    if (msf_sema_facts_some(member->facts, rules->witnessed_but) ||
        !is_protocol_requirement(bind, module, member)) {
        return false;
    }

    base = follow_bindings(solver, base);

    if (solver->types[base].kind == TYPE_METATYPE && solver->types[base].nargs) {
        base = follow_bindings(solver, type_arg(solver, base, 0));
    }

    if (solver->types[base].kind != TYPE_NOMINAL || type_is_protocol(bind, solver->types[base].name)) {
        return false;
    }

    if (type_name) {
        *type_name = solver->types[base].name;
    }

    return true;
}


/*
 * Resolve a protocol requirement chosen on a concrete type to its witness, for both decision
 * records and the receiver effects of a solved call.
 */
static bool witness_of_chosen(Solver *solver, const RawDecision *raw, MsfSemaWitness *witness) {
    Bind *bind = solver->bind;
    uint32_t type_name;

    if (raw->target_kind != MSF_SEMA_TARGET_PLACE || raw->how != MSF_SEMA_DECIDED_ONE ||
        !witnessed_on(solver, raw->target, raw->base, &type_name)) {
        return false;
    }

    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(raw->target)];
    *witness = requirement_witness(bind, type_name, from->module, from->index);
    return true;
}


/* A decision's substitutions into out->substitutions at *nsubs (moved on), their types final. */
static void
keep_substitutions(Solver *solver, const RawDecision *raw, MsfSemaResult *out, size_t *nsubs) {
    for (uint32_t i = 0; i < raw->nsubs; i++) {
        const RawSub *sub = &solver->raw_subs[raw->subs + i];
        MsfSemaSubstitution substitution = { .name = sub->name, .own = sub->own };

        substitution.known = final_ty(solver, sub->type, &substitution.type);
        out->substitutions[(*nsubs)++] = substitution;
    }
}


/* A decision's arguments into out->arguments at *nargs (moved on), as noted. */
static void keep_arguments(Solver *solver, const RawDecision *raw, MsfSemaResult *out, size_t *nargs) {
    for (uint32_t i = 0; i < raw->nargs; i++) {
        const RawArg *argument = &solver->raw_args[raw->args + i];

        out->arguments[(*nargs)++] =
            (MsfSemaArgument){ argument->node, argument->label, argument->param, argument->trailing };
    }
}


/*
 * A decision's parameters as the call uses them into out->call_params at *nparams (moved on):
 * label, flags, how many of its arguments go to each, and the type each takes. A parameter whose
 * place was not made with the choice (RawParam.place NONE) is made now, of its declared type and
 * the decision's map: its substitutions (the first TYPE_PARAMETER_ROOM), any other type parameter
 * rigid. That makes new types in the solver.
 */
static void
keep_call_params(Solver *solver, const RawDecision *raw, MsfSemaResult *out, size_t *nparams) {
    TypeParamMap map = { .count = 0, .fresh = false };

    for (uint32_t i = 0; i < raw->nsubs; i++) {
        type_param_map_add(
            solver, &map, solver->raw_subs[raw->subs + i].name, solver->raw_subs[raw->subs + i].type
        );
    }

    for (uint32_t k = 0; k < raw->nparams; k++) {
        RawParam param = solver->raw_params[raw->params + k];
        MsfSemaCallParam kept = { .label = param.label, .flags = param.flags };

        for (uint32_t i = 0; i < raw->nargs; i++) {
            kept.nargs += solver->raw_args[raw->args + i].param == k;
        }

        uint32_t place =
            param.place != NONE ? param.place : instantiate_type(solver, param.declared, &map, 0);

        kept.known = final_ty(solver, place, &kept.type);
        out->call_params[(*nparams)++] = kept;
    }

    type_param_map_free(&map);
}


/*
 * The result's record of a decision noted, appended to out->decisions, its records to the
 * result's tables at *nsubs, *nargs, *nparams (moved on past them): its types as the solution has
 * them (a variable left: not known), its token, the witness of a requirement chosen. The target is
 * kept as noted: NONE is the record's none (UINT32_MAX), the same value. The tables have the room:
 * keep_decisions sized them by the notes.
 */
static void keep_decision(
    Solver *solver,
    const RawDecision *raw,
    MsfSemaResult *out,
    size_t *nsubs,
    size_t *nargs,
    size_t *nparams
) {
    MsfSemaDecision kept = { .node = raw->node,
                             .how = raw->how,
                             .several = raw->several,
                             .on_guess = raw->on_guess,
                             .unsure = raw->unsure,
                             .call = raw->call,
                             .initializer = raw->initializer,
                             .cut = raw->cut,
                             .target_kind = raw->target_kind,
                             .target = raw->target,
                             .subs = (uint32_t)*nsubs,
                             .nsubs = raw->nsubs,
                             .args = (uint32_t)*nargs,
                             .nargs = raw->nargs,
                             .params = (uint32_t)*nparams,
                             .nparams = raw->nparams };

    kept.token = node_token(solver->bind, raw->node);
    final_ty(solver, raw->fn, &kept.type);
    MsfSemaWitness witness;
    if (witness_of_chosen(solver, raw, &witness)) {
        kept.requirement = witness.requirement;
        kept.witness = witness.status;
        if (witness.status == MSF_SEMA_WITNESS_FOUND) {
            kept.chosen = witness.witness;
        }
    }
    keep_substitutions(solver, raw, out, nsubs);
    keep_arguments(solver, raw, out, nargs);
    keep_call_params(solver, raw, out, nparams);

    out->decisions[out->ndecisions++] = kept;
}


/*
 * Marks in decided[] (a byte per constraint) each constraint a decision was noted for. How many
 * choices among candidates (CONSTRAINT_CHOICE) were never decided.
 */
static uint32_t mark_decided(const Solver *solver, uint8_t *decided) {
    uint32_t undecided = 0;

    for (uint32_t i = 0; i < solver->nraw_decisions; i++) {
        if (solver->raw_decisions[i].constraint < solver->nconstraints) {
            decided[solver->raw_decisions[i].constraint] = 1;
        }
    }

    for (uint32_t ci = 0; ci < solver->nconstraints; ci++) {
        undecided += solver->constraints[ci].kind == CONSTRAINT_CHOICE && !decided[ci];
    }

    return undecided;
}


/*
 * The record of a choice never made (MSF_SEMA_UNDECIDED: the solving ended before it was forced):
 * no candidate, no type, its records empty at the tables' ends.
 */
static MsfSemaDecision undecided_record(
    const Bind *bind,
    const Constraint *choice,
    size_t nsubs,
    size_t nargs,
    size_t nparams
) {
    assert(choice->kind == CONSTRAINT_CHOICE);
    return (MsfSemaDecision){ .node = choice->node,
                              .how = MSF_SEMA_UNDECIDED,
                              .call = choice->as.choice.call,
                              .token = node_token(bind, choice->node),
                              .target_kind = MSF_SEMA_TARGET_NONE,
                              .target = UINT32_MAX,
                              .subs = (uint32_t)nsubs,
                              .args = (uint32_t)nargs,
                              .params = (uint32_t)nparams };
}


/*
 * MSF_SEMA_DECISIONS: each decision noted as MsfSemaResult.decisions (with .substitutions,
 * .arguments, .call_params), once all is solved; then a record for each choice among candidates
 * never made. Only CONSTRAINT_CHOICE counts: a member or an operator never looked up (its
 * constraint not yet a choice) leaves no record. The records are sorted by node, those of one node
 * in the order made. False when memory ran out.
 */
bool keep_decisions(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;

    if (!bind->decisions) {
        return true;
    }

    uint8_t *decided = new_zeroed_array(solver->nconstraints + 1, sizeof *decided);

    if (!decided) {
        return false;
    }

    uint32_t undecided = mark_decided(solver, decided);
    size_t count = solver->nraw_decisions + undecided;

    out->decisions = new_array(count + 1, sizeof *out->decisions);
    out->substitutions = new_array(solver->nraw_subs + 1, sizeof *out->substitutions);
    out->arguments = new_array(solver->nraw_args + 1, sizeof *out->arguments);
    out->call_params = new_array(solver->nraw_params + 1, sizeof *out->call_params);

    bool ok = out->decisions && out->substitutions && out->arguments && out->call_params;
    size_t nsubs = 0, nargs = 0, nparams = 0;

    for (uint32_t i = 0; ok && i < solver->nraw_decisions; i++) {
        keep_decision(solver, &solver->raw_decisions[i], out, &nsubs, &nargs, &nparams);
    }

    for (uint32_t ci = 0; ok && ci < solver->nconstraints; ci++) {
        const Constraint *choice = &solver->constraints[ci];

        if (choice->kind == CONSTRAINT_CHOICE && !decided[ci]) {
            out->decisions[out->ndecisions++] = undecided_record(bind, choice, nsubs, nargs, nparams);
        }
    }

    out->nsubstitutions = nsubs;
    out->narguments = nargs;
    out->ncall_params = nparams;
    free(decided);

    MsfSemaDecision *scratch = ok ? new_array(out->ndecisions + 1, sizeof *scratch) : NULL;
    bool sorted = scratch != NULL;

    if (sorted) {
        sort_by_node(out->decisions, out->ndecisions, scratch);
    }

    free(scratch);
    return ok && sorted;
}


/* A mutating protocol requirement may be fulfilled by a nonmutating method. */
static bool nonmutating_witness(Solver *solver, const RawDecision *decision) {
    Bind *bind = solver->bind;
    int32_t mutating = bind->rules->mutating_base_fact;
    MsfSemaFacts facts;
    MsfSemaWitness witness;
    if (mutating < 0 || decision->target_kind != MSF_SEMA_TARGET_PLACE ||
        !facts_of_target(bind, decision->target, &facts) ||
        !msf_sema_facts_has(facts, mutating) ||
        !witness_of_chosen(solver, decision, &witness) ||
        witness.status != MSF_SEMA_WITNESS_FOUND) {
        return false;
    }
    uint32_t entry = msf_sema_entry_decl(bind->out, witness.witness);
    if (entry != UINT32_MAX) {
        return facts_of_target(bind, entry, &facts) && !msf_sema_facts_has(facts, mutating);
    }
    MsfDeclInfo info;
    return msf_decl_info(witness.witness, &info) && !msf_sema_facts_has(info.facts, mutating);
}


bool export_solved_calls(Solver *solver) {
    Bind *bind = solver->bind;
    uint32_t ncalls = 0, nargs = 0;
    for (uint32_t i = 0; i < solver->nraw_decisions; i++) {
        const RawDecision *dec = &solver->raw_decisions[i];
        if (!dec->call || dec->initializer || dec->on_guess || dec->node == NONE ||
            dec->how != MSF_SEMA_DECIDED_ONE) {
            continue;
        }
        ncalls++;
        nargs += dec->nargs;
    }
    if (!ncalls) {
        return true;
    }
    if (!chains_init(&bind->calls_by_node, ncalls, ncalls)) {
        bind->out->out_of_memory = true;
        return false;
    }
    bind->solved_calls = new_array(ncalls, sizeof *bind->solved_calls);
    bind->solved_call_args = nargs ? new_array(nargs, sizeof *bind->solved_call_args) : NULL;
    if (!bind->solved_calls || (nargs && !bind->solved_call_args)) {
        bind->out->out_of_memory = true;
        return false;
    }
    uint32_t ci = 0, ai = 0;
    for (uint32_t i = 0; i < solver->nraw_decisions; i++) {
        const RawDecision *dec = &solver->raw_decisions[i];
        if (!dec->call || dec->initializer || dec->on_guess || dec->node == NONE ||
            dec->how != MSF_SEMA_DECIDED_ONE) {
            continue;
        }
        uint32_t first = ai;
        for (uint32_t k = 0; k < dec->nargs; k++) {
            const RawArg *ra = &solver->raw_args[dec->args + k];
            MsfSemaTy pty = ra->param < dec->nparams
                                ? solver->raw_params[dec->params + ra->param].declared
                                : ty_none();
            uint8_t pflags = ra->param < dec->nparams
                                 ? solver->raw_params[dec->params + ra->param].flags
                                 : 0;
            bind->solved_call_args[ai++] = (SolvedCallArg){
                .arg_node = ra->node, .param_declared = pty, .param_flags = pflags
            };
        }
        uint32_t solved_target = (dec->target_kind == MSF_SEMA_TARGET_DECL ||
                                  dec->target_kind == MSF_SEMA_TARGET_PLACE)
                                     ? dec->target
                                     : MSF_SEMA_OUTSIDE;
        bind->solved_calls[ci] = (SolvedCall){ .callee_node = dec->node,
                                              .target = solved_target,
                                              .args_first = first,
                                              .nargs = dec->nargs,
                                              .nonmutating_witness = nonmutating_witness(solver, dec) };
        chains_push(&bind->calls_by_node, dec->node, (int32_t)ci);
        ci++;
    }
    bind->nsolved_calls = ci;
    bind->nsolved_call_args = ai;
    return true;
}

/* Frees the notes (Solver.raw_*), and conversions.c's notes and trace with them. */
void free_decisions(Solver *solver) {
    free(solver->raw_decisions);
    solver->raw_decisions = NULL;
    solver->nraw_decisions = 0;
    solver->raw_decisions_cap = 0;

    free(solver->raw_subs);
    solver->raw_subs = NULL;
    solver->nraw_subs = 0;
    solver->raw_subs_cap = 0;

    free(solver->raw_args);
    solver->raw_args = NULL;
    solver->nraw_args = 0;
    solver->raw_args_cap = 0;

    free(solver->raw_params);
    solver->raw_params = NULL;
    solver->nraw_params = 0;
    solver->raw_params_cap = 0;

    free(solver->raw_members);
    solver->raw_members = NULL;
    solver->nraw_members = 0;
    solver->raw_members_cap = 0;

    free(solver->conversion_values);
    solver->conversion_values = NULL;
    solver->nconversion_values = 0;
    solver->conversion_values_cap = 0;

    free(solver->conversion_parts);
    solver->conversion_parts = NULL;
    solver->nconversion_parts = 0;
    solver->conversion_parts_cap = 0;

    free(solver->applied_conversions);
    solver->applied_conversions = NULL;
    solver->napplied_conversions = 0;
    solver->applied_conversions_cap = 0;

    free(solver->applied_steps);
    solver->applied_steps = NULL;
    solver->napplied_steps = 0;
    solver->applied_steps_cap = 0;

    free(solver->applied_sources);
    solver->applied_sources = NULL;
    solver->napplied_sources = 0;
    solver->applied_sources_cap = 0;

    free(solver->trace);
    solver->trace = NULL;
    solver->ntrace = 0;
    solver->trace_cap = 0;
}
