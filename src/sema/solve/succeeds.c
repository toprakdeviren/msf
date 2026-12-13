/*
 * succeeds.c
 *
 * A cast that surely succeeds (`succeeds Cast 'as' '?' reports d`): `3 as? Int`, or `error as?
 * NSError` through a `bridges` pair. Such a cast is noted while the constraints are made, and
 * reported once everything is solved, when its value's type and its own are known through:
 *
 *   succeeds_rule      the `succeeds` rule of a cast node, if one is for it
 *   note_cast          a cast of such a rule, with its value's type and its own (from chains.c)
 *   report_succeeding  each noted cast whose value surely converts to its type (solve.c)
 *
 * Which casts these are, which types bridge and which collections cast element by element
 * (`covariant`) is the spec's. Whether a value converts is converts_to's (unify.c). Only the
 * Solver.casts list is this file's.
 */

#include "internal.h"


/*
 * The `succeeds` rule of the node `cast_id`: the first of the node's kind whose words are all its
 * word kids; -1 none.
 */
int32_t succeeds_rule(Bind *bind, uint32_t cast_id) {
    const MsfParserNode *cast = node(bind, cast_id);
    for (int32_t k = msf_sema_chain_first(&bind->rules->by_succeeds, cast->kind); k >= 0;
         k = bind->rules->by_succeeds.next[k]) {
        if (words_only(bind, cast, bind->rules->succeeds[k].words)) {
            return k;
        }
    }
    return -1;
}


/*
 * Notes the cast node `cast_id`, of a value of type `have` cast to `want`, when a `succeeds` rule
 * is for it: Solver.casts, read by report_succeeding. Nothing for any other cast.
 */
void note_cast(Solver *solver, uint32_t cast_id, uint32_t have, uint32_t want) {
    int32_t rule = succeeds_rule(solver->bind, cast_id);
    if (rule >= 0) {
        PUSH(
            solver, solver->casts, solver->ncasts, solver->casts_cap,
            ((Cast){ .node = cast_id, .have = have, .want = want, .rule = rule })
        );
    }
}


/* Are both types of the `covariant` ones (`[1] as? [Int]`: cast element by element)? */
static bool both_covariant(Solver *solver, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    return have_type->kind == TYPE_NOMINAL && want_type->kind == TYPE_NOMINAL &&
           spelled_in(bind, bind->rules->covariants, have_type->name) &&
           spelled_in(bind, bind->rules->covariants, want_type->name);
}


/* The type as a message says it; MSF_SEMA_NO_NAME: not known. */
static uint32_t spelled_for_message(Solver *solver, uint32_t type) {
    MsfSemaTy written;
    if (!export_type(solver, type, &written, 0)) {
        return MSF_SEMA_NO_NAME;
    }
    uint32_t aka = MSF_SEMA_NO_NAME;
    uint32_t text = ty_shown(solver->bind, written, true, &aka);
    if (text != MSF_SEMA_NO_NAME) {
        note_aka(solver->bind, text, aka);
    }
    return text;
}


/*
 * True when `have` is exactly one optional layer deeper than `want`, and what that layer wraps
 * converts directly to the peeled `want` (e.g., `Int? as! Int`, `CFBoolean? as! NSNumber`).
 */
static bool cast_only_unwraps_once(Solver *solver, uint32_t have, uint32_t want) {
    while (solver->types[have].kind == TYPE_OPTIONAL && solver->types[want].kind == TYPE_OPTIONAL) {
        have = follow_bindings(solver, type_arg(solver, have, 0));
        want = follow_bindings(solver, type_arg(solver, want, 0));
    }
    if (solver->types[have].kind != TYPE_OPTIONAL || solver->types[want].kind == TYPE_OPTIONAL) {
        return false;
    }
    uint32_t unwrapped = follow_bindings(solver, type_arg(solver, have, 0));
    if (solver->types[unwrapped].kind == TYPE_OPTIONAL) {
        return false;
    }
    return converts_to(solver, unwrapped, want, -1, 0) == CONVERTS_YES;
}


/*
 * Once everything is solved: each noted cast whose value surely converts or bridges to its type
 * (unify.c value_always_casts_to), or only unwraps one optional layer for an `unwrap` rule, gets
 * its rule's diagnostic at the cast.
 */
void report_succeeding(Solver *solver) {
    Bind *bind = solver->bind;
    if (!bind->members_closed) {
        return;
    }
    for (uint32_t i = 0; i < solver->ncasts; i++) {
        const Cast *cast = &solver->casts[i];
        uint32_t have = follow_bindings(solver, cast->have), want = follow_bindings(solver, cast->want);
        if (!fully_known(solver, have, 0) || !fully_known(solver, want, 0) ||
            solver->types[have].guessed) {
            continue;
        }
        const MsfSemaSucceeds *rule = &bind->rules->succeeds[cast->rule];
        bool matched = rule->unwrap
            ? cast_only_unwraps_once(solver, have, want)
            : (!both_covariant(solver, have, want) && value_always_casts_to(solver, have, want));
        if (!matched) {
            continue;
        }

        uint32_t have_text = spelled_for_message(solver, have),
                 want_text = spelled_for_message(solver, want);
        if (have_text == MSF_SEMA_NO_NAME || want_text == MSF_SEMA_NO_NAME) {
            continue;
        }
        PUSH(
            bind->out, bind->out->diags, bind->out->ndiags, bind->out->diags_cap,
            ((MsfSemaDiag){ (uint32_t)rule->diag,
                            node(bind, cast->node)->first, have_text, want_text, MSF_SEMA_NO_NAME })
        );
    }
}
