/*
 * facts.h
 *
 * Diagnostic subject model (`Subject`) and `.scope` `check`-clause evaluation interfaces shared
 * across `facts/` (private to `src/sema/`).
 *
 * Ownership and invariants:
 *   - `Subject` captures one checkable site (a call, reference, write, declaration, syntax node,
 *     or access-level use) together with the intersection (`all`) and union (`any`) of its
 *     resolved targets' `MsfSemaFacts`.
 *   - `Subject.target` holds a file-local `MsfDecl` index when the first target belongs to the
 *     current file, or `UINT32_MAX` when resolved to an external module place.
 *   - `decide` and `decide_said` evaluate `.scope` `check` clauses read-only against `Subject`
 *     and append matching `MsfSemaDiag` records to `bind->out->diags`.
 */

#ifndef MSF_SEMA_FACTS_H
#define MSF_SEMA_FACTS_H

#include "internal.h"


/* ============================================================
 * CHECK SUBJECT MODEL (facts/decide.c, subjects.c)
 * ============================================================ */

typedef struct {
    uint32_t place;
    uint32_t token;
    uint32_t name;
    uint32_t target;
    MsfSemaFacts all;
    MsfSemaFacts any;
    uint32_t place_of_own;

    /* Target location and mutation properties. */
    bool elsewhere;  /* every target lives in another file of the same module */
    bool member;     /* target is a type member */
    bool top;        /* target is at outermost module scope */
    bool other_base; /* member access on a base other than `self` (`o.n`) */
    bool changed;    /* `check refs`: mutated by a write */
    bool unchanged;  /* `check refs`: provably never mutated */
    bool alone;      /* owning declaration statement declares only this single binding */
    bool final;      /* call step is the final step of its chain */
    bool unit;       /* call's solved result type is the empty tuple */
    bool nonunit;    /* call's solved result is resolved and non-unit/non-optional-unit/non-bottom/non-foreign */
    bool unconsumed; /* call's result is not consumed by an enclosing expression, return body, or builder */
    bool has_resolved_target; /* true when `resolved_target` holds a uniquely decided call target */
    uint32_t resolved_target; /* uniquely decided call target when `has_resolved_target` is true */
    bool through;    /* write reaches through a member access */
    bool subscripted;/* written l-value is a subscript (`a[i] = x`) */
    bool implicit;   /* every target is an implicit declaration */

    uint8_t use;          /* MSF_SEMA_USE_* mask for this declaration */
    uint8_t use_together; /* intersection of MSF_SEMA_USE_* across sibling declarations */
    uint32_t type;        /* conforming type name (`MSF_SEMA_NO_NAME` when unused) */
    uint32_t lacks_type;  /* lacking type name (`MSF_SEMA_NO_NAME` when unused) */
    const MsfSemaRef *ref;
    uint32_t call_step;   /* call step node id (`0` when unused) */
    MsfSemaFlags flags;   /* `check writes`: active write flag */

    /* Access-level (`check levels`) subject fields (facts/levels.c). */
    uint16_t level_field;
    bool written;
    bool inferred;
    uint32_t level_word;
    uint32_t needed_word;
    uint32_t uses_word;
    uint32_t own_uses_word;
    uint32_t used_word;
} Subject;

/* Outcome of evaluating `.scope` check clauses on one `Subject`. */
enum {
    SAID_NOTHING,
    SAID_NONE,
    SAID_REPORTED
};


/* ============================================================
 * CLAUSE EVALUATION AND SUBJECT PASSES (facts/)
 * ============================================================ */

bool has_kid(
    const Bind *bind,
    const MsfParserNode *parent_node,
    MsfSemaList spellings,
    MsfSemaList kinds
);
uint32_t maker_of(Bind *bind, uint32_t node_id);
MsfSemaFacts facts_of_node(Bind *bind, uint32_t node_id, MsfSemaFacts wanted);
bool facts_of_ref(Bind *bind, const MsfSemaRef *ref, MsfSemaFacts *all, MsfSemaFacts *any);
uint32_t labeled_name(Bind *bind, const MsfSemaRef *ref);
const uint32_t *leaves_by_token(Bind *bind, uint32_t *count);

bool checks_of(const Bind *bind, uint8_t kind);
bool asks(Bind *bind, const MsfSemaCheck *check, uint8_t kind, const Subject *subject);
bool decide(Bind *bind, uint8_t kind, const Subject *subject);
bool decide_said(Bind *bind, uint8_t kind, const Subject *subject, int *said);

bool check_write_subjects(Bind *bind);
bool check_cycle_subjects(Bind *bind);
bool check_unused(Bind *bind);
bool check_typed_throws(Bind *bind);
bool check_exhaustive(Bind *bind);
bool check_call_subjects(Bind *bind, const RefIndex *index);
bool check_ref_subjects(Bind *bind);
bool check_use_subjects(Bind *bind);
bool check_decl_subjects(Bind *bind);
bool check_node_subjects(Bind *bind);

int level_of_facts(const MsfSemaLevels *levels, MsfSemaFacts facts);
bool check_level_subjects(Bind *bind);

#endif
