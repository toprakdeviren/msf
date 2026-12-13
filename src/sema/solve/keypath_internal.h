/*
 * keypath_internal.h
 *
 * Private definitions and member-inspection helpers shared between
 * keypaths.c (AST parsing, rule queries, key-path-to-function conversion)
 * and keypath_step.c (capability resolution, rootless diagnostics, and
 * CONSTRAINT_KEYPATH / CONSTRAINT_KEYPATH_USE stepping).
 */

#ifndef SOLVE_KEYPATH_INTERNAL_H
#define SOLVE_KEYPATH_INTERNAL_H

#include "internal.h"

/*
 * Key-path capability ordering (`keypath KeyPath types "KeyPath"
 * "WritableKeyPath" "ReferenceWritableKeyPath"`): a higher kind satisfies
 * every place expecting a lower kind.
 */
enum {
    PATH_KIND_NONE = -1,
    PATH_READ_ONLY,
    PATH_WRITABLE,
    PATH_REFERENCE,
    PATH_KINDS
};

/* Generic argument indices of `KeyPath<Root, Value>`. */
enum {
    KEY_PATH_ROOT,
    KEY_PATH_VALUE,
    KEY_PATH_ARGUMENTS
};

/* Function argument indices for single-parameter `(Root) -> Value` conversion. */
enum {
    FUNCTION_PARAMETER,
    FUNCTION_RESULT,
    ONE_PARAMETER_FUNCTION_ARGUMENTS
};

static inline bool keypath_of_dynamic_member(const Constraint *keypath) {
    assert(keypath->kind == CONSTRAINT_KEYPATH);
    return keypath->as.keypath.of_dynamic_member;
}

bool keypath_itself_leaf(Bind *bind, uint32_t leaf);
const MsfSemaStep *keypath_part_step_rule(Bind *bind, uint32_t part);
bool keypath_chosen_target(Solver *solver, uint32_t leaf, uint32_t *target);
bool keypath_member_facts(Solver *solver, uint32_t leaf, MsfSemaFacts *facts);
bool keypath_member_writable(const MsfSemaKeyPath *rule, MsfSemaFacts facts);
bool keypath_through_reference(Solver *solver, uint32_t type);
uint32_t keypath_expected_place(Solver *solver, const Constraint *keypath);
uint32_t keypath_type_name(Bind *bind, uint32_t kind);
uint32_t keypath_root_of_place(Solver *solver, const Constraint *keypath);

#endif /* SOLVE_KEYPATH_INTERNAL_H */
