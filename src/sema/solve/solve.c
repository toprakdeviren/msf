/*
 * solve.c
 *
 * A file's expressions typed: the solver's entry (solve_types) and the readers of what it kept
 * (solved_ty, thrown_ty, decl_typed_by).
 *
 * solve_types owns the Solver of one file. It is made on the stack, its per-node and
 * per-declaration arrays are allocated here, and everything it holds is freed at the end
 * (solver_free). In order:
 *   1. the error type, the first type made, and what the solver needs of the rules (read_rules);
 *   2. the constraints (generate): each declaration's type, each place's expectation (places.c),
 *      the bodies builders make (builders.c), each chain, then every other expression (visit.c);
 *   3. solving them (solve_all: components.c, step.c), then what is said once all are solved: a
 *      type parameter not inferred, a cast that surely succeeds, a pattern binding a name of
 *      another type, an opaque type's values of several types (report_*);
 *   4. the results, kept in bind->out (keep_results): each expression's type as an MsfSemaTy
 *      (out->expr_tys), each called function's thrown type, and with MSF_SEMA_DECISIONS what the
 *      solution decided.
 *
 * When memory runs out the result is false. Generating stops at once (each of its steps checks
 * Solver.out_of_memory), and so does solving; the reports and the results still run, on what was
 * made.
 *
 * Nothing here decides a type: the constraints are made by visit.c, places.c, builders.c and
 * chains.c, and solved by step.c and choose.c.
 */
#include "internal.h"


/* ── The rules ─────────────────────────────────────────────────────────── */

/* What the solver needs of the rules: the closure's node kind (`closures Closure`), the implicit
   numbered names (`implicit numbered "$" in Closure`), a closure head's function type when it
   writes no result (`type ClosureHead function ClosureParam …`). When the rules have several of
   the last two, the last is taken. */
static void read_rules(Solver *solver) {
    const MsfSemaTables *rules = solver->bind->rules;

    if (rules->numbered_implicit >= 0) {
        solver->numbered = &rules->implicits[rules->numbered_implicit];
    }
    if (rules->closure_head_type_of >= 0) {
        solver->head_kind = rules->type_ofs[rules->closure_head_type_of].node;
        solver->head_rule = &rules->type_ofs[rules->closure_head_type_of];
    }
}


/* ── The constraints ───────────────────────────────────────────────────── */

/* Is the node an expression not typed yet (no type of it: nothing visited it), of a kind that is
   one on its own: a literal, an apply, a chain, a closure, an `outer` one (`? a :`), a `through`
   one (`try x`, `await x`, `(x)`), a key path with its root written (`let _ = \S.x`)? Not a leaf,
   nor a node under a `skip … deep` node (no expression of the program). */
static bool standalone_expression(Solver *solver, uint32_t id) {
    Bind *bind = solver->bind;
    const MsfParserNode *expression = node(bind, id);
    if (opt_has(solver->of_node[id]) || expression->kind == MSF_PARSER_LEAF ||
        (bind->marks[id] & SKIPPED)) {
        return false;
    }

    return literal_of(bind, id) >= 0 ||
           node_has_kind_flag(
               bind, expression->kind, MSF_SEMA_NK_APPLY | MSF_SEMA_NK_CHAIN | MSF_SEMA_NK_CLOSURE
           ) ||
           outer_kind(solver, expression->kind) ||
           (node_has_kind_flag(bind, expression->kind, MSF_SEMA_NK_THROUGH_EXPR) &&
            through_kid(bind, id) != UINT32_MAX) ||
           keypath_rooted(bind, id);
}


/* Is node `id` inside a closure (at any depth)? Used so declarations inside closures are typed
   after their enclosing closures establish `closure_t` (`_ = xs.map { let y = $0; ... }`). */
static bool inside_closure(const Solver *solver, uint32_t id) {
    const Bind *bind = solver->bind;
    if (bind->rules->closures.n == 0 || id == UINT32_MAX) {
        return false;
    }
    for (uint32_t up = bind->parent[id]; up != UINT32_MAX; up = bind->parent[up]) {
        if (is_closure_kind(bind, node(bind, up)->kind)) {
            return true;
        }
    }
    return false;
}


/* The file's constraints, in this order: the closures a builder makes the bodies of (their types
   are made as such), each non-closure declaration's type (not an implicit one's), each place's
   expectation, the builders' bodies, each chain, every expression nothing visited, and finally
   any remaining declarations inside closures (now that every enclosing closure has `closure_t`).
   Stops when memory runs out: what is made after would stand on what could not be (add_constraint). */
static void generate(Solver *solver) {
    Bind *bind = solver->bind;
    find_built_closures(solver);

    for (size_t d = 0; d < bind->out->ndecls && !solver->out_of_memory; d++) {
        const MsfDecl *decl = &bind->out->decls[d];
        const MsfSemaTyped *tr = typed_rule(bind, decl);
        if (!decl->implicit &&
            (!inside_closure(solver, decl->node) || (tr && tr->how == MSF_SEMA_TYPED_MATCHED))) {
            decl_type(solver, (uint32_t)d, 0);
        }
    }
    if (!solver->out_of_memory) {
        places(solver);
    }
    if (!solver->out_of_memory) {
        builder_bodies(solver);
    }
    solver->visiting_standalone = true;
    for (size_t i = 0; i < bind->chains.n && !solver->out_of_memory; i++) {
        visit(solver, bind->chains.v[i], 0);
    }
    for (uint32_t id = 0; id < bind->tree->nnodes && !solver->out_of_memory; id++) {
        if (!node_is_dropped(bind, id) && standalone_expression(solver, id)) {
            visit(solver, id, 0);
        }
    }
    solver->visiting_standalone = false;
    for (size_t d = 0; d < bind->out->ndecls && !solver->out_of_memory; d++) {
        const MsfDecl *decl = &bind->out->decls[d];
        if (!decl->implicit && !opt_has(solver->of_decl[d]) && inside_closure(solver, decl->node)) {
            decl_type(solver, (uint32_t)d, 0);
        }
    }
}


/* ── The results kept ──────────────────────────────────────────────────── */

/* The declaration a type is hidden by, through its optionals (SolverType.hidden_by: the target +
   1, as note_hidden_by wrote it); 0: none, or `type` NONE. */
static uint32_t hidden_by_of(Solver *solver, uint32_t type) {
    uint32_t inner = type == NONE ? NONE : follow_bindings(solver, type);
    while (inner != NONE && solver->types[inner].kind == TYPE_OPTIONAL) {
        inner = follow_bindings(solver, type_arg(solver, inner, 0));
    }

    if (inner != NONE && solver->types[inner].kind == TYPE_OPAQUE &&
        opt_has(solver->types[inner].as.opaque.hidden_by)) {
        return opt_get(solver->types[inner].as.opaque.hidden_by) + 1;
    }
    return 0;
}


/* The type of the function declaration `decl` as a value of it (`let g = f`): its signature's,
   made with its own type parameters as themselves (Solver.rigid_callee), not new variables of a
   call. */
static uint32_t own_function_type(Solver *solver, uint32_t decl, uint32_t node_id) {
    solver->rigid_callee = true;
    uint32_t type = target_type(solver, decl, NONE, false, node_id, NULL);
    solver->rigid_callee = false;
    return type;
}


/* MSF_SEMA_DECISIONS (and strict, whose checks ask a closure's parameters'): each declaration's
   type as solved (MsfSemaResult.decl_tys; a function's, its signature's), and with
   MSF_SEMA_DECISIONS the declaration its type is hidden by (decl_hidden_by). False when memory
   ran out. */
static bool keep_decl_types(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    if (!bind->decisions && !bind->strict && !bind->enforced) {
        return true;
    }
    out->decl_tys = new_zeroed_array(out->ndecls + 1, sizeof *out->decl_tys);
    if (!out->decl_tys) {
        return false;
    }
    if (bind->decisions &&
        !(out->decl_hidden_by = new_zeroed_array(out->ndecls + 1, sizeof *out->decl_hidden_by))) {
        return false;
    }

    for (size_t d = 0; d < out->ndecls; d++) {
        const MsfDecl *decl = &out->decls[d];
        uint32_t type = opt_or(solver->of_decl[d], NONE);
        if (type == NONE && decl->implicit && solver->numbered) {
            uint32_t len, index;
            const uint8_t *text = msf_names_text(bind->names, decl->name, &len);
            if (text && numbered_index(bind, solver->numbered, text, len, &index)) {
                type = numbered_param_type(solver, decl->node, index);
            }
        }
        if (out->decl_hidden_by) {
            out->decl_hidden_by[d] = hidden_by_of(solver, type);
        }
        if (decl->sig != MSF_SEMA_NO_NAME && !decl->implicit) {
            type = own_function_type(solver, (uint32_t)d, decl->node);
        }
        if (type == NONE && decl->implicit && decl->typed == TYPED_FROM_IMPLICIT) {
            MsfSemaTy from_ty = ty_of_decl(bind, solver->chains, (uint32_t)d, 0);
            if (from_ty.kind != MSF_SEMA_TY_NONE) {
                out->decl_tys[d] = from_ty;
                continue;
            }
        }
        if (type == NONE || !export_type(solver, type, &out->decl_tys[d], 0)) {
            out->decl_tys[d] = ty_none();
        }
    }
    return true;
}


/* The declaration typed by the type node (a function's result, a property's annotation), not an
   implicit one; UINT32_MAX none. Each declaration is looked at. */
uint32_t decl_typed_by(const Bind *bind, uint32_t type_node) {
    for (uint32_t d = 0; d < bind->out->ndecls; d++) {
        if (bind->out->decls[d].typed_node == type_node && !bind->out->decls[d].implicit) {
            return d;
        }
    }
    return UINT32_MAX;
}


static int compare_opaque_by_decl(const void *lhs, const void *rhs) {
    uint32_t a = ((const MsfSemaOpaque *)lhs)->decl;
    uint32_t b = ((const MsfSemaOpaque *)rhs)->decl;
    return (a > b) - (a < b);
}


/* MSF_SEMA_DECISIONS: each declaration of a type it hides (`-> some P`), with what its values are
   of (MsfSemaResult.opaques): all one type, else not known. Solver.opaque_values holds them three
   by three (places.c): the place, the value, its rule's `differs` diagnostic (not read here).
   False when memory ran out. */
static bool keep_opaques(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    if (!bind->decisions) {
        return true;
    }

    for (size_t i = 0; i + 2 < solver->nopaque_values; i += 3) {
        uint32_t place = solver->opaque_values[i], value = solver->opaque_values[i + 1];
        uint32_t decl = decl_typed_by(bind, place);
        if (decl == UINT32_MAX) {
            continue;
        }

        MsfSemaTy type;
        bool solved = opt_has(solver->of_node[value]) &&
                      export_type(solver, opt_get(solver->of_node[value]), &type, 0);
        size_t at = 0;
        while (at < out->nopaques && out->opaques[at].decl != decl) {
            at++;
        }
        if (at == out->nopaques) {
            MsfSemaOpaque first = {
                .decl = decl, .underlying = solved ? type : ty_none(), .known = solved
            };
            PUSH(out, out->opaques, out->nopaques, out->opaques_cap, first);
            continue;
        }

        MsfSemaOpaque *kept = &out->opaques[at]; /* another value: the same type, or not known */
        if (kept->known && (!solved || same_ty(bind, kept->underlying, type) != SAME_YES)) {
            kept->known = false;
            kept->underlying = ty_none();
        }
    }
    if (out->nopaques > 1) {
        qsort(out->opaques, out->nopaques, sizeof *out->opaques, compare_opaque_by_decl);
    }
    return !out->out_of_memory;
}


/* The arrays of each node's type (out->expr_tys) and of where a chain's step's chain starts
   (out->expr_from), zeroed: not known, and not a step. False when memory ran out. */
static bool allocate_expression_types(Solver *solver) {
    MsfSemaResult *out = solver->bind->out;
    size_t count = solver->bind->tree->nnodes;
    out->expr_tys = new_zeroed_array(count + 1, sizeof *out->expr_tys);
    out->expr_from = new_zeroed_array(count + 1, sizeof *out->expr_from);
    if (!out->expr_tys || !out->expr_from) {
        return false;
    }

    out->nexpr_tys = count;
    return true;
}


static int compare_node_opt_by_key(const void *a, const void *b) {
    uint32_t x = ((const NodeOptEntry *)a)->key;
    uint32_t y = ((const NodeOptEntry *)b)->key;
    return x < y ? -1 : x > y;
}


/* The type the function each called name chose throws, where it is known (out->thrown_tys,
   stored sparsely in ascending node order). False when memory ran out. */
static bool keep_thrown_types(Solver *solver) {
    MsfSemaResult *out = solver->bind->out;
    if (solver->thrown_of.count == 0) {
        return true;
    }

    NodeOptEntry *sorted = new_array(solver->thrown_of.count, sizeof *sorted);
    if (!sorted) {
        out->out_of_memory = true;
        return false;
    }
    uint32_t nsorted = 0;
    for (uint32_t i = 0; i < solver->thrown_of.cap; i++) {
        NodeOptEntry entry = solver->thrown_of.entries[i];
        if (entry.key != UINT32_MAX && opt_has(entry.value)) {
            sorted[nsorted++] = entry;
        }
    }
    if (nsorted > 1) {
        qsort(sorted, nsorted, sizeof *sorted, compare_node_opt_by_key);
    }

    for (uint32_t i = 0; i < nsorted; i++) {
        MsfSemaTy thrown;
        if (!export_type(solver, opt_get(sorted[i].value), &thrown, 0)) {
            continue;
        }
        MAKE_ROOM(out, out->thrown_tys, out->nthrown_tys, out->thrown_tys_cap);
        if (out->out_of_memory) {
            free(sorted);
            return false;
        }
        out->thrown_tys[out->nthrown_tys].node = sorted[i].key;
        out->thrown_tys[out->nthrown_tys].type = thrown;
        out->nthrown_tys++;
    }
    free(sorted);
    return true;
}


/* Each typed node's type as an MsfSemaTy (one not known left none); with MSF_SEMA_DECISIONS the
   declaration it is hidden by (out->hidden_by); for a chain's step, where its chain starts
   (expr_from: the chain's first token + 1; its type is the chain's up to it). False when memory
   ran out. */
static bool keep_expression_types(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    size_t count = bind->tree->nnodes;
    if (bind->decisions && !(out->hidden_by = new_zeroed_array(count + 1, sizeof *out->hidden_by))) {
        return false;
    }

    for (uint32_t id = 0; id < count; id++) {
        uint32_t type = opt_or(solver->of_node[id], NONE);
        MsfSemaTy exported;
        if (type == NONE || !export_type(solver, type, &exported, 0)) {
            continue;
        }
        out->expr_tys[id] = exported;
        if (out->hidden_by) {
            out->hidden_by[id] = hidden_by_of(solver, type);
        }

        const MsfParserNode *expression = node(bind, id);
        const MsfSemaStep *step =
            expression->kind == MSF_PARSER_LEAF ? NULL : step_rule(bind, expression->kind);
        uint32_t up = bind->parent[id];
        if (step && up != UINT32_MAX &&
            node_has_kind_flag(bind, node(bind, up)->kind, MSF_SEMA_NK_CHAIN)) {
            out->expr_from[id] = node(bind, up)->first + 1;
        }
    }
    return true;
}


/* Frees solver working arrays that are no longer needed once constraint solving and post-solve
   reporting have finished. Keeps `types`, `pool`, `fn_param_flags`, `of_node`, `of_decl`,
   `closure_t`, `thrown_of`, `opaque_values`, `interpolated`, `tests`, and decision buffers as
   needed by the remaining `keep_*` steps. */
static void free_solver_pre_export(Solver *solver, bool drop_constraints) {
    size_t nnodes = solver->bind->tree->nnodes;
    size_t ndecls = solver->bind->out->ndecls;
    free_large(solver->undo_log, (size_t)solver->undo_cap * sizeof *solver->undo_log);
    solver->undo_log = NULL;
    solver->nundo = solver->undo_cap = 0;
    free(solver->undo_constraints);
    solver->undo_constraints = NULL;
    solver->nundo_constraints = solver->undo_constraints_cap = 0;

    free(solver->callee);
    solver->callee = NULL;
    solver->ncallee = solver->callee_cap = 0;

    free_large(solver->vars, (size_t)solver->vars_cap * sizeof *solver->vars);
    solver->vars = NULL;
    solver->nvars = solver->vars_cap = 0;

    free(solver->casts);
    solver->casts = NULL;
    solver->ncasts = solver->casts_cap = 0;

    free_large(solver->recorded, (nnodes + 1) * sizeof *solver->recorded);
    solver->recorded = NULL;
    free_large(solver->names_type, (nnodes + 1) * sizeof *solver->names_type);
    solver->names_type = NULL;
    node_opt_free(&solver->dynamic_target);
    if (!solver->bind->decisions && !solver->bind->strict && !solver->bind->enforced) {
        node_opt_free(&solver->closure_t);
        free_large(solver->of_decl, (ndecls + 1) * sizeof *solver->of_decl);
        solver->of_decl = NULL;
    }
    free_large(solver->decl_first, (ndecls + 1) * sizeof *solver->decl_first);
    solver->decl_first = NULL;
    free_large(solver->decl_end, (ndecls + 1) * sizeof *solver->decl_end);
    solver->decl_end = NULL;
    free(solver->pending_marks);
    solver->pending_marks = NULL;
    solver->npending_marks = 0;
    free(solver->built_closures);
    solver->built_closures = NULL;
    solver->nbuilt_closures = solver->built_closures_cap = 0;

    if (!drop_constraints) {
        return;
    }

    free_large(solver->constraints, (size_t)solver->constraints_cap * sizeof *solver->constraints);
    solver->constraints = NULL;
    solver->nconstraints = solver->constraints_cap = 0;
    free_large(
        solver->convert_wholes, (size_t)solver->convert_wholes_cap * sizeof *solver->convert_wholes
    );
    solver->convert_wholes = NULL;
    solver->nconvert_wholes = solver->convert_wholes_cap = 0;
    free_large(solver->call_args, (size_t)solver->call_args_cap * sizeof *solver->call_args);
    solver->call_args = NULL;
    solver->ncall_args = solver->call_args_cap = 0;
    free_large(solver->candidates, (size_t)solver->candidates_cap * sizeof *solver->candidates);
    solver->candidates = NULL;
    solver->ncandidates = solver->candidates_cap = 0;
    free(solver->found);
    solver->found = NULL;
    solver->found_cap = 0;
    free_large(
        solver->candidate_bases,
        (size_t)solver->candidate_bases_cap * sizeof *solver->candidate_bases
    );
    solver->candidate_bases = NULL;
    solver->candidate_bases_cap = 0;
    free(solver->opaque_values);
    solver->opaque_values = NULL;
    solver->nopaque_values = solver->opaque_values_cap = 0;
    free(solver->interpolated);
    solver->interpolated = NULL;
    solver->ninterpolated = solver->interpolated_cap = 0;
    free(solver->tests);
    solver->tests = NULL;
    solver->ntests = solver->tests_cap = 0;
    chains_free(&solver->type_declarations);
    free_decisions(solver);
}


/* Every result of the solution kept in bind->out, in this order: solved calls, decisions
   (MSF_SEMA_DECISIONS), called functions' thrown types, expression types, declarations', opaque
   types', wrappers, tests, literals, and conversions last (their checks read the types kept
   before them and change none). Frees transient solver buffers before allocating `out->expr_tys`
   so peak memory does not stack both at once. Stops at the first that runs out of memory: false. */
static bool keep_results(Solver *solver) {
    Bind *bind = solver->bind;
    if (!export_solved_calls(solver)) {
        return false;
    }
    if (!keep_decisions(solver)) {
        return false;
    }
    free_solver_pre_export(solver, !bind->decisions);
    if (!keep_thrown_types(solver)) {
        return false;
    }
    node_opt_free(&solver->thrown_of);

    if (!allocate_expression_types(solver) || !keep_expression_types(solver)) {
        return false;
    }
    if (!bind->decisions) {
        free_large(solver->of_node, (bind->tree->nnodes + 1) * sizeof *solver->of_node);
        solver->of_node = NULL;
    }
    return keep_decl_types(solver) && keep_opaques(solver) && keep_wrappers(solver) &&
           keep_tests(solver) && keep_literals(solver) && keep_conversions(solver);
}


/* ── The file ──────────────────────────────────────────────────────────── */

/* Everything the Solver holds. An array added to Solver is freed here too. */
static void solver_free(Solver *solver) {
    assert(!solver->active_trial);
    size_t nnodes = solver->bind->tree->nnodes;
    size_t ndecls = solver->bind->out->ndecls;
    free_large(solver->undo_log, (size_t)solver->undo_cap * sizeof *solver->undo_log);
    free(solver->undo_constraints);
    free(solver->callee);
    free_large(solver->types, (size_t)solver->types_cap * sizeof *solver->types);
    free_large(solver->vars, (size_t)solver->vars_cap * sizeof *solver->vars);
    free_large(solver->pool, (size_t)solver->pool_cap * sizeof *solver->pool);
    free_large(
        solver->fn_param_flags, (size_t)solver->fn_param_flags_cap * sizeof *solver->fn_param_flags
    );
    free_large(solver->constraints, (size_t)solver->constraints_cap * sizeof *solver->constraints);
    free_large(
        solver->convert_wholes, (size_t)solver->convert_wholes_cap * sizeof *solver->convert_wholes
    );
    free_large(solver->call_args, (size_t)solver->call_args_cap * sizeof *solver->call_args);
    free_large(solver->candidates, (size_t)solver->candidates_cap * sizeof *solver->candidates);
    free(solver->found);
    free_large(
        solver->candidate_bases,
        (size_t)solver->candidate_bases_cap * sizeof *solver->candidate_bases
    );
    solver->vars = NULL;
    solver->nvars = solver->vars_cap = 0;

    free_large(solver->components, (size_t)solver->ncomponents * sizeof *solver->components);
    free(solver->comp_constraints);
    free(solver->comp_needs);
    free_large(
        solver->current_constraints,
        (size_t)solver->current_constraints_cap * sizeof *solver->current_constraints
    );

    free(solver->casts);
    free_large(solver->of_node, (nnodes + 1) * sizeof *solver->of_node);
    free_large(solver->of_decl, (ndecls + 1) * sizeof *solver->of_decl);
    free_large(solver->recorded, (nnodes + 1) * sizeof *solver->recorded);
    free_large(solver->names_type, (nnodes + 1) * sizeof *solver->names_type);
    node_opt_free(&solver->closure_t);
    node_opt_free(&solver->thrown_of);
    node_opt_free(&solver->dynamic_target);
    free_large(solver->decl_first, (ndecls + 1) * sizeof *solver->decl_first);
    free_large(solver->decl_end, (ndecls + 1) * sizeof *solver->decl_end);
    free(solver->pending_marks);
    free(solver->opaque_values);
    free(solver->built_closures);
    free(solver->interpolated);
    free(solver->tests);
    chains_free(&solver->type_declarations);
    free_decisions(solver);
}


/* Types the file's expressions with the bound file `bind` (its tree, rules and results) and its
   declarations by scope and name (`chains`): the constraints made, solved, reported, and the
   results kept in bind->out (see the file's header). False when memory ran out, the solver's or
   the results'. */
bool solve_types(Bind *bind, const Chains *chains) {
    Solver solver = {
        .bind = bind,
        .chains = chains,
        .head_kind = -1,
        .current = NONE,
        .trace_choice = getenv("MSF_SOLVE_DBG") != NULL
    };
    size_t count = bind->tree->nnodes;
    solver.of_node = new_zeroed_array(count + 1, sizeof *solver.of_node);
    solver.of_decl = new_zeroed_array(bind->out->ndecls + 1, sizeof *solver.of_decl);
    solver.recorded = new_zeroed_array(count + 1, sizeof *solver.recorded);
    solver.names_type = new_zeroed_array(count + 1, sizeof *solver.names_type);
    solver.decl_first = new_zeroed_array(bind->out->ndecls + 1, sizeof *solver.decl_first);
    solver.decl_end = new_zeroed_array(bind->out->ndecls + 1, sizeof *solver.decl_end);
    bool ok = solver.of_node && solver.of_decl && solver.recorded && solver.names_type &&
              solver.decl_first && solver.decl_end;

    if (ok) {
        solver.error_type = make_type(&solver, TYPE_ERROR, 0, NULL, 0);
        read_rules(&solver);
        generate(&solver);
        if (!solver.out_of_memory && !bind->out->out_of_memory) {
            solve_all(&solver);
        }
        if (!solver.out_of_memory && !bind->out->out_of_memory) {
            report_uninferred(&solver);
            report_succeeding(&solver);
            report_same_types(&solver);
            report_generic_conflicts(&solver);
            report_pack_shapes(&solver);
            report_opaque_differs(&solver);
            report_conversion_warnings(&solver);
            report_call_constraints(&solver);
            report_needs(&solver);
            ok = keep_results(&solver);
        }
    }

    solver_free(&solver);
    return ok && !solver.out_of_memory && !bind->out->out_of_memory;
}


/* The type the function a called name chose throws (none: not known, or it throws none). */
MsfSemaTy thrown_ty(const Bind *bind, uint32_t id) {
    const MsfSemaResult *out = bind->out;
    size_t low = 0;
    size_t high = out->nthrown_tys;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (out->thrown_tys[mid].node < id) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    if (low < out->nthrown_tys && out->thrown_tys[low].node == id) {
        return out->thrown_tys[low].type;
    }
    return ty_none();
}


/* The one type the solver found for an expression node (none: not known). */
MsfSemaTy solved_ty(const Bind *bind, uint32_t id) {
    const MsfSemaResult *out = bind->out;
    return out->expr_tys && id < out->nexpr_tys ? out->expr_tys[id] : ty_none();
}
