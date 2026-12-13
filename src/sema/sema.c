/*
 * sema.c
 *
 * msf_sema_declare, msf_sema_bind, msf_sema_bind_branched, msf_sema_free:
 * a scope, type, and semantic check table set run over a parsed syntax tree.
 *
 * This file only orchestrates. Each step belongs to another file (see internal.h).
 *
 * Pass 1 (run_declare_pass — msf_sema_declare, and the first stage of msf_sema_bind):
 *   1. Walk the syntax tree to open scopes and collect declarations, types, extensions,
 *      type aliases, and raw references (bind/walk.c).
 *   2. Mark pass-1 syntactic facts, type parameters, declaration summaries, `where`
 *      conditions, signatures, implicit twins, and `same` pattern bindings
 *      (facts/mark.c, types/summary.c, bind/walk.c).
 *
 * Pass 2 (run_bind_pass — msf_sema_bind and msf_sema_bind_branched):
 *   1. Chain file declarations and open the sealed module universe, then refresh inherited
 *      facts, extension parameters, and primary associated-type equations (bind/lookup.c,
 *      facts/mark.c, types/summary.c).
 *   2. Resolve walked references across scopes, extensions, inherited types, and imported
 *      modules, then run pre-solver checks (bind/lookup.c, facts/).
 *   3. Solve expression types, overload choices, and implicit conversions (solve/solve.c),
 *      then invalidate solver-dependent late facts (facts/mark.c).
 *   4. Run post-solver conformance, initializer, override, closure, cycle, and effect
 *      checks (facts/), record unknowns, and materialize public handles and decision
 *      records (query/handles.c, facts/captures.c, facts/writes.c).
 *
 * A run stops early when:
 *   - memory runs out (MsfSemaResult.out_of_memory),
 *   - the syntax tree nests deeper than MSF_SEMA_MAX_DEPTH (MsfSemaResult.too_deep), or
 *   - an unsealed module is passed to msf_sema_bind.
 */

#include "internal.h"


/* ============================================================
 * TREE GUARDS AND BIND LIFECYCLE
 * ============================================================ */

/*
 * Checks iteratively whether the tree nests past MSF_SEMA_MAX_DEPTH.
 *
 * Folded operator chains can nest deeper than the parser's rule recursion depth, while
 * the tree walk and structural type readers recurse one C frame per tree level.
 */
static bool tree_is_too_deep(const MsfParserResult *tree) {
    if (tree->root < 0 || (uint32_t)tree->root >= tree->nnodes) {
        return false;
    }

    SemaWalkFrame stack[MSF_SEMA_MAX_DEPTH + 2];
    size_t depth = 0;
    stack[depth++] = (SemaWalkFrame){ .node = (uint32_t)tree->root, .next_child = 0, .flag = false };

    while (depth > 0) {
        if (depth > MSF_SEMA_MAX_DEPTH) {
            return true;
        }
        SemaWalkFrame *frame = &stack[depth - 1];
        const MsfParserNode *current = &tree->nodes[frame->node];
        if (current->kind == MSF_PARSER_LEAF || frame->next_child >= current->nkids) {
            depth--;
            continue;
        }
        uint32_t child_id = tree->kids[current->kids + frame->next_child++];
        stack[depth++] = (SemaWalkFrame){ .node = child_id, .next_child = 0, .flag = false };
    }
    return false;
}


/* Allocates per-node parent links (UINT32_MAX at root), walk marks, and opened-scope slots. */
static bool init_tree_nodes(Bind *bind) {
    const MsfParserResult *tree = bind->tree;

    bind->parent = malloc(tree->nnodes * sizeof *bind->parent);
    bind->marks = calloc(tree->nnodes, 1);
    bind->opened = malloc(tree->nnodes * sizeof *bind->opened);
    if (bind->parent == NULL || bind->marks == NULL || bind->opened == NULL) {
        return false;
    }
    if (bind->rules->nvocab > 0) {
        uint32_t *vocab_buf = calloc(2 * (size_t)bind->rules->nvocab, sizeof *vocab_buf);
        if (vocab_buf == NULL) {
            return false;
        }
        bind->vocab_names = vocab_buf;
        bind->vocab_missing_at = vocab_buf + bind->rules->nvocab;
    }

    msf_parser_parents(tree, bind->parent);

    for (size_t i = 0; i < tree->nnodes; i++) {
        bind->opened[i] = -1;
    }

    /*
     * When the caller did not pre-evaluate/prune conditional compilation (direct msf_sema_bind /
     * msf_sema_declare API), evaluate `#if` conditions here so inactive branches (`#if false`, etc.)
     * are marked DROPPED and excluded uniformly by Pass 1, solver, and facts.
     */
    if (bind->rules->conditional.node >= 0 && tree->root >= 0 &&
        bind->branches == NULL && bind->nbranches == 0) {
        MsfSemaConditions given = {
            .target = bind->target,
            .complete = false
        };
        if (!msf_sema_conditions(bind->rules, bind->src, bind->tokens, tree,
                                 &given, &bind->owned_compiled)) {
            msf_sema_compiled_free(&bind->owned_compiled);
            return false;
        }
        bind->has_owned_compiled = true;
        bind->branches = bind->owned_compiled.branches;
        bind->nbranches = bind->owned_compiled.nbranches;
        for (size_t i = 0; i < tree->nnodes; i++) {
            if (bind->owned_compiled.dropped[i]) {
                bind->marks[i] |= DROPPED;
            }
        }
    }

    return true;
}


/* Frees all working storage owned by Bind, leaving only MsfSemaResult allocations alive. */
static void free_bind(Bind *bind) {
    size_t nnodes = bind->tree != NULL ? bind->tree->nnodes : 0;
    generic_env_cache_free(&bind->generic_envs);
    free_large(bind->solved_calls, (size_t)bind->nsolved_calls * sizeof *bind->solved_calls);
    free_large(
        bind->solved_call_args, (size_t)bind->nsolved_call_args * sizeof *bind->solved_call_args
    );
    chains_free(&bind->calls_by_node);
    free(bind->reqs);
    chains_free(&bind->reqs_by_scope);
    free_large(bind->parent, nnodes * sizeof *bind->parent);
    free_large(bind->marks, nnodes * sizeof *bind->marks);
    free(bind->opened);
    free_large(bind->node_fact_slots, nnodes * sizeof *bind->node_fact_slots);
    free_large(bind->node_facts, bind->node_facts_cap * sizeof *bind->node_facts);
    free_large(bind->node_known, bind->node_facts_cap * sizeof *bind->node_known);
    free_large(bind->holds, nnodes * sizeof *bind->holds);
    free(bind->closure_places);
    free(bind->scope_kept.v);
    free(bind->type_kept.v);
    free(bind->unnamed_params.v);
    free(bind->opaque_params.v);
    free(bind->inherit_qualified.v);
    free(bind->inherit_node.v);
    free(bind->same_kept.v);
    free(bind->local_type_ids.v);
    free(bind->chains.v);
    free(bind->typing.v);
    free(bind->operators.v);
    free(bind->place_from.v);
    free(bind->conformances.v);
    free(bind->witnesses.v);
    free(bind->bindings.v);
    free(bind->captures.v);
    free(bind->vocab_names);
    free_large(bind->leaf_at_token, bind->leaf_at_token_count * sizeof *bind->leaf_at_token);
    free(bind->writes_cache);
    free(bind->claims_cache);
    if (bind->has_owned_compiled) {
        msf_sema_compiled_free(&bind->owned_compiled);
    }
}


/* ============================================================
 * DIAGNOSTIC ORDERING AND FILTERING
 * ============================================================ */

/* Stable merge sort of diagnostics by token index, preserving emission order at equal tokens. */
static void sort_diagnostics(MsfSemaDiag *diags, size_t count, MsfSemaDiag *scratch) {
    if (count < 2) {
        return;
    }

    size_t mid = count / 2;
    sort_diagnostics(diags, mid, scratch);
    sort_diagnostics(diags + mid, count - mid, scratch);

    size_t left = 0;
    size_t right = mid;
    size_t out_index = 0;

    while (left < mid && right < count) {
        if (diags[right].token < diags[left].token) {
            scratch[out_index++] = diags[right++];
        } else {
            scratch[out_index++] = diags[left++];
        }
    }
    while (left < mid) {
        scratch[out_index++] = diags[left++];
    }
    while (right < count) {
        scratch[out_index++] = diags[right++];
    }

    memcpy(diags, scratch, count * sizeof *diags);
}


/*
 * Moves `inner` diagnostics (MsfSemaDiagDef.inner) ahead of `outer` diagnostics emitted on the
 * same source line at earlier tokens (for example, `\.method` ahead of an enclosing key-path
 * conversion mismatch).
 */
static void move_inner_diagnostics_first(const Bind *bind, MsfSemaDiag *diags, size_t count) {
    for (size_t i = 1; i < count; i++) {
        if (!bind->rules->diags[diags[i].diag].inner) {
            continue;
        }

        MsfSemaDiag inner = diags[i];
        size_t target = i;

        while (target > 0 &&
               bind->rules->diags[diags[target - 1].diag].outer &&
               bind->tokens[diags[target - 1].token].line == bind->tokens[inner.token].line) {
            diags[target] = diags[target - 1];
            target--;
        }
        diags[target] = inner;
    }
}


static bool order_diagnostics(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (out->ndiags == 0) {
        return true;
    }

    MsfSemaDiag *scratch = malloc(out->ndiags * sizeof *scratch);
    if (scratch == NULL) {
        out->out_of_memory = true;
        return false;
    }

    sort_diagnostics(out->diags, out->ndiags, scratch);
    move_inner_diagnostics_first(bind, out->diags, out->ndiags);
    free(scratch);
    return true;
}


/*
 * Drops `sil`-stage diagnostics whenever the file already has a parse or semantic error,
 * matching compilers that only run dataflow/SIL passes after type-checking succeeds.
 */
static void drop_sil_diagnostics(
    const MsfSemaTables *rules,
    const MsfParserTables *syntax,
    const MsfParserResult *tree,
    MsfSemaResult *out
) {
    bool has_prior_error = false;

    for (size_t i = 0; i < tree->ndiags && !has_prior_error; i++) {
        has_prior_error = !syntax->diags[tree->diags[i].diag].warning;
    }
    for (size_t i = 0; i < out->ndiags && !has_prior_error; i++) {
        const MsfSemaDiagDef *def = &rules->diags[out->diags[i].diag];
        has_prior_error = !def->warning && !def->sil;
    }
    if (!has_prior_error) {
        return;
    }

    size_t kept = 0;
    for (size_t i = 0; i < out->ndiags; i++) {
        if (!rules->diags[out->diags[i].diag].sil) {
            out->diags[kept++] = out->diags[i];
        }
    }
    out->ndiags = kept;
}


/* ============================================================
 * PASS 1: DECLARATIONS AND SUMMARIES
 * ============================================================ */

static bool run_declare_pass(Bind *bind) {
    if (!init_tree_nodes(bind)) {
        bind->out->out_of_memory = true;
        return false;
    }

    if (!walk_tree(bind)) {
        return false;
    }

    /* Facts and type parameters run before summaries because signature and case summaries read them. */
    if (!mark_facts(bind) || !type_parameters(bind)) {
        return false;
    }

    summarize(bind);

    if (!type_conditions(bind) || !decl_conditions(bind) ||
        !read_signatures(bind) || !add_twins(bind)) {
        return false;
    }

    return check_same_rules(bind) && order_diagnostics(bind);
}


/* ============================================================
 * PASS 2: LOOKUPS, SOLVER, CHECKS, AND KEPT RECORDS
 * ============================================================ */

static void detect_testable_import(Bind *bind) {
    MsfSemaFactId unless_fact = bind->rules->moduleonly_unless;
    if (unless_fact < 0 || bind->node_fact_slots == NULL) {
        return;
    }

    MsfSemaFacts ask = msf_sema_fact((unsigned)unless_fact);
    for (uint32_t id = 0; id < bind->tree->nnodes && !bind->testable; id++) {
        if (node_is_dropped(bind, id)) {
            continue;
        }
        if (node(bind, id)->kind != MSF_PARSER_LEAF &&
            msf_sema_facts_has(facts_of_node(bind, id, ask), unless_fact)) {
            bind->testable = true;
        }
    }
}


static bool resolve_walked_references(Bind *bind, const Chains *decl_chains) {
    MsfSemaResult *out = bind->out;

    for (size_t i = 0; i < out->nrefs; i++) {
        if (!look_up_ref(bind, decl_chains, &out->refs[i])) {
            return false;
        }
    }

    for (size_t i = 0; i < out->nrefs; i++) {
        MsfSemaRef *ref = &out->refs[i];
        bool is_unbound_word = ref->count == 0 && !ref->element && ref->name != MSF_SEMA_NO_NAME;
        ref->builtin = is_unbound_word && spelled_name(bind, ref->name, bind->rules->tops);
    }

    return true;
}


static bool run_type_solver(Bind *bind, const Chains *decl_chains) {
    const MsfSemaResult *out = bind->out;

    bind->nbase_refs = out->nrefs;
    bind->decl_memo = new_zeroed_array(out->ndecls, sizeof *bind->decl_memo);

    bool ok = bind->decl_memo != NULL && solve_types(bind, decl_chains);
    if (ok) {
        forget_solver_facts(bind);
    }

    return ok && !out->out_of_memory;
}


static void record_reference_unknowns(const Bind *bind) {
    MsfSemaResult *out = bind->out;

    for (size_t i = 0; i < out->nrefs; i++) {
        const MsfSemaRef *ref = &out->refs[i];
        bool has_outside_target = false;

        for (uint32_t k = 0; k < ref->count && !has_outside_target; k++) {
            has_outside_target = out->targets[ref->first + k] == MSF_SEMA_OUTSIDE;
        }

        if (has_outside_target) {
            note_unknown(out, MSF_SEMA_UNKNOWN_OUTSIDE, ref->token, ref->name);
        } else if (ref->guess) {
            note_unknown(out, MSF_SEMA_UNKNOWN_GUESS, ref->token, ref->name);
        }
    }
}


static bool run_bind_pass(Bind *bind) {
    MsfSemaResult *out = bind->out;

    detect_testable_import(bind);
    qsort(out->refs, out->nrefs, sizeof *out->refs, by_token);

    Chains decl_chains = { 0 };
    bool ok = chain_decls(out, &decl_chains) && universe_init(bind);

    if (ok) {
        refresh_inherited_facts(bind);
        refresh_extension_params(bind, &decl_chains);
        collect_primary_equates(bind);
    }

    if (ok && bind->rules->circular >= 0) {
        bind->circular = new_zeroed_array(out->ndecls, sizeof *bind->circular);
        ok = bind->circular != NULL;
    }

    ok = ok && resolve_walked_references(bind, &decl_chains);

    /* Pre-solver checks run before member and operator references discovered by solve_types join. */
    ok = ok &&
         check_unfound(bind) &&
         check_redeclares(bind) &&
         check_inherits(bind) &&
         check_again(bind);

    bind->decl_chains = &decl_chains;

    ok = ok &&
         run_type_solver(bind, &decl_chains) &&
         check_conformances(bind) &&
         check_suppressions(bind) &&
         check_initializers(bind) &&
         check_init_calls(bind) &&
         check_member_overrides(bind) &&
         record_overrides(bind) &&
         check_closures_and_effects(bind) &&
         check_circular(bind) &&
         check_effects(bind);

    /* Drop the pre-sort token->ref cache before re-sorting all references by source order. */
    free(bind->last_ref_at);
    bind->last_ref_at = NULL;
    bind->nlast_ref_at = 0;
    bind->nrefs_indexed = 0;
    free(bind->writes_cache);
    bind->writes_cache = NULL;
    bind->nwrites_cache = 0;
    bind->writes_cached = false;
    free(bind->claims_cache);
    bind->claims_cache = NULL;
    bind->claims_cache_nrefs = 0;
    free_large(bind->leaf_at_token, bind->leaf_at_token_count * sizeof *bind->leaf_at_token);
    bind->leaf_at_token = NULL;
    bind->leaf_at_token_count = 0;

    if (ok) {
        qsort(out->refs, out->nrefs, sizeof *out->refs, by_token);
        record_reference_unknowns(bind);
    } else {
        out->out_of_memory = true;
    }

    ok = ok &&
         keep_handles(bind) &&
         keep_type_decls(bind) &&
         keep_scopes(bind) &&
         keep_captures(bind) &&
         keep_accesses(bind);

    if (ok && bind->names != NULL && bind->names->out_of_memory) {
        out->out_of_memory = true;
        ok = false;
    }
    if (!ok) {
        out->out_of_memory = true;
    }

    bind->decl_chains = NULL;
    free(bind->circular);
    bind->circular = NULL;
    free(bind->decl_memo);
    bind->decl_memo = NULL;
    chains_free(&decl_chains);
    universe_free(bind);

    return ok;
}


/* ============================================================
 * PUBLIC ENTRY POINTS
 * ============================================================ */

static bool copy_imported_modules(
    const MsfModule *const *outside,
    const uint8_t *outside_flags,
    size_t noutside,
    MsfSemaResult *out
) {
    if (noutside == 0) {
        return true;
    }

    out->imported = malloc(noutside * sizeof *out->imported);
    if (out->imported == NULL) {
        out->out_of_memory = true;
        return false;
    }
    memcpy(out->imported, outside, noutside * sizeof *out->imported);

    if (outside_flags != NULL) {
        out->imported_flags = malloc(noutside * sizeof *out->imported_flags);
        if (out->imported_flags == NULL) {
            free(out->imported);
            out->imported = NULL;
            out->out_of_memory = true;
            return false;
        }
        memcpy(out->imported_flags, outside_flags, noutside * sizeof *out->imported_flags);
    }

    out->nimported = noutside;
    return true;
}


static bool modules_are_sealed(
    const MsfModule *module,
    const MsfModule *const *outside,
    size_t noutside
) {
    if (module == NULL) {
        return true;
    }
    if (!module->sealed) {
        return false;
    }

    for (size_t i = 0; i < noutside; i++) {
        if (!outside[i]->sealed) {
            return false;
        }
    }
    return true;
}


static bool run_sema(
    const MsfSemaTables *rules,
    const MsfParserTables *syntax,
    const uint8_t *source,
    const MsfLexerToken *tokens,
    const MsfParserResult *tree,
    MsfNames *names,
    const MsfModule *module,
    uint32_t file,
    const MsfModule *const *outside,
    const uint8_t *outside_flags,
    size_t noutside,
    unsigned known_flags,
    const MsfSemaTarget *target,
    const MsfSemaBranch *branches,
    size_t nbranches,
    const char *const *spelled_modules,
    size_t nspelled_modules,
    bool run_lookups,
    MsfSemaResult *out
) {
    memset(out, 0, sizeof *out);
    out->module = module;
    out->file = file;
    out->names = names;

    bool has_closed_imports = (known_flags & MSF_SEMA_KNOWN_IMPORTS) != 0 && module != NULL;
    bool has_closed_members = has_closed_imports && (known_flags & MSF_SEMA_KNOWN_MEMBERS) != 0;
    out->members_closed = has_closed_members;

    if (tree->root < 0) {
        return true;
    }
    if (!modules_are_sealed(module, outside, noutside)) {
        return false;
    }
    if (tree_is_too_deep(tree)) {
        out->too_deep = true;
        return false;
    }
    if (module != NULL && !copy_imported_modules(outside, outside_flags, noutside, out)) {
        return false;
    }

    Bind bind = {
        .rules = rules,
        .syntax = syntax,
        .src = source,
        .tokens = tokens,
        .tree = tree,
        .names = names,
        .out = out,
        .module = module,
        .file = file,
        .outside = module != NULL ? outside : NULL,
        .noutside = module != NULL ? noutside : 0,
        .outside_flags = module != NULL ? outside_flags : NULL,
        .spelled_modules = spelled_modules,
        .nspelled_modules = nspelled_modules,
        .closed = has_closed_imports,
        .members_closed = has_closed_members,
        .one_source = (known_flags & MSF_SEMA_ONE_SOURCE) != 0,
        .expr_types = (known_flags & (MSF_SEMA_EXPR_TYPES | MSF_SEMA_DECISIONS)) != 0,
        .decisions = (known_flags & MSF_SEMA_DECISIONS) != 0,
        .modules_known = (known_flags & MSF_SEMA_KNOWN_MODULES) != 0,
        .script = (known_flags & MSF_SEMA_SCRIPT) != 0,
        .strict = (known_flags & MSF_SEMA_STRICT) != 0,
        .enforced = (known_flags & MSF_SEMA_ENFORCED) != 0,
        .target = target,
        .branches = branches,
        .nbranches = nbranches
    };

    bool ok = run_declare_pass(&bind) && (!run_lookups || run_bind_pass(&bind));
    if (names != NULL && names->out_of_memory) {
        out->out_of_memory = true;
        ok = false;
    }

    if (ok) {
        if (order_diagnostics(&bind)) {
            ok = drop_body_warnings(&bind);
            drop_sil_diagnostics(rules, syntax, tree, out);
        } else {
            ok = false;
        }
    }

    free_bind(&bind);
    return ok && !out->out_of_memory;
}


bool msf_sema_bind_branched(
    const MsfSemaTables *rules,
    const MsfParserTables *syntax,
    const uint8_t *src,
    const MsfLexerToken *tokens,
    const MsfParserResult *tree,
    MsfNames *names,
    const MsfModule *module,
    uint32_t file,
    const MsfModule *const *outside,
    const uint8_t *outside_flags,
    size_t noutside,
    unsigned known,
    const MsfSemaTarget *target,
    const MsfSemaBranch *branches,
    size_t nbranches,
    MsfSemaResult *out
) {
    return run_sema(
        rules,
        syntax,
        src,
        tokens,
        tree,
        names,
        module,
        file,
        outside,
        outside_flags,
        noutside,
        known,
        target,
        branches,
        nbranches,
        NULL,
        0,
        true,
        out
    );
}


bool msf_sema_bind(
    const MsfSemaTables *rules,
    const MsfParserTables *syntax,
    const uint8_t *src,
    const MsfLexerToken *tokens,
    const MsfParserResult *tree,
    MsfNames *names,
    const MsfModule *module,
    uint32_t file,
    const MsfModule *const *outside,
    const uint8_t *outside_flags,
    size_t noutside,
    unsigned known,
    const MsfSemaTarget *target,
    MsfSemaResult *out
) {
    return run_sema(
        rules,
        syntax,
        src,
        tokens,
        tree,
        names,
        module,
        file,
        outside,
        outside_flags,
        noutside,
        known,
        target,
        NULL,
        0,
        NULL,
        0,
        true,
        out
    );
}


bool msf_sema_declare(
    const MsfSemaTables *rules,
    const MsfParserTables *syntax,
    const uint8_t *src,
    const MsfLexerToken *tokens,
    const MsfParserResult *tree,
    MsfNames *names,
    const MsfSemaTarget *target,
    const char *const *spelled,
    size_t nspelled,
    MsfSemaResult *out
) {
    return run_sema(
        rules,
        syntax,
        src,
        tokens,
        tree,
        names,
        NULL,
        0,
        NULL,
        NULL,
        0,
        0,
        target,
        NULL,
        0,
        spelled,
        nspelled,
        false,
        out
    );
}


void msf_sema_free(MsfSemaResult *result) {
    free_large(result->scopes, result->scopes_cap * sizeof *result->scopes);
    free_large(result->decls, result->decls_cap * sizeof *result->decls);
    free_large(result->refs, result->refs_cap * sizeof *result->refs);
    free_large(result->targets, result->targets_cap * sizeof *result->targets);
    free(result->places);
    free_large(result->types, result->types_cap * sizeof *result->types);
    free(result->inherits);
    free(result->aliases);
    free(result->conditions);
    free(result->diags);
    free(result->akas);
    free_large(result->tyargs, result->tyargs_cap * sizeof *result->tyargs);
    free_large(result->params, result->params_cap * sizeof *result->params);
    free_large(result->sigs, result->sigs_cap * sizeof *result->sigs);
    free(result->unknowns);
    free(result->equates);
    free_large(result->expr_tys, (result->nexpr_tys + 1) * sizeof *result->expr_tys);
    free(result->thrown_tys);
    free_large(result->expr_from, (result->nexpr_tys + 1) * sizeof *result->expr_from);
    free(result->place_decls);
    free(result->imported);
    free(result->imported_flags);
    free(result->assoc_defaults);
    free(result->own_tops.decls);
    free(result->own_members.decls);
    free(result->type_decls);
    free(result->param_decls);
    free(result->node_scopes);
    free(result->decisions);
    free(result->substitutions);
    free(result->arguments);
    free(result->call_params);
    free(result->conversions);
    free(result->conversion_sources);
    free(result->decl_tys);
    free(result->hidden_by);
    free(result->decl_hidden_by);
    free(result->conformances);
    free(result->witnesses);
    free(result->assoc_bindings);
    free(result->captures);
    free(result->accesses);
    free(result->access_steps);
    free(result->literals);
    free(result->string_parts);
    free(result->literal_text);
    free(result->overrides);
    free(result->opaques);
    free(result->wrappers);
    free(result->tests);
    memset(result, 0, sizeof *result);
}
