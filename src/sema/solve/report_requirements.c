/*
 * report_requirements.c
 *
 * Post-solve generic requirement and declaration-level solver diagnostics (`report_same_types`,
 * `report_opaque_differs`, `report_call_constraints`, `report_needs`, `report_generic_conflicts`).
 *
 * Core question: once expression solving finishes, which generic `where`/same-type/protocol-bound
 * or opaque-return requirements are violated? Shared helpers live in `report.c`.
 */
#include "internal.h"

/* The fields of each entry of Solver.opaque_values (places.c): the opaque place's type node, the
   value's node, the rule's `differs` diag as an int32 (-1 none). */
enum { OPAQUE_PLACE, OPAQUE_VALUE, OPAQUE_DIFFERS, OPAQUE_FIELDS };

/* ── Once all is solved ───────────────────────────────────────────────── */

/* The `typed` diag of the `same` rule of the nearest node, from `at` out, that one is for; -1
   none. */
static int16_t same_typed_diag(Bind *bind, uint32_t at) {
    for (uint32_t id = at; id != UINT32_MAX; id = bind->parent[id]) {
        int32_t r = msf_sema_chain_first(&bind->rules->by_same, node(bind, id)->kind);
        if (r >= 0) {
            return bind->rules->sames[r].typed;
        }
    }
    return -1;
}


/*
 * Each later binding of a name in patterns (`same … typed`: MsfDecl.same_as, the first's + 1) of
 * another type than the first one's, both known through and not alike: the rule's `typed` diag at
 * the later one's name, {name} its type, {other} the first's. Tests neither members_closed nor
 * guessed.
 */
void report_same_types(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    for (size_t d = 0; d < out->ndecls; d++) {
        const MsfDecl *decl = &out->decls[d];
        if (!decl->same_as || !opt_has(solver->of_decl[d]) ||
            !opt_has(solver->of_decl[decl->same_as - 1]) || decl->node == UINT32_MAX) {
            continue;
        }
        int16_t diag = same_typed_diag(bind, decl->node);
        uint32_t later = opt_get(solver->of_decl[d]),
                 first = opt_get(solver->of_decl[decl->same_as - 1]);
        MsfSemaTy later_ty, first_ty;
        if (diag < 0 || !fully_known(solver, later, 0) || !fully_known(solver, first, 0) ||
            alike(solver, later, first, 0) || !export_type(solver, later, &later_ty, 0) ||
            !export_type(solver, first, &first_ty, 0)) {
            continue;
        }
        uint32_t later_text = ty_spelled(bind, later_ty, true),
                 first_text = ty_spelled(bind, first_ty, true);
        if (later_text != MSF_SEMA_NO_NAME && first_text != MSF_SEMA_NO_NAME) {
            add_diagnostic(
                bind,
                (MsfSemaDiag){ (uint32_t)diag, decl->token, later_text, first_text, MSF_SEMA_NO_NAME }
            );
        }
    }
}


/*
 * An opaque place (`-> some P`) of values of more than one type (Solver.opaque_values): when its
 * first value's type and a later one's are known through and not alike, its rule's `differs` diag
 * at the declaration's name, {name} the type as written; once per place. Tests neither
 * members_closed nor guessed.
 */
void report_opaque_differs(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;
    const uint32_t *values = solver->opaque_values;
    for (size_t i = 0; i + 2 < solver->nopaque_values; i += OPAQUE_FIELDS) {
        uint32_t place = values[i + OPAQUE_PLACE], value = values[i + OPAQUE_VALUE];
        int32_t diag = (int32_t)values[i + OPAQUE_DIFFERS];
        bool first = true; /* the place's first value: the others after it */
        for (size_t e = 0; e < i && first; e += OPAQUE_FIELDS) {
            first = values[e + OPAQUE_PLACE] != place;
        }
        if (diag < 0 || !first || !opt_has(solver->of_node[value])) {
            continue;
        }

        uint32_t type = opt_get(solver->of_node[value]);
        bool differs = false;
        for (size_t e = i + OPAQUE_FIELDS; e + 2 < solver->nopaque_values && !differs;
             e += OPAQUE_FIELDS) {
            uint32_t other = values[e + OPAQUE_VALUE];
            differs = values[e + OPAQUE_PLACE] == place && opt_has(solver->of_node[other]) &&
                      fully_known(solver, type, 0) &&
                      fully_known(solver, opt_get(solver->of_node[other]), 0) &&
                      !alike(solver, type, opt_get(solver->of_node[other]), 0);
        }
        uint32_t decl = decl_typed_by(bind, place);
        if (!differs || decl == UINT32_MAX) {
            continue;
        }

        uint32_t written = ty_spelled(bind, type_node_ty(bind, solver->chains, place, 0), true);
        if (written != MSF_SEMA_NO_NAME) {
            add_diagnostic(
                bind, (MsfSemaDiag){ (uint32_t)diag, out->decls[decl].token, written, MSF_SEMA_NO_NAME,
                                     MSF_SEMA_NO_NAME }
            );
        }
    }
}


/* ── Solver-backed generic call constraints & `needs` ──────────────────── */

static bool plain_value_nominal(Bind *bind, MsfSemaTy t) {
    int32_t rule = bind->rules->values_converts_rule;
    uint32_t kind;
    bool final;
    return t.kind == MSF_SEMA_TY_NOMINAL && !t.nargs && !t.guess && rule >= 0 &&
           kind_of_type(bind, t.name, &kind, &final) &&
           spelled_name(bind, kind, bind->rules->converts[rule].values);
}

static uint32_t unaliased_nominal_name(Bind *bind, uint32_t name) {
    for (uint32_t depth = 0; depth < 8; depth++) {
        uint32_t next = name;
        for (size_t a = 0; a < bind->out->naliases && next == name; a++) {
            const MsfSemaTypeAlias *alias = &bind->out->aliases[a];
            if (alias->name == name && alias->plain && !alias->nested) {
                next = alias->type;
            }
        }
        if (next == name) {
            next = aliased_type_name(bind, name);
        }
        if (next == name) {
            break;
        }
        name = next;
    }
    return name;
}

static bool sure_constraint_arg_node(Bind *bind, uint32_t arg) {
    const MsfParserNode *n = node(bind, arg);
    uint32_t leaf = n->kind == MSF_PARSER_LEAF ? arg
                    : node_has_kind_flag(bind, n->kind, MSF_SEMA_NK_CHAIN) && n->nkids
                        ? kid(bind, n, 0)
                        : UINT32_MAX;
    MsfSemaRef ref;
    if (leaf == UINT32_MAX || node(bind, leaf)->kind != MSF_PARSER_LEAF ||
        !ref_at(bind, node(bind, leaf)->first, &ref) || ref.count != 1) {
        return false;
    }
    uint32_t kind, t = bind->out->targets[ref.first];
    bool final;
    if (kind_of_type(bind, ref.name, &kind, &final)) {
        return true;
    }
    const MsfSemaTyped *rule = t == MSF_SEMA_OUTSIDE || msf_sema_is_place(t)
                                   ? NULL
                                   : typed_rule(bind, &bind->out->decls[t]);
    return leaf == arg && rule && rule->how == MSF_SEMA_TYPED_TYPE;
}

static bool module_top_shares_name(const Bind *bind, uint32_t name) {
    uint32_t len;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    uint8_t copy[256];
    if (!text || len > sizeof copy) {
        return true;
    }
    memcpy(copy, text, len);
    for (size_t u = 1; u < bind->nuniverse; u++) {
        const MsfModule *m = bind->universe[u];
        uint32_t found = msf_names_find(&m->names, copy, len);
        if (found != UINT32_MAX && chain(&m->top_by_name, found) >= 0) {
            return true;
        }
    }
    return false;
}

static bool own_outermost_func_target(const Bind *bind, uint32_t t) {
    if (t == MSF_SEMA_OUTSIDE || msf_sema_is_place(t)) {
        return false;
    }
    const MsfDecl *d = &bind->out->decls[t];
    for (int32_t o = bind->decl_chains ? chain(bind->decl_chains, chain_key(0, d->name)) : -1;
         o >= 0; o = bind->out->decls[o].next) {
        if ((uint32_t)o != t) {
            return false;
        }
    }
    return d->scope == 0 && bind->parent[d->node] != UINT32_MAX &&
           node(bind, bind->parent[d->node])->kind == bind->rules->constrains.node &&
           !module_top_shares_name(bind, d->name);
}

static bool decision_solved_arg(Solver *solver, uint32_t arg_node, MsfSemaTy *out_ty, uint32_t *out_st) {
    if (arg_node == NONE || !opt_has(solver->of_node[arg_node])) {
        return false;
    }
    uint32_t st = follow_bindings(solver, opt_get(solver->of_node[arg_node]));
    if (solver->types[st].guessed || !export_type(solver, st, out_ty, 0) || out_ty->guess) {
        return false;
    }
    if (out_st) {
        *out_st = st;
    }
    return true;
}

void report_call_constraints(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;
    if (rules->constrains.diag < 0 || !bind->members_closed) {
        return;
    }

    for (uint32_t di = 0; di < solver->nraw_decisions; di++) {
        const RawDecision *dec = &solver->raw_decisions[di];
        if (!dec->call || dec->initializer || dec->on_guess || dec->node == NONE ||
            dec->target == NONE || dec->target == MSF_SEMA_OUTSIDE ||
            (dec->how != MSF_SEMA_DECIDED_ONE && dec->how != MSF_SEMA_DECIDED_RECOVERY)) {
            continue;
        }
        const Constraint *choice = &solver->constraints[dec->constraint];
        if (choice->kind != CONSTRAINT_CHOICE || choice->as.choice.is_operator ||
            choice->as.choice.open || dec->base != NONE) {
            continue;
        }

        bool own_func = own_outermost_func_target(bind, dec->target);
        bool mod_top = msf_sema_is_place(dec->target) &&
                       bind->place_from.v[msf_sema_place_index(dec->target)].from == FROM_TOP &&
                       (dec->how == MSF_SEMA_DECIDED_ONE || dec->how == MSF_SEMA_DECIDED_RECOVERY);
        if (!own_func && !mod_top) {
            continue;
        }

        bool has_trailing = false;
        for (uint32_t a = 0; a < dec->nargs; a++) {
            const RawArg *ra = &solver->raw_args[dec->args + a];
            if (ra->trailing || ra->param == UINT32_MAX || ra->param >= dec->nparams) {
                has_trailing = true;
                break;
            }
        }
        if (has_trailing) {
            continue;
        }

        uint32_t anchor = node(bind, dec->node)->first;
        bool reported_conflict = false;
        if (rules->constrains.conflicting >= 0) {
            for (uint32_t k = 0; k < dec->nargs && !reported_conflict; k++) {
                const RawArg *ak_raw = &solver->raw_args[dec->args + k];
                MsfSemaTy pk = solver->raw_params[dec->params + ak_raw->param].declared;
                if (pk.kind != MSF_SEMA_TY_GENERIC_PARAM || pk.pack || pk.nargs || pk.guess) {
                    continue;
                }
                MsfSemaTy ak;
                if (!decision_solved_arg(solver, ak_raw->node, &ak, NULL) ||
                    !plain_value_nominal(bind, ak)) {
                    continue;
                }
                for (uint32_t j = k + 1; j < dec->nargs; j++) {
                    const RawArg *aj_raw = &solver->raw_args[dec->args + j];
                    MsfSemaTy pj = solver->raw_params[dec->params + aj_raw->param].declared;
                    if (pj.kind != MSF_SEMA_TY_GENERIC_PARAM || pj.name != pk.name || pj.pack ||
                        pj.nargs || pj.guess) {
                        continue;
                    }
                    MsfSemaTy aj;
                    if (!decision_solved_arg(solver, aj_raw->node, &aj, NULL) ||
                        !plain_value_nominal(bind, aj) || same_ty(bind, ak, aj) != SAME_NO ||
                        interconverts_pair(bind, ak.name, aj.name) ||
                        unaliased_nominal_name(bind, ak.name) ==
                            unaliased_nominal_name(bind, aj.name)) {
                        continue;
                    }
                    uint32_t one = ty_spelled(bind, ak, true);
                    uint32_t other = ty_spelled(bind, aj, true);
                    if (one != MSF_SEMA_NO_NAME && other != MSF_SEMA_NO_NAME) {
                        add_diagnostic(
                            bind, (MsfSemaDiag){ (uint32_t)rules->constrains.conflicting, anchor,
                                                 pk.name, one, other }
                        );
                        reported_conflict = true;
                        break;
                    }
                }
            }
        }
        if (reported_conflict || !own_func) {
            continue;
        }

        for (uint32_t k = 0; k < dec->nargs; k++) {
            const RawArg *ak_raw = &solver->raw_args[dec->args + k];
            MsfSemaTy pt = solver->raw_params[dec->params + ak_raw->param].declared;
            MsfSemaTy gp =
                msf_sema_ty_is_metatype(pt) ? msf_sema_ty_inner(bind->out->tyargs, pt) : pt;
            if (gp.kind != MSF_SEMA_TY_GENERIC_PARAM || gp.bound == MSF_SEMA_NO_NAME ||
                !type_is_protocol(bind, gp.bound)) {
                continue;
            }
            if (literal_of(bind, ak_raw->node) >= 0 ||
                !sure_constraint_arg_node(bind, ak_raw->node)) {
                continue;
            }
            MsfSemaTy at;
            uint32_t st = NONE;
            if (!decision_solved_arg(solver, ak_raw->node, &at, &st)) {
                continue;
            }
            if (msf_sema_ty_is_metatype(pt)) {
                if (!msf_sema_ty_is_metatype(at) || solver->types[st].kind != TYPE_METATYPE) {
                    continue;
                }
                at = msf_sema_ty_inner(bind->out->tyargs, at);
                st = follow_bindings(solver, type_arg(solver, st, 0));
            }
            if (!plain_value_nominal(bind, at) || !solver_type_surely_lacks(solver, st, gp.bound)) {
                continue;
            }
            uint32_t have = ty_spelled(bind, at, true);
            if (have != MSF_SEMA_NO_NAME) {
                add_diagnostic(
                    bind, (MsfSemaDiag){ (uint32_t)rules->constrains.diag, anchor,
                                         bind->out->decls[dec->target].name, have, gp.bound }
                );
                break;
            }
        }
    }
}

static bool node_has_word_kid_in(Bind *bind, const MsfParserNode *n, MsfSemaList words) {
    for (uint32_t i = 0; i < n->nkids; i++) {
        uint32_t k = kid(bind, n, i);
        if (word_leaf(bind, k) && spelled_as(bind, &bind->tokens[node(bind, k)->first], words)) {
            return true;
        }
    }
    return false;
}

void report_needs(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;
    if (!rules->nneeds || !bind->members_closed) {
        return;
    }

    for (uint32_t id = 0; id < bind->tree->nnodes; id++) {
        if (node_is_dropped(bind, id)) {
            continue;
        }
        const MsfParserNode *n = node(bind, id);
        for (int32_t k = msf_sema_chain_first(&rules->by_needs, n->kind); k >= 0;
             k = rules->by_needs.next[k]) {
            const MsfSemaNeeds *rule = &rules->needs[k];
            uint32_t value = rule->diag >= 0 ? kid_in(bind, n, rule->field) : UINT32_MAX;
            if (value == UINT32_MAX ||
                (rule->words.n && node_has_word_kid_in(bind, n, rule->words) != rule->when_words)) {
                continue;
            }
            int32_t literal = literal_of(bind, value);
            MsfSemaTy t = ty_none();
            if (literal >= 0) {
                uint32_t lit_name = literal_type_name(bind, &rules->literals[literal]);
                t = lit_name != MSF_SEMA_NO_NAME ? named_ty(bind, MSF_SEMA_TY_NOMINAL, lit_name)
                                                 : ty_none();
            } else if (opt_has(solver->of_node[value])) {
                uint32_t st = follow_bindings(solver, opt_get(solver->of_node[value]));
                if (!solver->types[st].guessed) {
                    export_type(solver, st, &t, 0);
                }
            }
            if (!plain_value_nominal(bind, t)) {
                continue;
            }
            bool open = false;
            if (type_reaches(bind, t.name, rule->protocol, &open) || open) {
                continue;
            }
            bool conforms_any = false;
            for (uint32_t p = 0; p < rule->protocol.n && !conforms_any; p++) {
                uint32_t p_name = spelling_name(bind, rule->protocol, p);
                if (p_name != MSF_SEMA_NO_NAME && type_conforms_name(bind, t.name, p_name)) {
                    conforms_any = true;
                }
            }
            if (conforms_any) {
                continue;
            }
            uint32_t have = ty_spelled(bind, t, true);
            uint32_t want = spelling_name(bind, rule->protocol, 0);
            if (have != MSF_SEMA_NO_NAME && want != MSF_SEMA_NO_NAME) {
                add_diagnostic(
                    bind, (MsfSemaDiag){ (uint32_t)rule->diag, node(bind, value)->first, have, want,
                                         MSF_SEMA_NO_NAME }
                );
            }
        }
    }
}


/*
 * Reports declaration-level conflicting same-type requirements discovered by `GenericEnv`
 * (e.g. `func f<T: P>(...) where T.X == Int, T.X == String {}`), even when the function body
 * never references `T.X`. Consumes `GenericEnv` directly without duplicating contradiction logic.
 */
static void report_generic_conflict_in_scope(Solver *solver, uint32_t scope, int16_t diag) {
    Bind *bind = solver->bind;
    const MsfSemaResult *out = bind->out;
    const GenericEnv *env = generic_env_for_scope(bind, solver->chains, (int32_t)scope);
    if (!env || generic_env_status(env) != GENERIC_ENV_CONFLICT) {
        return;
    }
    MsfSemaTy first_ty = ty_none(), second_ty = ty_none();
    if (!generic_env_conflict_types(env, &first_ty, &second_ty)) {
        return;
    }
    uint32_t first_text = ty_spelled(bind, first_ty, true);
    uint32_t second_text = ty_spelled(bind, second_ty, true);
    if (first_text == MSF_SEMA_NO_NAME || second_text == MSF_SEMA_NO_NAME) {
        return;
    }
    uint32_t tok = out->scopes[scope].node < bind->tree->nnodes
                       ? node(bind, out->scopes[scope].node)->first
                       : 0;
    for (size_t d = 0; d < out->ndecls; d++) {
        if (out->decls[d].own == (int32_t)scope) {
            tok = out->decls[d].token;
            break;
        }
    }
    add_diagnostic(
        bind, (MsfSemaDiag){ (uint32_t)diag, tok, first_text, second_text, MSF_SEMA_NO_NAME }
    );
}


static void add_unique_scope(U32Buf *scopes, uint32_t scope, bool *oom) {
    const uint32_t *items = u32_buf_cdata(scopes);
    for (uint32_t k = 0; k < scopes->count; k++) {
        if (items[k] == scope) {
            return;
        }
    }
    u32_buf_push(scopes, scope, oom);
}


void report_generic_conflicts(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaResult *out = bind->out;
    int32_t rule = bind->rules->values_converts_rule;
    if (rule < 0) {
        return;
    }
    int16_t diag = bind->rules->converts[rule].diag;
    if (diag < 0) {
        return;
    }
    U32Buf scopes = { 0 };
    for (size_t i = 0; i < out->nequates && !solver->out_of_memory; i++) {
        if (out->equates[i].scope < out->nscopes) {
            add_unique_scope(&scopes, out->equates[i].scope, &solver->out_of_memory);
        }
    }
    for (size_t d = 0; d < out->ndecls && !solver->out_of_memory; d++) {
        if (out->decls[d].parameter && out->decls[d].scope < out->nscopes) {
            add_unique_scope(&scopes, out->decls[d].scope, &solver->out_of_memory);
        }
    }
    const uint32_t *items = u32_buf_cdata(&scopes);
    for (uint32_t i = 0; i < scopes.count && !solver->out_of_memory; i++) {
        report_generic_conflict_in_scope(solver, items[i], diag);
    }
    u32_buf_free(&scopes);
}


/* ── Body-level pack expansion same-shape check ────────────────────────── */

enum { PACK_DEPTH_LIMIT = 32 };

static void collect_solver_pack_params(
    Solver *solver, uint32_t type, U32Buf *names, int depth
) {
    if (depth > PACK_DEPTH_LIMIT) {
        return;
    }
    type = follow_bindings(solver, type);
    const SolverType *st = &solver->types[type];
    if (st->kind == TYPE_PACK_EXPANSION) {
        return;
    }
    if (st->kind == TYPE_PARAMETER && st->as.param.pack) {
        const uint32_t *items = u32_buf_cdata(names);
        for (uint32_t i = 0; i < names->count; i++) {
            if (items[i] == st->name) {
                return;
            }
        }
        u32_buf_push(names, st->name, &solver->out_of_memory);
        return;
    }
    for (uint32_t i = 0; i < st->nargs; i++) {
        collect_solver_pack_params(solver, type_arg(solver, type, i), names, depth + 1);
    }
}

static uint32_t pack_uf_find(uint32_t *parent, uint32_t i) {
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

static void pack_uf_union(uint32_t *parent, uint32_t a, uint32_t b) {
    uint32_t ra = pack_uf_find(parent, a);
    uint32_t rb = pack_uf_find(parent, b);
    if (ra != rb) {
        parent[rb] = ra;
    }
}

static void collect_ty_pack_names_in_pattern(
    const Bind *bind,
    MsfSemaTy ty,
    const uint32_t *pack_names,
    uint32_t npacks,
    uint32_t *uf_parent,
    uint32_t *anchor,
    int depth
) {
    if (depth > PACK_DEPTH_LIMIT || ty.kind == MSF_SEMA_TY_NONE ||
        ty.kind == MSF_SEMA_TY_PACK_EXPANSION) {
        return;
    }
    if (ty.kind == MSF_SEMA_TY_GENERIC_PARAM && ty.pack) {
        for (uint32_t i = 0; i < npacks; i++) {
            if (pack_names[i] == ty.name) {
                if (*anchor == NONE) {
                    *anchor = i;
                } else {
                    pack_uf_union(uf_parent, *anchor, i);
                }
                break;
            }
        }
        return;
    }
    for (uint32_t i = 0; i < ty.nargs; i++) {
        collect_ty_pack_names_in_pattern(
            bind, bind->out->tyargs[ty.args + i], pack_names, npacks, uf_parent, anchor, depth + 1
        );
    }
}

static void merge_same_shape_from_ty(
    const Bind *bind,
    MsfSemaTy ty,
    const uint32_t *pack_names,
    uint32_t npacks,
    uint32_t *uf_parent,
    int depth
) {
    if (depth > PACK_DEPTH_LIMIT || ty.kind == MSF_SEMA_TY_NONE) {
        return;
    }
    if (ty.kind == MSF_SEMA_TY_PACK_EXPANSION && ty.nargs == 1) {
        uint32_t anchor = NONE;
        collect_ty_pack_names_in_pattern(
            bind, bind->out->tyargs[ty.args], pack_names, npacks, uf_parent, &anchor, 0
        );
    }
    for (uint32_t i = 0; i < ty.nargs; i++) {
        merge_same_shape_from_ty(
            bind, bind->out->tyargs[ty.args + i], pack_names, npacks, uf_parent, depth + 1
        );
    }
}

static uint32_t enclosing_scope_of_node(const Bind *bind, uint32_t node_id) {
    const MsfSemaResult *out = bind->out;
    for (uint32_t cur = node_id; cur != UINT32_MAX; cur = bind->parent[cur]) {
        for (size_t s = 0; s < out->nscopes; s++) {
            if (out->scopes[s].node == cur) {
                return (uint32_t)s;
            }
        }
    }
    return UINT32_MAX;
}

static bool scope_is_ancestor(const Bind *bind, uint32_t ancestor, uint32_t scope) {
    const MsfSemaResult *out = bind->out;
    for (int32_t cur = (int32_t)scope; cur >= 0 && (size_t)cur < out->nscopes;
         cur = out->scopes[cur].parent) {
        if ((uint32_t)cur == ancestor) {
            return true;
        }
    }
    return false;
}

/*
 * Checks every pack expansion expression (`repeat ...`) whose pattern references two or more
 * distinct rigid pack parameters: each pair must be linked by an enclosing declaration signature
 * pack expansion (establishing the same-shape requirement), else reports `pack_shape_diag`.
 */
void report_pack_shapes(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaResult *out = bind->out;
    int16_t diag = bind->rules->pack_shape_diag;
    if (diag < 0) {
        return;
    }

    for (uint32_t id = 0; id < bind->tree->nnodes && !solver->out_of_memory; id++) {
        if (node_is_dropped(bind, id)) {
            continue;
        }
        const MsfParserNode *n = node(bind, id);
        if (n->kind == MSF_PARSER_LEAF ||
            !node_has_kind_flag(bind, n->kind, MSF_SEMA_NK_THROUGH_PACK_EXP) ||
            !opt_has(solver->of_node[id])) {
            continue;
        }
        uint32_t exp_ty = follow_bindings(solver, opt_get(solver->of_node[id]));
        if (solver->types[exp_ty].kind != TYPE_PACK_EXPANSION || solver->types[exp_ty].nargs != 1) {
            continue;
        }

        U32Buf pack_names = { 0 };
        collect_solver_pack_params(solver, type_arg(solver, exp_ty, 0), &pack_names, 0);
        if (pack_names.count < 2 || solver->out_of_memory) {
            u32_buf_free(&pack_names);
            continue;
        }

        U32Buf uf = { 0 };
        if (!u32_buf_reserve(&uf, pack_names.count, &solver->out_of_memory)) {
            u32_buf_free(&pack_names);
            continue;
        }
        uint32_t *uf_parent = u32_buf_data(&uf);
        for (uint32_t i = 0; i < pack_names.count; i++) {
            uf_parent[i] = i;
        }

        uint32_t expr_scope = enclosing_scope_of_node(bind, id);
        const uint32_t *names = u32_buf_cdata(&pack_names);
        if (expr_scope != UINT32_MAX) {
            for (size_t d = 0; d < out->ndecls; d++) {
                const MsfDecl *decl = &out->decls[d];
                bool relevant = (decl->own >= 0 &&
                                 scope_is_ancestor(bind, (uint32_t)decl->own, expr_scope)) ||
                                (decl->scope < out->nscopes &&
                                 scope_is_ancestor(bind, decl->scope, expr_scope) &&
                                 decl->node != UINT32_MAX &&
                                 msf_sema_chain_first(
                                     &bind->rules->by_signature_param, node(bind, decl->node)->kind
                                 ) >= 0);
                if (!relevant) {
                    continue;
                }
                if (decl->type.kind != MSF_SEMA_TY_NONE) {
                    merge_same_shape_from_ty(
                        bind, decl->type, names, pack_names.count, uf_parent, 0
                    );
                }
            }
        }

        uint32_t root0 = pack_uf_find(uf_parent, 0);
        for (uint32_t i = 1; i < pack_names.count; i++) {
            if (pack_uf_find(uf_parent, i) != root0) {
                MsfSemaTy first = ty_generic_param(names[0], MSF_SEMA_NO_NAME);
                MsfSemaTy second = ty_generic_param(names[i], MSF_SEMA_NO_NAME);
                first.pack = true;
                second.pack = true;
                uint32_t first_text = ty_spelled(bind, first, true);
                uint32_t second_text = ty_spelled(bind, second, true);
                if (first_text != MSF_SEMA_NO_NAME && second_text != MSF_SEMA_NO_NAME) {
                    add_diagnostic(
                        bind, (MsfSemaDiag){ (uint32_t)diag, n->first, first_text, second_text,
                                             MSF_SEMA_NO_NAME }
                    );
                }
                break;
            }
        }
        u32_buf_free(&uf);
        u32_buf_free(&pack_names);
    }
}
