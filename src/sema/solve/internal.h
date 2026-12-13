/*
 * solve/internal.h
 *
 * Shared types, state ownership, and cross-file interfaces for the AOT-driven constraint solver.
 *
 * Each expression in the file receives a solver type variable or constructed `SolverType`, AOT
 * rules (`literal`, `tuple`, `through`, `step`, `expects`, `converts`, `rank`) generate
 * constraints, and a language-agnostic fixed-point engine solves unification, conversions,
 * overload sets, and literal defaults before exporting final `MsfSemaTy` results to `bind->out`.
 *
 * Directory layout by phase:
 *   1. Entry, Terms, Types & Bridge:
 *      - solve.c: solver lifecycle (`solve_types`), pass orchestration, result export readers
 *      - terms.c: `SolverType`, type pool, constraint, call-argument, and candidate allocation
 *      - type_map.c: `TypeParamMap` generic parameter & associated-type substitution map
 *      - bridge.c: `MsfSemaTy` -> `SolverType` instantiation (`instantiate_type`, `instantiate_part`)
 *      - bridge_export.c: `SolverType` -> `MsfSemaTy` export after solving (`export_type`)
 *      - trial.c: scoped transactional `SolverTrial` frames and trail-logged mutations
 *
 *   2. Unification & Conversions:
 *      - unify.c: type equality (`alike_checked`) and trail-logged unification (`unify_checked`)
 *      - converts.c: AOT `when convert` table evaluator (`converts_to`), promotion, tuple reorder
 *      - converts_special.c: literal protocol placement, pointer arguments, function effects/throws
 *      - texts.c: literal token text inspection and protocol narrowing (`literal_protocols`)
 *
 *   3. AST Constraint Generation:
 *      - visit.c: expression visitor (`visit`), `through` expressions, outer branch joins
 *      - visit_types.c: type-expression nodes (`T.self`, `Int.Type`, tuple/collection types)
 *      - visit_closures.c: closure function type and single-expression body wiring (`closure_type`)
 *      - visit_decls.c: value and function declaration typing (`decl_type`)
 *      - places.c: contextual `expects` rules, pattern tests, and opaque return value tracking
 *      - builders.c: result builder closure detection and body transformation (`builder_bodies`)
 *      - chains.c: member/subscript chain traversal (`chain_type`, `subscript_step`)
 *      - chain_types.c: nominal/metatype lookup, bare generic opening, module-qualified members
 *      - applies.c: call/operator expression constraint emission (`apply_type`)
 *      - names.c: identifier typing, call argument lowering, argument-to-parameter label matching
 *      - target_params.c: callee generic parameter maps, `where` equates, implicit initializers
 *      - target_type.c: declaration target -> instantiated `SolverType` (`target_type`)
 *      - equates.c: enclosing `where` clause bounds, same-type equations, and associated members
 *      - twins.c: property wrapper twin (`$x`, `_x`) typing and wrapper export (`keep_wrappers`)
 *      - dynamics.c: `@dynamicMemberLookup` keypath subscript rewriting (`dynamic_member`)
 *      - keypaths.c + keypath_step.c (sharing `keypath_internal.h`): keypath typing and stepping
 *
 *   4. Candidate Evaluation, Ranking & Overload Choice:
 *      - candidate_places.c, candidate_bounds.c, candidate_args.c, candidate_fixed.c, candidate.c
 *        (sharing `candidate_internal.h`): member lookup (`members_on`), argument/pack slots,
 *        conformance checks, closure/operator previews, and isolated `try_candidate` trials
 *      - rank_specialize.c + rank.c: pairwise candidate specialization and `rank by` dominance
 *      - choose.c: overload resolution driver (`choose`) and reference recording (`record`)
 *
 *   5. Component Partitioning & Fixed-Point Stepping:
 *      - components.c: connected-component constraint partitioning and dependency ordering
 *      - step.c, step_calls.c, step_members.c, step_operators.c, step_convert.c, step_defaults.c,
 *        step_join.c, step_variable.c (sharing `step_internal.h`): per-constraint steppers and
 *        fixed-point round scheduler (`solve_rounds`, `solve_all`)
 *
 *   6. Decision Export & Post-Solve Diagnostics:
 *      - decisions.c: overload decision recording and `MsfSemaResult.decisions` materialization
 *      - conversions.c: applied conversion trace recording and `MsfSemaResult.conversions` export
 *      - literals.c: solved literal value materialization (`keep_literals`)
 *      - uninferred.c: uninferred call type-parameter tracking and diagnostics
 *      - succeeds.c: `succeeds` cast tracking and always-succeeding cast warnings
 *      - report.c, report_convert.c, report_calls.c, report_requirements.c: conversion, call,
 *        member, operator, and post-solve requirement diagnostics
 */
#ifndef MSF_SEMA_SOLVE_INTERNAL_H
#define MSF_SEMA_SOLVE_INTERNAL_H

#include "../internal.h"
#include "../typing.h"

#include <assert.h>
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE UINT32_MAX

/* `Solver.recorded` per-node reference state */
enum {
    RECORDED = 1,
    RECORDED_OF_SEVERAL = 2,
};


/* ── Optional indices (+1 encoded; 0 is none so zero-init is OPT_NONE) ─── */

typedef struct {
    uint32_t raw;
} OptIndex;

#define OPT_NONE ((OptIndex){ 0 })

static inline bool opt_has(OptIndex opt) {
    return opt.raw != 0;
}

static inline OptIndex opt_some(uint32_t value) {
    assert(value != UINT32_MAX);
    return (OptIndex){ value + 1 };
}

static inline OptIndex opt_from(uint32_t value) {
    return value == UINT32_MAX ? OPT_NONE : opt_some(value);
}

static inline uint32_t opt_get(OptIndex opt) {
    assert(opt.raw != 0);
    return opt.raw - 1;
}

static inline uint32_t opt_or(OptIndex opt, uint32_t fallback) {
    return opt.raw ? opt.raw - 1 : fallback;
}

static inline bool opt_eq(OptIndex one, OptIndex other) {
    return one.raw == other.raw;
}


/* ── Solver types ──────────────────────────────────────────────────────── */

enum {
    TYPE_VARIABLE,
    TYPE_NOMINAL,
    TYPE_PARAMETER,
    TYPE_DYNAMIC_SELF,
    TYPE_DEPENDENT_MEMBER,
    TYPE_EXISTENTIAL,
    TYPE_OPAQUE,
    TYPE_PACK_EXPANSION,
    TYPE_FUNCTION,
    TYPE_TUPLE,
    TYPE_OPTIONAL,
    TYPE_METATYPE,
    TYPE_ERROR,
};

typedef struct {
    uint32_t bound; /* callee's own `T: P` protocol bound name; MSF_SEMA_NO_NAME none */
    OptIndex lit_of; /* scalar literal rule index; OPT_NONE none */
    OptIndex literal_node; /* AST node of lit_of, if known */
    OptIndex value; /* awaited declaration's value node; OPT_NONE unknown */
    OptIndex expect; /* expected result type from enclosing place (`rank results`) */
    OptIndex into; /* destination type of the first conversion out of this variable */
    OptIndex given_to; /* enclosing choice constraint when variable is a closure result arg */
    OptIndex joins; /* mixed collection join type name (`mixed with` rule); OPT_NONE none */
    uint32_t elements_used; /* max positional tuple element accessed (`f(t).0` -> 1) */
    uint8_t placed; /* 0, PLACED_ELEMENT, or PLACED_CLOSURE */
    uint8_t joined; /* 0, JOINED_PENDING, or JOINED_BY_VALUES */
    bool awaited; /* declaration value variable: uses do not back-propagate into it */
    bool chosen; /* pending result of CHOICE, OPERATOR, MEMBER, or KEYPATH */
    bool argument; /* call/operator argument variable */
    bool of_statements; /* multi-statement closure result constrained by inner `return`s */
    bool assigned; /* `expect` is an assigned RHS value converting into this LHS result */
    bool of_literals; /* operator result built solely from literal operands */
    bool early; /* literal feeding an awaited value: defaults before contextual conversion */
    bool function; /* unapplied operator function variable (`reduce(0, +)`) */
    bool pack; /* unbound parameter pack variable (`each T`) */
} SolverVar;

typedef struct {
    uint8_t kind;
    bool guessed; /* result of a choice forced while an argument was unknown: suppress cascading diag */
    uint8_t param_protocol_self : 1; /* TYPE_PARAMETER: protocol `Self` parameter */
    uint8_t param_implicit_some : 1; /* TYPE_PARAMETER: parameter-position `some P` (SE-0341) */
    uint32_t nargs;
    uint32_t args; /* slice in Solver.pool (FUNCTION: params then result; DEPENDENT_MEMBER: base;
                      EXISTENTIAL: protocol members; OPAQUE: constraint; PACK_EXPANSION: pattern;
                      OPTIONAL/METATYPE: inner) */
    uint32_t name; /* NOMINAL/PARAMETER/DYNAMIC_SELF/DEPENDENT_MEMBER/EXISTENTIAL(0..1)/tuple shape */
    OptIndex written; /* sugar/alias name + 1 it was found or written by; OPT_NONE none */
    union {
        struct {
            uint32_t binding; /* bound SolverType index; NONE when unbound */
            uint32_t info; /* index into Solver.vars */
        } var; /* TYPE_VARIABLE */

        struct {
            OptIndex lit_of; /* collection literal rule index (`[1, 2]`, `["a": 1]`); OPT_NONE none */
            uint32_t outer; /* leading outer-type generic arguments (`Outer<T>.Inner<U>`) */
            bool own_init; /* constructed via direct nominal initializer (`C()`, not `Self()`) */
            bool top; /* module-qualified outermost type (`Swift.Range`) */
        } nominal; /* TYPE_NOMINAL */

        struct {
            uint32_t bound; /* protocol constraint name (`T: P`); MSF_SEMA_NO_NAME none */
            OptIndex seen_at; /* AST node where rigid parameter was written; OPT_NONE unknown */
            uint32_t param_scope; /* declaring scope + 1 in file; 0 module/none */
            uint16_t param_index; /* ordinal in declaring parameter list */
            uint8_t param_depth; /* generic nesting depth */
            bool pack; /* rigid pack parameter */
        } param; /* TYPE_PARAMETER */

        struct {
            uint32_t bound; /* enclosing class name; MSF_SEMA_NO_NAME none */
            OptIndex seen_at; /* AST node where written; OPT_NONE none */
        } dyn_self; /* TYPE_DYNAMIC_SELF */

        struct {
            uint32_t bound; /* associated-type constraint name; MSF_SEMA_NO_NAME none */
            uint32_t assoc_protocol; /* declaring protocol name; MSF_SEMA_NO_NAME none */
            uint32_t assoc_decl; /* resolved associatedtype target + 1; 0 none */
            OptIndex seen_at; /* AST node where written; OPT_NONE none */
        } dep; /* TYPE_DEPENDENT_MEMBER */

        struct {
            OptIndex hidden_by; /* declaration target hiding this opaque type (`-> some P`) */
        } opaque; /* TYPE_OPAQUE */

        struct {
            OptIndex thrown; /* thrown error SolverType (`throws(E)`); OPT_NONE none */
            OptIndex param_flags; /* slice of (nargs - 1) bytes in Solver.fn_param_flags */
            uint8_t effects; /* bitmask of MsfSemaTy.effects */
            bool marks_known; /* parameter flags (`inout`, tail) are fixed */
            uint8_t convention : 2; /* calling convention (`MsfSemaConvention`) */
            uint8_t effects_known : 1; /* function effects are declared rather than inferred from body */
            uint8_t result_written : 1; /* closure header explicitly wrote `-> Result` */
            uint8_t thrown_inferred : 1; /* closure without explicit thrown type */
            uint8_t curried : 1; /* unapplied instance method referenced on metatype (`Type.method`) */
            uint8_t concurrent : 1; /* `@Sendable` function type */
            uint8_t isolated : 1; /* actor-isolated function type (`@MainActor () -> Void`) */
            uint8_t non_escaping : 1; /* non-escaping function parameter type */
            uint8_t is_closure : 1; /* closure literal: inherits escaping polarity from context */
        } fn; /* TYPE_FUNCTION */

        struct {
            bool pack; /* parameter-pack expansion tuple */
        } tuple; /* TYPE_TUPLE */

        struct {
            bool none; /* `nil` literal optional type (`when convert have none`) */
            bool implicit; /* implicitly unwrapped optional (`T!`) */
            bool explicit_optional; /* written `Optional<T>` rather than `T?` */
        } optional; /* TYPE_OPTIONAL */

        struct {
            uint8_t metatype_kind; /* MSF_SEMA_METATYPE_TYPE or MSF_SEMA_METATYPE_PROTOCOL */
        } metatype; /* TYPE_METATYPE */
    } as;
} SolverType;
_Static_assert(sizeof(SolverType) == 36, "SolverType stays 36 bytes");

/* Non-var cross-kind accessors for SolverType variant fields (return none/false on other kinds). */
static inline bool type_is_param_like(const SolverType *type) {
    return type->kind == TYPE_PARAMETER || type->kind == TYPE_DEPENDENT_MEMBER ||
           type->kind == TYPE_DYNAMIC_SELF;
}

static inline bool type_is_dynamic_self(const SolverType *type) {
    return type->kind == TYPE_DYNAMIC_SELF;
}

static inline OptIndex type_seen_at(const SolverType *type) {
    switch (type->kind) {
    case TYPE_PARAMETER:
        return type->as.param.seen_at;
    case TYPE_DYNAMIC_SELF:
        return type->as.dyn_self.seen_at;
    case TYPE_DEPENDENT_MEMBER:
        return type->as.dep.seen_at;
    default:
        return OPT_NONE;
    }
}

static inline bool type_is_none(const SolverType *type) {
    return type->kind == TYPE_OPTIONAL && type->as.optional.none;
}

static inline bool type_is_implicit_opt(const SolverType *type) {
    return type->kind == TYPE_OPTIONAL && type->as.optional.implicit;
}

static inline bool type_is_own_init(const SolverType *type) {
    return type->kind == TYPE_NOMINAL && type->as.nominal.own_init;
}

static inline bool type_is_curried(const SolverType *type) {
    return type->kind == TYPE_FUNCTION && type->as.fn.curried;
}

static inline OptIndex type_thrown(const SolverType *type) {
    return type->kind == TYPE_FUNCTION ? type->as.fn.thrown : OPT_NONE;
}

enum { JOINED_PENDING = 1, JOINED_BY_VALUES }; /* SolverType.var.joined: 0 is none */
enum { PLACED_ELEMENT = 1, PLACED_CLOSURE };   /* SolverType.var.placed: 0 is none */
enum { ON_VALUE = 1, ON_DYNAMIC_SELF };        /* Constraint.as.{member,choice}.on_value */
enum { WHOLE_OF_VALUE = 1, WHOLE_NOT_VALUE };  /* Constraint.as.unwrap.mode: 0 is `x?` / `x!` */


/* ── Constraints & arguments ───────────────────────────────────────────── */

enum {
    CONSTRAINT_EQUAL,
    CONSTRAINT_CONVERT,
    CONSTRAINT_LITERAL_DEFAULT,
    CONSTRAINT_MEMBER,
    CONSTRAINT_CHOICE,
    CONSTRAINT_APPLY,
    CONSTRAINT_UNWRAP,
    CONSTRAINT_ELEMENT,
    CONSTRAINT_IMPLICIT_MEMBER,
    CONSTRAINT_ASSOCIATED_TYPE,
    CONSTRAINT_OPERATOR,
    CONSTRAINT_OPERATOR_VALUE,
    CONSTRAINT_KEYPATH,
    CONSTRAINT_KEYPATH_USE,
    CONSTRAINT_CLOSURE_RESULT,
};

/* Enclosing function conversion tracked on decomposed parameter/result part conversions so a
   mismatch reports once on the whole function expression rather than per part. */
typedef struct {
    OptIndex have, want;
    uint32_t node;
    int32_t rule;
} ConversionWhole;

typedef struct {
    uint8_t kind;
    bool done;
    uint8_t outcome; /* StepOutcome recorded when done (OUTCOME_NONE before done) */
    uint32_t node;   /* AST anchor node; NONE if synthetic / unreported */
    union {
        struct {
            uint32_t lhs, rhs;
        } equal; /* CONSTRAINT_EQUAL */

        struct {
            uint32_t have, want;
            int32_t rule; /* `converts` rule index, -1 none */
            union {
                OptIndex effects_at; /* node for function effects diag when header node == NONE */
                OptIndex value_at;   /* source expression when header node suppresses diagnostics */
            };
            OptIndex whole;     /* index into Solver.convert_wholes; OPT_NONE none */
            bool effects_only;  /* check exceeding effects only once both function types are known */
            bool thrown;        /* thrown error types of two functions (`throws(E)`) */
            bool speculative;   /* from non-definite choice (TIE/RECOVERY): skip AppliedConversion */
            bool value_at_only; /* union holds value_at rather than effects_at */
        } convert; /* CONSTRAINT_CONVERT */

        struct {
            uint32_t type;
            int32_t rule; /* `literal` rule index */
        } literal_default; /* CONSTRAINT_LITERAL_DEFAULT */

        struct {
            uint32_t result;
        } closure_result; /* CONSTRAINT_CLOSURE_RESULT */

        struct {
            uint32_t wrapped, result;
            uint8_t mode;        /* 0 = unwrap (`x?`/`x!`), WHOLE_OF_VALUE, WHOLE_NOT_VALUE */
            OptIndex value_node; /* wrapped value's node (`try? x`); OPT_NONE uses header node */
        } unwrap; /* CONSTRAINT_UNWRAP */

        struct {
            uint32_t base, result;
            uint32_t name;          /* MSF_SEMA_NO_NAME for positional tuple element */
            uint32_t args, nargs;   /* slice into Solver.call_args (valid when call == true) */
            union {
                uint32_t tuple_index;   /* valid when name == MSF_SEMA_NO_NAME && !dynamic */
                uint32_t dynamic_owner; /* subscript owner type (valid when dynamic == true) */
            };
            uint8_t on_value;       /* 0, ON_VALUE, ON_DYNAMIC_SELF */
            bool call;
            bool dynamic;
            bool advisory;          /* waits while an argument is unknown */
        } member; /* CONSTRAINT_MEMBER */

        struct {
            uint32_t base, result;
            uint32_t name;
            uint32_t args;                    /* slice into Solver.call_args */
            uint32_t candidates, ncandidates; /* slice into Solver.candidates / candidate_bases */
            uint16_t nargs;
            uint8_t on_value : 2;             /* 0, ON_VALUE, ON_DYNAMIC_SELF */
            bool call : 1;
            bool open : 1;                    /* base type's members are not all known */
            bool dynamic : 1;
            bool advisory : 1;
            bool by_literal : 1;              /* operator candidates gathered from literal defaults */
            bool is_operator : 1;             /* choice lowered from CONSTRAINT_OPERATOR */
        } choice; /* CONSTRAINT_CHOICE */

        struct {
            uint32_t callee, result;
            uint32_t args, nargs; /* slice into Solver.call_args */
        } apply; /* CONSTRAINT_APPLY */

        struct {
            uint32_t result, name;
            uint32_t args, nargs; /* slice into Solver.call_args */
        } op; /* CONSTRAINT_OPERATOR */

        struct {
            uint32_t function, name;
        } op_value; /* CONSTRAINT_OPERATOR_VALUE */

        struct {
            uint32_t owner, result, name;
        } assoc_type; /* CONSTRAINT_ASSOCIATED_TYPE */

        struct {
            uint32_t sequence, result;
            uint32_t scope;
            int32_t typed_rule; /* `typed` rule index */
        } element; /* CONSTRAINT_ELEMENT */

        struct {
            uint32_t place, result, name;
            uint32_t args, nargs; /* slice into Solver.call_args (valid when call == true) */
            bool call;
        } implicit_member; /* CONSTRAINT_IMPLICIT_MEMBER */

        struct {
            uint32_t root, value, result;
            uint32_t parts, nparts; /* slice into Solver.call_args */
            bool of_dynamic_member; /* single-member path built by keypath_of_member */
        } keypath; /* CONSTRAINT_KEYPATH */

        struct {
            uint32_t path, base, result;
        } keypath_use; /* CONSTRAINT_KEYPATH_USE */
    } as;
} Constraint;
_Static_assert(sizeof(Constraint) == 36, "Constraint stays 36 bytes");

static inline uint32_t constraint_result(const Constraint *constraint) {
    switch (constraint->kind) {
    case CONSTRAINT_MEMBER:
        return constraint->as.member.result;
    case CONSTRAINT_CHOICE:
        return constraint->as.choice.result;
    case CONSTRAINT_APPLY:
        return constraint->as.apply.result;
    case CONSTRAINT_UNWRAP:
        return constraint->as.unwrap.result;
    case CONSTRAINT_ELEMENT:
        return constraint->as.element.result;
    case CONSTRAINT_IMPLICIT_MEMBER:
        return constraint->as.implicit_member.result;
    case CONSTRAINT_ASSOCIATED_TYPE:
        return constraint->as.assoc_type.result;
    case CONSTRAINT_OPERATOR:
        return constraint->as.op.result;
    case CONSTRAINT_KEYPATH:
        return constraint->as.keypath.result;
    case CONSTRAINT_KEYPATH_USE:
        return constraint->as.keypath_use.result;
    default:
        return NONE;
    }
}

static inline uint32_t constraint_name(const Constraint *constraint) {
    switch (constraint->kind) {
    case CONSTRAINT_MEMBER:
        return constraint->as.member.name;
    case CONSTRAINT_CHOICE:
        return constraint->as.choice.name;
    case CONSTRAINT_IMPLICIT_MEMBER:
        return constraint->as.implicit_member.name;
    case CONSTRAINT_ASSOCIATED_TYPE:
        return constraint->as.assoc_type.name;
    case CONSTRAINT_OPERATOR:
        return constraint->as.op.name;
    case CONSTRAINT_OPERATOR_VALUE:
        return constraint->as.op_value.name;
    default:
        return MSF_SEMA_NO_NAME;
    }
}

static inline uint32_t constraint_call_args(const Constraint *constraint, uint32_t *args_out) {
    uint32_t args = NONE, nargs = 0;
    switch (constraint->kind) {
    case CONSTRAINT_MEMBER:
        if (constraint->as.member.call) {
            args = constraint->as.member.args;
            nargs = constraint->as.member.nargs;
        }
        break;
    case CONSTRAINT_CHOICE:
        args = constraint->as.choice.args;
        nargs = constraint->as.choice.nargs;
        break;
    case CONSTRAINT_APPLY:
        args = constraint->as.apply.args;
        nargs = constraint->as.apply.nargs;
        break;
    case CONSTRAINT_OPERATOR:
        args = constraint->as.op.args;
        nargs = constraint->as.op.nargs;
        break;
    case CONSTRAINT_IMPLICIT_MEMBER:
        if (constraint->as.implicit_member.call) {
            args = constraint->as.implicit_member.args;
            nargs = constraint->as.implicit_member.nargs;
        }
        break;
    default:
        break;
    }
    if (args_out) {
        *args_out = args;
    }
    return nargs;
}

static inline uint32_t constraint_direct_types(const Constraint *constraint, uint32_t out[3]) {
    switch (constraint->kind) {
    case CONSTRAINT_EQUAL:
        out[0] = constraint->as.equal.lhs;
        out[1] = constraint->as.equal.rhs;
        return 2;
    case CONSTRAINT_CONVERT:
        out[0] = constraint->as.convert.have;
        out[1] = constraint->as.convert.want;
        return 2;
    case CONSTRAINT_LITERAL_DEFAULT:
        out[0] = constraint->as.literal_default.type;
        return 1;
    case CONSTRAINT_CLOSURE_RESULT:
        out[0] = constraint->as.closure_result.result;
        return 1;
    case CONSTRAINT_UNWRAP:
        out[0] = constraint->as.unwrap.wrapped;
        out[1] = constraint->as.unwrap.result;
        return 2;
    case CONSTRAINT_MEMBER:
        out[0] = constraint->as.member.base;
        out[1] = constraint->as.member.result;
        if (constraint->as.member.dynamic) {
            out[2] = constraint->as.member.dynamic_owner;
            return 3;
        }
        return 2;
    case CONSTRAINT_CHOICE:
        out[0] = constraint->as.choice.base;
        out[1] = constraint->as.choice.result;
        return 2;
    case CONSTRAINT_APPLY:
        out[0] = constraint->as.apply.callee;
        out[1] = constraint->as.apply.result;
        return 2;
    case CONSTRAINT_OPERATOR:
        out[0] = constraint->as.op.result;
        return 1;
    case CONSTRAINT_OPERATOR_VALUE:
        out[0] = constraint->as.op_value.function;
        return 1;
    case CONSTRAINT_ASSOCIATED_TYPE:
        out[0] = constraint->as.assoc_type.owner;
        out[1] = constraint->as.assoc_type.result;
        return 2;
    case CONSTRAINT_ELEMENT:
        out[0] = constraint->as.element.sequence;
        out[1] = constraint->as.element.result;
        return 2;
    case CONSTRAINT_IMPLICIT_MEMBER:
        out[0] = constraint->as.implicit_member.place;
        out[1] = constraint->as.implicit_member.result;
        return 2;
    case CONSTRAINT_KEYPATH:
        out[0] = constraint->as.keypath.root;
        out[1] = constraint->as.keypath.value;
        out[2] = constraint->as.keypath.result;
        return 3;
    case CONSTRAINT_KEYPATH_USE:
        out[0] = constraint->as.keypath_use.path;
        out[1] = constraint->as.keypath_use.base;
        out[2] = constraint->as.keypath_use.result;
        return 3;
    }
    return 0;
}

typedef struct {
    uint32_t t;
    uint32_t label; /* MSF_SEMA_NO_NAME none */
    bool trailing;
    uint32_t node;
    bool forward; /* trailing closure of a forward-scanning rule (`trailing … forward`) */
} ConstraintArg;

DEFINE_INLINE_BUF(ConstraintArgBuf, constraint_arg_buf, ConstraintArg, CONSTRAINT_ARG_BUF_INLINE, 32)


/* ── Auxiliary solver records ──────────────────────────────────────────── */

/* Call type parameter left to inference (`f<T>()`), checked post-solve (`uninferred.c`). */
typedef struct {
    uint32_t node;
    uint32_t choice;
    uint32_t target;
    uint32_t name;
    uint32_t type;
    uint32_t base; /* base parameter variable when `type` is `T.A`; NONE otherwise */
    bool own;
    bool unnamed;
    bool several;
    bool told;
    bool checked;
    bool ripe;
} CallTypeParameter;

/* `succeeds` cast record (`succeeds.c`). */
typedef struct {
    uint32_t node, have, want;
    int32_t rule;
} Cast;

/* Connected constraint component solved as an isolated unit (`components.c`). */
enum { COMPONENT_WAITING, COMPONENT_SOLVING, COMPONENT_SOLVED };

typedef struct {
    uint32_t c_first, c_count; /* slice into Solver.comp_constraints */
    uint32_t n_first, n_count; /* slice into Solver.comp_needs */
    uint8_t state;
} Component;

/* Sparse node-id -> OptIndex hash map (`UINT32_MAX` key = empty slot). */
typedef struct {
    uint32_t key;
    OptIndex value;
} NodeOptEntry;

typedef struct {
    NodeOptEntry *entries;
    uint32_t count;
    uint32_t cap;
} NodeOptMap;

/* Raw overload decision & conversion records exported under `MSF_SEMA_DECISIONS`. */
typedef struct {
    uint32_t constraint, node, target;
    uint8_t how;         /* MSF_SEMA_DECIDED_* */
    uint8_t target_kind; /* MSF_SEMA_TARGET_* */
    bool several, on_guess, unsure, call, initializer, cut;
    uint32_t fn;
    uint32_t base;
    bool dynamic_self;
    uint32_t subs, nsubs;     /* slice into Solver.raw_subs */
    uint32_t args, nargs;     /* slice into Solver.raw_args */
    uint32_t params, nparams; /* slice into Solver.raw_params */
} RawDecision;

typedef struct {
    uint32_t name, type;
    bool own;
} RawSub;

typedef struct {
    uint32_t node, label, param;
    bool trailing;
} RawArg;

typedef struct {
    uint32_t label;
    uint8_t flags;
    uint32_t place;
    MsfSemaTy declared;
} RawParam;

typedef struct {
    uint32_t node, target, base;
} RawMember;

typedef struct {
    uint32_t constraint, node;
} ConversionValue;

typedef struct {
    uint32_t part, whole, index;
} ConversionPart;

typedef enum {
    APPLIED_CONV_NONE = 0,
    APPLIED_CONV_LITERAL_TYPED,
    APPLIED_CONV_UNWRAP_ALIKE,
    APPLIED_CONV_FUNCTION_PARTS,
    APPLIED_CONV_KEYPATH_FN,
    APPLIED_CONV_POINTER,
    APPLIED_CONV_RULES,
    APPLIED_CONV_WHOLE_UNWRAP,
} AppliedConversionKind;

typedef struct {
    uint32_t depth;
    uint32_t line;    /* rules->whens index, or UINT32_MAX for IUO / POINTER / KEYPATH */
    uint32_t part;    /* function part / tuple elem / CONVERSION_WRAPPED */
    uint32_t have;
    uint32_t want;
    uint8_t by;       /* MSF_SEMA_CONVERTED_BY_* */
    uint8_t says;     /* MSF_SEMA_SAYS_* when by == MSF_SEMA_CONVERTED_BY_LINE */
    int8_t converts;  /* 1 yes, -1 unknown */
    uint32_t sources; /* slice into Solver.applied_sources (REORDER permutation) */
    uint32_t nsources;
} AppliedStep;

typedef struct {
    uint32_t constraint;
    uint32_t node;
    bool base;
    uint32_t have;
    uint32_t want;
    int32_t rule;
    uint8_t kind; /* AppliedConversionKind */
    int8_t pointer_fit;
    bool had_iuo;
    bool decomposed;
    uint32_t steps_at; /* slice into Solver.applied_steps */
    uint32_t nsteps;
} AppliedConversion;

enum { CONVERSION_WRAPPED = UINT32_MAX };

typedef struct {
    uint32_t depth, line, part, have, want;
    uint8_t says;
} TracedConvertLine;

/* Callee generic parameter side channel snapshot (`trial.c`, `target_params.c`, `choose.c`). */
typedef struct {
    uint32_t name;
    uint32_t type;
    bool own;
} CalleeParam;

enum { CALLEE_PARAM_INLINE = 16 };

typedef struct {
    CalleeParam inline_items[CALLEE_PARAM_INLINE];
    CalleeParam *heap_items;
    uint32_t count, named;
} CalleeParams;


/* ── Step outcomes, matches & candidate ranking records ────────────────── */

typedef enum {
    STEP_WAIT,    /* deferred: retry in a later round */
    STEP_DONE,    /* finished: mark constraint done, progress made */
    STEP_STOPPED, /* aborted: OOM or hard solver stop */
} StepSchedule;

typedef enum {
    OUTCOME_NONE,
    OUTCOME_OK,
    OUTCOME_UNKNOWN,
    OUTCOME_UNSATISFIED,
    OUTCOME_LIMIT,
} StepOutcome;

typedef struct {
    StepSchedule schedule;
    StepOutcome outcome;
} StepResult;

static inline bool step_result_valid(StepResult result) {
    switch (result.schedule) {
    case STEP_WAIT:
        return result.outcome == OUTCOME_UNKNOWN;
    case STEP_DONE:
        return result.outcome == OUTCOME_OK || result.outcome == OUTCOME_UNKNOWN ||
               result.outcome == OUTCOME_UNSATISFIED || result.outcome == OUTCOME_LIMIT;
    case STEP_STOPPED:
        return result.outcome == OUTCOME_NONE;
    }
    return false;
}

static inline StepResult step_wait(void) {
    return (StepResult){ .schedule = STEP_WAIT, .outcome = OUTCOME_UNKNOWN };
}

static inline StepResult step_done(StepOutcome outcome) {
    StepResult result = { .schedule = STEP_DONE, .outcome = outcome };
    assert(step_result_valid(result));
    return result;
}

static inline StepResult step_stopped(void) {
    return (StepResult){ .schedule = STEP_STOPPED, .outcome = OUTCOME_NONE };
}

typedef enum {
    MATCH_FAIL = 0,
    MATCH_OK = 1,
    MATCH_LIMIT = 2,
} MatchResult;

typedef enum {
    LITERAL_NO,
    LITERAL_MAY,
    LITERAL_YES,
} LiteralFit;

enum {
    CONVERTS_LIMIT = -3,
    NOT_THIS_CONVERSION = -2,
    CONVERTS_UNKNOWN = -1,
    CONVERTS_NO = 0,
    CONVERTS_YES = 1,
    LITERAL_BOUNDS_ROOM = 16,
};

/* Result of trying a single overload candidate (`candidate.c`, `rank.c`, `choose.c`). */
typedef struct {
    bool labels_fit;
    bool fits;
    uint32_t measures[MSF_SEMA_NBY];
    uint32_t target;
    uint32_t owner_name;
    bool protocol_default;
    bool witnessed;
    uint32_t requirements;
    bool result_fits;
    bool fixable_by_unwrap;
    uint32_t nones_not_own;
    bool unmet;
    uint32_t unmet_type, unmet_bound;
    uint32_t total_own_params;
    uint32_t unbound_own_params;
    bool hit_limit;
} CandidateTrial;

/* Summary of ranking all trials of a `CONSTRAINT_CHOICE` (`rank.c`, `choose.c`). */
typedef struct {
    uint32_t best;
    CandidateTrial best_trial;
    uint32_t ntied;
    uint32_t labels_fit;
    uint32_t nlabels_fit;
    uint32_t fixable;
    uint32_t nfixable;
} Ranking;

typedef enum {
    CHOICE_ONE,
    CHOICE_WAIT,
    CHOICE_NONE,
    CHOICE_AMBIGUOUS,
    CHOICE_TIE,
    CHOICE_RECOVERY,
    CHOICE_LIMIT,
} Choice;


/* ── Transactional trials (`trial.c`) ──────────────────────────────────── */

typedef enum {
    UNDO_TYPE_U32,
    UNDO_TYPE_U8,
    UNDO_VAR_U32,
    UNDO_VAR_U8,
    UNDO_CONSTRAINT_DONE,
    UNDO_CONSTRAINT_OUTCOME,
    UNDO_CONSTRAINT_NODE,
    UNDO_CONSTRAINT_FULL,
    UNDO_OF_NODE,
    UNDO_OF_DECL,
    UNDO_CLOSURE_T,
    UNDO_DECL_FIRST,
    UNDO_DECL_END,
    UNDO_THROWN_OF,
    UNDO_DYNAMIC_TARGET,
    UNDO_RECORDED,
    UNDO_NAMES_TYPE,
} UndoKind;

typedef struct {
    uint32_t target;
    uint32_t old_value;
    uint16_t field;
    uint8_t kind;
} UndoEntry;

typedef struct SolverTrial SolverTrial;
struct SolverTrial {
    SolverTrial *parent;
    uint32_t undo_mark;
    uint32_t undo_constraints_mark;
    uint32_t ntypes, nvars, npool, nfn_param_flags, nconstraints, nconvert_wholes,
        component_nconstraints;
    uint32_t ncall_args, ncandidates;
    size_t ninterpolated, nopaque_values, ntests;
    uint32_t ncasts;
    size_t nbuilt_closures;
    uint32_t nraw_members;
    uint32_t nconversion_values, nconversion_parts, napplied_conversions;
    uint32_t napplied_steps, napplied_sources;
    OptIndex trying_at;
    bool guessing;
    CalleeParams callee;
    TyargsMark tyargs_mark;
    bool active;
};


/* ── Solver state & field ownership ────────────────────────────────────── */

typedef struct {
    /* === Owned by solve.c (immutable context, rule cache, per-node/decl slots & OOM state) === */
    Bind *bind;
    const Chains *chains;
    uint32_t error_type;
    int32_t head_kind;
    const MsfSemaTypeOf *head_rule;
    const MsfSemaImplicit *numbered;
    OptIndex *of_node;        /* per AST node: assigned SolverType */
    OptIndex *of_decl;        /* per declaration: assigned SolverType */
    NodeOptMap closure_t;     /* per closure node: function SolverType */
    NodeOptMap thrown_of;     /* per called name node: thrown error SolverType */
    uint8_t *recorded;        /* per AST node: RECORDED / RECORDED_OF_SEVERAL */
    uint8_t *names_type;      /* per member leaf: resolved to a nested nominal type */
    NodeOptMap dynamic_target; /* per dynamic member leaf: chosen target on keypath root */
    uint32_t *decl_first;     /* per declaration: first constraint generated by decl_type */
    uint32_t *decl_end;       /* per declaration: one-past-last constraint from decl_type */
    bool rigid_callee;        /* keep_decl_types: instantiate own type params as rigid */
    uint32_t max_rounds;      /* optional round budget override; 0 uses default MAX_ROUNDS */
    bool out_of_memory;

    /* === Owned by terms.c (arena-like pools rewound on SolverTrial discard) === */
    SolverType *types;
    uint32_t ntypes, types_cap;
    SolverVar *vars;
    uint32_t nvars, vars_cap;
    uint32_t *pool;
    uint32_t npool, pool_cap;
    uint8_t *fn_param_flags;
    uint32_t nfn_param_flags, fn_param_flags_cap;
    Constraint *constraints;
    uint32_t nconstraints, constraints_cap;
    ConversionWhole *convert_wholes;
    uint32_t nconvert_wholes, convert_wholes_cap;
    ConstraintArg *call_args;
    uint32_t ncall_args, call_args_cap;
    uint32_t *candidates;
    uint32_t *candidate_bases;
    uint32_t ncandidates, candidates_cap, candidate_bases_cap;

    /* === Owned by visit.c, places.c, builders.c & succeeds.c (AST generation accumulators) === */
    uint32_t *interpolated; /* (literal node, interpolation builder type) pairs */
    size_t ninterpolated, interpolated_cap;
    uint32_t *opaque_values; /* (place node, value node, differs diag) triples */
    size_t nopaque_values, opaque_values_cap;
    uint32_t *tests; /* (how, node, subject, type) quads for `expects … casts` */
    size_t ntests, tests_cap;
    uint32_t *built_closures; /* (closure node, builder name) pairs */
    size_t nbuilt_closures, built_closures_cap;
    Cast *casts; /* `succeeds` casts checked post-solve */
    uint32_t ncasts, casts_cap;

    /* === Owned by target_params.c, choose.c & uninferred.c (overload & callee channels) === */
    OptIndex trying_at;    /* AST node of active try_candidates; OPT_NONE outside */
    bool guessing;         /* active CHOICE_TIE target_type instantiation */
    bool probing_closure;  /* active speculative closure-body disambiguation probe */
    CalleeParam *callee;
    uint32_t ncallee, callee_cap;
    uint32_t callee_named;
    CallTypeParameter *found;
    uint32_t nfound, found_cap;

    /* === Owned by components.c & step.c (component partition & round scratch) === */
    Component *components;
    uint32_t ncomponents;
    uint32_t *comp_constraints;    /* flat constraint indices for all components */
    uint32_t *comp_needs;          /* flat dependency indices for all components */
    uint32_t *current_constraints; /* active component's constraint list (grows during solve_rounds) */
    uint32_t ncurrent_constraints, current_constraints_cap;
    uint32_t current; /* active component index; NONE outside component solving */
    uint8_t *pending_marks;
    uint32_t npending_marks;
    Chains type_declarations; /* lazy index of in-file nominal declarations by name */

    /* === Owned by decisions.c & conversions.c (MSF_SEMA_DECISIONS raw logs & traces) === */
    RawDecision *raw_decisions;
    uint32_t nraw_decisions, raw_decisions_cap;
    RawSub *raw_subs;
    uint32_t nraw_subs, raw_subs_cap;
    RawArg *raw_args;
    uint32_t nraw_args, raw_args_cap;
    RawParam *raw_params;
    uint32_t nraw_params, raw_params_cap;
    RawMember *raw_members;
    uint32_t nraw_members, raw_members_cap;
    ConversionValue *conversion_values;
    uint32_t nconversion_values, conversion_values_cap;
    ConversionPart *conversion_parts;
    uint32_t nconversion_parts, conversion_parts_cap;
    AppliedConversion *applied_conversions;
    uint32_t napplied_conversions, applied_conversions_cap;
    AppliedStep *applied_steps;
    uint32_t napplied_steps, applied_steps_cap;
    uint32_t *applied_sources;
    uint32_t napplied_sources, applied_sources_cap;
    TracedConvertLine *trace;
    uint32_t ntrace, trace_cap;
    bool tracing;
    uint32_t trace_part;
    uint32_t trace_limit;

    /* === Owned by trial.c (active transactional trial stack & undo log) === */
    SolverTrial *active_trial;
    UndoEntry *undo_log;
    uint32_t nundo, undo_cap;
    Constraint *undo_constraints;
    uint32_t nundo_constraints, undo_constraints_cap;

    bool trace_choice;        /* cached getenv("MSF_SOLVE_DBG") != NULL */
    bool visiting_standalone; /* true while generate() visits unconsumed standalone expressions */
} Solver;

/* Unified OOM predicate across both solver-owned and bind-owned allocations. */
static inline bool solver_oom(Solver *solver) {
    if (solver->bind) {
        if ((solver->bind->out && solver->bind->out->out_of_memory) ||
            (solver->bind->names && solver->bind->names->out_of_memory)) {
            if (solver->bind->out) {
                solver->bind->out->out_of_memory = true;
            }
            solver->out_of_memory = true;
        }
    }
    return solver->out_of_memory;
}

static inline uint8_t fn_param_flag(const Solver *solver, const SolverType *fn, uint32_t index) {
    if (fn->kind != TYPE_FUNCTION || !opt_has(fn->as.fn.param_flags) || index + 1 >= fn->nargs) {
        return 0;
    }
    return solver->fn_param_flags[opt_get(fn->as.fn.param_flags) + index];
}

static inline bool next_solving(const Solver *solver, uint32_t *at, uint32_t *index) {
    bool in_component = solver->current != NONE;
    uint32_t limit = in_component ? solver->ncurrent_constraints : solver->nconstraints;
    if (*at >= limit) {
        return false;
    }
    *index = in_component ? solver->current_constraints[*at] : *at;
    (*at)++;
    return true;
}

static inline uint32_t node_opt_hash(uint32_t key) {
    return (key * 2654435761u) ^ (key >> 16);
}

static inline OptIndex node_opt_get(const NodeOptMap *map, uint32_t key) {
    if (map->cap == 0) {
        return OPT_NONE;
    }
    uint32_t mask = map->cap - 1;
    uint32_t slot = node_opt_hash(key) & mask;
    while (map->entries[slot].key != UINT32_MAX) {
        if (map->entries[slot].key == key) {
            return map->entries[slot].value;
        }
        slot = (slot + 1) & mask;
    }
    return OPT_NONE;
}

static inline void node_opt_set_existing(NodeOptMap *map, uint32_t key, OptIndex value) {
    if (map->cap == 0) {
        return;
    }
    uint32_t mask = map->cap - 1;
    uint32_t slot = node_opt_hash(key) & mask;
    while (map->entries[slot].key != UINT32_MAX) {
        if (map->entries[slot].key == key) {
            map->entries[slot].value = value;
            return;
        }
        slot = (slot + 1) & mask;
    }
}

static inline NodeOptEntry *node_opt_ensure_slot(Solver *solver, NodeOptMap *map, uint32_t key) {
    if (map->cap != 0) {
        uint32_t mask = map->cap - 1;
        uint32_t slot = node_opt_hash(key) & mask;
        while (map->entries[slot].key != UINT32_MAX) {
            if (map->entries[slot].key == key) {
                return &map->entries[slot];
            }
            slot = (slot + 1) & mask;
        }
    }
    if (map->cap == 0 || (uint64_t)(map->count + 1) * 10 >= (uint64_t)map->cap * 7) {
        uint32_t new_cap = map->cap ? map->cap * 2 : 64;
        if (new_cap < map->cap) {
            solver->out_of_memory = true;
            return NULL;
        }
        NodeOptEntry *entries = new_array(new_cap, sizeof *entries);
        if (!entries) {
            solver->out_of_memory = true;
            return NULL;
        }
        for (uint32_t i = 0; i < new_cap; i++) {
            entries[i].key = UINT32_MAX;
            entries[i].value = OPT_NONE;
        }
        uint32_t new_mask = new_cap - 1;
        for (uint32_t i = 0; i < map->cap; i++) {
            if (map->entries[i].key != UINT32_MAX) {
                uint32_t s = node_opt_hash(map->entries[i].key) & new_mask;
                while (entries[s].key != UINT32_MAX) {
                    s = (s + 1) & new_mask;
                }
                entries[s] = map->entries[i];
            }
        }
        free(map->entries);
        map->entries = entries;
        map->cap = new_cap;
    }
    uint32_t mask = map->cap - 1;
    uint32_t slot = node_opt_hash(key) & mask;
    while (map->entries[slot].key != UINT32_MAX) {
        slot = (slot + 1) & mask;
    }
    map->entries[slot].key = key;
    map->entries[slot].value = OPT_NONE;
    map->count++;
    return &map->entries[slot];
}

static inline void node_opt_free(NodeOptMap *map) {
    free(map->entries);
    *map = (NodeOptMap){ 0 };
}


/* ── Generic substitution map (`type_map.c`) ───────────────────────────── */

enum { TYPE_PARAM_INLINE = 16, TYPE_PARAM_OWN_INLINE = 8 };

typedef struct {
    uint32_t inline_names[TYPE_PARAM_INLINE];
    uint32_t inline_types[TYPE_PARAM_INLINE];
    uint32_t *heap_names;
    uint32_t *heap_types;
    uint32_t count, cap;
    bool fresh;
    uint32_t owner;
    OptIndex self;
    OptIndex at;
    OptIndex pack_element;
    uint32_t inline_own[TYPE_PARAM_OWN_INLINE];
    uint32_t *heap_own;
    uint32_t nown, own_cap;
    OptIndex own_scope;
} TypeParamMap;

static inline const uint32_t *type_param_names(const TypeParamMap *map) {
    return map->heap_names ? map->heap_names : map->inline_names;
}

static inline const uint32_t *type_param_types(const TypeParamMap *map) {
    return map->heap_types ? map->heap_types : map->inline_types;
}

static inline const uint32_t *type_param_own(const TypeParamMap *map) {
    return map->heap_own ? map->heap_own : map->inline_own;
}

static inline TypeParamMap written_at(uint32_t node) {
    return (TypeParamMap){ .count = 0, .fresh = false, .at = opt_from(node) };
}


/* === TRANSACTIONAL TRIALS & UNDO TRAIL (trial.c) === */

CalleeParams solver_save_callee(Solver *solver);
void solver_load_callee(Solver *solver, const CalleeParams *callee);
void callee_params_free(CalleeParams *callee);
bool solver_reserve_callee(Solver *solver, uint32_t count);
bool solver_trial_begin(Solver *solver, SolverTrial *trial);
void solver_trial_commit(Solver *solver, SolverTrial *trial);
void solver_trial_discard(Solver *solver, SolverTrial *trial);
void solver_set_type_u32(Solver *solver, uint32_t type_id, uint16_t offset, uint32_t value);
void solver_set_type_u8(Solver *solver, uint32_t type_id, uint16_t offset, uint8_t value);
void solver_set_var_u32(Solver *solver, uint32_t type_id, uint16_t offset, uint32_t value);
void solver_set_var_u8(Solver *solver, uint32_t type_id, uint16_t offset, uint8_t value);
void solver_finish_constraint(Solver *solver, uint32_t constraint_id, StepOutcome outcome);
void solver_set_constraint_node(Solver *solver, uint32_t constraint_id, uint32_t node);
void solver_replace_constraint(Solver *solver, uint32_t constraint_id, Constraint next);
void solver_set_of_node(Solver *solver, uint32_t node_id, OptIndex value);
void solver_set_of_decl(Solver *solver, uint32_t decl_id, OptIndex value);
void solver_set_closure_t(Solver *solver, uint32_t node_id, OptIndex value);
void solver_set_decl_first(Solver *solver, uint32_t decl_id, uint32_t value);
void solver_set_decl_end(Solver *solver, uint32_t decl_id, uint32_t value);
void solver_set_thrown_of(Solver *solver, uint32_t node_id, OptIndex value);
void solver_set_dynamic_target(Solver *solver, uint32_t node_id, OptIndex value);
void solver_set_recorded(Solver *solver, uint32_t node_id, uint8_t value);
void solver_set_names_type(Solver *solver, uint32_t node_id, uint8_t value);

#define SOLVER_SET_TYPE_U32(solver, id, field, value)                                              \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverType *)0)->field) == sizeof(uint32_t), "u32 field");         \
        solver_set_type_u32(                                                                       \
            (solver), (id), (uint16_t)offsetof(SolverType, field), (uint32_t)(value)               \
        );                                                                                         \
    } while (0)

#define SOLVER_SET_TYPE_OPT(solver, id, field, value)                                              \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverType *)0)->field) == sizeof(OptIndex), "OptIndex field");    \
        OptIndex _msf_opt_val = (value);                                                           \
        solver_set_type_u32(                                                                       \
            (solver), (id), (uint16_t)offsetof(SolverType, field), _msf_opt_val.raw                \
        );                                                                                         \
    } while (0)

#define SOLVER_SET_TYPE_U8(solver, id, field, value)                                               \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverType *)0)->field) == sizeof(uint8_t), "u8 field");           \
        solver_set_type_u8(                                                                        \
            (solver), (id), (uint16_t)offsetof(SolverType, field), (uint8_t)(value)                \
        );                                                                                         \
    } while (0)

#define SOLVER_SET_TYPE_BOOL(solver, id, field, value)                                             \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverType *)0)->field) == sizeof(bool), "bool field");            \
        _Static_assert(sizeof(bool) == sizeof(uint8_t), "bool size");                              \
        solver_set_type_u8(                                                                        \
            (solver), (id), (uint16_t)offsetof(SolverType, field), (uint8_t)((bool)(value))        \
        );                                                                                         \
    } while (0)

#define SOLVER_SET_VAR_U32(solver, id, field, value)                                               \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverVar *)0)->field) == sizeof(uint32_t), "var u32 field");      \
        solver_set_var_u32(                                                                        \
            (solver), (id), (uint16_t)offsetof(SolverVar, field), (uint32_t)(value)                \
        );                                                                                         \
    } while (0)

#define SOLVER_SET_VAR_OPT(solver, id, field, value)                                               \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverVar *)0)->field) == sizeof(OptIndex), "var OptIndex field"); \
        OptIndex _msf_opt_val = (value);                                                           \
        solver_set_var_u32(                                                                        \
            (solver), (id), (uint16_t)offsetof(SolverVar, field), _msf_opt_val.raw                 \
        );                                                                                         \
    } while (0)

#define SOLVER_SET_VAR_U8(solver, id, field, value)                                                \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverVar *)0)->field) == sizeof(uint8_t), "var u8 field");        \
        solver_set_var_u8(                                                                         \
            (solver), (id), (uint16_t)offsetof(SolverVar, field), (uint8_t)(value)                 \
        );                                                                                         \
    } while (0)

#define SOLVER_SET_VAR_BOOL(solver, id, field, value)                                              \
    do {                                                                                           \
        _Static_assert(sizeof(((SolverVar *)0)->field) == sizeof(bool), "var bool field");         \
        _Static_assert(sizeof(bool) == sizeof(uint8_t), "bool size");                              \
        solver_set_var_u8(                                                                         \
            (solver), (id), (uint16_t)offsetof(SolverVar, field), (uint8_t)((bool)(value))         \
        );                                                                                         \
    } while (0)

static inline SolverVar *var_of(Solver *solver, uint32_t type_id) {
    assert(type_id < solver->ntypes && solver->types[type_id].kind == TYPE_VARIABLE);
    return &solver->vars[solver->types[type_id].as.var.info];
}

static inline const SolverVar *cvar_of(const Solver *solver, uint32_t type_id) {
    assert(type_id < solver->ntypes && solver->types[type_id].kind == TYPE_VARIABLE);
    return &solver->vars[solver->types[type_id].as.var.info];
}

static inline const SolverVar *type_cvar(const Solver *solver, const SolverType *type) {
    assert(type->kind == TYPE_VARIABLE);
    return &solver->vars[type->as.var.info];
}

static inline OptIndex type_lit_of(const Solver *solver, const SolverType *type) {
    if (type->kind == TYPE_VARIABLE) {
        return type_cvar(solver, type)->lit_of;
    }
    if (type->kind == TYPE_NOMINAL) {
        return type->as.nominal.lit_of;
    }
    return OPT_NONE;
}

static inline uint32_t type_bound(const Solver *solver, const SolverType *type) {
    switch (type->kind) {
    case TYPE_VARIABLE:
        return type_cvar(solver, type)->bound;
    case TYPE_PARAMETER:
        return type->as.param.bound;
    case TYPE_DYNAMIC_SELF:
        return type->as.dyn_self.bound;
    case TYPE_DEPENDENT_MEMBER:
        return type->as.dep.bound;
    default:
        return MSF_SEMA_NO_NAME;
    }
}

static inline bool type_is_pack(const Solver *solver, const SolverType *type) {
    if (type->kind == TYPE_VARIABLE) {
        return type_cvar(solver, type)->pack;
    }
    if (type->kind == TYPE_TUPLE) {
        return type->as.tuple.pack;
    }
    if (type->kind == TYPE_PACK_EXPANSION) {
        return true;
    }
    return type->kind == TYPE_PARAMETER && type->as.param.pack;
}

static inline OptIndex type_expect(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE ? type_cvar(solver, type)->expect : OPT_NONE;
}

static inline bool type_is_awaited(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE && type_cvar(solver, type)->awaited;
}

static inline uint8_t type_placed(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE ? type_cvar(solver, type)->placed : 0;
}

static inline uint8_t type_joined(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE ? type_cvar(solver, type)->joined : 0;
}

static inline bool type_is_chosen(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE && type_cvar(solver, type)->chosen;
}

static inline bool type_of_literals(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE && type_cvar(solver, type)->of_literals;
}

static inline bool type_is_assigned(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE && type_cvar(solver, type)->assigned;
}

static inline bool type_is_early(const Solver *solver, const SolverType *type) {
    return type->kind == TYPE_VARIABLE && type_cvar(solver, type)->early;
}


/* === SOLVER ENTRY HELPERS (solve.c) === */

uint32_t decl_typed_by(const Bind *bind, uint32_t type_node);


/* === SOLVER TYPES, VARIABLES & CONSTRAINT POOLS (terms.c) === */

uint32_t name_add(Bind *bind, const uint8_t *text, uint32_t len);
uint32_t make_type(Solver *solver, uint8_t kind, uint32_t name, const uint32_t *args, uint32_t nargs);
uint32_t new_variable(Solver *solver);
void set_fn_param_flags(Solver *solver, uint32_t fn_id, const uint8_t *flags, uint32_t nparams);
void set_fn_param_flags_from_ty(Solver *solver, uint32_t fn_id, MsfSemaTy type);
void set_fn_param_flags_from_params(
    Solver *solver, uint32_t fn_id, const MsfSemaParam *params, uint32_t nparams
);
uint32_t make_optional(Solver *solver, uint32_t wrapped);
uint32_t make_metatype(Solver *solver, uint32_t inner, uint8_t metatype_kind);
uint32_t make_existential(
    Solver *solver, const uint32_t *members, uint32_t nmembers, uint32_t builtin_name
);
uint32_t make_opaque(Solver *solver, uint32_t constraint, OptIndex hidden_by);
uint32_t make_dependent_member(
    Solver *solver,
    uint32_t base,
    uint32_t member,
    uint32_t bound,
    uint32_t assoc_protocol,
    uint32_t assoc_decl,
    OptIndex seen_at
);
uint32_t dependent_parts(
    Solver *solver, uint32_t type, uint32_t *root_out, uint32_t *members, uint32_t room
);
uint32_t type_arg(Solver *solver, uint32_t type, uint32_t index);
uint32_t follow_bindings(Solver *solver, uint32_t type);
uint32_t add_constraint(Solver *solver, Constraint constraint);
void require_equal(Solver *solver, uint32_t left, uint32_t right);
uint32_t store_arguments(Solver *solver, const ConstraintArg *args, uint32_t nargs);
uint32_t store_candidates(
    Solver *solver, const uint32_t *targets, const uint32_t *bases, uint32_t ncandidates
);
uint32_t candidate_base(Solver *solver, const Constraint *choice, uint32_t index);


/* === GENERIC PARAMETER SUBSTITUTION MAP (type_map.c) === */

bool type_param_map_add(Solver *solver, TypeParamMap *map, uint32_t name, uint32_t type);
bool type_param_map_add_own(Solver *solver, TypeParamMap *map, uint32_t name);
void type_param_map_remove(TypeParamMap *map, uint32_t index);
bool type_param_map_clone(Solver *solver, TypeParamMap *dst, const TypeParamMap *src);
void type_param_map_free(TypeParamMap *map);
bool type_param_map_has_own(const TypeParamMap *type_params, uint32_t name);
bool declared_by_candidate(const Solver *solver, const TypeParamMap *type_params, uint32_t name);
uint32_t map_find(const TypeParamMap *type_params, uint32_t name);
uint32_t map_parameter_full(
    Solver *solver,
    TypeParamMap *type_params,
    uint32_t name,
    uint32_t constraint,
    MsfSemaTy meta
);
uint32_t map_parameter(
    Solver *solver, TypeParamMap *type_params, uint32_t name, uint32_t constraint
);
bool associated_here(Solver *solver, const TypeParamMap *type_params, uint32_t name);
uint32_t make_associated_type(
    Solver *solver, const TypeParamMap *type_params, uint32_t owner, uint32_t name
);


/* === DECLARED TYPE INSTANTIATION & EXPORT (bridge.c, bridge_export.c) === */

void note_hidden_by(Solver *solver, uint32_t type, uint32_t target);
uint32_t instantiate_part(Solver *solver, MsfSemaTy type, TypeParamMap *type_params, int depth);
uint32_t instantiate_type(Solver *solver, MsfSemaTy type, TypeParamMap *type_params, int depth);
uint32_t instantiate_written(Solver *solver, MsfSemaTy type, uint32_t at);
bool is_concrete_pack_tuple(Solver *solver, uint32_t type);
uint32_t materialize_packs(Solver *solver, uint32_t type, bool unwrap_top_pack, int depth);
bool export_type(Solver *solver, uint32_t type, MsfSemaTy *out, int depth);


/* === UNIFICATION & CONVERSIONS (unify.c, converts.c, converts_special.c, texts.c) === */

MatchResult unify_checked(Solver *solver, uint32_t left, uint32_t right, int depth);
MatchResult alike_checked(Solver *solver, uint32_t left, uint32_t right, int depth);
bool unify(Solver *solver, uint32_t left, uint32_t right, int depth);
bool alike(Solver *solver, uint32_t left, uint32_t right, int depth);
bool unify_same_nominal(Solver *solver, uint32_t one, uint32_t other);
uint32_t unify_metatype_alias(Solver *solver, uint32_t type);
uint32_t function_alias(Solver *solver, uint32_t type);
bool written_optional(Solver *solver, const SolverType *type);
void result_not_known(Solver *solver, uint32_t result);
void mark_awaited(Solver *solver, uint32_t type, OptIndex value, int depth);

bool top_name(Solver *solver, uint32_t name);
bool is_any_object_name(Bind *bind, uint32_t name);
bool concrete_name(Bind *bind, uint32_t name);
uint32_t erased_protocol(Bind *bind, uint32_t name);
bool interconverts_pair(Bind *bind, uint32_t have, uint32_t want);
bool promotes(Solver *solver, uint32_t have, uint32_t want, int32_t rule);
const MsfSemaWhen *convert_line(Solver *solver, uint32_t have, uint32_t want);
bool convert_unwraps(Solver *solver, uint32_t have, uint32_t want);
bool place_unwraps(Solver *solver, uint32_t want);
const uint8_t *tuple_label(Bind *bind, const SolverType *tuple, uint32_t index, uint32_t *length);
bool tuple_reorder(Solver *solver, uint32_t have, uint32_t want, U32Buf *order);
bool convert_reorders(Solver *solver, uint32_t have, uint32_t want);
bool convert_parts(Solver *solver, uint32_t have, uint32_t want, bool *spread);
bool function_part(
    Solver *solver,
    uint32_t have,
    uint32_t want,
    bool spread,
    uint32_t index,
    uint32_t *from,
    uint32_t *to
);
int converts_to(Solver *solver, uint32_t have, uint32_t want, int32_t rule, int depth);

bool collection_literal_of(Solver *solver, uint32_t have, uint32_t place);
LiteralFit literal_place(
    Solver *solver, const MsfSemaLiteral *rule, MsfSemaList as, uint32_t *place
);
int pointer_converts(
    Solver *solver,
    int32_t rule,
    uint32_t value_node,
    uint32_t have,
    uint32_t want,
    uint32_t *pointee
);
bool marks_differ(const Solver *solver, const SolverType *one, const SolverType *other);
bool is_bottom_type(Solver *solver, uint32_t type);
uint32_t make_bottom_type(Solver *solver);
uint32_t make_untyped_throw_type(Solver *solver);
bool is_untyped_throw_error(Solver *solver, const SolverType *type);
uint8_t effective_fn_effects(Solver *solver, const SolverType *fn);
uint8_t effects_exceeding(Solver *solver, const SolverType *have, const SolverType *want);
int thrown_converts(Solver *solver, uint32_t have, uint32_t want);
bool value_always_casts_to(Solver *solver, uint32_t have, uint32_t want);

bool literal_plain(const Bind *bind, const MsfSemaLiteral *rule, uint32_t node_id);
MsfSemaList literal_protocols(Solver *solver, uint32_t type, uint32_t literal, uint32_t node);


/* === EXPRESSION, CLOSURE, DECLARATION & PLACE VISITORS (visit*.c, places.c, builders.c) === */

uint32_t literal_variable(Solver *solver, uint32_t node_id, int32_t literal);
bool outer_kind(Solver *solver, int32_t kind);
uint32_t outer_alone_kid(Solver *solver, uint32_t node_id, int depth);
bool outer_branch_node(Solver *solver, uint32_t node_id, int depth);
bool is_void_type(Solver *solver, uint32_t type);
int32_t joined_rule(Bind *bind, const MsfParserNode *apply);
uint32_t visit(Solver *solver, uint32_t node_id, int depth);

uint32_t type_value_type(Solver *solver, uint32_t node_id);
uint32_t visit_type_expression(Solver *solver, uint32_t node_id, int depth);

uint32_t closure_type(Solver *solver, uint32_t node_id, int depth);
uint32_t decl_type(Solver *solver, uint32_t decl_id, int depth);

bool expected_by_rule(Solver *solver, uint32_t node_id, uint32_t kid_id);
void places(Solver *solver);
bool keep_tests(Solver *solver);

uint32_t builder_type(Bind *bind, uint32_t node_id);
bool built_closure(const Solver *solver, uint32_t closure);
void find_built_closures(Solver *solver);
void builder_bodies(Solver *solver);


/* === CHAINS, APPLIES, NAMES & TARGET TYPES (chain_types.c, chains.c, applies.c, names.c, target_*.c) === */

bool bare_generic_type(Solver *solver, uint32_t type);
uint32_t open_bare_generic(Solver *solver, uint32_t type);
uint32_t bare_generic(Solver *solver, uint32_t meta);
uint32_t around_type(Solver *solver, uint32_t name, uint32_t at);
MsfSemaTy self_equated(Bind *bind, uint32_t scope);
uint32_t dynamic_self_parameter(Solver *solver, uint32_t class_name);
uint32_t parameter_metatype(Solver *solver, uint32_t decl);
uint32_t wrap_metatype_target(Solver *solver, uint32_t inner_type, uint8_t metatype_kind);
uint32_t chain_declared_metatype(Solver *solver, uint32_t target, uint32_t used_in, uint32_t leaf);
bool targets_name_one_metatype(
    Solver *solver, const MsfSemaRef *ref, uint32_t *out_target, MsfSemaTy *out_meta_ty
);
bool lookup_module_top_member(
    Bind *bind,
    uint32_t module_idx,
    uint32_t step_id,
    bool reject_itself,
    uint32_t *out_leaf,
    MsfSemaRef *out_ref,
    size_t *out_mark
);
uint32_t named_type(Solver *solver, uint32_t leaf);

bool member_name_leaf(Bind *bind, uint32_t leaf, uint32_t *name);
bool tuple_index_leaf(Bind *bind, uint32_t leaf, uint32_t *index);
uint32_t apply_written_type_args(
    Solver *solver, uint32_t type, const MsfParserNode *step, bool *has_args
);
uint32_t nested_member_nominal(
    Solver *solver, uint32_t on, uint32_t member_name, const uint32_t *own_args, uint32_t nown_args
);
uint32_t member_type_written(Solver *solver, const MsfParserNode *step, uint32_t on, uint32_t name);
uint32_t chain_optional_whole(Solver *solver, uint32_t value, uint32_t whole_node);
uint32_t subscript_step(
    Solver *solver,
    const MsfParserNode *chain,
    uint32_t at,
    const MsfSemaStep *step,
    uint32_t on,
    int depth
);
uint32_t chain_type(Solver *solver, uint32_t node_id, int depth);

bool words_only(Bind *bind, const MsfParserNode *node_ptr, MsfSemaList list);
uint32_t apply_type(Solver *solver, uint32_t node_id, int depth);

bool match_args(
    Solver *solver,
    const MsfSemaParam *params,
    uint32_t nparams,
    const ConstraintArg *args,
    uint32_t nargs,
    U32Buf *map,
    bool positional
);
uint32_t call_arguments(Solver *solver, const CallArgs *call, int depth, uint32_t *nargs_out);
void add_reference_choice(
    Solver *solver,
    const MsfSemaRef *ref,
    uint32_t base,
    bool call,
    uint32_t args,
    uint32_t nargs,
    uint32_t result,
    uint32_t node
);
uint32_t contextual_leaf(Bind *bind, uint32_t node_id);
bool numbered_token(Solver *solver, const MsfLexerToken *word, uint32_t *index);
uint32_t numbered_param_type(Solver *solver, uint32_t closure, uint32_t index);
uint32_t name_type(
    Solver *solver, uint32_t leaf, bool call, uint32_t args, uint32_t nargs, int depth
);

uint32_t initializer_name(Bind *bind);
bool init_name(Bind *bind, uint32_t name);
bool declared_as_pack(const Bind *bind, uint32_t leaf);
bool implicit_init_target(Solver *solver, uint32_t target, uint32_t base);
MatchResult target_equates_hold(Solver *solver, uint32_t target, uint32_t base);
void keep_callee_parameters(Solver *solver, const TypeParamMap *type_params, uint32_t named);
uint32_t target_callee_base(Solver *solver, uint32_t base);
TypeParamMap target_callee_map(Solver *solver, uint32_t base, uint32_t target);
uint32_t target_owner_applied(
    Solver *solver, MsfSemaTy said, uint32_t owner, TypeParamMap *type_params
);
uint32_t target_call_result(
    Solver *solver, MsfSemaTy said, uint32_t base, TypeParamMap *type_params
);
void target_hide_own_parameters(Solver *solver, uint32_t target, TypeParamMap *type_params);
bool target_unmodeled_parameter(Solver *solver, uint32_t target, uint32_t name);
void target_add_unnamed_own_parameters(
    Solver *solver,
    uint32_t target,
    TypeParamMap *type_params,
    const MsfSemaParam *params,
    uint32_t nparams
);
uint32_t target_type(
    Solver *solver, uint32_t target, uint32_t base, bool call, uint32_t at, ParamBuf *params
);


/* === GENERIC WHERE CLAUSES, TWINS, DYNAMICS & KEYPATHS (equates.c, twins.c, dynamics.c, keypath*.c) === */

bool declared_generic_parameter(Solver *solver, uint32_t at, uint32_t name);
bool parameter_unconstrained(Solver *solver, uint32_t name, uint32_t at);
uint32_t parameter_equated(Solver *solver, uint32_t name, uint32_t at);
uint32_t parameter_bounds(
    Solver *solver,
    uint32_t name,
    uint32_t own,
    uint32_t at,
    uint32_t *bounds,
    uint32_t room,
    bool *open
);
uint32_t dependent_where_bounds(
    Solver *solver,
    uint32_t dep_type,
    uint32_t at,
    uint32_t *bounds,
    uint32_t room,
    bool *open_out
);
uint32_t parameter_member(Solver *solver, uint32_t owner, uint32_t member, uint32_t at, int depth);

uint32_t twin_type(Solver *solver, uint32_t twin, TypeParamMap *type_params);
bool twin_facts(Solver *solver, uint32_t twin, MsfSemaFacts *facts);
bool is_twin(const Bind *bind, uint32_t target);
uint32_t held_type(Solver *solver, uint32_t decl, TypeParamMap *type_params);
bool keep_wrappers(Solver *solver);

bool dynamic_member(Solver *solver, uint32_t constraint_index, const Constraint *member);

bool keypath_rooted(const Bind *bind, uint32_t node_id);
bool key_path_name(Bind *bind, uint32_t name);
int key_path_kind(Bind *bind, uint32_t name);
int member_path_kind(Solver *solver, uint32_t root, uint32_t name);
const MsfSemaStep *keypath_member_rule(const Bind *bind, uint32_t node_id);
uint32_t keypath_of_member(Solver *solver, uint32_t leaf, uint32_t name, uint32_t subscripted);
uint32_t keypath_type(Solver *solver, uint32_t node_id, int depth);
bool keypath_pending(Solver *solver, uint32_t type);
bool keypath_into_function(Solver *solver, uint32_t have, uint32_t want, uint32_t path);
int keypath_converts_to_function(Solver *solver, uint32_t have, uint32_t want, int depth);
uint32_t keypath_application(
    Solver *solver, uint32_t on, uint32_t args, uint32_t nargs, uint32_t node
);
StepResult keypath_step(Solver *solver, const Constraint *constraint, bool force);
StepResult keypath_use_step(Solver *solver, const Constraint *constraint, bool force);


/* === CANDIDATE TRIALS, RANKING & OVERLOAD CHOICE (candidate*.c, rank*.c, choose.c) === */

uint32_t members_on(
    Solver *solver,
    uint32_t base,
    uint32_t name,
    uint32_t at,
    U32Buf *targets,
    bool *open,
    bool *meta
);
LiteralFit literal_fits(
    Solver *solver, uint32_t arg, uint32_t param, uint32_t arg_node, int depth
);
bool literal_may_take(Solver *solver, uint32_t literal, uint32_t place);
uint32_t argument_place(Solver *solver, uint32_t fn, const MsfSemaParam *params, uint32_t index);
void note_closure_place(Solver *solver, uint32_t value, uint32_t place, const uint32_t *given);
uint32_t pack_slot(
    Solver *solver,
    uint32_t fn,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    uint32_t nargs,
    uint32_t arg_index,
    bool bind_pack
);
void empty_packs(Solver *solver, uint32_t fn, const MsfSemaParam *params, uint32_t nparams);
bool pack_call_shape_mismatch(
    Solver *solver, uint32_t fn, const MsfSemaParam *params, uint32_t nparams,
    const ConstraintArg *args, uint32_t nargs, const uint32_t *param_of,
    uint32_t *first_var_out, uint32_t *second_var_out
);
uint32_t expected_of(Solver *solver, uint32_t result);
bool made_of_literals(Solver *solver, uint32_t value, int depth);

int dependent_where_meets_bound(
    Solver *solver, uint32_t arg, uint32_t site, uint32_t bound, bool check_conforms, bool check_alias
);
bool solver_type_surely_lacks(Solver *solver, uint32_t arg, uint32_t bound);
bool literal_defaults_meet(Solver *solver, const Constraint *choice, uint32_t target);
CandidateTrial try_candidate(
    Solver *solver, const Constraint *choice, uint32_t candidate, uint32_t expected_result
);

int rank_compare_owners(Bind *bind, uint32_t one, uint32_t other);
int rank_compare_specialized(
    Bind *bind,
    const Chains *chains,
    const CandidateTrial *one,
    const CandidateTrial *other
);
int rank_compare_unbound_parameters(const CandidateTrial *one, const CandidateTrial *other);
int rank_compare_narrowed_parameters(
    Bind *bind, const CandidateTrial *one, const CandidateTrial *other
);
int rank_compare_optional_result(
    Solver *solver, const CandidateTrial *one, const CandidateTrial *other
);
bool rank_alike_written(Bind *bind, MsfSemaTy one, MsfSemaTy other, int depth);
bool protocol_requirement(Bind *bind, uint32_t target);
bool candidate_supersedes(Bind *bind, uint32_t over, uint32_t hidden);
bool several_take(Solver *solver, const Constraint *choice, const CandidateTrial *trials);
void select_non_dominated(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    const uint32_t *eligible,
    uint32_t neligible,
    bool force,
    bool result_feeds_pending,
    bool check_implicit_witness,
    uint32_t *best_out,
    uint32_t *ntied_out
);
Ranking rank_trials(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    bool any_result_fits,
    bool force,
    bool result_feeds_pending
);

bool record_element(Solver *solver, uint32_t at, uint32_t name, uint32_t index);
bool record(
    Solver *solver, uint32_t at, uint32_t name, uint32_t target, bool open, bool guess, bool recovered
);
bool unmet_requirement(Solver *solver, const Constraint *choice, uint32_t *type, uint32_t *bound);
uint32_t choose(
    Solver *solver,
    const Constraint *choice,
    bool force,
    uint32_t *fn,
    U32Buf *param_of,
    ParamBuf *params,
    Choice *outcome,
    bool *several,
    CalleeParams *callee_out
);


/* === COMPONENT PARTITIONING & CONSTRAINT STEPPING (components.c, step*.c) === */

void component_add(Solver *solver, uint32_t index);
void solve_components(Solver *solver);

StepResult step_constraint(Solver *solver, uint32_t constraint_index, bool force);
void solve_rounds(Solver *solver);
void solve_all(Solver *solver);

bool literal_coerced(Solver *solver, uint32_t meta, uint32_t args, uint32_t nargs, uint32_t result);
bool fully_known(Solver *solver, uint32_t type, int depth);
const Constraint *operator_made(Solver *solver, uint32_t result);
bool operand_type_sure(Solver *solver, uint32_t type);
bool outside_deep_skip(Bind *bind, uint32_t at);
int32_t con_rule(Solver *solver, const Constraint *constraint);
bool alias_of(Solver *solver, uint32_t named, uint32_t other);
bool implicitly_unwraps(Solver *solver, uint32_t have, uint32_t want);
uint32_t shared_element_type(Solver *solver, const uint32_t *elements, uint32_t nelements);


/* === DECISIONS, CONVERSIONS, LITERALS & POST-SOLVE DIAGNOSTICS === */

/* decisions.c */
bool declares_type(Solver *solver, uint32_t target);
bool witnessed_on(Solver *solver, uint32_t target, uint32_t base, uint32_t *type_name);
void note_member_use(Solver *solver, uint32_t node, uint32_t target, uint32_t base);
uint32_t note_decision(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *choice,
    uint32_t chosen,
    Choice outcome,
    bool several,
    uint32_t fn,
    const uint32_t *param_of,
    const MsfSemaParam *params,
    uint32_t nparams
);
uint32_t note_initializer(
    Solver *solver,
    uint32_t constraint_index,
    const Constraint *call,
    uint32_t target,
    uint32_t type,
    const TypeParamMap *own,
    const MsfSemaParam *params,
    uint32_t nparams,
    const uint32_t *param_of
);
void decision_unsure(Solver *solver, uint32_t decision, bool on_guess, bool unsure);
bool export_solved_calls(Solver *solver);
bool keep_decisions(Solver *solver);
void free_decisions(Solver *solver);

/* conversions.c & literals.c */
uint32_t superclass_at_owner(Solver *solver, uint32_t have, uint32_t owner, uint32_t nparams);
void note_conversion_value(Solver *solver, uint32_t constraint, uint32_t node);
void note_conversion_part(Solver *solver, uint32_t part, uint32_t whole, uint32_t index);
void record_applied_conversion(Solver *solver, AppliedConversion applied);
void record_base_conversion(
    Solver *solver, uint32_t node, uint32_t target, uint32_t base, const RawDecision *decision
);
bool keep_conversions(Solver *solver);
bool keep_literals(Solver *solver);

/* uninferred.c & succeeds.c */
bool mentions(Solver *solver, uint32_t type, uint32_t variable, int depth);
void note_found(
    Solver *solver,
    uint32_t choice,
    uint32_t target,
    uint32_t node_id,
    uint32_t result,
    bool several
);
void ripen_uninferred(Solver *solver);
void report_uninferred(Solver *solver);

int32_t succeeds_rule(Bind *bind, uint32_t cast_id);
void note_cast(Solver *solver, uint32_t cast_id, uint32_t have, uint32_t want);
void report_succeeding(Solver *solver);

/* report.c, report_convert.c, report_calls.c, report_requirements.c */
void add_diagnostic(Bind *bind, MsfSemaDiag diagnostic);
int32_t place_rule(Bind *bind, uint32_t value_node);
bool expression_node(Solver *solver, uint32_t node_id);
uint32_t only_kid(Bind *bind, const MsfParserNode *node_ptr);
bool unwrap_fixes(Solver *solver, int32_t rule, uint32_t have, uint32_t want);
bool void_place(Solver *solver, int32_t rule, uint32_t want);
bool parameter_seen_at(Bind *bind, uint32_t name, uint32_t at);
bool type_is_plain(Bind *bind, const MsfSemaConverts *converts, MsfSemaTy type, int depth);
uint32_t report_nearest_around_of_kind(const Bind *bind, uint32_t node_id, int16_t kind);
int32_t report_written_kind(Bind *bind, uint32_t node_id);
bool report_mismatch_sure(
    Bind *bind,
    const MsfSemaConverts *converts,
    uint32_t node_id,
    MsfSemaTy have,
    MsfSemaTy want,
    bool marked,
    bool by_arguments
);
bool report_already_at(const Bind *bind, int16_t diag, uint32_t token);
uint32_t report_expression_anchor(Solver *solver, uint32_t node_id, int depth);
uint32_t report_first_joined_anchor(Solver *solver, uint32_t value);
uint32_t report_effect_anchor(Solver *solver, int32_t rule, uint32_t node_id);

void report(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want);
void report_coerced(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want);
void report_thrown(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want);
void report_whole(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want);
void report_effects(
    Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want, uint8_t effects
);
void report_dynamic(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want);
void report_conversion_warnings(Solver *solver);

int32_t next_step_kind(Bind *bind, uint32_t at);
bool optional_pattern(Bind *bind, uint32_t step_id);
uint32_t dynamic_self_class(Solver *solver, uint32_t type);
bool call_of(Solver *solver, uint32_t at, CallArgs *call);
bool ambiguous_call(
    Solver *solver,
    const Constraint *choice,
    const CandidateTrial *trials,
    bool any_result_fits
);
void report_ambiguous(Solver *solver, const Constraint *choice);
void report_forced(Solver *solver, uint32_t step_id, uint32_t value);
void report_on_value(
    Solver *solver, const Constraint *member, const uint32_t *candidates, uint32_t count
);
void report_member(Solver *solver, const Constraint *constraint);
void report_mismatch(Solver *solver, const Constraint *constraint);
void report_unfit_operand(Solver *solver, const Constraint *constraint);
void report_binary_operands(Solver *solver, const Constraint *constraint);
void report_unmet_operand(Solver *solver, const Constraint *constraint);

void report_same_types(Solver *solver);
void report_generic_conflicts(Solver *solver);
void report_pack_shapes(Solver *solver);
void report_opaque_differs(Solver *solver);
void report_call_constraints(Solver *solver);
void report_needs(Solver *solver);

#endif
