/*
 * type_map.c
 *
 * Scoped generic type-parameter map (`TypeParamMap`) used when instantiating `MsfSemaTy` trees
 * into solver terms (`SolverType`).
 *
 * Maps type parameter names (`T`, `Element`, `Self`) either to fresh solver variables (when
 * instantiating a candidate's own generic signature) or to rigid `TYPE_PARAMETER` nodes (when
 * instantiating types written inside a generic body), and materializes associated-type lookups on
 * a protocol `Self` receiver as `CONSTRAINT_ASSOCIATED_TYPE`.
 */
#include "internal.h"


/* ============================================================================
 * MAP STORAGE AND LIFECYCLE
 * ============================================================================ */

bool type_param_map_add(Solver *solver, TypeParamMap *map, uint32_t name, uint32_t type) {
    if (!map->heap_names && map->count < TYPE_PARAM_INLINE) {
        map->inline_names[map->count] = name;
        map->inline_types[map->count++] = type;
        return true;
    }

    if (map->count >= map->cap) {
        size_t cap = map->cap ? (size_t)map->cap * 2 : TYPE_PARAM_INLINE * 2;
        if (cap > UINT32_MAX) {
            solver->out_of_memory = true;
            return false;
        }
        uint32_t *names = malloc(cap * sizeof *names);
        uint32_t *types = names ? malloc(cap * sizeof *types) : NULL;
        if (!names || !types) {
            free(names);
            free(types);
            solver->out_of_memory = true;
            return false;
        }
        if (map->count) {
            memcpy(names, type_param_names(map), map->count * sizeof *names);
            memcpy(types, type_param_types(map), map->count * sizeof *types);
        }
        free(map->heap_names);
        free(map->heap_types);
        map->heap_names = names;
        map->heap_types = types;
        map->cap = (uint32_t)cap;
    }

    map->heap_names[map->count] = name;
    map->heap_types[map->count++] = type;
    return true;
}

bool type_param_map_add_own(Solver *solver, TypeParamMap *map, uint32_t name) {
    if (!map->heap_own && map->nown < TYPE_PARAM_OWN_INLINE) {
        map->inline_own[map->nown++] = name;
        return true;
    }

    if (map->nown >= map->own_cap) {
        size_t cap = map->own_cap ? (size_t)map->own_cap * 2 : TYPE_PARAM_OWN_INLINE * 2;
        if (cap > UINT32_MAX) {
            solver->out_of_memory = true;
            return false;
        }
        uint32_t *own = malloc(cap * sizeof *own);
        if (!own) {
            solver->out_of_memory = true;
            return false;
        }
        if (map->nown) {
            memcpy(own, type_param_own(map), map->nown * sizeof *own);
        }
        free(map->heap_own);
        map->heap_own = own;
        map->own_cap = (uint32_t)cap;
    }

    map->heap_own[map->nown++] = name;
    return true;
}

void type_param_map_remove(TypeParamMap *map, uint32_t index) {
    assert(index < map->count);
    uint32_t last = --map->count;
    if (index == last) {
        return;
    }

    if (map->heap_names) {
        map->heap_names[index] = map->heap_names[last];
        map->heap_types[index] = map->heap_types[last];
    } else {
        map->inline_names[index] = map->inline_names[last];
        map->inline_types[index] = map->inline_types[last];
    }
}

bool type_param_map_clone(Solver *solver, TypeParamMap *dst, const TypeParamMap *src) {
    *dst = (TypeParamMap){
        .fresh = src->fresh,
        .owner = src->owner,
        .self = src->self,
        .at = src->at,
        .pack_element = src->pack_element,
        .own_scope = src->own_scope,
    };

    const uint32_t *names = type_param_names(src);
    const uint32_t *types = type_param_types(src);
    for (uint32_t i = 0; i < src->count; i++) {
        if (!type_param_map_add(solver, dst, names[i], types[i])) {
            type_param_map_free(dst);
            return false;
        }
    }

    const uint32_t *own = type_param_own(src);
    for (uint32_t i = 0; i < src->nown; i++) {
        if (!type_param_map_add_own(solver, dst, own[i])) {
            type_param_map_free(dst);
            return false;
        }
    }
    return true;
}

void type_param_map_free(TypeParamMap *map) {
    free(map->heap_names);
    free(map->heap_types);
    free(map->heap_own);
    map->heap_names = NULL;
    map->heap_types = NULL;
    map->heap_own = NULL;
    map->count = 0;
    map->cap = 0;
    map->nown = 0;
    map->own_cap = 0;
}


/* ============================================================================
 * PARAMETER LOOKUP AND MATERIALIZATION
 * ============================================================================ */

uint32_t map_find(const TypeParamMap *type_params, uint32_t name) {
    if (!type_params) {
        return NONE;
    }

    const uint32_t *names = type_param_names(type_params);
    const uint32_t *types = type_param_types(type_params);
    for (uint32_t i = 0; i < type_params->count; i++) {
        if (names[i] == name) {
            return types[i];
        }
    }
    return NONE;
}

bool type_param_map_has_own(const TypeParamMap *type_params, uint32_t name) {
    if (!type_params) {
        return false;
    }

    const uint32_t *own = type_param_own(type_params);
    for (uint32_t i = 0; i < type_params->nown; i++) {
        if (own[i] == name) {
            return true;
        }
    }
    return false;
}

bool declared_by_candidate(const Solver *solver, const TypeParamMap *type_params, uint32_t name) {
    if (type_param_map_has_own(type_params, name)) {
        return true;
    }
    if (!type_params || !opt_has(type_params->own_scope)) {
        return false;
    }

    const MsfSemaResult *out = solver->bind->out;
    uint32_t scope = opt_get(type_params->own_scope);
    for (int32_t decl_idx = chain(solver->chains, chain_key(scope, name));
         decl_idx >= 0;
         decl_idx = out->decls[decl_idx].next) {
        if (out->decls[decl_idx].parameter) {
            return true;
        }
    }
    return false;
}

static bool outer_of_self(Solver *solver, const TypeParamMap *type_params, uint32_t name) {
    if (!type_params || !opt_has(type_params->self) || type_param_map_has_own(type_params, name)) {
        return false;
    }

    uint32_t self_id = follow_bindings(solver, opt_get(type_params->self));
    if (solver->types[self_id].kind == TYPE_METATYPE) {
        self_id = follow_bindings(solver, type_arg(solver, self_id, 0));
    }

    const SolverType *self_type = &solver->types[self_id];
    if (self_type->kind == TYPE_DYNAMIC_SELF && self_type->as.dyn_self.bound != MSF_SEMA_NO_NAME) {
        return type_has_param(solver->bind, self_type->as.dyn_self.bound, name) ||
               outer_parameter(solver->bind, self_type->as.dyn_self.bound, name);
    }
    return self_type->kind == TYPE_NOMINAL &&
           !self_type->nargs &&
           outer_parameter(solver->bind, self_type->name, name);
}

static void apply_param_metadata(Solver *solver, uint32_t type_id, MsfSemaTy src) {
    if (solver->types[type_id].kind != TYPE_PARAMETER || src.kind != MSF_SEMA_TY_GENERIC_PARAM) {
        return;
    }

    SolverType *dst = &solver->types[type_id];
    dst->param_protocol_self |= src.protocol_self;
    dst->param_implicit_some |= src.implicit_some;
    dst->as.param.pack |= src.pack;
    if (src.param_scope) {
        dst->as.param.param_scope = src.param_scope;
        dst->as.param.param_depth = src.param_depth;
        dst->as.param.param_index = src.param_index;
    }
}

uint32_t map_parameter_full(
    Solver *solver,
    TypeParamMap *type_params,
    uint32_t name,
    uint32_t constraint,
    MsfSemaTy meta
) {
    uint32_t type = map_find(type_params, name);
    if (type != NONE) {
        return type;
    }

    bool captured_outer = type_params &&
                          opt_has(type_params->own_scope) &&
                          type_params->owner == MSF_SEMA_NO_NAME &&
                          !declared_by_candidate(solver, type_params, name);
    bool fresh = type_params &&
                 (type_params->fresh || type_param_map_has_own(type_params, name)) &&
                 !captured_outer &&
                 !outer_of_self(solver, type_params, name);
    bool equated_where_seen = !fresh && type_params && opt_has(type_params->at);

    type = equated_where_seen ? parameter_equated(solver, name, opt_get(type_params->at)) : NONE;
    if (type == NONE) {
        type = fresh ? new_variable(solver) : make_type(solver, TYPE_PARAMETER, name, NULL, 0);
        if (solver->types[type].kind == TYPE_VARIABLE) {
            solver->vars[solver->types[type].as.var.info].bound = constraint;
        } else if (solver->types[type].kind == TYPE_PARAMETER) {
            solver->types[type].as.param.bound = constraint;
            if (type_params) {
                solver->types[type].as.param.seen_at = type_params->at;
            }
            apply_param_metadata(solver, type, meta);
        }
    }

    if (type_params) {
        type_param_map_add(solver, type_params, name, type);
    }
    return type;
}

uint32_t map_parameter(
    Solver *solver,
    TypeParamMap *type_params,
    uint32_t name,
    uint32_t constraint
) {
    return map_parameter_full(solver, type_params, name, constraint, ty_none());
}

bool associated_here(Solver *solver, const TypeParamMap *type_params, uint32_t name) {
    return type_params &&
           opt_has(type_params->self) &&
           !declared_by_candidate(solver, type_params, name) &&
           !outer_of_self(solver, type_params, name) &&
           associated_of(solver->bind, solver->chains, type_params->owner, name);
}

uint32_t make_associated_type(
    Solver *solver,
    const TypeParamMap *type_params,
    uint32_t owner,
    uint32_t name
) {
    uint32_t type = new_variable(solver);
    uint32_t at = type_params ? opt_or(type_params->at, NONE) : NONE;
    Constraint associated = {
        .kind = CONSTRAINT_ASSOCIATED_TYPE,
        .node = at,
        .as.assoc_type = { .owner = owner, .result = type, .name = name },
    };
    uint32_t constraint = add_constraint(solver, associated);

    uint32_t resolved_owner = follow_bindings(solver, owner);
    if (constraint != NONE && solver->types[resolved_owner].kind != TYPE_VARIABLE) {
        StepResult step = step_constraint(solver, constraint, false);
        if (step.schedule == STEP_DONE) {
            solver_finish_constraint(solver, constraint, step.outcome);
            return type;
        }
    }

    resolved_owner = follow_bindings(solver, owner);
    if (constraint != NONE &&
        (solver->types[resolved_owner].kind == TYPE_NOMINAL ||
         solver->types[resolved_owner].kind == TYPE_VARIABLE)) {
        if (solver->types[type].kind == TYPE_VARIABLE) {
            SOLVER_SET_VAR_BOOL(solver, type, chosen, true);
        }
    }
    return type;
}
