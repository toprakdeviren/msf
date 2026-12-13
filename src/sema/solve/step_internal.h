/*
 * step_internal.h
 *
 * Private declarations shared exclusively among the constraint-stepping
 * translation units (`step.c`, `step_convert.c`, `step_join.c`,
 * `step_variable.c`, `step_defaults.c`, `step_operators.c`, `step_members.c`,
 * `step_calls.c`, and `keypath_step.c`).
 */

#ifndef MSF_SEMA_SOLVE_STEP_INTERNAL_H
#define MSF_SEMA_SOLVE_STEP_INTERNAL_H

#include "internal.h"

/* pointer_converts sentinel when an argument is not a rule-governed pointer argument. */
enum { NOT_POINTER_ARGUMENT = -2 };

/* step_defaults.c — shared step outcomes, literal defaults, closure results, unwraps */
StepResult finish_outcome(Solver *solver, uint32_t result, StepOutcome outcome);
StepResult finish_unknown(Solver *solver, uint32_t result);
StepResult wait_unless_forced(Solver *solver, uint32_t result, bool force);
uint32_t literal_own_type(Solver *solver, const MsfSemaLiteral *rule);
uint32_t without_optionals(Solver *solver, uint32_t type);
uint32_t tuple_label_index(Bind *bind, const SolverType *tuple, uint32_t label);
void step_record_conversion(
    Solver *solver,
    uint32_t constraint_index,
    uint32_t node,
    uint32_t have,
    uint32_t want,
    int32_t rule,
    uint8_t kind,
    bool had_iuo,
    bool decomposed,
    int8_t pointer_fit
);
StepResult closure_result_step(Solver *solver, const Constraint *closure_result, bool force);
uint32_t literal_destination(Solver *solver, uint32_t literal);
StepResult literal_default_step(Solver *solver, const Constraint *literal_default, bool force);
StepResult unwrap_step(
    Solver *solver, uint32_t constraint_index, const Constraint *unwrap, bool force
);

/* step_join.c — collection/branch element joining and unknown-into-known-place */
bool placed_elements_fit(Solver *solver, uint32_t element, uint32_t place);
bool step_collection_literal_fits_nondefault(Solver *solver, uint32_t lit_type, uint32_t place);
StepResult step_unknown_into_place(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t want,
    bool force
);
bool step_join_into_top(Solver *solver, uint32_t have, uint32_t place, bool force);
uint32_t step_joined_values_type(Solver *solver, uint32_t place, uint32_t have);
bool step_join_nested(
    Solver *solver, const Constraint *conversion, uint32_t have, uint32_t place, bool force
);
bool step_join_alone(Solver *solver, uint32_t element);
bool step_join_known_elements(Solver *solver, uint32_t element);

/* step_variable.c — conversions into unbound type variables */
bool declared_at(Solver *solver, uint32_t node_id, uint32_t variable);
bool own_literal(Solver *solver, uint32_t at, uint32_t want);
bool step_sibling_conflicts(Solver *solver, uint32_t have, uint32_t joined);
bool joined_by_values(Solver *solver, uint32_t type);
bool assigned_to_awaited(Solver *solver, const Constraint *conversion, uint32_t want);
StepResult step_effects_only(
    Solver *solver, const Constraint *conversion, uint32_t have, uint32_t want, bool force
);
StepResult step_unknown_into_variable(
    Solver *solver, const Constraint *conversion, uint32_t have, uint32_t want, bool force
);
StepResult step_known_into_variable(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *conversion,
    uint32_t have,
    uint32_t want,
    bool force
);

/* step_convert.c — CONSTRAINT_CONVERT dispatch and known-into-known-place */
uint32_t conversion_node(const Constraint *conversion);
void note_none_type(Solver *solver, uint32_t node_id, uint32_t have, uint32_t want);
uint32_t step_unwrapped_place(Solver *solver, uint32_t have, uint32_t want);
StepResult convert_step(
    Solver *solver, uint32_t constraint_index, const Constraint *conversion, bool force
);

/* step_operators.c — operator lookup and operator-as-value stepping */
uint32_t expected_operator_type(Solver *solver, const Constraint *operation);
uint32_t expected_result_type(Solver *solver, const Constraint *operation);
uint32_t known_operand_count(Solver *solver, const Constraint *operation);
bool literal_operator_decides(Solver *solver, uint32_t literal);
bool operator_literals_differ(Solver *solver, const Constraint *operation);
StepResult operator_step(
    Solver *solver, uint32_t constraint_index, const Constraint *operation, bool force
);
StepResult operator_value_step(Solver *solver, const Constraint *operator_value, bool force);

/* step_members.c — member, implicit-member, element, and associated-type stepping */
StepResult associated_type_step(Solver *solver, const Constraint *associated, bool force);
bool awaits_literal_default(Solver *solver, uint32_t type);
StepResult element_step(Solver *solver, const Constraint *element_of_sequence, bool force);
StepResult implicit_member_step(
    Solver *solver, uint32_t constraint_index, const Constraint *implicit, bool force
);
StepResult member_step(
    Solver *solver, uint32_t constraint_index, const Constraint *member, bool force
);

/* step_calls.c — overload choice and function/initializer apply stepping */
uint32_t own_init_result(Solver *solver, const Constraint *call, uint32_t result);
StepResult apply_step(
    Solver *solver, uint32_t constraint_index, const Constraint *apply, bool force
);
StepResult choice_step(
    Solver *solver, uint32_t constraint_index, const Constraint *choice, bool force
);

#endif /* MSF_SEMA_SOLVE_STEP_INTERNAL_H */
