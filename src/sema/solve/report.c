/*
 * report.c
 *
 * Shared solver diagnostic sink (`add_diagnostic`), AST/place rule lookup (`expression_node`,
 * `only_kid`, `place_rule`), mismatch certainty predicates (`parameter_seen_at`, `type_is_plain`,
 * `unwrap_fixes`, `void_place`, `report_mismatch_sure`), and source token anchoring
 * (`report_expression_anchor`, `report_first_joined_anchor`, `report_effect_anchor`).
 *
 * Conversion mismatch diagnostics live in `report_convert.c`; call, member, operator, and
 * ambiguity diagnostics live in `report_calls.c`; post-solve generic requirement diagnostics live
 * in `report_requirements.c`.
 */
#include "internal.h"

/* Maximum chain-head recursion depth for `report_expression_anchor`. */
enum { MAX_ANCHOR_DEPTH = 8 };

/* Maximum structural nesting depth for `type_is_plain`. */
enum { MAX_PLAIN_DEPTH = 8 };


/* ============================================================================
 * DIAGNOSTIC SINK AND TREE QUERIES
 * ============================================================================ */

void add_diagnostic(Bind *bind, MsfSemaDiag diagnostic) {
    MsfSemaResult *out = bind->out;
    PUSH(out, out->diags, out->ndiags, out->diags_cap, diagnostic);
}

bool expression_node(Solver *solver, uint32_t id) {
    Bind *bind = solver->bind;
    const MsfParserNode *expression = node(bind, id);
    if (expression->kind == MSF_PARSER_LEAF) {
        return !word_leaf(bind, id);
    }

    uint32_t kind_flags = expression->kind >= 0 &&
                          (uint32_t)expression->kind < bind->rules->nnode_kind_flags
                              ? bind->rules->node_kind_flags[expression->kind]
                              : 0;
    if (kind_flags & (MSF_SEMA_NK_CHAIN | MSF_SEMA_NK_APPLY | MSF_SEMA_NK_TUPLE |
                      MSF_SEMA_NK_OUTER | MSF_SEMA_NK_KEYPATH | MSF_SEMA_NK_CLOSURE)) {
        return true;
    }

    return ((kind_flags & MSF_SEMA_NK_LITERAL) && literal_of(bind, id) >= 0) ||
           ((kind_flags & MSF_SEMA_NK_OUTER_BRANCH) && outer_branch_node(solver, id, 0)) ||
           ((kind_flags & MSF_SEMA_NK_CONTEXTUAL) && contextual_leaf(bind, id) != UINT32_MAX) ||
           ((kind_flags & MSF_SEMA_NK_THROUGH) && through_kid(bind, id) != UINT32_MAX);
}

uint32_t only_kid(Bind *bind, const MsfParserNode *parent) {
    uint32_t one = UINT32_MAX;
    for (uint32_t i = 0; i < parent->nkids; i++) {
        if (!word_leaf(bind, kid(bind, parent, i))) {
            if (one != UINT32_MAX) {
                return UINT32_MAX;
            }
            one = kid(bind, parent, i);
        }
    }
    return one;
}

uint32_t report_nearest_around_of_kind(const Bind *bind, uint32_t id, int16_t kind) {
    uint32_t around = bind->parent[id];
    while (around != UINT32_MAX && node(bind, around)->kind != kind) {
        around = bind->parent[around];
    }
    return around;
}

int32_t place_rule(Bind *bind, uint32_t value) {
    uint32_t place = bind->parent[value];
    for (int level = 0; level < 2 && place != UINT32_MAX; level++, place = bind->parent[place]) {
        const MsfParserNode *place_node = node(bind, place);
        for (int32_t rule_idx = msf_sema_chain_first(
                 &bind->rules->by_place_converts, place_node->kind
             );
             rule_idx >= 0;
             rule_idx = bind->rules->by_place_converts.next[rule_idx]) {
            const MsfSemaConverts *converts = &bind->rules->converts[rule_idx];
            if (converts->in.n &&
                (bind->parent[place] == UINT32_MAX ||
                 !selects(bind, converts->in, node(bind, bind->parent[place])->kind))) {
                continue;
            }

            if (level == 0 && converts->alone && only_kid(bind, place_node) == value) {
                return rule_idx;
            }
            if (converts->alone) {
                continue;
            }
            if (level == 0 && converts->kids) {
                return rule_idx;
            }
            if (level == 0 && converts->last && place_node->nkids &&
                kid(bind, place_node, place_node->nkids - 1) == value) {
                return rule_idx;
            }
            if (level == 0 && !converts->kids && !converts->last &&
                call_rule_of(bind, place_node->kind)) {
                return rule_idx;
            }
            if (level == 1 && !converts->kids && !converts->last) {
                return rule_idx;
            }
        }
    }
    return -1;
}


/* ============================================================================
 * MISMATCH CERTAINTY PREDICATES
 * ============================================================================ */

static bool equate_ty_mentions_name(const Bind *bind, MsfSemaTy ty, uint32_t name, int depth) {
    if (depth > 16 || ty.kind == MSF_SEMA_TY_NONE) {
        return false;
    }
    if ((ty.kind == MSF_SEMA_TY_GENERIC_PARAM || ty.kind == MSF_SEMA_TY_NOMINAL) &&
        !ty.nargs &&
        ty.name == name) {
        return true;
    }
    for (uint32_t i = 0; i < ty.nargs; i++) {
        if (equate_ty_mentions_name(bind, bind->out->tyargs[ty.args + i], name, depth + 1)) {
            return true;
        }
    }
    return false;
}

static bool equated_at(Bind *bind, uint32_t at, uint32_t name) {
    if (at == NONE) {
        return true;
    }

    const MsfSemaResult *out = bind->out;
    const FileEquates *eq_index = file_equates(bind);
    if (eq_index == NULL) {
        return false;
    }
    for (int32_t scope = (int32_t)scope_at(bind, at, UINT32_MAX);
         scope >= 0;
         scope = out->scopes[scope].parent) {
        for (int32_t eq_idx = chain(&eq_index->by_scope, (uint32_t)scope);
             eq_idx >= 0;
             eq_idx = eq_index->by_scope.next[eq_idx]) {
            const MsfSemaEquate *equate = &out->equates[eq_idx];
            if (equate_ty_mentions_name(bind, equate->left, name, 0) ||
                equate_ty_mentions_name(bind, equate->right, name, 0)) {
                return true;
            }
        }
    }
    return false;
}

static bool opaque_param(Bind *bind, MsfSemaTy type, uint32_t at) {
    const MsfSemaTables *rules = bind->rules;
    if (rules->opaque < 0 || type.guess || type.calls) {
        return false;
    }
    if (msf_sema_ty_is_opaque(type)) {
        return true;
    }
    if (msf_sema_ty_is_metatype(type) &&
        msf_sema_ty_inner(bind->out->tyargs, type).kind == MSF_SEMA_TY_GENERIC_PARAM) {
        type = msf_sema_ty_inner(bind->out->tyargs, type);
    }
    if (type.kind == MSF_SEMA_TY_DYNAMIC_SELF &&
        type.bound != MSF_SEMA_NO_NAME &&
        dynamic_self(bind, type.bound)) {
        return true;
    }
    if (type.kind != MSF_SEMA_TY_GENERIC_PARAM || type.nargs) {
        return false;
    }

    uint32_t declarations = 0;
    uint32_t here = scope_at(bind, at, UINT32_MAX);
    if (bind->decl_chains != NULL) {
        for (int32_t decl_idx = chain(bind->decl_chains, type.name);
             decl_idx >= 0;
             decl_idx = bind->decl_chains->next[decl_idx]) {
            const MsfDecl *decl = &bind->out->decls[decl_idx];
            bool implicit_opaque = decl->implicit && decl->parameter && decl->typed_node != UINT32_MAX;
            if (!implicit_opaque &&
                (decl->implicit ||
                 bind->parent[decl->node] == UINT32_MAX ||
                 node(bind, bind->parent[decl->node])->kind != rules->opaque)) {
                return false;
            }

            int32_t scope = (int32_t)here;
            while (scope >= 0 && (uint32_t)scope != decl->scope) {
                scope = bind->out->scopes[scope].parent;
            }
            if (scope < 0) {
                return false;
            }
            declarations++;
        }
    } else {
        for (size_t decl_idx = 0; decl_idx < bind->out->ndecls; decl_idx++) {
            const MsfDecl *decl = &bind->out->decls[decl_idx];
            if (decl->name != type.name) {
                continue;
            }
            bool implicit_opaque = decl->implicit && decl->parameter && decl->typed_node != UINT32_MAX;
            if (!implicit_opaque &&
                (decl->implicit ||
                 bind->parent[decl->node] == UINT32_MAX ||
                 node(bind, bind->parent[decl->node])->kind != rules->opaque)) {
                return false;
            }

            int32_t scope = (int32_t)here;
            while (scope >= 0 && (uint32_t)scope != decl->scope) {
                scope = bind->out->scopes[scope].parent;
            }
            if (scope < 0) {
                return false;
            }
            declarations++;
        }
    }
    return declarations && !equated_at(bind, at, type.name);
}

bool parameter_seen_at(Bind *bind, uint32_t name, uint32_t at) {
    const MsfSemaTables *rules = bind->rules;
    if (rules->opaque < 0) {
        return false;
    }

    const FileDecls *decls_index = file_decls(bind);
    if (decls_index == NULL) {
        return false;
    }
    for (int32_t scope = (int32_t)scope_at(bind, at, UINT32_MAX);
         scope >= 0;
         scope = bind->out->scopes[scope].parent) {
        for (int32_t decl_idx = chain(&decls_index->by_scope, (uint32_t)scope);
             decl_idx >= 0;
             decl_idx = decls_index->by_scope.next[decl_idx]) {
            const MsfDecl *decl = &bind->out->decls[decl_idx];
            if (decl->name != name) {
                continue;
            }
            bool implicit_opaque =
                decl->implicit && decl->parameter && decl->typed_node != UINT32_MAX;
            return (implicit_opaque ||
                    (!decl->implicit &&
                     bind->parent[decl->node] != UINT32_MAX &&
                     node(bind, bind->parent[decl->node])->kind == rules->opaque)) &&
                   !equated_at(bind, at, name);
        }
    }
    return false;
}

bool type_is_plain(Bind *bind, const MsfSemaConverts *converts, MsfSemaTy type, int depth) {
    uint32_t kind;
    bool is_final;
    if (depth > MAX_PLAIN_DEPTH) {
        return false;
    }
    if (ty_is_parameter_like(type) && converts->parameters) {
        return true;
    }
    if (msf_sema_ty_is_optional(type)) {
        MsfSemaTy inner = msf_sema_ty_inner(bind->out->tyargs, type);
        if (inner.kind == MSF_SEMA_TY_TUPLE || inner.kind == MSF_SEMA_TY_FUNCTION) {
            return false;
        }
        return type_is_plain(bind, converts, inner, depth + 1);
    }
    if (msf_sema_ty_is_metatype(type)) {
        return type_is_plain(bind, converts, msf_sema_ty_inner(bind->out->tyargs, type), depth + 1);
    }
    if (type.kind == MSF_SEMA_TY_TUPLE || (type.kind == MSF_SEMA_TY_FUNCTION && type.nargs)) {
        bool is_tuple = type.kind == MSF_SEMA_TY_TUPLE;
        uint32_t count = type.kind == MSF_SEMA_TY_FUNCTION ? type.nargs - type.thrown : type.nargs;
        for (uint32_t i = 0; i < count; i++) {
            MsfSemaTy element = bind->out->tyargs[type.args + i];
            if ((is_tuple && msf_sema_ty_is_metatype(element)) ||
                !type_is_plain(bind, converts, element, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    if (type.kind != MSF_SEMA_TY_NOMINAL) {
        return false;
    }
    return kind_of_type(bind, type.name, &kind, &is_final) &&
           spelled_in(bind, converts->values, kind) &&
           declared_once(bind, type.name);
}

bool unwrap_fixes(Solver *solver, int32_t rule, uint32_t have, uint32_t want) {
    if (rule < 0 || solver->bind->rules->converts[rule].unwrap < 0) {
        return false;
    }
    uint32_t value = follow_bindings(solver, have);
    uint32_t place = follow_bindings(solver, want);
    return solver->types[value].kind == TYPE_OPTIONAL &&
           solver->types[place].kind != TYPE_OPTIONAL &&
           solver->types[place].kind != TYPE_VARIABLE &&
           alike(solver, type_arg(solver, value, 0), place, 0);
}

static bool void_type(Bind *bind, const MsfSemaConverts *converts, MsfSemaTy type) {
    if (type.kind == MSF_SEMA_TY_TUPLE && !type.nargs) {
        return true;
    }
    return type.kind == MSF_SEMA_TY_NOMINAL && !type.nargs &&
           spelled_in(bind, converts->voids, type.name);
}

bool void_place(Solver *solver, int32_t rule, uint32_t want) {
    MsfSemaTy place;
    return rule >= 0 &&
           solver->bind->rules->converts[rule].voids.n &&
           export_type(solver, want, &place, 0) &&
           void_type(solver->bind, &solver->bind->rules->converts[rule], place);
}

int32_t report_written_kind(Bind *bind, uint32_t node_id) {
    for (uint32_t inner = through_kid(bind, node_id);
         inner != UINT32_MAX;
         inner = through_kid(bind, node_id)) {
        node_id = inner;
    }
    return (int32_t)node(bind, node_id)->kind;
}

static bool made_by_keypath(Bind *bind, uint32_t node_id) {
    return bind->rules->keypath.node >= 0 &&
           report_written_kind(bind, node_id) == bind->rules->keypath.node;
}

bool report_mismatch_sure(
    Bind *bind,
    const MsfSemaConverts *converts,
    uint32_t node_id,
    MsfSemaTy have,
    MsfSemaTy want,
    bool marked,
    bool by_arguments
) {
    MsfSemaTy have_meta_inner =
        msf_sema_ty_is_metatype(have) ? msf_sema_ty_inner(bind->out->tyargs, have) : ty_none();
    MsfSemaTy want_meta_inner =
        msf_sema_ty_is_metatype(want) ? msf_sema_ty_inner(bind->out->tyargs, want) : ty_none();
    bool meta_mismatch = msf_sema_ty_is_metatype(have) &&
                         msf_sema_ty_is_metatype(want) &&
                         !ty_is_parameter_like(have_meta_inner) &&
                         !ty_is_parameter_like(want_meta_inner) &&
                         (have.metatype_kind != want.metatype_kind ||
                          have_meta_inner.kind != want_meta_inner.kind);
    bool exact = made_by_keypath(bind, node_id) ||
                 meta_mismatch ||
                 (msf_sema_ty_is_metatype(have) &&
                  !msf_sema_ty_is_metatype(want) &&
                  !msf_sema_ty_is_optional(want) &&
                  type_is_plain(bind, converts, want, 0));

    for (int side = 0; side < 2 && !marked && !exact; side++) {
        MsfSemaTy type = side ? want : have;
        if (by_arguments &&
            have.kind == MSF_SEMA_TY_NOMINAL &&
            want.kind == MSF_SEMA_TY_NOMINAL &&
            have.name == want.name) {
            continue;
        }
        if (opaque_param(bind, type, node_id)) {
            continue;
        }
        if (side && void_type(bind, converts, type)) {
            continue;
        }
        if (!type_is_plain(bind, converts, type, 0)) {
            return false;
        }
    }
    return marked || same_ty(bind, have, want) == SAME_NO;
}

bool report_already_at(const Bind *bind, int16_t diag, uint32_t token) {
    for (size_t i = 0; i < bind->out->ndiags; i++) {
        if (bind->out->diags[i].diag == (uint32_t)diag && bind->out->diags[i].token == token) {
            return true;
        }
    }
    return false;
}


/* ============================================================================
 * DIAGNOSTIC TOKEN ANCHORS
 * ============================================================================ */

uint32_t report_expression_anchor(Solver *solver, uint32_t id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *expression = node(bind, id);
    if (expression->kind == MSF_PARSER_LEAF || depth > MAX_ANCHOR_DEPTH) {
        return expression->first;
    }
    if (node_has_kind_flag(bind, expression->kind, MSF_SEMA_NK_APPLY)) {
        uint32_t op_node = operator_kid(bind, expression);
        return op_node == UINT32_MAX ? expression->first : node(bind, op_node)->first;
    }
    if (!node_has_kind_flag(bind, expression->kind, MSF_SEMA_NK_CHAIN) || expression->nkids < 2) {
        return expression->first;
    }

    for (uint32_t at = expression->nkids - 1; at > 0; at--) {
        uint32_t step_id = kid(bind, expression, at);
        const MsfSemaStep *step = step_rule(bind, node(bind, step_id)->kind);
        if (step && (step->how == MSF_SEMA_STEP_CALL || step->how == MSF_SEMA_STEP_TRAILING)) {
            continue;
        }
        if (step && step->how == MSF_SEMA_STEP_MEMBER) {
            uint32_t leaf = kid_in(bind, node(bind, step_id), step->field);
            if (leaf != UINT32_MAX &&
                spelled_as(bind, &bind->tokens[node(bind, leaf)->first], step->itself)) {
                continue;
            }
            if (leaf != UINT32_MAX && solver->names_type[leaf]) {
                return expression->first;
            }
            return leaf != UINT32_MAX ? node(bind, leaf)->first : node(bind, step_id)->first;
        }
        return node(bind, step_id)->first;
    }
    return report_expression_anchor(solver, kid(bind, expression, 0), depth + 1);
}

uint32_t report_first_joined_anchor(Solver *solver, uint32_t value) {
    Bind *bind = solver->bind;
    uint32_t up = bind->parent[value];
    while (up != UINT32_MAX &&
           (outer_alone_kid(solver, up, 0) != UINT32_MAX || outer_branch_node(solver, up, 0))) {
        if (outer_branch_node(solver, up, 0)) {
            uint32_t top = up;
            while (bind->parent[top] != UINT32_MAX &&
                   (outer_branch_node(solver, bind->parent[top], 0) ||
                    (outer_alone_kid(solver, bind->parent[top], 0) != UINT32_MAX &&
                     bind->parent[bind->parent[top]] != UINT32_MAX &&
                     outer_branch_node(solver, bind->parent[bind->parent[top]], 0)))) {
                top = bind->parent[top];
            }
            const MsfParserNode *branch_node = node(bind, top);
            for (int32_t rule_idx = msf_sema_chain_first(
                     &bind->rules->by_expects, branch_node->kind
                 );
                 rule_idx >= 0;
                 rule_idx = bind->rules->by_expects.next[rule_idx]) {
                const MsfSemaExpects *exp = &bind->rules->expects[rule_idx];
                if (!exp->outer || exp->kids || exp->alone || exp->with >= 0) {
                    continue;
                }
                for (uint32_t i = 0; i < branch_node->nkids; i++) {
                    uint32_t child_id = kid(bind, branch_node, i);
                    if (node(bind, child_id)->field == exp->where) {
                        uint32_t alone = outer_alone_kid(solver, child_id, 0);
                        return report_expression_anchor(
                            solver, alone != UINT32_MAX ? alone : child_id, 0
                        );
                    }
                }
            }
            return report_expression_anchor(solver, value, 0);
        }
        up = bind->parent[up];
    }

    uint32_t apply = bind->parent[value];
    if (outer_kind(solver, node(bind, apply)->kind)) {
        apply = bind->parent[apply];
    }
    const MsfParserNode *apply_node = node(bind, apply);
    for (uint32_t i = 0; i < apply_node->nkids; i++) {
        uint32_t operand = kid(bind, apply_node, i);
        if (word_leaf(bind, operand) || expected_by_rule(solver, apply, operand)) {
            continue;
        }
        const MsfParserNode *first = node(bind, operand);
        for (uint32_t j = 0; outer_kind(solver, first->kind) && j < first->nkids; j++) {
            if (!word_leaf(bind, kid(bind, first, j))) {
                return report_expression_anchor(solver, kid(bind, first, j), 0);
            }
        }
        return report_expression_anchor(solver, operand, 0);
    }
    return node(bind, value)->first;
}

uint32_t report_effect_anchor(Solver *solver, int32_t rule, uint32_t node_id) {
    Bind *bind = solver->bind;
    if (rule < 0 || !bind->rules->converts[rule].anchored || bind->rules->converts[rule].with < 0) {
        return report_expression_anchor(solver, node_id, 0);
    }

    const MsfSemaConverts *converts = &bind->rules->converts[rule];
    uint32_t owner = report_nearest_around_of_kind(bind, node_id, converts->node);
    const MsfParserNode *owner_node = owner == UINT32_MAX ? NULL : node(bind, owner);
    for (uint32_t i = 0; owner_node && i < owner_node->nkids; i++) {
        if (node(bind, kid(bind, owner_node, i))->kind == converts->with) {
            return node(bind, kid(bind, owner_node, i))->first;
        }
    }
    return report_expression_anchor(solver, node_id, 0);
}
