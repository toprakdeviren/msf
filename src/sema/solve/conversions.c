/*
 * conversions.c
 *
 * Solver-owned conversion recording and pure post-solve materialization (MSF_SEMA_DECISIONS:
 * sema.h MsfSemaConversion).
 *
 * Ownership contract:
 *   - During solving, step.c and decisions.c call `record_applied_conversion` and
 *     `record_base_conversion` at the exact moment a conversion or inherited-member base upcast
 *     commits. Committed steps (AppliedStep) and tuple-reorder permutations (applied_sources) are
 *     stored in Solver arrays that are rewound atomically by SolverTrial on discard.
 *   - Failed (`converts == 0`), limit-hit (`CONVERTS_LIMIT` / `OUTCOME_LIMIT`), and abandoned
 *     trial conversions are never emitted into MsfSemaResult.conversions.
 *   - Once solving finishes, `keep_conversions` performs pure representation materialization:
 *     following final type-variable bindings, exporting MsfSemaTy, and interleaving committed
 *     base and value records in ascending AST node order. `keep_conversions` never re-runs
 *     `converts_to`, `pointer_converts`, `implicitly_unwraps`, `alike`, `alias_of`,
 *     `tuple_reorder`, or `member_class`.
 */

#include "internal.h"


/*
 * The trace limit that keeps every line converts_to takes: past this depth it answers CONVERTS_LIMIT
 * without reading the lines (unify.c), so no line is deeper. A limit of 0 keeps the top line only.
 */
enum { KEEP_EVERY_DEPTH = 12 };

/*
 * Room for the last record of each depth while a conversion's steps are materialized.
 */
enum { LINE_DEPTHS = 16 };
_Static_assert(KEEP_EVERY_DEPTH < LINE_DEPTHS - 1, "every kept line has a depth slot of its own");

/*
 * How deep the parts of a conversion are written under it (emit_records).
 */
enum { MAX_PART_DEPTH = 64 };


/* ── Solver-time notes ─────────────────────────────────────────────────── */

void note_conversion_value(Solver *solver, uint32_t constraint, uint32_t node) {
    if (solver->bind->decisions && constraint != NONE && node != NONE) {
        PUSH(
            solver, solver->conversion_values, solver->nconversion_values, solver->conversion_values_cap,
            ((ConversionValue){ constraint, node })
        );
    }
}


void note_conversion_part(Solver *solver, uint32_t part, uint32_t whole, uint32_t index) {
    if (solver->bind->decisions && part != NONE) {
        PUSH(
            solver, solver->conversion_parts, solver->nconversion_parts, solver->conversion_parts_cap,
            ((ConversionPart){ part, whole, index })
        );
    }
}


/*
 * Pure post-solve identity check for two resolved thrown error types: compares only the
 * resolved SolverType structure (`kind`, `name`, `nargs`, and direct type arguments) without
 * re-invoking unification or conversion rules during materialization.
 */
static bool same_resolved_thrown(Solver *solver, uint32_t left, uint32_t right, int depth) {
    if (depth > 8) {
        return false;
    }
    left = follow_bindings(solver, left);
    right = follow_bindings(solver, right);
    if (left == right) {
        return true;
    }
    const SolverType *lt = &solver->types[left], *rt = &solver->types[right];
    if (lt->kind != rt->kind || lt->name != rt->name || lt->nargs != rt->nargs) {
        return false;
    }
    for (uint32_t i = 0; i < lt->nargs; i++) {
        if (!same_resolved_thrown(solver, type_arg(solver, left, i), type_arg(solver, right, i), depth + 1)) {
            return false;
        }
    }
    return true;
}


/*
 * Do two TYPE_FUNCTION types differ in effective effects, thrown error type, or parameter flags
 * (e.g. `() -> Void` converting to `() throws -> Void` or `@convention(c)`)?
 * Reads only resolved SolverType fields (no post-hoc conversion/unification decisions).
 */
static bool fn_effects_or_marks_differ(Solver *solver, uint32_t have, uint32_t want) {
    const SolverType *ht = &solver->types[have], *wt = &solver->types[want];
    if (ht->kind != TYPE_FUNCTION || wt->kind != TYPE_FUNCTION) {
        return false;
    }
    uint8_t have_eff = effective_fn_effects(solver, ht);
    uint8_t want_eff = effective_fn_effects(solver, wt);
    if (have_eff != want_eff) {
        return true;
    }
    bool have_throws = opt_has(ht->as.fn.thrown) && !is_bottom_type(solver, opt_get(ht->as.fn.thrown));
    bool want_throws = opt_has(wt->as.fn.thrown) && !is_bottom_type(solver, opt_get(wt->as.fn.thrown));
    if (have_throws != want_throws) {
        uint8_t throw_mask = solver->bind->rules->throwing_effects_mask;
        bool have_untyped = !have_throws && (have_eff & throw_mask);
        bool want_untyped = !want_throws && (want_eff & throw_mask);
        if (have_untyped && want_throws &&
            is_untyped_throw_error(
                solver, &solver->types[follow_bindings(solver, opt_get(wt->as.fn.thrown))]
            )) {
            /* `() throws -> T` and `() throws(any Error) -> T` are equivalent. */
        } else if (want_untyped && have_throws &&
                   is_untyped_throw_error(
                       solver, &solver->types[follow_bindings(solver, opt_get(ht->as.fn.thrown))]
                   )) {
            /* `() throws(any Error) -> T` and `() throws -> T` are equivalent. */
        } else {
            return true;
        }
    } else if (have_throws && want_throws) {
        if (!same_resolved_thrown(solver, opt_get(ht->as.fn.thrown), opt_get(wt->as.fn.thrown), 0)) {
            return true;
        }
    }
    if (marks_differ(solver, ht, wt) || ht->as.fn.convention != wt->as.fn.convention) {
        return true;
    }
    /* An escaping function value (not a closure literal, which inherits escaping polarity from
       context) passed to a non-escaping parameter undergoes an escaping-to-noescape conversion. */
    if (!ht->as.fn.is_closure && !ht->as.fn.non_escaping && wt->as.fn.non_escaping) {
        return true;
    }
    return false;
}


/*
 * Captures the winning `when convert` line chain chosen by `converts_to` at solver commit time.
 * Only called inside `record_applied_conversion` / `record_base_conversion`, never post-solve.
 */
static int
capture_convert_lines(Solver *solver, uint32_t have, uint32_t want, int32_t rule, uint32_t deepest) {
    solver->tracing = true;
    solver->ntrace = 0;
    solver->trace_part = CONVERSION_WRAPPED;
    solver->trace_limit = deepest;

    int converts = converts_to(solver, have, want, rule, 0);

    solver->tracing = false;
    return converts;
}


static void push_applied_step(Solver *solver, AppliedStep step) {
    PUSH(solver, solver->applied_steps, solver->napplied_steps, solver->applied_steps_cap, step);
}


/*
 * Records a solver-committed conversion and its exact `AppliedStep` chain at step commit time.
 * Discards failed (`converts == 0`) or limit-hit (`CONVERTS_LIMIT`) conversions cleanly.
 */
void record_applied_conversion(Solver *solver, AppliedConversion applied) {
    if (!solver->bind->decisions || solver->out_of_memory || applied.constraint == NONE) {
        return;
    }

    uint32_t have = follow_bindings(solver, applied.have);
    uint32_t want = follow_bindings(solver, applied.want);
    if (have == NONE || want == NONE) {
        return;
    }

    if (applied.kind == APPLIED_CONV_LITERAL_TYPED && !applied.had_iuo) {
        return;
    }

    bool fn_diff = fn_effects_or_marks_differ(solver, have, want);
    if (!applied.had_iuo && !applied.decomposed && applied.kind != APPLIED_CONV_KEYPATH_FN &&
        applied.kind != APPLIED_CONV_POINTER) {
        MatchResult eq = alike_checked(solver, have, want, 0);
        if (eq == MATCH_LIMIT) {
            return;
        }
        if ((eq == MATCH_OK && !fn_diff) || alias_of(solver, want, have) ||
            alias_of(solver, have, want)) {
            return;
        }
    }

    uint32_t steps_start = solver->napplied_steps;
    uint32_t sources_start = solver->napplied_sources;
    uint32_t base_depth = 0;

    if (applied.had_iuo && type_is_implicit_opt(&solver->types[have])) {
        push_applied_step(
            solver,
            (AppliedStep){ .depth = 0,
                           .line = UINT32_MAX,
                           .part = CONVERSION_WRAPPED,
                           .have = have,
                           .want = want,
                           .by = MSF_SEMA_CONVERTED_BY_IUO,
                           .converts = 1 }
        );
        base_depth = 1;
        have = follow_bindings(solver, type_arg(solver, have, 0));
        fn_diff = fn_effects_or_marks_differ(solver, have, want);
        if (applied.kind == APPLIED_CONV_LITERAL_TYPED ||
            (alike_checked(solver, have, want, 0) == MATCH_OK && !fn_diff)) {
            goto commit;
        }
    }

    if (applied.kind == APPLIED_CONV_KEYPATH_FN) {
        push_applied_step(
            solver,
            (AppliedStep){ .depth = base_depth,
                           .line = UINT32_MAX,
                           .part = CONVERSION_WRAPPED,
                           .have = have,
                           .want = want,
                           .by = MSF_SEMA_CONVERTED_BY_KEYPATH,
                           .converts = 1 }
        );
        goto commit;
    }

    if (applied.kind == APPLIED_CONV_POINTER) {
        if (applied.pointer_fit == 0 || applied.pointer_fit == CONVERTS_LIMIT) {
            solver->napplied_steps = steps_start;
            solver->napplied_sources = sources_start;
            return;
        }
        uint32_t pointer_type = want;
        if (solver->types[want].kind == TYPE_OPTIONAL) {
            capture_convert_lines(solver, have, want, applied.rule, 0);
            if (solver->ntrace && solver->trace[0].says == MSF_SEMA_SAYS_UNWRAP) {
                push_applied_step(
                    solver,
                    (AppliedStep){ .depth = base_depth,
                                   .line = solver->trace[0].line,
                                   .part = CONVERSION_WRAPPED,
                                   .have = have,
                                   .want = want,
                                   .by = MSF_SEMA_CONVERTED_BY_LINE,
                                   .says = MSF_SEMA_SAYS_UNWRAP,
                                   .converts = applied.pointer_fit }
                );
                base_depth++;
                pointer_type = follow_bindings(solver, type_arg(solver, want, 0));
            }
        }
        push_applied_step(
            solver,
            (AppliedStep){ .depth = base_depth,
                           .line = UINT32_MAX,
                           .part = CONVERSION_WRAPPED,
                           .have = have,
                           .want = pointer_type,
                           .by = MSF_SEMA_CONVERTED_BY_POINTER,
                           .converts = applied.pointer_fit }
        );
        goto commit;
    }

    /* Committed rule-table conversion (RULES / UNWRAP_ALIKE / FUNCTION_PARTS / WHOLE_UNWRAP). */
    int converts = capture_convert_lines(
        solver, have, want, applied.rule, applied.decomposed ? 0 : KEEP_EVERY_DEPTH
    );
    if (converts == 0 || converts == CONVERTS_LIMIT || !solver->ntrace) {
        /* If IUO unwrap already succeeded above, keep only the IUO step; else record nothing. */
        if (base_depth == 0) {
            solver->napplied_steps = steps_start;
            solver->napplied_sources = sources_start;
            return;
        }
        goto commit;
    }

    for (uint32_t t = 0; t < solver->ntrace; t++) {
        const TracedConvertLine *line = &solver->trace[t];
        /* Avoid emitting a spurious `parts` step inside `unwrap` when the wrapped function types
           are completely identical (e.g. `(Double) -> String` -> `((Double) -> String)?`). */
        if (line->depth > 0 && line->says == MSF_SEMA_SAYS_PARTS &&
            alike_checked(solver, line->have, line->want, 0) == MATCH_OK &&
            !fn_effects_or_marks_differ(solver, line->have, line->want)) {
            continue;
        }

        uint32_t src_at = solver->napplied_sources;
        uint32_t nsrc = 0;
        if (line->says == MSF_SEMA_SAYS_REORDER &&
            (converts == 1 || (applied.decomposed && converts == -1))) {
            U32Buf order = { 0 };
            if (tuple_reorder(solver, line->have, line->want, &order)) {
                const uint32_t *items = u32_buf_cdata(&order);
                for (uint32_t i = 0; i < order.count; i++) {
                    PUSH(
                        solver, solver->applied_sources, solver->napplied_sources,
                        solver->applied_sources_cap, items[i]
                    );
                }
                nsrc = order.count;
            }
            u32_buf_free(&order);
        }

        int8_t step_converts =
            (int8_t)(line->depth == 0 || converts == 1
                         ? (line->says == MSF_SEMA_SAYS_REORDER && applied.decomposed && nsrc > 0 &&
                                    converts == -1
                                ? 1
                                : converts)
                         : -1);
        push_applied_step(
            solver,
            (AppliedStep){ .depth = base_depth + line->depth,
                           .line = line->line,
                           .part = line->depth ? line->part : CONVERSION_WRAPPED,
                           .have = line->have,
                           .want = line->want,
                           .by = MSF_SEMA_CONVERTED_BY_LINE,
                           .says = line->says,
                           .converts = step_converts,
                           .sources = src_at,
                           .nsources = nsrc }
        );
    }

commit:
    applied.steps_at = steps_start;
    applied.nsteps = solver->napplied_steps - steps_start;
    if (applied.nsteps > 0 && !solver->out_of_memory) {
        PUSH(
            solver, solver->applied_conversions, solver->napplied_conversions,
            solver->applied_conversions_cap, applied
        );
    }
}


/* ── Inherited-member base conversion helpers (solver-time) ────────────── */

static uint32_t base_first(Solver *solver, uint32_t member) {
    Bind *bind = solver->bind;
    uint32_t step_id = bind->parent[member];
    const MsfSemaStep *step = step_id == UINT32_MAX ? NULL : step_rule(bind, node(bind, step_id)->kind);
    uint32_t chain = step && step->how == MSF_SEMA_STEP_MEMBER ? bind->parent[step_id] : UINT32_MAX;
    return node(bind, chain != UINT32_MAX ? chain : member)->first;
}


static bool initializer_target(Bind *bind, uint32_t target) {
    uint32_t name = MSF_SEMA_NO_NAME;

    if (!msf_sema_is_place(target)) {
        name = bind->out->decls[target].name;
    } else {
        const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
        const MsfModule *module = bind->universe[from->module];
        if (from->from != FROM_MODULE) {
            name = msf_names_add_from(
                bind->names, &module->names, module_decl_at(module, from->from, from->index)->name
            );
        }
    }

    return name != MSF_SEMA_NO_NAME && init_name(bind, name);
}


uint32_t superclass_at_owner(
    Solver *solver, uint32_t have, uint32_t owner, uint32_t nparams
) {
    Bind *bind = solver->bind;
    uint32_t cur = have;
    for (int depth = 0; depth < 64 && cur != NONE && solver->types[cur].kind == TYPE_NOMINAL;
         depth++) {
        uint32_t cur_name = solver->types[cur].name;
        if (cur_name == owner) {
            return solver->types[cur].nargs == nparams ? cur : NONE;
        }
        uint32_t up = superclass_named(bind, cur_name);
        if (up == MSF_SEMA_NO_NAME) {
            break;
        }
        uint32_t written = superclass_written(bind, cur_name);
        if (written == UINT32_MAX) {
            cur = make_type(solver, TYPE_NOMINAL, up, NULL, 0);
            continue;
        }
        U32Buf cur_params = { 0 };
        uint32_t ncur = params_of(bind, cur_name, &cur_params);
        TypeParamMap map = { 0 };
        const uint32_t *cp_items = u32_buf_cdata(&cur_params);
        uint32_t cur_nargs = solver->types[cur].nargs;
        for (uint32_t p = 0; p < ncur && p < cur_nargs; p++) {
            type_param_map_add(solver, &map, cp_items[p], type_arg(solver, cur, p));
        }
        MsfSemaTy super_ty = type_node_ty(bind, solver->chains, written, 1);
        cur = instantiate_type(solver, super_ty, &map, 0);
        type_param_map_free(&map);
        u32_buf_free(&cur_params);
    }
    return NONE;
}


static uint32_t member_class(
    Solver *solver, uint32_t node, uint32_t target, const RawDecision *decision, uint32_t have
) {
    Bind *bind = solver->bind;
    uint32_t owner = target_owner_name(bind, target);

    if (owner == MSF_SEMA_NO_NAME || type_is_protocol(bind, owner)) {
        return NONE;
    }

    if (initializer_target(bind, target) || (decision && decision->initializer)) {
        return type_is_param_like(&solver->types[have])
                   ? around_type(solver, type_bound(solver, &solver->types[have]), node)
                   : have;
    }

    U32Buf params = { 0 }, args = { 0 };
    uint32_t nparams = params_of(bind, owner, &params);
    if (nparams && solver->types[have].kind == TYPE_NOMINAL && solver->types[have].name != owner) {
        uint32_t inherited = superclass_at_owner(solver, have, owner, nparams);
        if (inherited != NONE) {
            u32_buf_free(&params);
            return inherited;
        }
    }
    if (nparams && !u32_buf_reserve(&args, nparams, &solver->out_of_memory)) {
        u32_buf_free(&params);
        return solver->error_type;
    }
    const uint32_t *param_items = u32_buf_cdata(&params);
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t k = 0; k < nparams; k++) {
        arg_items[k] = NONE;
        for (uint32_t i = 0; decision && i < decision->nsubs && arg_items[k] == NONE; i++) {
            const RawSub *sub = &solver->raw_subs[decision->subs + i];
            if (!sub->own && sub->name == param_items[k]) {
                arg_items[k] = sub->type;
            }
        }
        if (arg_items[k] == NONE) {
            arg_items[k] = new_variable(solver);
        }
    }
    uint32_t made = make_type(solver, TYPE_NOMINAL, owner, arg_items, nparams);
    u32_buf_free(&params);
    u32_buf_free(&args);
    return made;
}


/*
 * Records a member's base upcast (`Sub -> Base`) at the exact solver moment a choice or bare
 * member reference commits (decisions.c), replacing post-solve `classify_base`.
 */
void record_base_conversion(
    Solver *solver, uint32_t node, uint32_t target, uint32_t base, const RawDecision *decision
) {
    if (!solver->bind->decisions || solver->out_of_memory) {
        return;
    }
    if (base == NONE || target == NONE || target == MSF_SEMA_OUTSIDE || node == NONE) {
        return;
    }

    uint32_t have = follow_bindings(solver, base);
    if (decision && decision->dynamic_self && solver->types[have].kind == TYPE_NOMINAL) {
        have = dynamic_self_parameter(solver, solver->types[have].name);
    }

    uint8_t kind = solver->types[have].kind;
    if (kind != TYPE_NOMINAL && !type_is_param_like(&solver->types[have])) {
        return;
    }

    uint32_t want = member_class(solver, node, target, decision, have);
    if (want == NONE || (kind == TYPE_NOMINAL && solver->types[have].name == solver->types[want].name)) {
        return;
    }

    int converts = capture_convert_lines(solver, have, want, -1, 0);
    if (converts == 0 || converts == CONVERTS_LIMIT || !solver->ntrace) {
        return;
    }

    const TracedConvertLine *line = &solver->trace[0];
    uint32_t steps_start = solver->napplied_steps;
    push_applied_step(
        solver,
        (AppliedStep){ .depth = 0,
                       .line = line->line,
                       .part = CONVERSION_WRAPPED,
                       .have = have,
                       .want = want,
                       .by = MSF_SEMA_CONVERTED_BY_LINE,
                       .says = line->says,
                       .converts = (int8_t)converts }
    );
    if (!solver->out_of_memory) {
        AppliedConversion applied = { .constraint = NONE,
                                      .node = node,
                                      .base = true,
                                      .have = have,
                                      .want = want,
                                      .rule = -1,
                                      .kind = APPLIED_CONV_RULES,
                                      .steps_at = steps_start,
                                      .nsteps = 1 };
        PUSH(
            solver, solver->applied_conversions, solver->napplied_conversions,
            solver->applied_conversions_cap, applied
        );
    }
}


/* ── Pure post-solve materialization (zero semantic re-decisions) ──────── */

typedef struct {
    MsfSemaConversion record;
    uint32_t parent;
} ClassifiedConversion;

typedef struct {
    ClassifiedConversion *v;
    uint32_t n, cap;
    bool out_of_memory;
    U32Buf sources;
} ClassifiedList;

typedef struct {
    uint32_t first, count;
} RecordRange;

typedef struct {
    uint32_t value_node, constraint;
} TopConversion;


static void add_classified(ClassifiedList *list, ClassifiedConversion classified) {
    PUSH(list, list->v, list->n, list->cap, classified);
}


static MsfSemaConversion
new_record(Solver *solver, uint32_t node, uint8_t by, uint32_t have, uint32_t want, int32_t rule) {
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);
    MsfSemaConversion record = {
        .node = node, .by = by, .line = UINT32_MAX, .rule = rule, .part = UINT32_MAX
    };
    bool have_exported = export_type(solver, have, &record.have, 0);
    bool want_exported = export_type(solver, want, &record.want, 0);

    if (!have_exported) {
        record.have = ty_none();
    }
    if (!want_exported) {
        record.want = ty_none();
    }

    record.known =
        have_exported && want_exported && fully_known(solver, have, 0) && fully_known(solver, want, 0);
    return record;
}


/*
 * Materializes a solver-committed AppliedConversion directly from its recorded AppliedStep slice.
 * Pure representation translation: never calls converts_to, pointer_converts, implicitly_unwraps,
 * alike, alias_of, or tuple_reorder.
 */
static void materialize_committed(
    Solver *solver,
    const AppliedConversion *applied,
    uint32_t node,
    ClassifiedList *records
) {
    if (!applied || !applied->nsteps) {
        return;
    }

    uint32_t first = records->n;
    uint32_t last_at[LINE_DEPTHS];
    for (uint32_t d = 0; d < LINE_DEPTHS; d++) {
        last_at[d] = 0;
    }

    for (uint32_t s = 0; s < applied->nsteps; s++) {
        const AppliedStep *step = &solver->applied_steps[applied->steps_at + s];
        uint32_t depth = step->depth < LINE_DEPTHS - 1 ? step->depth : LINE_DEPTHS - 1;
        uint32_t parent = depth ? last_at[depth - 1] : 0;
        int32_t step_rule = depth ? -1 : applied->rule;

        ClassifiedConversion entry = {
            new_record(solver, node, step->by, step->have, step->want, step_rule), parent
        };
        entry.record.line = step->line;
        entry.record.says = step->says;
        entry.record.part = depth ? step->part : UINT32_MAX;
        entry.record.converts = step->converts;
        if (step->nsources) {
            entry.record.sources = records->sources.count;
            entry.record.nsources = step->nsources;
            for (uint32_t i = 0; i < step->nsources; i++) {
                if (!u32_buf_push(
                        &records->sources, solver->applied_sources[step->sources + i],
                        &records->out_of_memory
                    )) {
                    break;
                }
            }
        }
        add_classified(records, entry);

        last_at[depth] = records->n - first;
        for (uint32_t deeper = depth + 1; deeper < LINE_DEPTHS; deeper++) {
            last_at[deeper] = 0;
        }
    }
}


static uint32_t
value_node(const Solver *solver, uint32_t constraint_index, const uint32_t *noted_value) {
    const Constraint *constraint = &solver->constraints[constraint_index];

    if (constraint->kind == CONSTRAINT_UNWRAP && opt_has(constraint->as.unwrap.value_node)) {
        return opt_get(constraint->as.unwrap.value_node);
    }
    return noted_value[constraint_index] ? noted_value[constraint_index] - 1 : constraint->node;
}


static void emit_records(
    Solver *solver,
    uint32_t constraint_index,
    uint32_t node,
    uint32_t parent,
    uint32_t part,
    const RecordRange *records_of,
    const ClassifiedList *classified,
    const uint32_t *first_part,
    const uint32_t *next_part,
    const ConversionPart *parts,
    MsfSemaResult *out,
    int depth
) {
    const RecordRange *own = &records_of[constraint_index];
    uint32_t base = (uint32_t)out->nconversions;

    for (uint32_t k = 0; k < own->count; k++) {
        ClassifiedConversion entry = classified->v[own->first + k];
        MsfSemaConversion record = entry.record;
        record.node = node;
        record.first = node != NONE && node < solver->bind->tree->nnodes
                           ? solver->bind->tree->nodes[node].first
                           : UINT32_MAX;
        if (entry.parent) {
            record.parent = base + entry.parent;
        } else {
            record.parent = parent;
            if (parent) {
                record.part = part;
            }
        }
        out->conversions[out->nconversions++] = record;
    }

    uint32_t whole = own->count ? base + 1 : parent;
    for (uint32_t p = first_part[constraint_index]; p != NONE && depth < MAX_PART_DEPTH;
         p = next_part[p]) {
        emit_records(
            solver, parts[p].part, node, whole, parts[p].index, records_of, classified, first_part,
            next_part, parts, out, depth + 1
        );
    }
}


static int by_value_node(const void *x, const void *y) {
    const TopConversion *a = x, *b = y;
    if (a->value_node != b->value_node) {
        return a->value_node < b->value_node ? -1 : 1;
    }
    return a->constraint < b->constraint ? -1 : a->constraint > b->constraint;
}


static int by_member(const void *x, const void *y) {
    const ClassifiedConversion *a = x, *b = y;
    if (a->record.node != b->record.node) {
        return a->record.node < b->record.node ? -1 : 1;
    }
    return a->parent < b->parent ? -1 : a->parent > b->parent;
}


static bool has_descendant_records(
    uint32_t ci,
    const RecordRange *records_of,
    const uint32_t *first_part,
    const uint32_t *next_part,
    const ConversionPart *parts,
    int depth
) {
    if (depth >= MAX_PART_DEPTH) {
        return false;
    }
    for (uint32_t p = first_part[ci]; p != NONE; p = next_part[p]) {
        uint32_t child = parts[p].part;
        if (records_of[child].count > 0 ||
            has_descendant_records(child, records_of, first_part, next_part, parts, depth + 1)) {
            return true;
        }
    }
    return false;
}


bool keep_conversions(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    if (!bind->decisions) {
        return true;
    }

    uint32_t nconstraints = solver->nconstraints;
    uint32_t *noted_value = new_zeroed_array(nconstraints + 1, sizeof *noted_value);
    uint32_t *applied_at = new_zeroed_array(nconstraints + 1, sizeof *applied_at);
    uint32_t *first_part = new_array(nconstraints + 1, sizeof *first_part);
    uint32_t *next_part = new_array(solver->nconversion_parts + 1, sizeof *next_part);
    uint8_t *is_part = new_zeroed_array(nconstraints + 1, 1);
    RecordRange *records_of = new_zeroed_array(nconstraints + 1, sizeof *records_of);
    TopConversion *tops = new_array(nconstraints + 1, sizeof *tops);
    ClassifiedList classified = { 0 };
    ClassifiedList bases = { 0 };
    bool ok = noted_value && applied_at && first_part && next_part && is_part && records_of && tops;

    for (uint32_t i = 0; ok && i < solver->nconversion_values; i++) {
        if (solver->conversion_values[i].constraint < nconstraints) {
            noted_value[solver->conversion_values[i].constraint] = solver->conversion_values[i].node + 1;
        }
    }
    for (uint32_t i = 0; ok && i < solver->napplied_conversions; i++) {
        const AppliedConversion *ac = &solver->applied_conversions[i];
        if (ac->base) {
            if (ac->nsteps > 0) {
                const AppliedStep *step = &solver->applied_steps[ac->steps_at];
                ClassifiedConversion entry = {
                    new_record(solver, ac->node, step->by, step->have, step->want, -1), bases.n
                };
                entry.record.base = true;
                entry.record.first = base_first(solver, ac->node);
                entry.record.line = step->line;
                entry.record.says = step->says;
                entry.record.converts = step->converts;
                add_classified(&bases, entry);
            }
        } else if (ac->constraint < nconstraints) {
            applied_at[ac->constraint] = i + 1;
        }
    }

    for (uint32_t ci = 0; ok && ci <= nconstraints; ci++) {
        first_part[ci] = NONE;
    }
    for (uint32_t p = solver->nconversion_parts; ok && p-- > 0;) {
        const ConversionPart *part = &solver->conversion_parts[p];
        if (part->part >= nconstraints || part->whole >= nconstraints) {
            continue;
        }
        next_part[p] = first_part[part->whole];
        first_part[part->whole] = p;
        is_part[part->part] = 1;
    }

    uint32_t ntops = 0;
    /* Pass 1: materialize non-decomposed committed conversions. */
    for (uint32_t ci = 0; ok && ci < nconstraints; ci++) {
        const Constraint *constraint = &solver->constraints[ci];
        bool is_convert = constraint->kind == CONSTRAINT_CONVERT &&
                          !constraint->as.convert.effects_only && !constraint->as.convert.thrown &&
                          !constraint->as.convert.speculative;
        bool value_whole =
            constraint->kind == CONSTRAINT_UNWRAP && constraint->as.unwrap.mode == WHOLE_OF_VALUE;
        if ((!is_convert && !value_whole) || constraint->outcome == OUTCOME_LIMIT ||
            constraint->outcome == OUTCOME_UNSATISFIED) {
            continue;
        }
        const AppliedConversion *applied =
            applied_at[ci] ? &solver->applied_conversions[applied_at[ci] - 1] : NULL;
        if (!applied || applied->decomposed) {
            continue;
        }
        uint32_t vnode = value_node(solver, ci, noted_value);
        if (!is_part[ci] && vnode == NONE) {
            continue;
        }
        records_of[ci].first = classified.n;
        materialize_committed(solver, applied, vnode, &classified);
        records_of[ci].count = classified.n - records_of[ci].first;
    }
    /* Pass 2: materialize decomposed parent conversions (e.g. function/tuple parts) only when
       at least one descendant part converted or function effects/marks differ after solving. */
    for (uint32_t ci = 0; ok && ci < nconstraints; ci++) {
        const Constraint *constraint = &solver->constraints[ci];
        bool is_convert = constraint->kind == CONSTRAINT_CONVERT &&
                          !constraint->as.convert.effects_only && !constraint->as.convert.thrown &&
                          !constraint->as.convert.speculative;
        bool value_whole =
            constraint->kind == CONSTRAINT_UNWRAP && constraint->as.unwrap.mode == WHOLE_OF_VALUE;
        if ((!is_convert && !value_whole) || constraint->outcome == OUTCOME_LIMIT ||
            constraint->outcome == OUTCOME_UNSATISFIED) {
            continue;
        }
        const AppliedConversion *applied =
            applied_at[ci] ? &solver->applied_conversions[applied_at[ci] - 1] : NULL;
        uint32_t vnode = value_node(solver, ci, noted_value);
        if (!is_part[ci] && vnode == NONE) {
            continue;
        }
        if (applied && applied->decomposed) {
            uint32_t have = follow_bindings(solver, applied->have);
            uint32_t want = follow_bindings(solver, applied->want);
            bool has_reorder = false;
            for (uint32_t s = 0; s < applied->nsteps && !has_reorder; s++) {
                const AppliedStep *st = &solver->applied_steps[applied->steps_at + s];
                has_reorder = st->says == MSF_SEMA_SAYS_REORDER && st->nsources > 0;
            }
            bool keep = has_reorder || fn_effects_or_marks_differ(solver, have, want) ||
                        has_descendant_records(
                            ci, records_of, first_part, next_part, solver->conversion_parts, 0
                        );
            if (keep) {
                records_of[ci].first = classified.n;
                materialize_committed(solver, applied, vnode, &classified);
                records_of[ci].count = classified.n - records_of[ci].first;
            }
        }
        if (!is_part[ci] && (records_of[ci].count || first_part[ci] != NONE)) {
            tops[ntops++] = (TopConversion){ vnode, ci };
        }
    }

    ok = ok && !classified.out_of_memory && !bases.out_of_memory && !solver->out_of_memory;
    if (ok) {
        qsort(tops, ntops, sizeof *tops, by_value_node);
        qsort(bases.v, bases.n, sizeof *bases.v, by_member);
    }

    out->conversions = ok ? new_array(classified.n + bases.n + 1, sizeof *out->conversions) : NULL;
    ok = ok && out->conversions;
    if (ok && classified.sources.count) {
        out->conversion_sources = new_array(classified.sources.count, sizeof *out->conversion_sources);
        ok = out->conversion_sources != NULL;
        if (ok) {
            out->nconversion_sources = classified.sources.count;
            memcpy(
                out->conversion_sources, u32_buf_cdata(&classified.sources),
                out->nconversion_sources * sizeof *out->conversion_sources
            );
        }
    }
    uint32_t next_base = 0;
    for (uint32_t t = 0; ok && t < ntops; t++) {
        while (next_base < bases.n && bases.v[next_base].record.node <= tops[t].value_node) {
            out->conversions[out->nconversions++] = bases.v[next_base++].record;
        }
        emit_records(
            solver, tops[t].constraint, tops[t].value_node, 0, UINT32_MAX, records_of, &classified,
            first_part, next_part, solver->conversion_parts, out, 0
        );
    }
    while (ok && next_base < bases.n) {
        out->conversions[out->nconversions++] = bases.v[next_base++].record;
    }

    free(noted_value), free(applied_at), free(first_part), free(next_part), free(is_part),
        free(records_of), free(tops);
    u32_buf_free(&classified.sources);
    free(classified.v), free(bases.v);
    return ok;
}
