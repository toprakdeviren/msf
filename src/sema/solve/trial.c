/*
 * trial.c
 *
 * Scoped transactional trials and undo log (trail) for the type solver.
 *
 * Every speculative evaluation path in the solver (trying overload candidates, dynamic member
 * subscript filtering, property wrapper initializer probing, guarded final candidate checks, and
 * temporary bindings) opens a `SolverTrial` frame with `solver_trial_begin` and closes it with
 * either `solver_trial_discard` or `solver_trial_commit`.
 *
 * Nested trials (depth >= 1) follow strict innermost-checkpoint semantics:
 *   - Mutations to records that existed before the *active* (innermost) trial
 *     (`target < active_trial->ntypes` or `target < active_trial->nconstraints`) and all writes to
 *     permanent node/decl caches (`of_node`, `of_decl`, `closure_t`, `decl_first`, `decl_end`,
 *     `thrown_of`, `dynamic_target`, `recorded`, `names_type`) record their exact prior value in
 *     `Solver.undo_log` BEFORE applying the write.
 *   - `solver_trial_discard` first replays `[trial->undo_mark .. solver->nundo)` in reverse order
 *     while all arrays remain at their high-water counts, then rewinds all append-only counters
 *     and restores scalar/side-channel state (`trying_at`, `guessing`, `callee_*`). It never
 *     allocates and never clears `Solver.out_of_memory`.
 *   - `solver_trial_commit` pops the frame; when nested (`parent != NULL`), it retains the undo
 *     entries so an enclosing trial can still unwind them on discard. Only the outermost commit
 *     resets `solver->nundo = 0`.
 *   - If recording an undo entry runs out of memory, `Solver.out_of_memory` is set and the
 *     mutation is skipped so pre-trial state is never corrupted.
 */
#include "internal.h"


/* ── Callee parameter side-channel snapshot ────────────────────────────── */

bool solver_reserve_callee(Solver *solver, uint32_t count) {
    if (count <= solver->callee_cap) {
        return true;
    }
    size_t cap = solver->callee_cap ? (size_t)solver->callee_cap * 2 : 16;
    while (cap < count) {
        cap *= 2;
    }
    if (cap > UINT32_MAX) {
        solver->out_of_memory = true;
        return false;
    }
    CalleeParam *grown = realloc(solver->callee, cap * sizeof *grown);
    if (!grown) {
        solver->out_of_memory = true;
        return false;
    }
    solver->callee = grown;
    solver->callee_cap = (uint32_t)cap;
    return true;
}


CalleeParams solver_save_callee(Solver *solver) {
    CalleeParams saved = { .count = solver->ncallee, .named = solver->callee_named };
    if (!saved.count) {
        return saved;
    }
    if (saved.count <= CALLEE_PARAM_INLINE) {
        memcpy(saved.inline_items, solver->callee, saved.count * sizeof *saved.inline_items);
        return saved;
    }
    saved.heap_items = malloc((size_t)saved.count * sizeof *saved.heap_items);
    if (!saved.heap_items) {
        solver->out_of_memory = true;
        saved.count = 0;
        saved.named = 0;
        return saved;
    }
    memcpy(saved.heap_items, solver->callee, saved.count * sizeof *saved.heap_items);
    return saved;
}


void solver_load_callee(Solver *solver, const CalleeParams *callee) {
    if (!callee->count) {
        solver->ncallee = 0;
        solver->callee_named = 0;
        return;
    }
    if (!solver_reserve_callee(solver, callee->count)) {
        solver->ncallee = 0;
        solver->callee_named = 0;
        return;
    }
    const CalleeParam *items = callee->heap_items ? callee->heap_items : callee->inline_items;
    memcpy(solver->callee, items, callee->count * sizeof *items);
    solver->ncallee = callee->count;
    solver->callee_named = callee->named;
}


void callee_params_free(CalleeParams *callee) {
    free(callee->heap_items);
    callee->heap_items = NULL;
    callee->count = 0;
    callee->named = 0;
}


/* ── Undo trail storage ────────────────────────────────────────────────── */

static bool
trail_push(Solver *solver, uint8_t kind, uint32_t target, uint16_t field, uint32_t old_value) {
    if (solver->out_of_memory) {
        return false;
    }
    if (solver->nundo == solver->undo_cap) {
        size_t cap = solver->undo_cap ? (size_t)solver->undo_cap * 2 : 64;
        if (cap > UINT32_MAX) {
            solver->out_of_memory = true;
            return false;
        }
        UndoEntry *grown = realloc(solver->undo_log, cap * sizeof *grown);
        if (!grown) {
            solver->out_of_memory = true;
            return false;
        }
        solver->undo_log = grown;
        solver->undo_cap = (uint32_t)cap;
    }
    solver->undo_log[solver->nundo++] = (UndoEntry){
        .target = target, .old_value = old_value, .field = field, .kind = kind
    };
    return true;
}


static void undo_apply(Solver *solver, const UndoEntry *entry) {
    switch ((UndoKind)entry->kind) {
    case UNDO_TYPE_U32:
        assert(entry->target < solver->ntypes);
        assert((size_t)entry->field + sizeof(uint32_t) <= sizeof(SolverType));
        memcpy((uint8_t *)&solver->types[entry->target] + entry->field, &entry->old_value, sizeof(uint32_t));
        break;
    case UNDO_TYPE_U8: {
        assert(entry->target < solver->ntypes);
        assert((size_t)entry->field + sizeof(uint8_t) <= sizeof(SolverType));
        uint8_t byte = (uint8_t)entry->old_value;
        memcpy((uint8_t *)&solver->types[entry->target] + entry->field, &byte, sizeof(uint8_t));
        break;
    }
    case UNDO_VAR_U32:
        assert(entry->target < solver->nvars);
        assert((size_t)entry->field + sizeof(uint32_t) <= sizeof(SolverVar));
        memcpy((uint8_t *)&solver->vars[entry->target] + entry->field, &entry->old_value, sizeof(uint32_t));
        break;
    case UNDO_VAR_U8: {
        assert(entry->target < solver->nvars);
        assert((size_t)entry->field + sizeof(uint8_t) <= sizeof(SolverVar));
        uint8_t byte = (uint8_t)entry->old_value;
        memcpy((uint8_t *)&solver->vars[entry->target] + entry->field, &byte, sizeof(uint8_t));
        break;
    }
    case UNDO_CONSTRAINT_DONE:
        assert(entry->target < solver->nconstraints);
        solver->constraints[entry->target].done = entry->old_value != 0;
        break;
    case UNDO_CONSTRAINT_OUTCOME:
        assert(entry->target < solver->nconstraints);
        solver->constraints[entry->target].outcome = (uint8_t)entry->old_value;
        break;
    case UNDO_CONSTRAINT_NODE:
        assert(entry->target < solver->nconstraints);
        solver->constraints[entry->target].node = entry->old_value;
        break;
    case UNDO_CONSTRAINT_FULL:
        assert(entry->target < solver->nconstraints);
        assert(entry->old_value < solver->nundo_constraints);
        solver->constraints[entry->target] = solver->undo_constraints[entry->old_value];
        break;
    case UNDO_OF_NODE:
        solver->of_node[entry->target].raw = entry->old_value;
        break;
    case UNDO_OF_DECL:
        solver->of_decl[entry->target].raw = entry->old_value;
        break;
    case UNDO_CLOSURE_T:
        node_opt_set_existing(&solver->closure_t, entry->target, (OptIndex){ entry->old_value });
        break;
    case UNDO_DECL_FIRST:
        solver->decl_first[entry->target] = entry->old_value;
        break;
    case UNDO_DECL_END:
        solver->decl_end[entry->target] = entry->old_value;
        break;
    case UNDO_THROWN_OF:
        node_opt_set_existing(&solver->thrown_of, entry->target, (OptIndex){ entry->old_value });
        break;
    case UNDO_DYNAMIC_TARGET:
        node_opt_set_existing(&solver->dynamic_target, entry->target, (OptIndex){ entry->old_value });
        break;
    case UNDO_RECORDED:
        solver->recorded[entry->target] = (uint8_t)entry->old_value;
        break;
    case UNDO_NAMES_TYPE:
        solver->names_type[entry->target] = (uint8_t)entry->old_value;
        break;
    }
}


/* ── Trial lifecycle ───────────────────────────────────────────────────── */

bool solver_trial_begin(Solver *solver, SolverTrial *trial) {
    if (solver->out_of_memory) {
        *trial = (SolverTrial){ 0 };
        return false;
    }
    CalleeParams saved = solver_save_callee(solver);
    if (solver->out_of_memory) {
        callee_params_free(&saved);
        *trial = (SolverTrial){ 0 };
        return false;
    }
    *trial = (SolverTrial){
        .parent = solver->active_trial,
        .undo_mark = solver->nundo,
        .undo_constraints_mark = solver->nundo_constraints,
        .ntypes = solver->ntypes,
        .nvars = solver->nvars,
        .npool = solver->npool,
        .nfn_param_flags = solver->nfn_param_flags,
        .nconstraints = solver->nconstraints,
        .nconvert_wholes = solver->nconvert_wholes,
        .component_nconstraints =
            solver->current != NONE ? solver->ncurrent_constraints : 0,
        .ncall_args = solver->ncall_args,
        .ncandidates = solver->ncandidates,
        .ninterpolated = solver->ninterpolated,
        .nopaque_values = solver->nopaque_values,
        .ntests = solver->ntests,
        .ncasts = solver->ncasts,
        .nbuilt_closures = solver->nbuilt_closures,
        .nraw_members = solver->nraw_members,
        .nconversion_values = solver->nconversion_values,
        .nconversion_parts = solver->nconversion_parts,
        .napplied_conversions = solver->napplied_conversions,
        .napplied_steps = solver->napplied_steps,
        .napplied_sources = solver->napplied_sources,
        .trying_at = solver->trying_at,
        .guessing = solver->guessing,
        .callee = saved,
        .tyargs_mark = tyargs_mark(solver->bind),
        .active = true
    };
    solver->active_trial = trial;
    return true;
}


void solver_trial_commit(Solver *solver, SolverTrial *trial) {
    assert(trial->active && solver->active_trial == trial);
    solver->active_trial = trial->parent;
    if (!solver->active_trial) {
        solver->nundo = 0;
        solver->nundo_constraints = 0;
    }
    callee_params_free(&trial->callee);
    trial->active = false;
}


void solver_trial_discard(Solver *solver, SolverTrial *trial) {
    assert(trial->active && solver->active_trial == trial);

    /* 1. Replay undo entries in reverse while high-water bounds are still valid. */
    while (solver->nundo > trial->undo_mark) {
        undo_apply(solver, &solver->undo_log[--solver->nundo]);
    }
    solver->nundo_constraints = trial->undo_constraints_mark;

    /* 2. Rewind all append-only arrays. */
    solver->ntypes = trial->ntypes;
    solver->nvars = trial->nvars;
    solver->npool = trial->npool;
    solver->nfn_param_flags = trial->nfn_param_flags;
    solver->nconstraints = trial->nconstraints;
    solver->nconvert_wholes = trial->nconvert_wholes;
    if (solver->current != NONE) {
        assert(solver->ncurrent_constraints >= trial->component_nconstraints);
        solver->ncurrent_constraints = trial->component_nconstraints;
    }
    solver->ncall_args = trial->ncall_args;
    solver->ncandidates = trial->ncandidates;
    solver->ninterpolated = trial->ninterpolated;
    solver->nopaque_values = trial->nopaque_values;
    solver->ntests = trial->ntests;
    solver->ncasts = trial->ncasts;
    solver->nbuilt_closures = trial->nbuilt_closures;
    solver->nraw_members = trial->nraw_members;
    solver->nconversion_values = trial->nconversion_values;
    solver->nconversion_parts = trial->nconversion_parts;
    solver->napplied_conversions = trial->napplied_conversions;
    solver->napplied_steps = trial->napplied_steps;
    solver->napplied_sources = trial->napplied_sources;

    /* 3. Restore scalar and fixed-size side channels (allocation-free: callee_cap never shrinks). */
    solver->trying_at = trial->trying_at;
    solver->guessing = trial->guessing;
    assert(trial->callee.count <= solver->callee_cap);
    solver_load_callee(solver, &trial->callee);
    callee_params_free(&trial->callee);

    /* 4. Reclaim transient out->tyargs entries and pop trial frame (never clears out_of_memory). */
    tyargs_rewind(solver->bind, trial->tyargs_mark);
    solver->active_trial = trial->parent;
    trial->active = false;
}


/* ── Trail-logged mutation helpers ─────────────────────────────────────── */

void solver_set_type_u32(Solver *solver, uint32_t type_id, uint16_t offset, uint32_t value) {
    assert(type_id < solver->ntypes);
    assert((size_t)offset + sizeof(uint32_t) <= sizeof(SolverType));
    uint8_t *slot = (uint8_t *)&solver->types[type_id] + offset;
    uint32_t old_value;
    memcpy(&old_value, slot, sizeof old_value);
    if (old_value == value) {
        return;
    }
    if (solver->active_trial && type_id < solver->active_trial->ntypes) {
        if (!trail_push(solver, UNDO_TYPE_U32, type_id, offset, old_value)) {
            return;
        }
    }
    memcpy(slot, &value, sizeof value);
}


void solver_set_type_u8(Solver *solver, uint32_t type_id, uint16_t offset, uint8_t value) {
    assert(type_id < solver->ntypes);
    assert((size_t)offset + sizeof(uint8_t) <= sizeof(SolverType));
    uint8_t *slot = (uint8_t *)&solver->types[type_id] + offset;
    uint8_t old_value;
    memcpy(&old_value, slot, sizeof old_value);
    if (old_value == value) {
        return;
    }
    if (solver->active_trial && type_id < solver->active_trial->ntypes) {
        if (!trail_push(solver, UNDO_TYPE_U8, type_id, offset, old_value)) {
            return;
        }
    }
    memcpy(slot, &value, sizeof value);
}


void solver_set_var_u32(Solver *solver, uint32_t type_id, uint16_t offset, uint32_t value) {
    assert(type_id < solver->ntypes && solver->types[type_id].kind == TYPE_VARIABLE);
    uint32_t var_id = solver->types[type_id].as.var.info;
    assert(var_id < solver->nvars);
    assert((size_t)offset + sizeof(uint32_t) <= sizeof(SolverVar));
    uint8_t *slot = (uint8_t *)&solver->vars[var_id] + offset;
    uint32_t old_value;
    memcpy(&old_value, slot, sizeof old_value);
    if (old_value == value) {
        return;
    }
    if (solver->active_trial && var_id < solver->active_trial->nvars) {
        if (!trail_push(solver, UNDO_VAR_U32, var_id, offset, old_value)) {
            return;
        }
    }
    memcpy(slot, &value, sizeof value);
}


void solver_set_var_u8(Solver *solver, uint32_t type_id, uint16_t offset, uint8_t value) {
    assert(type_id < solver->ntypes && solver->types[type_id].kind == TYPE_VARIABLE);
    uint32_t var_id = solver->types[type_id].as.var.info;
    assert(var_id < solver->nvars);
    assert((size_t)offset + sizeof(uint8_t) <= sizeof(SolverVar));
    uint8_t *slot = (uint8_t *)&solver->vars[var_id] + offset;
    uint8_t old_value;
    memcpy(&old_value, slot, sizeof old_value);
    if (old_value == value) {
        return;
    }
    if (solver->active_trial && var_id < solver->active_trial->nvars) {
        if (!trail_push(solver, UNDO_VAR_U8, var_id, offset, old_value)) {
            return;
        }
    }
    memcpy(slot, &value, sizeof value);
}


void solver_finish_constraint(Solver *solver, uint32_t constraint_id, StepOutcome outcome) {
    assert(constraint_id < solver->nconstraints);
    assert(outcome != OUTCOME_NONE);
    bool old_done = solver->constraints[constraint_id].done;
    uint8_t old_outcome = solver->constraints[constraint_id].outcome;
    if (solver->active_trial && constraint_id < solver->active_trial->nconstraints) {
        if (!old_done && !trail_push(solver, UNDO_CONSTRAINT_DONE, constraint_id, 0, 0u)) {
            return;
        }
        if (old_outcome != (uint8_t)outcome &&
            !trail_push(solver, UNDO_CONSTRAINT_OUTCOME, constraint_id, 0, old_outcome)) {
            return;
        }
    }
    solver->constraints[constraint_id].done = true;
    solver->constraints[constraint_id].outcome = (uint8_t)outcome;
}


void solver_set_constraint_node(Solver *solver, uint32_t constraint_id, uint32_t node) {
    assert(constraint_id < solver->nconstraints);
    uint32_t old_value = solver->constraints[constraint_id].node;
    if (old_value == node) {
        return;
    }
    if (solver->active_trial && constraint_id < solver->active_trial->nconstraints) {
        if (!trail_push(solver, UNDO_CONSTRAINT_NODE, constraint_id, 0, old_value)) {
            return;
        }
    }
    solver->constraints[constraint_id].node = node;
}


void solver_replace_constraint(Solver *solver, uint32_t constraint_id, Constraint next) {
    assert(constraint_id < solver->nconstraints);
    if (solver->active_trial && constraint_id < solver->active_trial->nconstraints) {
        if (solver->out_of_memory) {
            return;
        }
        if (solver->nundo_constraints == solver->undo_constraints_cap) {
            size_t cap = solver->undo_constraints_cap
                ? (size_t)solver->undo_constraints_cap * 2
                : 16;
            if (cap > UINT32_MAX) {
                solver->out_of_memory = true;
                return;
            }
            Constraint *grown = realloc(solver->undo_constraints, cap * sizeof *grown);
            if (!grown) {
                solver->out_of_memory = true;
                return;
            }
            solver->undo_constraints = grown;
            solver->undo_constraints_cap = (uint32_t)cap;
        }
        uint32_t saved_idx = solver->nundo_constraints;
        solver->undo_constraints[saved_idx] = solver->constraints[constraint_id];
        if (!trail_push(solver, UNDO_CONSTRAINT_FULL, constraint_id, 0, saved_idx)) {
            return;
        }
        solver->nundo_constraints++;
    }
    solver->constraints[constraint_id] = next;
}


void solver_set_of_node(Solver *solver, uint32_t node_id, OptIndex value) {
    OptIndex old_value = solver->of_node[node_id];
    if (opt_eq(old_value, value)) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_OF_NODE, node_id, 0, old_value.raw)) {
            return;
        }
    }
    solver->of_node[node_id] = value;
}


void solver_set_of_decl(Solver *solver, uint32_t decl_id, OptIndex value) {
    OptIndex old_value = solver->of_decl[decl_id];
    if (opt_eq(old_value, value)) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_OF_DECL, decl_id, 0, old_value.raw)) {
            return;
        }
    }
    solver->of_decl[decl_id] = value;
}


void solver_set_closure_t(Solver *solver, uint32_t node_id, OptIndex value) {
    OptIndex old_value = node_opt_get(&solver->closure_t, node_id);
    if (opt_eq(old_value, value)) {
        return;
    }
    NodeOptEntry *slot = node_opt_ensure_slot(solver, &solver->closure_t, node_id);
    if (!slot) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_CLOSURE_T, node_id, 0, old_value.raw)) {
            return;
        }
    }
    slot->value = value;
}


void solver_set_decl_first(Solver *solver, uint32_t decl_id, uint32_t value) {
    uint32_t old_value = solver->decl_first[decl_id];
    if (old_value == value) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_DECL_FIRST, decl_id, 0, old_value)) {
            return;
        }
    }
    solver->decl_first[decl_id] = value;
}


void solver_set_decl_end(Solver *solver, uint32_t decl_id, uint32_t value) {
    uint32_t old_value = solver->decl_end[decl_id];
    if (old_value == value) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_DECL_END, decl_id, 0, old_value)) {
            return;
        }
    }
    solver->decl_end[decl_id] = value;
}


void solver_set_thrown_of(Solver *solver, uint32_t node_id, OptIndex value) {
    OptIndex old_value = node_opt_get(&solver->thrown_of, node_id);
    if (opt_eq(old_value, value)) {
        return;
    }
    NodeOptEntry *slot = node_opt_ensure_slot(solver, &solver->thrown_of, node_id);
    if (!slot) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_THROWN_OF, node_id, 0, old_value.raw)) {
            return;
        }
    }
    slot->value = value;
}


void solver_set_dynamic_target(Solver *solver, uint32_t node_id, OptIndex value) {
    OptIndex old_value = node_opt_get(&solver->dynamic_target, node_id);
    if (opt_eq(old_value, value)) {
        return;
    }
    NodeOptEntry *slot = node_opt_ensure_slot(solver, &solver->dynamic_target, node_id);
    if (!slot) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_DYNAMIC_TARGET, node_id, 0, old_value.raw)) {
            return;
        }
    }
    slot->value = value;
}


void solver_set_recorded(Solver *solver, uint32_t node_id, uint8_t value) {
    uint8_t old_value = solver->recorded[node_id];
    if (old_value == value) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_RECORDED, node_id, 0, old_value)) {
            return;
        }
    }
    solver->recorded[node_id] = value;
}


void solver_set_names_type(Solver *solver, uint32_t node_id, uint8_t value) {
    uint8_t old_value = solver->names_type[node_id];
    if (old_value == value) {
        return;
    }
    if (solver->active_trial) {
        if (!trail_push(solver, UNDO_NAMES_TYPE, node_id, 0, old_value)) {
            return;
        }
    }
    solver->names_type[node_id] = value;
}
