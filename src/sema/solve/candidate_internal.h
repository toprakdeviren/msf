/*
 * candidate_internal.h
 *
 * Private definitions shared across the candidate preparation and trial split:
 *   - candidate_places.c: member lookup (`members_on`), literal viability, argument/pack slots,
 *     expected result & collection literal checks
 *   - candidate_bounds.c: protocol conformance, conditional conformance, and `where` bounds
 *   - candidate_args.c: pre-stepped argument/closure preview and early argument rejection filters
 *   - candidate_fixed.c: trial-local fixed type-parameter bounds, same-type equates, uninferred
 *     parameter counts, and rootless keypath argument parameter extraction
 *   - candidate.c: speculative single-candidate trial driver (`try_candidate`)
 */
#ifndef MSF_SEMA_SOLVE_CANDIDATE_INTERNAL_H
#define MSF_SEMA_SOLVE_CANDIDATE_INTERNAL_H

#include "internal.h"

/*
 * Recursion limits. Types nest and constraints chain only a few levels deep in real code; these
 * limits stop a walk that a cyclic binding or a runaway type would make endless. Each function
 * says what it answers at its limit.
 */
enum {
    TYPE_DEPTH_LIMIT = 8,    /* a type's arguments walked inside each other (`[[Int]]?`) */
    NESTED_CHECK_LIMIT = 4,  /* a check made again on the arguments of an argument's type: the
                                literals inside it, the conditional conformances of its parts */
    CHAIN_LIMIT = 4,         /* constraints followed from one variable to the one it comes from */
    SUPERCLASS_LIMIT = 8,    /* superclasses walked up from a class */
    BOUNDS_ROOM = 32,        /* inline protocol bound capacity before open flag */
};

/*
 * How an argument goes with a candidate's parameter, as try_candidate's filters pass it on. The
 * first three are converts_to's answers. ARGUMENT_NOT_THAT_KIND is the answer of a filter that
 * speaks of one kind of argument only, for every other kind (`pointer_converts`: `&x` where a
 * pointer is; `candidate_collection_converts`: a collection literal): the next filter decides.
 */
typedef enum {
    ARGUMENT_LIMIT = CONVERTS_LIMIT,
    ARGUMENT_NOT_THAT_KIND = -2,
    ARGUMENT_NOT_KNOWN = -1,
    ARGUMENT_UNFIT = 0,
    ARGUMENT_FITS = 1,
} ArgumentFit;

/*
 * Whether a type meets a protocol (`candidate_type_meets_name` and the checks built on it). The
 * checks only exclude: a candidate is let go of when an argument surely does not meet what it
 * needs, never because that is not known.
 */
typedef enum {
    MEETS_NOT_KNOWN = -1,
    MEETS_SURELY_NOT = 0,
    MEETS_YES = 1,
} Meets;

/*
 * The argument of a type's conditional conformance that surely does not meet what the conformance
 * requires of it (`K` of `K?` for `Equatable`), when `known`: the argument's type and the protocol
 * it lacks.
 */
typedef struct {
    bool known;
    uint32_t type;
    uint32_t bound;
} Lacking;

/* === RESULT, LITERAL & COLLECTION CHECKS (candidate_places.c) === */

int candidate_result_converts(
    Solver *solver, uint32_t result, uint32_t candidate_value, uint32_t expected
);
bool candidate_literal_not_own(Solver *solver, uint32_t arg, uint32_t param);
bool candidate_none_not_own(Solver *solver, uint32_t arg, uint32_t param);
bool candidate_wraps_into(Solver *solver, uint32_t arg, uint32_t param);
ArgumentFit candidate_collection_converts(Solver *solver, uint32_t arg, uint32_t param);

/* === PROTOCOL CONFORMANCE & WHERE BOUNDS (candidate_bounds.c) === */

Meets candidate_type_meets_name(
    Solver *solver, uint32_t arg, uint32_t bound, int depth, bool strict, Lacking *lacking
);
Meets candidate_meets_bound(Solver *solver, uint32_t arg, uint32_t param);
bool candidate_base_lacks_owner(
    Solver *solver, uint32_t base, uint32_t at, uint32_t owner, Lacking *lacking
);
bool candidate_base_lacks_conditions(Solver *solver, uint32_t target, uint32_t base, uint32_t at);
bool candidate_self_argument_lacks_owner(
    Solver *solver,
    uint32_t owner,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    const ConstraintArg *args,
    uint32_t nargs,
    Lacking *lacking
);
bool candidate_conditions_met(
    Solver *solver,
    uint32_t target,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    const ConstraintArg *args,
    uint32_t nargs,
    CandidateTrial *trial
);
bool candidate_own_bounds_met(
    Solver *solver,
    uint32_t target,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    const ConstraintArg *args,
    uint32_t nargs
);
bool candidate_unapplied_bounds_met(Solver *solver, uint32_t fn, uint32_t expected);

/* === ARGUMENT PREVIEW & REJECTION FILTERS (candidate_args.c) === */

void candidate_fixed_by_argument(
    Solver *solver,
    uint32_t have,
    uint32_t param,
    uint32_t first_own,
    U32Buf *vars,
    U32Buf *types,
    int depth
);
ArgumentFit candidate_converts_when_fixed(
    Solver *solver,
    uint32_t arg,
    uint32_t param,
    int32_t rule,
    const uint32_t *vars,
    const uint32_t *types,
    uint32_t nfixed,
    bool check_literal,
    uint32_t arg_node
);
bool candidate_mentions_variable(Solver *solver, uint32_t type, uint32_t variable, int depth);
void candidate_bind_equated(Solver *solver, uint32_t first_constraint);
uint32_t candidate_unplaced_literal_default(Solver *solver, uint32_t type);
bool candidate_operator_result_unfit(Solver *solver, uint32_t have, uint32_t param);
uint32_t candidate_closure_given_params(Solver *solver, uint32_t given, uint32_t place);
bool candidate_contextual_member_unfit(Solver *solver, const ConstraintArg *arg, uint32_t param);
bool candidate_contextual_member_wraps(Solver *solver, const ConstraintArg *arg, uint32_t param);
bool candidate_nested_literal_unfit(Solver *solver, uint32_t have, uint32_t param, int depth);
bool candidate_closure_exceeds(Solver *solver, uint32_t arg_node, uint32_t param);
bool candidate_other_level(Solver *solver, uint32_t base, uint32_t target);
bool candidate_inout_into_plain(
    Solver *solver, uint32_t arg_node, uint32_t fn, const MsfSemaParam *params, uint32_t param
);
bool candidate_plain_into_inout(
    Solver *solver,
    const Constraint *choice,
    uint32_t arg_node,
    const MsfSemaParam *params,
    uint32_t param
);

/* === FIXED TYPE-PARAMETER BOUNDS & EQUATES (candidate_fixed.c) === */

uint32_t candidate_fixed_unmet_bounds(
    Solver *solver,
    const CalleeParams *callee,
    const MsfSemaCondition *conditions,
    uint32_t nconditions,
    uint32_t var,
    uint32_t fixed_type
);
void candidate_count_uninferred_parameters(
    Solver *solver,
    uint32_t fn,
    uint32_t expected_result,
    uint32_t first_own,
    const CalleeParams *callee,
    U32Buf *fixed_var,
    U32Buf *fixed_type,
    CandidateTrial *trial
);
void candidate_check_fixed_equates(
    Solver *solver,
    uint32_t first_constraint,
    uint32_t first_own,
    const U32Buf *fixed_var,
    const U32Buf *fixed_type,
    CandidateTrial *trial
);
void candidate_fixed_by_keypath_argument(
    Solver *solver,
    uint32_t have,
    uint32_t param,
    uint32_t first_own,
    U32Buf *fixed_var,
    U32Buf *fixed_type
);

#endif
