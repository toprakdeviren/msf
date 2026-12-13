/*
 * components.c
 *
 * The file's constraints split into the parts that are solved alone, and solved in turn
 * (solve_components, from step.c's solve_all).
 *
 * Two constraints are in one component when they mention one type variable (a structured type's
 * variables too: `[T]`, `(A) -> B`). A use of a declaration whose type is its value's (a variable
 * `awaited`, unify.c mark_awaited: `let a = f(1)` used in `g(a)`) joins nothing: each statement
 * is solved alone, a use does not tell the declaration's type. The use's component needs the
 * declaration's (where decl_type made its value's constraints): that one is solved first. So what
 * is solved together is a statement's, not the file's: the rounds of steps (step.c solve_rounds)
 * go over one component's constraints, and so do the helpers that look for the constraints of a
 * variable (next_solving).
 *
 * Components that need each other (a closure's statements: `let i = s - b` in it needs `b`'s
 * declaration, which needs the closure's parameter, which is the call's around it, which uses i)
 * are one system: solved together, as the one they are.
 *
 * The parts:
 *   1. the variables of a constraint, and which of them are uses (variables_of, is_use);
 *   2. the components: union-find over the variables, a component per root (split);
 *   3. the cycles of what they need made one (merge_cycles: Tarjan's strongly connected
 *      components);
 *   4. solving them, the ones a component needs before it (solve_in_order); while one is solved,
 *      the constraints made are added to it (component_add), and trials rewind them on discard
 *      (trial.c).
 *
 * This file owns Solver.components (made by split, freed at the end of solve_components) and
 * Solver.current, the component being solved (NONE outside solve_rounds). Which constraint steps
 * when is step.c's.
 */
#include "internal.h"


/* How deep variables_of looks into a type. A variable only deeper joins nothing: two constraints
   that share it may fall into different components. Not reported. */
enum { VARIABLES_MAX_DEPTH = 64 };


/* ── 1. A constraint's variables ───────────────────────────────────────── */

typedef struct {
    uint32_t *list;
    size_t count, cap;
} Variables;


/* The type variables a type is made of (itself, a variable; a structured type's arguments and
   what a function type throws, on and on, to VARIABLES_MAX_DEPTH), added to `variables`
   (Solver.out_of_memory when it cannot grow). NONE and a type not made add none. */
static void variables_of(Solver *solver, uint32_t type, Variables *variables, int depth) {
    type = follow_bindings(solver, type);
    if (type == NONE || type >= solver->ntypes || depth > VARIABLES_MAX_DEPTH) {
        return;
    }

    const SolverType *shape = &solver->types[type];
    if (shape->kind == TYPE_VARIABLE) {
        PUSH(solver, variables->list, variables->count, variables->cap, type);
        return;
    }
    for (uint32_t i = 0; i < shape->nargs; i++) {
        variables_of(solver, type_arg(solver, type, i), variables, depth + 1);
    }
    if (shape->kind == TYPE_FUNCTION && opt_has(shape->as.fn.thrown)) {
        variables_of(solver, opt_get(shape->as.fn.thrown), variables, depth + 1);
    }
}


/* The variables of constraint `index` into `variables` (emptied first): its types', its
   arguments' and its candidates' bases'. */
static void constraint_variables(Solver *solver, uint32_t index, Variables *variables) {
    const Constraint *constraint = &solver->constraints[index];
    variables->count = 0;

    uint32_t types[3];
    uint32_t ntypes = constraint_direct_types(constraint, types);
    for (uint32_t k = 0; k < ntypes; k++) {
        variables_of(solver, types[k], variables, 0);
    }

    uint32_t args_at = NONE;
    uint32_t nargs = constraint_call_args(constraint, &args_at);
    for (uint32_t k = 0; k < nargs; k++) {
        variables_of(solver, solver->call_args[args_at + k].t, variables, 0);
    }
    if (constraint->kind == CONSTRAINT_KEYPATH) {
        for (uint32_t k = 0; k < constraint->as.keypath.nparts; k++) {
            variables_of(solver, solver->call_args[constraint->as.keypath.parts + k].t, variables, 0);
        }
    }
    if (constraint->kind == CONSTRAINT_CHOICE && solver->candidate_bases) {
        for (uint32_t k = 0; k < constraint->as.choice.ncandidates; k++) {
            uint32_t base = solver->candidate_bases[constraint->as.choice.candidates + k];
            if (base != NONE) {
                variables_of(solver, base, variables, 0);
            }
        }
    }
}


/* Per node, the declaration whose value it is: the first declaration of it decl_type made
   constraints for (`let (a, b) = f()` has one value). Sparse map avoids an O(nnodes) array. */
static bool fill_declarations_of_values(Solver *solver, uint32_t nnodes, NodeOptMap *decl_of_value) {
    const MsfSemaResult *out = solver->bind->out;
    for (uint32_t d = 0; d < out->ndecls; d++) {
        uint32_t value = out->decls[d].typed_node;
        if (value >= nnodes || solver->decl_end[d] <= solver->decl_first[d]) {
            continue;
        }
        NodeOptEntry *slot = node_opt_ensure_slot(solver, decl_of_value, value);
        if (!slot) {
            return false;
        }
        if (!opt_has(slot->value)) {
            slot->value = opt_some(d);
        }
    }
    return true;
}


/* Is the variable, in constraint `constraint`, a use of a declaration whose type is its value's:
   the variable awaited (SolverType.value: its declaration's value), the constraint not one
   decl_type made for that declaration? */
static bool is_use(
    const Solver *solver,
    uint32_t constraint,
    uint32_t variable,
    const NodeOptMap *decl_of_value,
    uint32_t nnodes
) {
    const SolverType *variable_type = &solver->types[variable];
    if (variable_type->kind != TYPE_VARIABLE || !solver->vars[variable_type->as.var.info].awaited ||
        !opt_has(solver->vars[variable_type->as.var.info].value) || opt_get(solver->vars[variable_type->as.var.info].value) >= nnodes) {
        return false;
    }

    OptIndex decl_opt = node_opt_get(decl_of_value, opt_get(solver->vars[variable_type->as.var.info].value));
    if (!opt_has(decl_opt)) {
        return false;
    }
    uint32_t declaration = opt_get(decl_opt);
    return constraint < solver->decl_first[declaration] || constraint >= solver->decl_end[declaration];
}


/* ── 2. The components ─────────────────────────────────────────────────── */

/* The root of the element's set (union-find), the path to it halved on the way. */
static uint32_t root_of(uint32_t *parent, uint32_t element) {
    while (parent[element] != element) {
        parent[element] = parent[parent[element]];
        element = parent[element];
    }
    return element;
}


/* What split works with: per type, its union-find parent and the component of a root; per
   constraint, its first variable that is not a use; per node, the declaration it is the value
   of; the uses, packed as `(constraint << 32) | variable` and rewritten in-place into edges. */
typedef struct {
    uint32_t *parent, *component_of_root, *first_variable;
    NodeOptMap decl_of_value;
    uint64_t *uses;
    size_t nuses, uses_cap;
    Variables variables;
} SplitState;


static void split_state_free(SplitState *state, uint32_t ntypes, uint32_t nconstraints) {
    free_large(state->parent, (size_t)ntypes * sizeof *state->parent);
    free_large(state->component_of_root, (size_t)ntypes * sizeof *state->component_of_root);
    free_large(state->first_variable, (size_t)nconstraints * sizeof *state->first_variable);
    node_opt_free(&state->decl_of_value);
    free_large(state->uses, state->uses_cap * sizeof *state->uses);
    free(state->variables.list);
}


/* The variables of the types of the file's declarations among constraint `index`'s candidates (a
   choice's: `g(…)`, g a pattern's closure, its type made only when it is tried), added to
   `variables`. Those awaited are uses (a declaration whose type is its value's or its pattern's:
   what the call needs solved first), as a variable of the constraint's own is; the others join. */
static void candidate_variables(Solver *solver, uint32_t index, Variables *variables) {
    const Constraint *constraint = &solver->constraints[index];
    if (constraint->kind != CONSTRAINT_CHOICE) {
        return;
    }
    for (uint32_t k = 0; k < constraint->as.choice.ncandidates; k++) {
        uint32_t target = solver->candidates[constraint->as.choice.candidates + k];
        if (target != MSF_SEMA_OUTSIDE && !msf_sema_is_place(target) &&
            target < solver->bind->out->ndecls && opt_has(solver->of_decl[target])) {
            variables_of(solver, opt_get(solver->of_decl[target]), variables, 0);
        }
    }
}


/* The variables of each constraint joined (union-find), its uses kept apart as pairs. */
static void join_variables(Solver *solver, SplitState *state, uint32_t nnodes) {
    for (uint32_t i = 0; i < solver->nconstraints && !solver->out_of_memory; i++) {
        state->first_variable[i] = NONE;
        constraint_variables(solver, i, &state->variables);
        size_t own_count = state->variables.count;
        candidate_variables(solver, i, &state->variables);

        for (size_t k = 0; k < state->variables.count; k++) {
            uint32_t variable = state->variables.list[k];
            bool awaited_candidate = k >= own_count && type_is_awaited(solver, &solver->types[variable]);
            if (awaited_candidate || is_use(solver, i, variable, &state->decl_of_value, nnodes)) {
                uint64_t pair = ((uint64_t)i << 32) | variable;
                if (state->nuses == 0 || state->uses[state->nuses - 1] != pair) {
                    PUSH(solver, state->uses, state->nuses, state->uses_cap, pair);
                }
                continue;
            }
            if (state->first_variable[i] == NONE) {
                state->first_variable[i] = variable;
            }
            uint32_t root = root_of(state->parent, state->first_variable[i]);
            uint32_t variable_root = root_of(state->parent, variable);
            if (root != variable_root) {
                state->parent[variable_root] = root;
            }
        }
    }
}


/* The component of constraint `index`: its root's; a new one for a root met first, and for a
   constraint of no variable. NONE: out of memory. */
static uint32_t
component_for(Solver *solver, SplitState *state, uint32_t index, uint32_t *components_cap) {
    uint32_t first = state->first_variable[index];
    uint32_t root = first == NONE ? NONE : root_of(state->parent, first);
    if (root != NONE && state->component_of_root[root] != NONE) {
        return state->component_of_root[root];
    }

    PUSH(solver, solver->components, solver->ncomponents, *components_cap, (Component){ 0 });
    if (solver->out_of_memory) {
        return NONE;
    }
    if (root != NONE) {
        state->component_of_root[root] = solver->ncomponents - 1;
    }
    return solver->ncomponents - 1;
}


static int ascending_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}


/* Packs sorted (user, need) `edges[0 .. nedges)` into flat `comp_needs` and sets each
   component's `n_first` / `n_count`. Returns NULL only on OOM (when nedges > 0). */
static uint32_t *pack_needs(
    Solver *solver,
    Component *components,
    uint32_t ncomponents,
    uint64_t *edges,
    size_t nedges
) {
    if (nedges == 0) {
        return NULL;
    }
    qsort(edges, nedges, sizeof *edges, ascending_u64);

    size_t unique = 1;
    for (size_t i = 1; i < nedges; i++) {
        if (edges[i] != edges[unique - 1]) {
            edges[unique++] = edges[i];
        }
    }

    uint32_t *needs = new_array(unique, sizeof *needs);
    if (!needs) {
        solver->out_of_memory = true;
        return NULL;
    }

    for (size_t i = 0; i < unique; i++) {
        uint32_t user = (uint32_t)(edges[i] >> 32);
        components[user].n_count++;
    }
    uint32_t offset = 0;
    for (uint32_t c = 0; c < ncomponents; c++) {
        components[c].n_first = offset;
        offset += components[c].n_count;
    }
    for (size_t i = 0; i < unique; i++) {
        needs[i] = (uint32_t)edges[i];
    }
    return needs;
}


/* What each use's component needs: the component of the declaration it uses (each once; not
   itself), packed flat into `solver->comp_needs` by rewriting `state->uses` in place. */
static void add_needs(Solver *solver, SplitState *state, const uint32_t *component_of) {
    if (state->nuses == 0) {
        return;
    }

    size_t nedges = 0;
    for (size_t u = 0; u < state->nuses; u++) {
        uint32_t constraint = (uint32_t)(state->uses[u] >> 32);
        uint32_t variable = (uint32_t)state->uses[u];
        uint32_t user = component_of[constraint];
        uint32_t need = state->component_of_root[root_of(state->parent, variable)];
        if (need != NONE && need != user) {
            state->uses[nedges++] = ((uint64_t)user << 32) | need;
        }
    }
    solver->comp_needs =
        pack_needs(solver, solver->components, solver->ncomponents, state->uses, nedges);
}


/* The file's constraints in components (Solver.components), each's constraints in the order
   made, and what each needs. Solver.out_of_memory when memory ran out. */
static void split(Solver *solver) {
    uint32_t ntypes = solver->ntypes, nconstraints = solver->nconstraints,
             nnodes = solver->bind->tree->nnodes;
    SplitState state = { .parent = new_array(ntypes, sizeof *state.parent),
                         .component_of_root = new_array(ntypes, sizeof *state.component_of_root),
                         .first_variable = new_array(nconstraints, sizeof *state.first_variable) };
    uint32_t *component_of = new_array(nconstraints, sizeof *component_of);
    if (!state.parent || !state.component_of_root || !state.first_variable || !component_of ||
        !fill_declarations_of_values(solver, nnodes, &state.decl_of_value)) {
        solver->out_of_memory = true;
        split_state_free(&state, ntypes, nconstraints);
        free_large(component_of, (size_t)nconstraints * sizeof *component_of);
        return;
    }
    for (uint32_t t = 0; t < ntypes; t++) {
        state.parent[t] = t;
        state.component_of_root[t] = NONE;
    }

    join_variables(solver, &state, nnodes);
    node_opt_free(&state.decl_of_value);
    free(state.variables.list);
    state.variables.list = NULL;
    state.variables.count = state.variables.cap = 0;

    uint32_t components_cap = 0;
    for (uint32_t i = 0; i < nconstraints && !solver->out_of_memory; i++) {
        uint32_t component = component_for(solver, &state, i, &components_cap);
        if (component == NONE) {
            break;
        }
        solver->components[component].c_count++;
        component_of[i] = component;
    }
    free_large(state.first_variable, (size_t)nconstraints * sizeof *state.first_variable);
    state.first_variable = NULL;

    if (!solver->out_of_memory && nconstraints > 0) {
        uint32_t *flat = new_array(nconstraints, sizeof *flat);
        uint32_t *cursor = new_array(solver->ncomponents, sizeof *cursor);
        if (!flat || !cursor) {
            free(flat);
            free(cursor);
            solver->out_of_memory = true;
        } else {
            uint32_t offset = 0;
            for (uint32_t c = 0; c < solver->ncomponents; c++) {
                solver->components[c].c_first = offset;
                cursor[c] = offset;
                offset += solver->components[c].c_count;
            }
            for (uint32_t i = 0; i < nconstraints; i++) {
                flat[cursor[component_of[i]]++] = i;
            }
            free(cursor);
            solver->comp_constraints = flat;
        }
    }

    if (!solver->out_of_memory) {
        add_needs(solver, &state, component_of);
    }
    split_state_free(&state, ntypes, nconstraints);
    free_large(component_of, (size_t)nconstraints * sizeof *component_of);
}


/* ── 3. Cycles made one ────────────────────────────────────────────────── */

static int ascending(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}


/* Tarjan's strongly connected components of the needs, iteratively (a stack of frames: a
   component and the next of its needs to look at): per component, its cycle (*cycle_of); how many
   cycles. NONE: out of memory. */
static uint32_t find_cycles(Solver *solver, uint32_t *cycle_of) {
    uint32_t count = solver->ncomponents, next_order = 0, ncycles = 0;
    uint32_t *order = new_array(count, sizeof *order), *low = new_array(count, sizeof *low);
    uint32_t *stack = new_array(count, sizeof *stack), *frames = new_array(count, sizeof *frames);
    uint32_t *next_need = new_array(count, sizeof *next_need);
    bool *on_stack = new_zeroed_array(count, sizeof *on_stack);
    uint32_t nstack = 0, nframes = 0;
    bool ok = order && low && stack && frames && next_need && on_stack;
    for (uint32_t k = 0; ok && k < count; k++) {
        order[k] = NONE;
    }

    for (uint32_t root = 0; ok && root < count; root++) {
        if (order[root] != NONE) {
            continue;
        }
        order[root] = low[root] = next_order++, stack[nstack++] = root, on_stack[root] = true;
        frames[nframes] = root, next_need[nframes++] = 0;
        while (nframes) {
            uint32_t component = frames[nframes - 1];
            const Component *part = &solver->components[component];
            if (next_need[nframes - 1] < part->n_count) {
                uint32_t needed = solver->comp_needs[part->n_first + next_need[nframes - 1]++];
                if (order[needed] == NONE) {
                    order[needed] = low[needed] = next_order++, stack[nstack++] = needed,
                    on_stack[needed] = true;
                    frames[nframes] = needed, next_need[nframes++] = 0;
                } else if (on_stack[needed] && order[needed] < low[component]) {
                    low[component] = order[needed];
                }
                continue;
            }

            nframes--;
            if (low[component] == order[component]) { /* it and those above it: one cycle */
                uint32_t member;
                do {
                    member = stack[--nstack];
                    on_stack[member] = false;
                    cycle_of[member] = ncycles;
                } while (member != component);
                ncycles++;
            }
            if (nframes && low[component] < low[frames[nframes - 1]]) {
                low[frames[nframes - 1]] = low[component];
            }
        }
    }

    free(order), free(low), free(stack), free(frames), free(next_need), free(on_stack);
    return ok ? ncycles : NONE;
}


/* Each cycle of components made one component: their constraints together (in the order made),
   what they need of the others. *merged_of: per component before, the one it is part of now (the
   order to solve them from). Solver.out_of_memory when memory ran out (nothing merged then). */
static void merge_cycles(Solver *solver, uint32_t **merged_of) {
    uint32_t count = solver->ncomponents;
    uint32_t *cycle_of = new_array(count, sizeof *cycle_of);
    uint32_t ncycles = cycle_of ? find_cycles(solver, cycle_of) : NONE;
    if (ncycles == NONE) {
        solver->out_of_memory = true;
        free(cycle_of);
        return;
    }
    if (ncycles == count) {
        for (uint32_t k = 0; k < count; k++) {
            cycle_of[k] = k;
        }
        *merged_of = cycle_of;
        return;
    }

    Component *merged = new_zeroed_array(ncycles, sizeof *merged);
    uint32_t *cursor = new_array(ncycles, sizeof *cursor);
    uint32_t *members = new_zeroed_array(ncycles, sizeof *members);
    size_t total_constraints = 0;
    size_t total_needs = 0;
    for (uint32_t k = 0; k < count; k++) {
        total_constraints += solver->components[k].c_count;
        total_needs += solver->components[k].n_count;
    }
    uint32_t *new_constraints = total_constraints ? new_array(total_constraints, sizeof *new_constraints) : NULL;
    uint64_t *edges = total_needs ? new_array(total_needs, sizeof *edges) : NULL;
    if (!merged || !cursor || !members || (total_constraints && !new_constraints) || (total_needs && !edges)) {
        solver->out_of_memory = true;
        free(cycle_of);
        free(merged);
        free(cursor);
        free(members);
        free(new_constraints);
        free(edges);
        return;
    }

    for (uint32_t k = 0; k < count; k++) {
        uint32_t cycle = cycle_of[k];
        merged[cycle].c_count += solver->components[k].c_count;
        members[cycle]++;
    }
    uint32_t offset = 0;
    for (uint32_t cycle = 0; cycle < ncycles; cycle++) {
        merged[cycle].c_first = offset;
        cursor[cycle] = offset;
        offset += merged[cycle].c_count;
    }

    size_t nedges = 0;
    for (uint32_t k = 0; k < count; k++) {
        const Component *part = &solver->components[k];
        uint32_t cycle = cycle_of[k];
        if (part->c_count > 0) {
            memcpy(
                new_constraints + cursor[cycle],
                solver->comp_constraints + part->c_first,
                (size_t)part->c_count * sizeof *new_constraints
            );
            cursor[cycle] += part->c_count;
        }
        for (uint32_t j = 0; j < part->n_count; j++) {
            uint32_t need = cycle_of[solver->comp_needs[part->n_first + j]];
            if (need != cycle) {
                edges[nedges++] = ((uint64_t)cycle << 32) | need;
            }
        }
    }
    for (uint32_t cycle = 0; cycle < ncycles; cycle++) {
        if (members[cycle] > 1 && merged[cycle].c_count > 1) {
            qsort(
                new_constraints + merged[cycle].c_first,
                merged[cycle].c_count,
                sizeof *new_constraints,
                ascending
            );
        }
    }

    uint32_t *new_needs = pack_needs(solver, merged, ncycles, edges, nedges);
    free(cursor);
    free(members);
    free(edges);
    if (solver->out_of_memory) {
        free(cycle_of);
        free(merged);
        free(new_constraints);
        free(new_needs);
        return;
    }

    free(solver->components);
    free(solver->comp_constraints);
    free(solver->comp_needs);
    solver->components = merged;
    solver->ncomponents = ncycles;
    solver->comp_constraints = new_constraints;
    solver->comp_needs = new_needs;
    *merged_of = cycle_of;
}


/* ── 4. Solving them ───────────────────────────────────────────────────── */

/* Puts the constraint `index`, just made, in the component being solved (Solver.current), so that
   the rounds solving it see it; none when no component is being solved (generating, reporting:
   every constraint is visited then, next_solving). Solver.out_of_memory when it cannot grow. */
void component_add(Solver *solver, uint32_t index) {
    if (solver->current == NONE) {
        return;
    }

    PUSH(
        solver,
        solver->current_constraints,
        solver->ncurrent_constraints,
        solver->current_constraints_cap,
        index
    );
}


/* The component `start`, the ones it needs first (and theirs), each solved once: a stack, not
   recursion (a file's chain of declarations may be long). A component met the first time has its
   needs not solved yet pushed above it (COMPONENT_SOLVING: waiting for them); met again, they
   are all solved (the needs have no cycle: merge_cycles), and it is solved (Solver.current set
   around solve_rounds). */
static void solve_in_order(Solver *solver, uint32_t start, uint32_t **stack, size_t *stack_cap) {
    size_t height = 0;
    PUSH(solver, *stack, height, *stack_cap, start);
    while (height && !solver->out_of_memory) {
        uint32_t component = (*stack)[height - 1];
        Component *part = &solver->components[component];
        if (part->state == COMPONENT_SOLVED) {
            height--;
            continue;
        }
        if (part->state == COMPONENT_WAITING) {
            part->state = COMPONENT_SOLVING;
            for (uint32_t j = 0; j < part->n_count; j++) {
                uint32_t needed = solver->comp_needs[part->n_first + j];
                if (solver->components[needed].state == COMPONENT_WAITING) {
                    PUSH(solver, *stack, height, *stack_cap, needed);
                }
            }
            continue;
        }

        solver->ncurrent_constraints = 0;
        MAKE_ROOM_FOR(
            solver,
            solver->current_constraints,
            0,
            solver->current_constraints_cap,
            part->c_count
        );
        if (solver->out_of_memory) {
            break;
        }
        if (part->c_count > 0) {
            memcpy(
                solver->current_constraints,
                solver->comp_constraints + part->c_first,
                (size_t)part->c_count * sizeof *solver->current_constraints
            );
            solver->ncurrent_constraints = part->c_count;
        }

        TyargsMark saved_tyargs = tyargs_mark(solver->bind);
        solver->current = component;
        solve_rounds(solver);
        solver->current = NONE;
        solver->ncurrent_constraints = 0;
        tyargs_rewind(solver->bind, saved_tyargs);
        part->state = COMPONENT_SOLVED;
        height--;
    }
}


/* The file's constraints solved, a component at a time (see the file's header), each after the
   ones it needs, in the order their first constraints were made. Solver.components is freed at
   the end, and Solver.current is NONE. When memory runs out nothing more is solved
   (Solver.out_of_memory). */
void solve_components(Solver *solver) {
    solver->current = NONE;
    split(solver);
    uint32_t nsplit = solver->ncomponents, *merged_of = NULL;
    if (!solver->out_of_memory) {
        merge_cycles(solver, &merged_of);
    }

    uint32_t *stack = NULL;
    size_t stack_cap = 0;
    for (uint32_t k = 0; merged_of && k < nsplit && !solver->out_of_memory; k++) {
        solve_in_order(solver, merged_of[k], &stack, &stack_cap);
    }
    free(merged_of);

    solver->current = NONE;
    free(solver->components);
    solver->components = NULL;
    solver->ncomponents = 0;
    free(solver->comp_constraints);
    solver->comp_constraints = NULL;
    free(solver->comp_needs);
    solver->comp_needs = NULL;
    free(solver->current_constraints);
    solver->current_constraints = NULL;
    solver->ncurrent_constraints = solver->current_constraints_cap = 0;
    free(stack);
}
