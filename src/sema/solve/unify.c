/*
 * unify.c
 *
 * Structural unification and non-binding equivalence of solver types:
 * `unify_checked`, `alike_checked`, `unify`, `alike`, `mark_awaited`,
 * `result_not_known`, and alias normalization for optional/void/function/metatype
 * spellings.
 *
 * Rule-table `when convert` dispatch lives in converts.c; thrown errors,
 * function effects/marks, literal fit, pointers, and sure-cast queries live in
 * converts_special.c.
 */

#include "internal.h"


enum {
    MATCH_MAX_DEPTH = 16,
    MARK_AWAITED_MAX_DEPTH = 8
};

typedef enum {
    MATCH_ALIKE,
    MATCH_BINDING
} MatchMode;

static MatchResult match(Solver *solver, uint32_t left, uint32_t right, int depth, MatchMode mode);


/* ============================================================================
 * VARIABLE BINDING AND ALIAS NORMALIZATION
 * ============================================================================ */

void mark_awaited(Solver *solver, uint32_t type, OptIndex value, int depth) {
    type = follow_bindings(solver, type);

    if (solver->types[type].kind == TYPE_VARIABLE) {
        if (!solver->vars[solver->types[type].as.var.info].awaited) {
            SOLVER_SET_VAR_OPT(solver, type, value, value);
        }
        SOLVER_SET_VAR_BOOL(solver, type, awaited, true);
        return;
    }

    for (uint32_t i = 0; depth < MARK_AWAITED_MAX_DEPTH && i < solver->types[type].nargs; i++) {
        mark_awaited(solver, type_arg(solver, type, i), value, depth + 1);
    }
}

static void bind_variable(Solver *solver, uint32_t variable, uint32_t other) {
    assert(solver->types[variable].kind == TYPE_VARIABLE);
    SOLVER_SET_TYPE_U32(solver, variable, as.var.binding, other);

    if (solver->vars[solver->types[variable].as.var.info].awaited) {
        mark_awaited(solver, other, solver->vars[solver->types[variable].as.var.info].value, 0);
    }

    if (solver->types[other].kind == TYPE_VARIABLE &&
        solver->vars[solver->types[other].as.var.info].bound == MSF_SEMA_NO_NAME) {
        SOLVER_SET_VAR_U32(solver, other, bound, solver->vars[solver->types[variable].as.var.info].bound);
    }

    if (solver->types[other].kind == TYPE_VARIABLE && !solver->vars[solver->types[other].as.var.info].placed &&
        solver->vars[solver->types[variable].as.var.info].placed == PLACED_ELEMENT) {
        SOLVER_SET_VAR_U8(solver, other, placed, PLACED_ELEMENT);
    }
    if (solver->types[other].kind == TYPE_VARIABLE && solver->vars[solver->types[variable].as.var.info].of_statements &&
        !solver->vars[solver->types[other].as.var.info].of_statements) {
        SOLVER_SET_VAR_BOOL(solver, other, of_statements, true);
    }
}

bool unify_same_nominal(Solver *solver, uint32_t one, uint32_t other) {
    return one == other ||
           aliased_type_name(solver->bind, one) == aliased_type_name(solver->bind, other);
}

bool written_optional(Solver *solver, const SolverType *type) {
    return type->kind == TYPE_NOMINAL && type->nargs == 1 &&
           type->name == optional_type_name(solver->bind);
}

static bool bare_optional(Solver *solver, const SolverType *type) {
    return type->kind == TYPE_NOMINAL && !type->nargs &&
           type->name == optional_type_name(solver->bind);
}

static bool empty_tuple_alias(Solver *solver, const SolverType *type) {
    if (type->kind != TYPE_NOMINAL || type->nargs) {
        return false;
    }

    MsfSemaTy aliased = written_alias_named(solver->bind, type->name);
    return aliased.kind == MSF_SEMA_TY_TUPLE && !aliased.nargs;
}

uint32_t function_alias(Solver *solver, uint32_t type) {
    const SolverType *named = &solver->types[type];
    if (named->kind != TYPE_NOMINAL || named->nargs) {
        return NONE;
    }

    MsfSemaTy aliased = written_alias_named(solver->bind, named->name);
    if (aliased.kind != MSF_SEMA_TY_FUNCTION) {
        aliased = alias_function_ty(solver->bind, solver->chains, named->name);
    }
    if (aliased.kind != MSF_SEMA_TY_FUNCTION || aliased.guess || aliased.calls) {
        return NONE;
    }

    return instantiate_written(solver, aliased, UINT32_MAX);
}

uint32_t unify_metatype_alias(Solver *solver, uint32_t type) {
    const SolverType *named = &solver->types[type];
    if (named->kind != TYPE_NOMINAL || named->nargs) {
        return NONE;
    }

    MsfSemaTy aliased = written_alias_named(solver->bind, named->name);
    if (aliased.kind != MSF_SEMA_TY_METATYPE || aliased.guess || aliased.calls) {
        return NONE;
    }

    return instantiate_written(solver, aliased, UINT32_MAX);
}


/* ============================================================================
 * STRUCTURAL MATCHING AND TRANSACTIONAL UNIFICATION
 * ============================================================================ */

/* Order-insensitive matching for existential compositions (`any P & Q` == `any Q & P`). */
static MatchResult
match_existentials(Solver *solver, uint32_t left, uint32_t right, int depth, MatchMode mode) {
    const SolverType *lt = &solver->types[left], *rt = &solver->types[right];
    if (lt->nargs == 0 || rt->nargs == 0) {
        return lt->nargs == 0 && rt->nargs == 0 && unify_same_nominal(solver, lt->name, rt->name)
                   ? MATCH_OK
                   : MATCH_FAIL;
    }
    if (lt->nargs == 1 && rt->nargs == 1) {
        return match(solver, type_arg(solver, left, 0), type_arg(solver, right, 0), depth + 1, mode);
    }
    uint32_t nl = lt->nargs, nr = rt->nargs;
    MatchResult overall = MATCH_OK;
    for (uint32_t i = 0; i < nl; i++) {
        uint32_t li = type_arg(solver, left, i);
        bool found = false;
        for (uint32_t j = 0; j < nr; j++) {
            MatchResult sub = match(solver, li, type_arg(solver, right, j), depth + 1, MATCH_ALIKE);
            if (sub != MATCH_FAIL) {
                found = true;
                if (sub == MATCH_LIMIT) {
                    overall = MATCH_LIMIT;
                }
                break;
            }
        }
        if (!found) {
            return MATCH_FAIL;
        }
    }
    for (uint32_t j = 0; j < nr; j++) {
        uint32_t rj = type_arg(solver, right, j);
        bool found = false;
        for (uint32_t i = 0; i < nl; i++) {
            MatchResult sub = match(solver, type_arg(solver, left, i), rj, depth + 1, MATCH_ALIKE);
            if (sub != MATCH_FAIL) {
                found = true;
                if (sub == MATCH_LIMIT) {
                    overall = MATCH_LIMIT;
                }
                break;
            }
        }
        if (!found) {
            return MATCH_FAIL;
        }
    }
    return overall;
}

static bool same_generic_param(const SolverType *left_type, const SolverType *right_type) {
    if (left_type->name != right_type->name) {
        return false;
    }
    if (left_type->as.param.param_scope && right_type->as.param.param_scope &&
        left_type->as.param.param_scope != right_type->as.param.param_scope) {
        return false;
    }
    return true;
}

static MatchResult match(Solver *solver, uint32_t left, uint32_t right, int depth, MatchMode mode) {
    left = follow_bindings(solver, left);
    right = follow_bindings(solver, right);
    if (left == right) {
        return MATCH_OK;
    }
    if (depth > MATCH_MAX_DEPTH) {
        return MATCH_LIMIT;
    }

    const SolverType *left_type = &solver->types[left];
    const SolverType *right_type = &solver->types[right];
    if (left_type->kind == TYPE_ERROR || right_type->kind == TYPE_ERROR) {
        return MATCH_OK;
    }

    if (left_type->kind == TYPE_VARIABLE || right_type->kind == TYPE_VARIABLE) {
        if (mode == MATCH_ALIKE) {
            return MATCH_OK;
        }
        uint32_t variable = left_type->kind == TYPE_VARIABLE ? left : right;
        uint32_t other = left_type->kind == TYPE_VARIABLE ? right : left;
        bind_variable(solver, variable, other);
        return MATCH_OK;
    }

    /* Alternate spellings of the same structural type (`Optional<T>` vs `T?`, `Void` vs `()`). */
    if ((left_type->kind == TYPE_OPTIONAL) != (right_type->kind == TYPE_OPTIONAL) &&
        bare_optional(solver, left_type->kind == TYPE_OPTIONAL ? right_type : left_type)) {
        return MATCH_OK;
    }
    if ((left_type->kind == TYPE_OPTIONAL) != (right_type->kind == TYPE_OPTIONAL) &&
        written_optional(solver, left_type->kind == TYPE_OPTIONAL ? right_type : left_type)) {
        return match(solver, type_arg(solver, left, 0), type_arg(solver, right, 0), depth + 1, mode);
    }
    if ((left_type->kind == TYPE_TUPLE) != (right_type->kind == TYPE_TUPLE) &&
        empty_tuple_alias(solver, left_type->kind == TYPE_TUPLE ? right_type : left_type) &&
        (left_type->kind == TYPE_TUPLE ? left_type : right_type)->nargs == 0) {
        return MATCH_OK;
    }
    if ((left_type->kind == TYPE_FUNCTION) != (right_type->kind == TYPE_FUNCTION)) {
        bool function_left = left_type->kind == TYPE_FUNCTION;
        uint32_t aliased = function_alias(solver, function_left ? right : left);
        if (aliased != NONE) {
            return function_left ? match(solver, left, aliased, depth + 1, mode)
                                 : match(solver, aliased, right, depth + 1, mode);
        }
        left_type = &solver->types[left];
        right_type = &solver->types[right];
    }
    if ((left_type->kind == TYPE_METATYPE) != (right_type->kind == TYPE_METATYPE)) {
        bool meta_left = left_type->kind == TYPE_METATYPE;
        uint32_t aliased = unify_metatype_alias(solver, meta_left ? right : left);
        if (aliased != NONE) {
            return meta_left ? match(solver, left, aliased, depth + 1, mode)
                             : match(solver, aliased, right, depth + 1, mode);
        }
        left_type = &solver->types[left];
        right_type = &solver->types[right];
    }

    if ((left_type->kind == TYPE_PACK_EXPANSION) != (right_type->kind == TYPE_PACK_EXPANSION)) {
        uint32_t exp = left_type->kind == TYPE_PACK_EXPANSION ? left : right;
        uint32_t other = left_type->kind == TYPE_PACK_EXPANSION ? right : left;
        const SolverType *ot = &solver->types[other];
        if (ot->kind == TYPE_TUPLE && ot->as.tuple.pack && ot->nargs == 1) {
            return match(solver, type_arg(solver, exp, 0), type_arg(solver, other, 0), depth + 1, mode);
        }
        if (ot->kind == TYPE_PARAMETER && ot->as.param.pack) {
            return match(solver, type_arg(solver, exp, 0), other, depth + 1, mode);
        }
    }
    if ((left_type->kind == TYPE_TUPLE && left_type->as.tuple.pack && left_type->nargs == 1 &&
         right_type->kind == TYPE_PARAMETER && right_type->as.param.pack) ||
        (right_type->kind == TYPE_TUPLE && right_type->as.tuple.pack && right_type->nargs == 1 &&
         left_type->kind == TYPE_PARAMETER && left_type->as.param.pack)) {
        uint32_t tup = left_type->kind == TYPE_TUPLE ? left : right;
        uint32_t par = left_type->kind == TYPE_TUPLE ? right : left;
        return match(solver, type_arg(solver, tup, 0), par, depth + 1, mode);
    }

    if (left_type->kind != right_type->kind) {
        return MATCH_FAIL;
    }

    switch (left_type->kind) {
    case TYPE_PARAMETER:
        return same_generic_param(left_type, right_type) ? MATCH_OK : MATCH_FAIL;

    case TYPE_DYNAMIC_SELF:
        if (left_type->name != right_type->name) {
            return MATCH_FAIL;
        }
        if (left_type->as.dyn_self.bound != MSF_SEMA_NO_NAME &&
            right_type->as.dyn_self.bound != MSF_SEMA_NO_NAME &&
            !unify_same_nominal(solver, left_type->as.dyn_self.bound, right_type->as.dyn_self.bound)) {
            return MATCH_FAIL;
        }
        return MATCH_OK;

    case TYPE_DEPENDENT_MEMBER:
        if (left_type->name != right_type->name) {
            return MATCH_FAIL;
        }
        return match(solver, type_arg(solver, left, 0), type_arg(solver, right, 0), depth + 1, mode);

    case TYPE_EXISTENTIAL:
        return match_existentials(solver, left, right, depth, mode);

    case TYPE_OPAQUE:
        if (opt_has(left_type->as.opaque.hidden_by) || opt_has(right_type->as.opaque.hidden_by)) {
            return opt_eq(left_type->as.opaque.hidden_by, right_type->as.opaque.hidden_by)
                       ? MATCH_OK
                       : MATCH_FAIL;
        }
        return match(solver, type_arg(solver, left, 0), type_arg(solver, right, 0), depth + 1, mode);

    case TYPE_METATYPE: {
        uint32_t left_inner = type_arg(solver, left, 0);
        uint32_t right_inner = type_arg(solver, right, 0);
        if (left_type->as.metatype.metatype_kind != right_type->as.metatype.metatype_kind) {
            bool left_proto_to_var =
                left_type->as.metatype.metatype_kind == MSF_SEMA_METATYPE_PROTOCOL &&
                solver->types[right_inner].kind == TYPE_VARIABLE;
            bool right_proto_to_var =
                right_type->as.metatype.metatype_kind == MSF_SEMA_METATYPE_PROTOCOL &&
                solver->types[left_inner].kind == TYPE_VARIABLE;
            if (!left_proto_to_var && !right_proto_to_var) {
                return MATCH_FAIL;
            }
        }
        return match(solver, left_inner, right_inner, depth + 1, mode);
    }

    case TYPE_NOMINAL:
        if (!unify_same_nominal(solver, left_type->name, right_type->name)) {
            return MATCH_FAIL;
        }
        break;

    default:
        break;
    }

    if (left_type->nargs != right_type->nargs) {
        return (left_type->kind == TYPE_NOMINAL && (!left_type->nargs || !right_type->nargs))
                   ? MATCH_OK
                   : MATCH_FAIL;
    }
    uint32_t nargs = left_type->nargs;
    MatchResult overall = MATCH_OK;
    MatchMode arg_mode = mode;
    for (uint32_t i = 0; i < nargs; i++) {
        MatchResult part =
            match(solver, type_arg(solver, left, i), type_arg(solver, right, i), depth + 1, arg_mode);
        if (part == MATCH_FAIL) {
            return MATCH_FAIL;
        }
        if (part == MATCH_LIMIT) {
            overall = MATCH_LIMIT;
            arg_mode = MATCH_ALIKE;
        }
    }
    left_type = &solver->types[left];
    right_type = &solver->types[right];
    if (left_type->kind == TYPE_FUNCTION &&
        left_type->as.fn.convention != right_type->as.fn.convention) {
        return MATCH_FAIL;
    }
    if (left_type->kind == TYPE_FUNCTION && opt_has(left_type->as.fn.thrown) &&
        opt_has(right_type->as.fn.thrown)) {
        MatchResult thrown = match(
            solver, opt_get(left_type->as.fn.thrown), opt_get(right_type->as.fn.thrown), depth + 1,
            arg_mode
        );
        if (thrown == MATCH_FAIL) {
            return MATCH_FAIL;
        }
        if (thrown == MATCH_LIMIT) {
            overall = MATCH_LIMIT;
        }
    }
    return overall;
}

MatchResult unify_checked(Solver *solver, uint32_t left, uint32_t right, int depth) {
    if (solver->out_of_memory) {
        return MATCH_FAIL;
    }
    left = follow_bindings(solver, left);
    right = follow_bindings(solver, right);
    if (left == right) {
        return MATCH_OK;
    }
    if (depth > MATCH_MAX_DEPTH) {
        return MATCH_LIMIT;
    }
    const SolverType *left_type = &solver->types[left];
    const SolverType *right_type = &solver->types[right];
    if (left_type->kind == TYPE_ERROR || right_type->kind == TYPE_ERROR) {
        return MATCH_OK;
    }
    if (left_type->kind == TYPE_VARIABLE || right_type->kind == TYPE_VARIABLE) {
        uint32_t variable = left_type->kind == TYPE_VARIABLE ? left : right;
        uint32_t other = left_type->kind == TYPE_VARIABLE ? right : left;
        bind_variable(solver, variable, other);
        return MATCH_OK;
    }

    SolverTrial trial;
    if (!solver_trial_begin(solver, &trial)) {
        return MATCH_FAIL;
    }
    MatchResult result = match(solver, left, right, depth, MATCH_BINDING);
    if (result == MATCH_OK) {
        solver_trial_commit(solver, &trial);
    } else {
        solver_trial_discard(solver, &trial);
    }
    return result;
}

MatchResult alike_checked(Solver *solver, uint32_t left, uint32_t right, int depth) {
    return match(solver, left, right, depth, MATCH_ALIKE);
}

bool unify(Solver *solver, uint32_t left, uint32_t right, int depth) {
    return unify_checked(solver, left, right, depth) == MATCH_OK;
}

bool alike(Solver *solver, uint32_t left, uint32_t right, int depth) {
    return alike_checked(solver, left, right, depth) == MATCH_OK;
}

void result_not_known(Solver *solver, uint32_t result) {
    uint32_t resolved = follow_bindings(solver, result);

    if (solver->types[resolved].kind == TYPE_VARIABLE) {
        SOLVER_SET_TYPE_U32(solver, resolved, as.var.binding, solver->error_type);
    }
}
