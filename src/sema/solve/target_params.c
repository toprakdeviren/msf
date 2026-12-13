/*
 * target_params.c
 *
 * Initializer naming, callee generic-parameter map construction (`callee_map`,
 * own-parameter hiding, pack/unmodeled parameter detection, unnamed own
 * generic parameters, `keep_callee_parameters`), and enclosing extension
 * same-type requirement satisfaction (`target_equates_hold`).
 *
 * Candidate value/function solver-type construction (`target_type`) lives in
 * target_type.c; bare name typing and call argument matching live in names.c.
 */

#include "internal.h"


/* Maximum recursion depth when scanning signature types for unmodeled pack parameters. */
enum { UNMODELED_DEPTH = 4 };


/* ============================================================================
 * INITIALIZER MEMBER NAMES
 * ============================================================================ */

uint32_t initializer_name(Bind *bind) {
    return vocab_name(bind, bind->rules->vocab_init_member);
}

bool init_name(Bind *bind, uint32_t name) {
    return vocab_equals_name(bind, bind->rules->vocab_init_member, name);
}

bool implicit_init_target(Solver *solver, uint32_t target, uint32_t base) {
    Bind *bind = solver->bind;
    if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target) || base == NONE ||
        solver->types[base].kind != TYPE_NOMINAL) {
        return false;
    }
    const MsfDecl *decl = &bind->out->decls[target];
    const MsfSemaTyped *rule = typed_rule(bind, decl);
    return !decl->implicit && rule && rule->how == MSF_SEMA_TYPED_ITSELF &&
           msf_sema_ty_is_metatype(decl->type) &&
           msf_sema_ty_inner(bind->out->tyargs, decl->type).name == solver->types[base].name;
}


/* ============================================================================
 * CALLEE GENERIC PARAMETER MAP AND RESULT SUBSTITUTION
 * ============================================================================ */

uint32_t target_callee_base(Solver *solver, uint32_t base) {
    base = follow_bindings(solver, base);
    if (base != NONE && solver->types[base].kind == TYPE_METATYPE) {
        base = follow_bindings(solver, type_arg(solver, base, 0));
    }
    return base;
}

TypeParamMap target_callee_map(Solver *solver, uint32_t base, uint32_t target) {
    Bind *bind = solver->bind;
    TypeParamMap type_params = {
        .count = 0,
        .fresh = !solver->rigid_callee,
        .owner = target_owner_name(bind, target),
    };
    if (base == NONE) {
        return type_params;
    }

    const SolverType *type = &solver->types[base];
    if ((type->kind == TYPE_NOMINAL || type->kind == TYPE_OPTIONAL) && type->nargs) {
        uint32_t owner = type->kind == TYPE_OPTIONAL ? optional_type_name(bind) : type->name;
        U32Buf names = { 0 };
        uint32_t count = type_is_protocol(bind, owner) ? primary_params_of(bind, owner, &names)
                                                       : context_params_of(bind, owner, type->nargs, &names);
        const uint32_t *name_items = u32_buf_cdata(&names);
        for (uint32_t i = 0; i < count && i < type->nargs; i++) {
            type_param_map_add(solver, &type_params, name_items[i], type_arg(solver, base, i));
        }
        u32_buf_free(&names);
    } else if (type->kind == TYPE_EXISTENTIAL && type->nargs == 1) {
        uint32_t proto = follow_bindings(solver, type_arg(solver, base, 0));
        const SolverType *pt = &solver->types[proto];
        if (pt->kind == TYPE_NOMINAL && pt->nargs) {
            U32Buf names = { 0 };
            uint32_t count = context_params_of(bind, pt->name, pt->nargs, &names);
            const uint32_t *name_items = u32_buf_cdata(&names);
            for (uint32_t i = 0; i < count && i < pt->nargs; i++) {
                type_param_map_add(solver, &type_params, name_items[i], type_arg(solver, proto, i));
            }
            u32_buf_free(&names);
        }
    }

    uint32_t self = self_name(bind);
    if (self != MSF_SEMA_NO_NAME) {
        type_param_map_add(solver, &type_params, self, base);
    }

    if (type_is_param_like(type) || type->kind == TYPE_NOMINAL ||
        type->kind == TYPE_EXISTENTIAL || type->kind == TYPE_OPAQUE) {
        type_params.self = opt_some(base);
    }
    return type_params;
}

static uint32_t wrap_solver_optionals(Solver *solver, uint32_t inner, uint32_t depth, bool outer_iuo) {
    uint32_t cur = inner;
    for (uint32_t o = 0; o < depth; o++) {
        cur = make_optional(solver, cur);
        if (o + 1 == depth && outer_iuo && solver->types[cur].kind == TYPE_OPTIONAL) {
            solver->types[cur].as.optional.implicit = true;
        }
    }
    return cur;
}

uint32_t target_owner_applied(
    Solver *solver, MsfSemaTy said, uint32_t owner, TypeParamMap *type_params
) {
    Bind *bind = solver->bind;
    uint32_t opt_depth = 0;
    bool outer_iuo = false;
    MsfSemaTy core = msf_sema_ty_peel_optionals(bind->out->tyargs, said, &opt_depth, &outer_iuo);
    U32Buf names = { 0 };
    uint32_t count = 0, outer_n = 0;
    if (core.kind != MSF_SEMA_TY_NOMINAL || core.nargs || core.name != owner ||
        owner == MSF_SEMA_NO_NAME ||
        (count = outer_and_own_params(bind, owner, &names, &outer_n)) == 0 ||
        count == outer_n) {
        u32_buf_free(&names);
        return NONE;
    }

    U32Buf args = { 0 };
    if (!u32_buf_reserve(&args, count, &solver->out_of_memory)) {
        u32_buf_free(&names);
        return solver->error_type;
    }
    const uint32_t *name_items = u32_buf_cdata(&names);
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t i = 0; i < count; i++) {
        arg_items[i] = instantiate_type(
            solver, ty_generic_param(name_items[i], MSF_SEMA_NO_NAME), type_params, 0
        );
    }
    uint32_t applied = make_type(solver, TYPE_NOMINAL, owner, arg_items, count);
    if (outer_n > 0 && solver->types[applied].kind == TYPE_NOMINAL) {
        solver->types[applied].as.nominal.outer = outer_n;
    }
    u32_buf_free(&names);
    u32_buf_free(&args);
    return wrap_solver_optionals(solver, applied, opt_depth, outer_iuo);
}

uint32_t target_call_result(
    Solver *solver, MsfSemaTy said, uint32_t base, TypeParamMap *type_params
) {
    Bind *bind = solver->bind;
    if (type_params->owner != MSF_SEMA_NO_NAME) {
        uint32_t applied = target_owner_applied(solver, said, type_params->owner, type_params);
        if (applied != NONE) {
            return applied;
        }
    }
    uint32_t opt_depth = 0;
    bool outer_iuo = false;
    MsfSemaTy core = msf_sema_ty_peel_optionals(bind->out->tyargs, said, &opt_depth, &outer_iuo);
    U32Buf names = { 0 };
    uint32_t count = 0, outer_n = 0;
    bool bare_self = (core.kind == MSF_SEMA_TY_GENERIC_PARAM || core.kind == MSF_SEMA_TY_DYNAMIC_SELF) &&
                     core.name == self_name(bind) && !core.nargs &&
                     base != NONE && solver->types[base].kind == TYPE_NOMINAL &&
                     !solver->types[base].nargs;
    if (!bare_self ||
        (count = outer_and_own_params(bind, solver->types[base].name, &names, &outer_n)) == 0 ||
        count == outer_n) {
        u32_buf_free(&names);
        return instantiate_type(solver, said, type_params, 0);
    }

    U32Buf args = { 0 };
    uint32_t owner = solver->types[base].name;
    if (!u32_buf_reserve(&args, count, &solver->out_of_memory)) {
        u32_buf_free(&names);
        return solver->error_type;
    }
    const uint32_t *name_items = u32_buf_cdata(&names);
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t i = 0; i < count; i++) {
        arg_items[i] = instantiate_type(
            solver, ty_generic_param(name_items[i], MSF_SEMA_NO_NAME), type_params, 0
        );
    }
    uint32_t result = make_type(solver, TYPE_NOMINAL, owner, arg_items, count);
    if (outer_n > 0 && solver->types[result].kind == TYPE_NOMINAL) {
        solver->types[result].as.nominal.outer = outer_n;
    }
    u32_buf_free(&names);
    u32_buf_free(&args);
    return wrap_solver_optionals(solver, result, opt_depth, outer_iuo);
}


/* ============================================================================
 * OWN GENERIC PARAMETERS, PACKS, AND `keep_callee_parameters`
 * ============================================================================ */

static void module_own_parameters(Solver *solver, uint32_t target, TypeParamMap *type_params) {
    Bind *bind = solver->bind;
    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from == FROM_MODULE) {
        return;
    }

    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *declaration = module_decl_at(module, place->from, place->index);
    for (uint32_t k = 0; k < declaration->nparams; k++) {
        uint32_t name =
            msf_names_add_from(bind->names, &module->names, module->params.v[declaration->params + k]);
        if (name == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return;
        }
        if (!type_param_map_add_own(solver, type_params, name)) {
            return;
        }
        const uint32_t *names = type_param_names(type_params);
        for (uint32_t i = 0; i < type_params->count; i++) {
            if (names[i] == name) {
                type_param_map_remove(type_params, i);
                break;
            }
        }
    }
}

void target_hide_own_parameters(Solver *solver, uint32_t target, TypeParamMap *type_params) {
    const MsfSemaResult *out = solver->bind->out;
    if (target != MSF_SEMA_OUTSIDE && msf_sema_is_place(target)) {
        module_own_parameters(solver, target, type_params);
        return;
    }
    if (target == MSF_SEMA_OUTSIDE) {
        return;
    }

    int32_t scope = own_scope(solver->bind, &out->decls[target]);
    type_params->own_scope = scope >= 0 ? opt_some((uint32_t)scope) : OPT_NONE;
    for (uint32_t i = 0; scope >= 0 && i < type_params->count;) {
        const uint32_t *names = type_param_names(type_params);
        bool hidden = false;
        for (int32_t decl = chain(solver->chains, chain_key((uint32_t)scope, names[i]));
             decl >= 0 && !hidden; decl = out->decls[decl].next) {
            hidden = out->decls[decl].parameter;
        }
        if (!hidden) {
            i++;
            continue;
        }
        type_param_map_remove(type_params, i);
    }
}

static bool equated(const MsfSemaEquate *equates, uint32_t nequates, uint32_t name) {
    for (uint32_t i = 0; i < nequates; i++) {
        if ((equates[i].left.kind == MSF_SEMA_TY_GENERIC_PARAM && equates[i].left.name == name) ||
            (equates[i].right.kind == MSF_SEMA_TY_GENERIC_PARAM && equates[i].right.name == name)) {
            return true;
        }
    }
    return false;
}

static bool
named_by_unmodeled(const Bind *bind, MsfSemaTy type, uint32_t name, bool under_unmodeled, int depth) {
    under_unmodeled |= type.guess || msf_sema_ty_is_pack_expansion(type) || type.pack;
    if (under_unmodeled && !type.nargs &&
        (type.kind == MSF_SEMA_TY_GENERIC_PARAM || type.kind == MSF_SEMA_TY_NOMINAL) &&
        type.name == name) {
        return true;
    }
    for (uint32_t i = 0; depth < UNMODELED_DEPTH && i < type.nargs; i++) {
        if (named_by_unmodeled(
                bind, bind->out->tyargs[type.args + i], name, under_unmodeled, depth + 1
            )) {
            return true;
        }
    }
    return false;
}

static bool signature_names_unmodeled(
    const Bind *bind, const MsfSemaParam *params, uint32_t nparams, uint32_t name
) {
    for (uint32_t i = 0; i < nparams; i++) {
        if (named_by_unmodeled(bind, params[i].type, name, false, 0)) {
            return true;
        }
    }
    return false;
}

bool declared_as_pack(const Bind *bind, uint32_t leaf) {
    uint32_t declaring = bind->parent[leaf];
    if (declaring == UINT32_MAX) {
        return false;
    }
    const MsfParserNode *declaring_node = node(bind, declaring);
    for (uint32_t i = 0; i < declaring_node->nkids; i++) {
        uint32_t word = kid(bind, declaring_node, i);
        if (word_leaf(bind, word) &&
            spelled_as(bind, &bind->tokens[node(bind, word)->first], bind->rules->all_pack_words)) {
            return true;
        }
    }
    return false;
}

static bool module_name_equals(
    const MsfModule *module,
    uint32_t mod_name,
    const uint8_t *want_text,
    uint32_t want_len
) {
    if (mod_name == MSF_SEMA_NO_NAME) {
        return false;
    }
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(&module->names, mod_name, &len);
    return same_bytes(text, len, want_text, want_len);
}

static bool module_ty_names_pack(
    const MsfModule *module,
    MsfSemaTy ty,
    const uint8_t *want_text,
    uint32_t want_len,
    int depth
) {
    if (depth > 8 || ty.kind == MSF_SEMA_TY_NONE) {
        return false;
    }
    if (ty.kind == MSF_SEMA_TY_GENERIC_PARAM && ty.pack &&
        module_name_equals(module, ty.name, want_text, want_len)) {
        return true;
    }
    if (ty.kind == MSF_SEMA_TY_PACK_EXPANSION && ty.nargs == 1) {
        MsfSemaTy pat = module->tyargs.v[ty.args];
        if ((pat.kind == MSF_SEMA_TY_GENERIC_PARAM || pat.kind == MSF_SEMA_TY_NOMINAL) &&
            module_name_equals(module, pat.name, want_text, want_len)) {
            return true;
        }
    }
    for (uint32_t i = 0; i < ty.nargs; i++) {
        if (module_ty_names_pack(
                module, module->tyargs.v[ty.args + i], want_text, want_len, depth + 1
            )) {
            return true;
        }
    }
    return false;
}

bool target_unmodeled_parameter(Solver *solver, uint32_t target, uint32_t name) {
    Bind *bind = solver->bind;
    const MsfSemaResult *out = bind->out;
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    if (msf_sema_is_place(target)) {
        const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
        if (from->from != FROM_TOP && from->from != FROM_MEMBER) {
            return false;
        }
        uint32_t want_len = 0;
        const uint8_t *want_text = msf_names_text(bind->names, name, &want_len);
        if (!want_text) {
            return false;
        }
        const MsfModule *module = bind->universe[from->module];
        const ModuleDecl *md = module_decl_at(module, from->from, from->index);
        if (module_ty_names_pack(module, md->type, want_text, want_len, 0)) {
            return true;
        }
        for (uint32_t s = 0; md->sig != MSF_SEMA_NO_NAME && s < md->nsig; s++) {
            if (module_ty_names_pack(
                    module, module->sigs.v[md->sig + s].type, want_text, want_len, 0
                )) {
                return true;
            }
        }
        if (from->from == FROM_MEMBER) {
            for (size_t t = 0; t < module->types.n; t++) {
                const ModuleType *mt = &module->types.v[t];
                if (from->index < mt->members || from->index >= mt->members + mt->nmembers) {
                    continue;
                }
                for (uint32_t g = 0; g < mt->ngenerics; g++) {
                    const ModuleDecl *gd = &module->members.v[mt->members + mt->nmembers + g];
                    if (gd->type.pack &&
                        module_name_equals(module, gd->name, want_text, want_len)) {
                        return true;
                    }
                }
            }
        }
        return false;
    }
    const FileDecls *file = file_decls(bind);
    if (target >= out->ndecls || !file) {
        return false;
    }
    int32_t from =
        out->decls[target].own >= 0 ? out->decls[target].own : (int32_t)out->decls[target].scope;
    for (int32_t scope = from; scope >= 0; scope = out->scopes[scope].parent) {
        for (int32_t decl = chain(&file->by_scope, (uint32_t)scope); decl >= 0;
             decl = file->by_scope.next[decl]) {
            if (out->decls[decl].parameter && out->decls[decl].name == name) {
                return declared_as_pack(solver->bind, out->decls[decl].node);
            }
        }
    }
    return false;
}

void target_add_unnamed_own_parameters(
    Solver *solver,
    uint32_t target,
    TypeParamMap *type_params,
    const MsfSemaParam *params,
    uint32_t nparams
) {
    const MsfSemaResult *out = solver->bind->out;
    if (target == MSF_SEMA_OUTSIDE || msf_sema_is_place(target) || !opt_has(type_params->own_scope)) {
        return;
    }

    EquateBuf equates = { 0 };
    uint32_t nequates = target_own_equates(solver->bind, target, &equates);
    const MsfSemaEquate *eq_items = equate_buf_cdata(&equates);
    const FileDecls *file = file_decls(solver->bind);
    for (int32_t decl = file ? chain(&file->by_scope, opt_get(type_params->own_scope)) : -1; decl >= 0;
         decl = file->by_scope.next[decl]) {
        if (out->decls[decl].parameter && map_find(type_params, out->decls[decl].name) == NONE &&
            !equated(eq_items, nequates, out->decls[decl].name) &&
            !signature_names_unmodeled(solver->bind, params, nparams, out->decls[decl].name)) {
            instantiate_type(
                solver, ty_generic_param(out->decls[decl].name, MSF_SEMA_NO_NAME), type_params, 0
            );
        }
    }
    equate_buf_free(&equates);
}

void keep_callee_parameters(Solver *solver, const TypeParamMap *type_params, uint32_t named) {
    if (!type_params->count) {
        solver->ncallee = 0;
        solver->callee_named = 0;
        return;
    }
    if (!solver_reserve_callee(solver, type_params->count)) {
        solver->ncallee = 0;
        solver->callee_named = 0;
        return;
    }
    const uint32_t *names = type_param_names(type_params);
    const uint32_t *types = type_param_types(type_params);
    for (uint32_t i = 0; i < type_params->count; i++) {
        solver->callee[i] = (CalleeParam){
            .name = names[i],
            .type = types[i],
            .own = declared_by_candidate(solver, type_params, names[i]),
        };
    }
    solver->ncallee = type_params->count;
    solver->callee_named = named;
}


/* ============================================================================
 * ENCLOSING EXTENSION SAME-TYPE REQUIREMENT SATISFACTION
 * ============================================================================ */

static bool not_given(Solver *solver, MsfSemaTy side, const TypeParamMap *type_params) {
    return (side.kind == MSF_SEMA_TY_NOMINAL || side.kind == MSF_SEMA_TY_GENERIC_PARAM) &&
           !side.nargs && !side.top && map_find(type_params, side.name) == NONE &&
           !type_named(solver->bind, side.name);
}

static bool own_parameter_member(Solver *solver, MsfSemaTy side, const TypeParamMap *type_params) {
    if (side.kind != MSF_SEMA_TY_DEPENDENT_MEMBER) {
        return false;
    }
    MsfSemaTy root = ty_none();
    uint32_t parts[DEP_MAX_PARTS];
    if (!ty_dependent_parts(solver->bind->out->tyargs, side, &root, parts, DEP_MAX_PARTS)) {
        return false;
    }
    if (root.kind != MSF_SEMA_TY_GENERIC_PARAM && root.kind != MSF_SEMA_TY_NOMINAL) {
        return false;
    }
    return map_find(type_params, root.name) == NONE &&
           (declared_by_candidate(solver, type_params, root.name) ||
            !type_named(solver->bind, root.name));
}

static bool outer_itself(Solver *solver, uint32_t base, MsfSemaTy side, uint32_t given) {
    const SolverType *owner = &solver->types[follow_bindings(solver, base)];
    if (owner->kind == TYPE_METATYPE) {
        owner =
            &solver->types[follow_bindings(solver, type_arg(solver, follow_bindings(solver, base), 0))];
    }
    const SolverType *type = &solver->types[follow_bindings(solver, given)];
    return (side.kind == MSF_SEMA_TY_NOMINAL || side.kind == MSF_SEMA_TY_GENERIC_PARAM) &&
           !side.nargs && type->kind == TYPE_PARAMETER && type->name == side.name &&
           owner->kind == TYPE_NOMINAL && outer_parameter(solver->bind, owner->name, side.name);
}

MatchResult target_equates_hold(Solver *solver, uint32_t target, uint32_t base) {
    EquateBuf equates_buf = { 0 };
    uint32_t count = target_equates(solver->bind, target, &equates_buf);
    MatchResult overall = MATCH_OK;
    const MsfSemaEquate *equates = equate_buf_cdata(&equates_buf);
    base = target_callee_base(solver, base);
    for (uint32_t i = 0; i < count && base != NONE; i++) {
        TypeParamMap type_params = target_callee_map(solver, base, target);
        target_hide_own_parameters(solver, target, &type_params);
        if (not_given(solver, equates[i].left, &type_params) ||
            not_given(solver, equates[i].right, &type_params) ||
            (own_parameter_member(solver, equates[i].left, &type_params) &&
             own_parameter_member(solver, equates[i].right, &type_params))) {
            type_param_map_free(&type_params);
            continue;
        }

        uint32_t left = instantiate_part(solver, equates[i].left, &type_params, 0);
        uint32_t right = instantiate_part(solver, equates[i].right, &type_params, 0);
        type_param_map_free(&type_params);
        if (outer_itself(solver, base, equates[i].left, left) ||
            outer_itself(solver, base, equates[i].right, right)) {
            continue;
        }
        uint8_t lk = solver->types[follow_bindings(solver, left)].kind;
        uint8_t rk = solver->types[follow_bindings(solver, right)].kind;
        if (lk == TYPE_ERROR || rk == TYPE_ERROR || lk == TYPE_VARIABLE || rk == TYPE_VARIABLE ||
            (type_is_param_like(&solver->types[follow_bindings(solver, base)]) &&
             (lk == TYPE_PARAMETER || rk == TYPE_PARAMETER ||
              lk == TYPE_DEPENDENT_MEMBER || rk == TYPE_DEPENDENT_MEMBER))) {
            continue;
        }

        MatchResult eq = alike_checked(solver, left, right, 0);
        if (eq == MATCH_FAIL) {
            equate_buf_free(&equates_buf);
            return MATCH_FAIL;
        }
        if (eq == MATCH_LIMIT) {
            overall = MATCH_LIMIT;
        }
    }
    equate_buf_free(&equates_buf);
    return overall;
}
