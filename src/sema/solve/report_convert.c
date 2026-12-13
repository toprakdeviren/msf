/*
 * report_convert.c
 *
 * Conversion mismatch, function-part/effect/thrown-type, coercion, and post-solve conversion
 * warning diagnostics (`report`, `report_whole`, `report_thrown`, `report_effects`,
 * `report_dynamic`, `report_coerced`, `report_conversion_warnings`).
 *
 * Shared AST/place queries, mismatch certainty predicates, and source token anchors live in
 * `report.c`.
 */
#include "internal.h"


/* ============================================================================
 * MISMATCH TYPE FORMATTING AND SPECIAL CASES
 * ============================================================================ */

static uint32_t pairs_side_types(
    Solver *solver,
    const MsfSemaConverts *converts,
    uint32_t collection,
    uint32_t side,
    U32Buf *types
) {
    Bind *bind = solver->bind;
    const MsfParserNode *list = node(bind, collection);
    u32_buf_clear(types);

    for (uint32_t i = 0; i < list->nkids; i++) {
        const MsfParserNode *pair = node(bind, kid(bind, list, i));
        uint32_t part = 0;
        if (pair->kind != converts->with || pair->kind == MSF_PARSER_LEAF) {
            continue;
        }
        for (uint32_t j = 0; j < pair->nkids; j++) {
            uint32_t at = kid(bind, pair, j);
            if (word_leaf(bind, at) || part++ != side) {
                continue;
            }
            uint32_t type = opt_has(solver->of_node[at])
                                ? follow_bindings(solver, opt_get(solver->of_node[at]))
                                : NONE;
            if (type != NONE &&
                (solver->types[type].kind != TYPE_VARIABLE ||
                 opt_has(solver->vars[solver->types[type].as.var.info].lit_of))) {
                if (!u32_buf_push(types, type, &solver->out_of_memory)) {
                    return types->count;
                }
            }
        }
    }
    return types->count;
}

static bool pairs_spelled(
    Solver *solver,
    const MsfSemaConverts *converts,
    uint32_t collection,
    uint32_t failed,
    uint32_t *key_text,
    uint32_t *value_text
) {
    Bind *bind = solver->bind;
    uint32_t failed_side = 0;
    uint32_t spelled[2] = { MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME };
    const MsfParserNode *pair = node(bind, bind->parent[failed]);
    for (uint32_t j = 0; j < pair->nkids && kid(bind, pair, j) != failed; j++) {
        failed_side += !word_leaf(bind, kid(bind, pair, j));
    }

    U32Buf types = { 0 };
    for (uint32_t side = 0; side < 2; side++) {
        uint32_t count = pairs_side_types(solver, converts, collection, side, &types);
        uint32_t shared = count ? shared_element_type(solver, u32_buf_cdata(&types), count) : NONE;
        if (shared == NONE && (side == failed_side || count > 1)) {
            if (side ? !bind->rules->tops.n : !converts->nkeys) {
                u32_buf_free(&types);
                return false;
            }
            spelled[side] = side ? spelling_name(bind, bind->rules->tops, 0)
                                 : converts_keys_name(bind, converts);
            continue;
        }
        MsfSemaTy type;
        if (shared == NONE ||
            !export_type(solver, shared, &type, 0) ||
            (spelled[side] = ty_spelled(bind, type, true)) == MSF_SEMA_NO_NAME) {
            u32_buf_free(&types);
            return false;
        }
    }
    u32_buf_free(&types);
    *key_text = spelled[0];
    *value_text = spelled[1];
    return true;
}

static bool arguments_differ(Bind *bind, MsfSemaTy have, MsfSemaTy want, MsfSemaTy *shown) {
    have = optional_as_mark(bind, have);
    want = optional_as_mark(bind, want);

    uint32_t have_opt = 0;
    uint32_t want_opt = 0;
    MsfSemaTy have_core = msf_sema_ty_peel_optionals(bind->out->tyargs, have, &have_opt, NULL);
    MsfSemaTy want_core = msf_sema_ty_peel_optionals(bind->out->tyargs, want, &want_opt, NULL);
    bool have_meta = msf_sema_ty_is_metatype(have_core);
    bool want_meta = msf_sema_ty_is_metatype(want_core);
    if (have_meta != want_meta) {
        return false;
    }

    MsfSemaTy have_nom = have_meta ? msf_sema_ty_inner(bind->out->tyargs, have_core) : have_core;
    MsfSemaTy want_nom = want_meta ? msf_sema_ty_inner(bind->out->tyargs, want_core) : want_core;
    if (have_nom.kind != MSF_SEMA_TY_NOMINAL || want_nom.kind != MSF_SEMA_TY_NOMINAL) {
        return false;
    }

    *shown = want;
    if (have_opt && want_opt) {
        return true;
    }
    if (have_opt || (want_opt && !have_nom.nargs)) {
        return false;
    }
    *shown = want_core;
    return have_nom.name == want_nom.name && have_nom.nargs && have_nom.nargs == want_nom.nargs;
}

static int curried_unfit_diag(const Bind *bind) {
    int32_t idx = bind->rules->curried_step_rule;
    return idx >= 0 ? bind->rules->steps[idx].curried_unfit : -1;
}

static bool report_curried_member_unfit(
    Solver *solver,
    uint32_t node_id,
    uint32_t have,
    uint32_t want,
    uint32_t *own
) {
    Bind *bind = solver->bind;
    uint32_t function = follow_bindings(solver, have);
    int diag = curried_unfit_diag(bind);
    if (!type_is_curried(&solver->types[function]) || diag < 0) {
        return false;
    }

    uint32_t place = follow_bindings(solver, want);
    if (solver->types[place].kind == TYPE_FUNCTION &&
        solver->types[place].nargs == 2 &&
        converts_to(solver, type_arg(solver, function, 1), type_arg(solver, place, 1), -1, 0) != 0) {
        return false;
    }

    const MsfParserNode *chain = node(bind, node_id);
    const MsfSemaStep *step =
        node_has_kind_flag(bind, chain->kind, MSF_SEMA_NK_CHAIN) && chain->nkids > 1
            ? step_rule(bind, node(bind, kid(bind, chain, chain->nkids - 1))->kind)
            : NULL;
    uint32_t leaf = step && step->how == MSF_SEMA_STEP_MEMBER
                        ? kid_in(bind, node(bind, kid(bind, chain, chain->nkids - 1)), step->field)
                        : UINT32_MAX;
    uint32_t name;
    MsfSemaTy type;
    if (leaf == UINT32_MAX ||
        !member_name_leaf(bind, leaf, &name) ||
        !export_type(solver, type_arg(solver, function, 0), &type, 0)) {
        return false;
    }

    uint32_t type_text = ty_spelled(bind, type, true);
    if (type_text == MSF_SEMA_NO_NAME) {
        return false;
    }

    add_diagnostic(
        bind,
        (MsfSemaDiag){ (uint32_t)diag, node(bind, node_id)->first, name, type_text, MSF_SEMA_NO_NAME }
    );
    *own = type_arg(solver, function, 1);
    return true;
}

static bool inout_into_pointer(
    Solver *solver,
    const MsfSemaConverts *converts,
    uint32_t node_id,
    uint32_t have,
    uint32_t want
) {
    Bind *bind = solver->bind;
    uint32_t place = follow_bindings(solver, want);
    while (solver->types[place].kind == TYPE_OPTIONAL) {
        place = follow_bindings(solver, type_arg(solver, place, 0));
    }
    uint32_t value = follow_bindings(solver, have);
    return converts->pointer >= 0 &&
           node(bind, node_id)->kind == converts->pointer &&
           solver->types[place].kind == TYPE_NOMINAL &&
           spelled_in(bind, converts->pointers, solver->types[place].name) &&
           !(solver->types[value].kind == TYPE_NOMINAL &&
             spelled_in(bind, converts->pointers, solver->types[value].name));
}

static void report_unwrap(
    Solver *solver,
    const MsfSemaConverts *converts,
    uint32_t node_id,
    MsfSemaTy have,
    MsfSemaTy want
) {
    Bind *bind = solver->bind;
    uint32_t have_text = ty_spelled(bind, have, true);
    uint32_t want_text = ty_spelled(bind, want, true);
    uint32_t token = report_expression_anchor(solver, node_id, 0);
    if (have_text != MSF_SEMA_NO_NAME && want_text != MSF_SEMA_NO_NAME) {
        said_why(bind, converts->where, converts->nwhere);
        add_diagnostic(
            bind,
            (MsfSemaDiag){ (uint32_t)converts->unwrap, token, have_text, want_text, MSF_SEMA_NO_NAME }
        );
    }
}

static bool report_but(
    Solver *solver,
    const MsfSemaConverts *converts,
    uint32_t node_id,
    MsfSemaTy have,
    MsfSemaTy want
) {
    Bind *bind = solver->bind;
    if (have.kind != MSF_SEMA_TY_NOMINAL || have.nargs) {
        return false;
    }

    const MsfSemaConverts *but_rule = NULL;
    if (converts->nbut && converts->but_diag >= 0) {
        but_rule = converts;
    } else if (want.kind == MSF_SEMA_TY_NOMINAL && !want.nargs && literal_of(bind, node_id) < 0) {
        for (uint32_t idx = 0; idx < bind->rules->nas_but_converts; idx++) {
            uint32_t rule_idx = (uint32_t)bind->rules->as_but_converts[idx];
            if (vocab_equals_name(bind, bind->rules->converts_as_vocab[rule_idx], want.name)) {
                but_rule = &bind->rules->converts[rule_idx];
                break;
            }
        }
    }
    if (!but_rule) {
        return false;
    }

    uint32_t protocol = converts_but_name(bind, but_rule);
    uint32_t have_aka;
    uint32_t have_text = ty_shown(bind, have, true, &have_aka);
    bool open = false;
    if (protocol == MSF_SEMA_NO_NAME ||
        have_text == MSF_SEMA_NO_NAME ||
        !type_reaches_name(bind, have.name, protocol, &open)) {
        return false;
    }

    said_why(bind, but_rule->where, but_rule->nwhere);
    note_aka(bind, have_text, have_aka);
    add_diagnostic(
        bind,
        (MsfSemaDiag){
            (uint32_t)but_rule->but_diag,
            report_expression_anchor(solver, node_id, 0),
            have_text,
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME,
        }
    );
    return true;
}


/* ============================================================================
 * PUBLIC CONVERSION DIAGNOSTICS
 * ============================================================================ */

void report(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    if (rule < 0 && node_id != NONE) {
        rule = place_rule(bind, node_id);
    }
    if (rule < 0 || node_id == NONE || !bind->members_closed ||
        solver->types[follow_bindings(solver, have)].guessed) {
        return;
    }

    const MsfSemaConverts *converts = &bind->rules->converts[rule];
    if (converts->diag < 0 || inout_into_pointer(solver, converts, node_id, have, want)) {
        return;
    }

    if (converts->joined &&
        (outer_kind(solver, node(bind, node_id)->kind) ||
         outer_kind(solver, node(bind, bind->parent[node_id])->kind))) {
        uint32_t joined_type = have;
        have = want;
        want = joined_type;
    }
    if (promotes(solver, have, want, rule)) {
        want = follow_bindings(solver, type_arg(solver, follow_bindings(solver, want), 0));
    }

    MsfSemaTy have_ty;
    MsfSemaTy want_ty;
    if (!export_type(solver, have, &have_ty, 0) || !export_type(solver, want, &want_ty, 0)) {
        return;
    }

    if (unwrap_fixes(solver, rule, have, want)) {
        report_unwrap(solver, converts, node_id, have_ty, want_ty);
        return;
    }
    if (report_but(solver, converts, node_id, have_ty, want_ty)) {
        return;
    }

    bool marked = marks_differ(
        solver,
        &solver->types[follow_bindings(solver, have)],
        &solver->types[follow_bindings(solver, want)]
    );
    MsfSemaTy shown = want_ty;
    bool by_arguments = arguments_differ(bind, have_ty, want_ty, &shown);
    bool arguments_words = by_arguments && converts->arguments >= 0;
    if (!report_mismatch_sure(bind, converts, node_id, have_ty, want_ty, marked, by_arguments)) {
        return;
    }

    uint32_t own;
    if (report_curried_member_unfit(solver, node_id, have, want, &own)) {
        if (converts_to(solver, own, want, -1, 0) == 0) {
            report(solver, rule, node_id, own, want);
        }
        return;
    }

    uint32_t have_aka;
    uint32_t want_aka;
    uint32_t have_text = ty_shown(bind, have_ty, false, &have_aka);
    uint32_t want_text = ty_shown(bind, by_arguments ? shown : want_ty, false, &want_aka);
    if (have_text == MSF_SEMA_NO_NAME || want_text == MSF_SEMA_NO_NAME) {
        return;
    }
    qualify_alike(bind, have_ty, by_arguments ? shown : want_ty, &have_text, &want_text);

    uint32_t token = converts->joined ? report_first_joined_anchor(solver, node_id)
                                      : report_expression_anchor(solver, node_id, 0);
    if (converts->joined && report_already_at(bind, converts->diag, token)) {
        return;
    }
    if (arguments_words && converts->anchored) {
        token = report_effect_anchor(solver, rule, node_id);
    }
    if (converts->mixed) {
        uint32_t collection = report_nearest_around_of_kind(bind, node_id, converts->node);
        if (collection == UINT32_MAX) {
            return;
        }
        token = node(bind, collection)->first;
        if (report_already_at(bind, converts->diag, token)) {
            return;
        }
        have_text = MSF_SEMA_NO_NAME;
        want_text = MSF_SEMA_NO_NAME;
        have_aka = MSF_SEMA_NO_NAME;
        want_aka = MSF_SEMA_NO_NAME;
        if (converts->with >= 0 &&
            !pairs_spelled(solver, converts, collection, node_id, &have_text, &want_text)) {
            return;
        }
    }

    said_why(bind, converts->where, converts->nwhere);
    int16_t diag = arguments_words ? converts->arguments : converts->diag;
    if (!arguments_words &&
        converts->of_diag >= 0 &&
        report_written_kind(bind, node_id) == converts->of_node) {
        diag = converts->of_diag;
    }
    note_aka(bind, have_text, have_aka);
    note_aka(bind, want_text, want_aka);
    add_diagnostic(
        bind, (MsfSemaDiag){ (uint32_t)diag, token, have_text, want_text, MSF_SEMA_NO_NAME }
    );
}

void report_whole(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    size_t before = out->ndiags;
    size_t kept = before;

    report(solver, rule, node_id, have, want);
    for (size_t i = before; i < out->ndiags; i++) {
        bool again = false;
        for (size_t prev = 0; prev < before && !again; prev++) {
            again = out->diags[prev].diag == out->diags[i].diag &&
                    out->diags[prev].token == out->diags[i].token;
        }
        if (!again) {
            out->diags[kept++] = out->diags[i];
        }
    }
    out->ndiags = kept;
}

void report_thrown(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    if (rule < 0 && node_id != NONE) {
        rule = place_rule(bind, node_id);
    }
    if (rule < 0 || node_id == NONE || !bind->members_closed ||
        bind->rules->converts[rule].throwing < 0 ||
        solver->types[follow_bindings(solver, have)].guessed) {
        return;
    }

    const MsfSemaConverts *converts = &bind->rules->converts[rule];
    MsfSemaTy have_ty;
    MsfSemaTy want_ty;
    if (!export_type(solver, have, &have_ty, 0) || !export_type(solver, want, &want_ty, 0)) {
        return;
    }
    uint32_t have_text = ty_spelled(bind, have_ty, true);
    uint32_t want_text = ty_spelled(bind, want_ty, true);
    if (have_text == MSF_SEMA_NO_NAME || want_text == MSF_SEMA_NO_NAME) {
        return;
    }

    said_why(bind, converts->where, converts->nwhere);
    add_diagnostic(
        bind,
        (MsfSemaDiag){
            (uint32_t)converts->throwing,
            report_expression_anchor(solver, node_id, 0),
            have_text,
            want_text,
            MSF_SEMA_NO_NAME,
        }
    );
}

void report_effects(
    Solver *solver,
    int32_t rule,
    uint32_t node_id,
    uint32_t have,
    uint32_t want,
    uint8_t effects
) {
    Bind *bind = solver->bind;
    if (node_id == NONE || !bind->members_closed ||
        solver->types[follow_bindings(solver, have)].guessed) {
        return;
    }

    MsfSemaTy have_ty;
    MsfSemaTy want_ty;
    if (!export_type(solver, have, &have_ty, 0) || !export_type(solver, want, &want_ty, 0)) {
        return;
    }
    uint32_t have_text = ty_spelled(bind, have_ty, true);
    uint32_t want_text = ty_spelled(bind, want_ty, true);
    if (have_text == MSF_SEMA_NO_NAME || want_text == MSF_SEMA_NO_NAME) {
        return;
    }

    for (uint32_t effect_idx = 0; effect_idx < bind->rules->neffects; effect_idx++) {
        if ((effects >> effect_idx) & 1) {
            const MsfSemaEffect *effect = &bind->rules->effects[effect_idx];
            bool placed = effect->placed < 0 ||
                          (rule >= 0 && bind->rules->converts[rule].diag == effect->placed);
            uint32_t diag_id = (uint32_t)(placed ? effect->diag : effect->otherwise);
            uint32_t at = report_effect_anchor(solver, rule, node_id);
            bool already = false;
            for (size_t i = 0; i < bind->out->ndiags; i++) {
                if (bind->out->diags[i].diag == diag_id && bind->out->diags[i].token == at) {
                    already = true;
                    break;
                }
            }
            if (!already) {
                add_diagnostic(
                    bind, (MsfSemaDiag){ diag_id, at, have_text, want_text, MSF_SEMA_NO_NAME }
                );
            }
        }
    }
}

void report_dynamic(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    MsfSemaTy have_ty;
    MsfSemaTy want_ty;
    if (rule < 0 || node_id == NONE || !bind->members_closed ||
        bind->rules->converts[rule].diag < 0 || !bind->rules->converts[rule].dynamic.n ||
        !export_type(solver, have, &have_ty, 0) || !export_type(solver, want, &want_ty, 0)) {
        return;
    }

    uint32_t have_text = ty_spelled(bind, have_ty, true);
    uint32_t want_text = ty_spelled(bind, want_ty, true);
    if (have_text == MSF_SEMA_NO_NAME || want_text == MSF_SEMA_NO_NAME) {
        return;
    }
    const MsfSemaConverts *converts = &bind->rules->converts[rule];
    said_why(bind, converts->where, converts->nwhere);
    add_diagnostic(
        bind,
        (MsfSemaDiag){
            (uint32_t)converts->diag,
            report_expression_anchor(solver, node_id, 0),
            have_text,
            want_text,
            MSF_SEMA_NO_NAME,
        }
    );
}

void report_coerced(Solver *solver, int32_t rule, uint32_t node_id, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    if (rule < 0 || node_id == NONE) {
        return;
    }
    const MsfSemaConverts *converts = &bind->rules->converts[rule];
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);
    uint32_t coerced = converts->ncoerce ? converts_coerce_name(bind, converts)
                                         : MSF_SEMA_NO_NAME;
    bool want_nom_or_top_ex =
        solver->types[want].kind == TYPE_NOMINAL ||
        (solver->types[want].kind == TYPE_EXISTENTIAL && !solver->types[want].nargs);
    if (coerced == MSF_SEMA_NO_NAME || converts->coerce_diag < 0 ||
        solver->types[have].kind != TYPE_OPTIONAL || !want_nom_or_top_ex ||
        solver->types[want].name != coerced) {
        return;
    }

    MsfSemaTy have_ty;
    MsfSemaTy want_ty;
    if (!export_type(solver, have, &have_ty, 0) || !export_type(solver, want, &want_ty, 0)) {
        return;
    }
    uint32_t have_text = ty_spelled(bind, have_ty, true);
    uint32_t want_text = ty_spelled(bind, want_ty, true);
    if (have_text != MSF_SEMA_NO_NAME && want_text != MSF_SEMA_NO_NAME) {
        add_diagnostic(
            bind,
            (MsfSemaDiag){
                (uint32_t)converts->coerce_diag,
                node(bind, node_id)->first,
                have_text,
                want_text,
                MSF_SEMA_NO_NAME,
            }
        );
    }
}

void report_conversion_warnings(Solver *solver) {
    Bind *bind = solver->bind;
    for (uint32_t index = 0; index < solver->nconstraints; index++) {
        const Constraint *constraint = &solver->constraints[index];
        if (constraint->kind != CONSTRAINT_CONVERT || !constraint->done ||
            constraint->outcome == OUTCOME_UNSATISFIED || constraint->outcome == OUTCOME_LIMIT ||
            constraint->as.convert.effects_only || constraint->as.convert.thrown) {
            continue;
        }
        uint32_t at = constraint->node != NONE ? constraint->node
                      : !constraint->as.convert.value_at_only
                          ? opt_or(constraint->as.convert.effects_at, NONE)
                          : NONE;
        if (at == NONE) {
            continue;
        }

        uint32_t have = follow_bindings(solver, constraint->as.convert.have);
        uint32_t want = follow_bindings(solver, constraint->as.convert.want);
        for (unsigned depth = 0; depth < 12 && have != want; depth++) {
            if (solver->types[have].kind == TYPE_VARIABLE ||
                solver->types[want].kind == TYPE_VARIABLE ||
                solver->types[have].kind == TYPE_ERROR ||
                solver->types[want].kind == TYPE_ERROR) {
                break;
            }
            const MsfSemaWhen *line = convert_line(solver, have, want);
            if (!line) {
                break;
            }
            uint32_t token = report_expression_anchor(solver, at, 0);
            if (line->warning &&
                !report_already_at(bind, (int16_t)(line->warning - 1), token) &&
                converts_to(solver, have, want, -1, 0) == 1) {
                MsfSemaTy have_ty;
                MsfSemaTy want_ty;
                uint32_t have_name = export_type(solver, have, &have_ty, 0)
                                         ? ty_spelled(bind, have_ty, true)
                                         : solver->types[have].name;
                uint32_t want_name = export_type(solver, want, &want_ty, 0)
                                         ? ty_spelled(bind, want_ty, true)
                                         : solver->types[want].name;
                add_diagnostic(
                    bind,
                    (MsfSemaDiag){ line->warning - 1, token, have_name, want_name, MSF_SEMA_NO_NAME }
                );
            }
            if (line->result != MSF_SEMA_SAYS_UNWRAP || solver->types[want].kind != TYPE_OPTIONAL) {
                break;
            }
            if (solver->types[have].kind == TYPE_OPTIONAL) {
                have = follow_bindings(solver, type_arg(solver, have, 0));
            }
            want = follow_bindings(solver, type_arg(solver, want, 0));
        }
    }
}
