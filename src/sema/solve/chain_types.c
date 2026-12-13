/*
 * chain_types.c
 *
 * Type-naming expressions in value position: resolving identifier leaves that
 * stand for metatypes (`S(x: 1)`, `Self`, generic parameters `T`), opening
 * bare generic types and metatypes with fresh type variables (`Set`, `Box(...)`),
 * and module-qualified top-level metatype/member lookup helpers.
 */

#include "internal.h"


/* ============================================================================
 * METATYPES OF GENERIC PARAMETERS AND `Self`
 * ============================================================================ */

/*
 * The metatype of a generic type parameter written as a value (`T(exactly: x)`,
 * `T.Element.self` inside `func f<T: P>`).
 */
uint32_t parameter_metatype(Solver *solver, uint32_t decl) {
    MsfSemaTy param_ty = ty_generic_param(solver->bind->out->decls[decl].name, MSF_SEMA_NO_NAME);
    populate_param_identity(solver->bind, decl, &param_ty);
    uint32_t parameter = instantiate_written(solver, param_ty, solver->bind->out->decls[decl].node);

    return make_metatype(solver, parameter, MSF_SEMA_METATYPE_TYPE);
}

/*
 * The type that members of `name` see as `Self` at AST node `at` (e.g. `G<E>`
 * inside `struct G<E>`, refined by enclosing `where` clauses, or a protocol's
 * `Self` parameter).
 */
uint32_t around_type(Solver *solver, uint32_t name, uint32_t at) {
    return instantiate_written(solver, self_of_protocol(solver->bind, ty_nominal(name)), at);
}

/*
 * A class's dynamic `Self` (`\Self.n`, `Self.make()`): a `TYPE_DYNAMIC_SELF`
 * bounded by `class_name`.
 */
uint32_t dynamic_self_parameter(Solver *solver, uint32_t class_name) {
    uint32_t type = make_type(solver, TYPE_DYNAMIC_SELF, self_name(solver->bind), NULL, 0);

    if (solver->types[type].kind == TYPE_DYNAMIC_SELF) {
        solver->types[type].as.dyn_self.bound = class_name;
    }
    return type;
}

static bool names_self(Bind *bind, const MsfSemaTy *type) {
    return (type->kind == MSF_SEMA_TY_NOMINAL || type->kind == MSF_SEMA_TY_GENERIC_PARAM ||
            type->kind == MSF_SEMA_TY_DYNAMIC_SELF) &&
           !type->nargs && type->name == self_name(bind);
}

/*
 * The concrete nominal type to which an enclosing `where Self == Concrete`
 * clause equates `Self` in `scope`, or `ty_none()` if none applies.
 */
MsfSemaTy self_equated(Bind *bind, uint32_t scope) {
    const MsfSemaResult *out = bind->out;

    for (int32_t enclosing = (int32_t)scope; enclosing >= 0; enclosing = out->scopes[enclosing].parent) {
        for (size_t i = 0; i < out->nequates; i++) {
            if (out->equates[i].scope != (uint32_t)enclosing) {
                continue;
            }

            const MsfSemaTy *self_side = &out->equates[i].left;
            const MsfSemaTy *other = &out->equates[i].right;

            if (!names_self(bind, self_side)) {
                self_side = &out->equates[i].right;
                other = &out->equates[i].left;
            }

            if (names_self(bind, self_side) && other->kind == MSF_SEMA_TY_NOMINAL &&
                concrete_name(bind, other->name)) {
                return *other;
            }
        }
    }

    return ty_none();
}


/* ============================================================================
 * IDENTIFIER LEAVES NAMING METATYPES
 * ============================================================================ */

static uint32_t own_target(Bind *bind, const MsfSemaRef *ref) {
    uint32_t found = NONE;

    for (uint32_t k = 0; k < ref->count && ref->first + k < bind->out->ntargets; k++) {
        uint32_t target = bind->out->targets[ref->first + k];

        if (target == MSF_SEMA_OUTSIDE) {
            continue;
        }

        if (found != NONE) {
            return NONE;
        }

        found = target;
    }

    return found;
}

static uint32_t named_target(Bind *bind, uint32_t leaf, MsfSemaRef *ref) {
    if (!ref_at(bind, node(bind, leaf)->first, ref) || !ref->count ||
        ref->first >= bind->out->ntargets) {
        return NONE;
    }

    uint32_t target = ref->count == 1 ? bind->out->targets[ref->first] : own_target(bind, ref);
    if (target == NONE) {
        return NONE;
    }

    if (ref->count > 1 &&
        (msf_sema_is_place(target) || !msf_sema_ty_is_metatype(bind->out->decls[target].type))) {
        return NONE;
    }

    return target;
}

static uint32_t self_metatype(Solver *solver, uint32_t self_scope, uint32_t used_in, uint32_t leaf) {
    Bind *bind = solver->bind;
    MsfSemaTy around = enclosing_ty(bind, self_scope);
    MsfSemaTy equated = around.kind == MSF_SEMA_TY_NOMINAL && type_is_protocol(bind, around.name)
                            ? self_equated(bind, used_in)
                            : ty_none();

    if (equated.kind == MSF_SEMA_TY_NOMINAL) {
        uint32_t type = instantiate_written(solver, equated, leaf);
        return make_metatype(solver, type, MSF_SEMA_METATYPE_TYPE);
    }

    if (around.kind == MSF_SEMA_TY_NOMINAL && !dynamic_self(bind, around.name) &&
        (concrete_name(bind, around.name) || type_is_protocol(bind, around.name))) {
        uint32_t type = around_type(solver, around.name, leaf);
        return make_metatype(solver, type, MSF_SEMA_METATYPE_TYPE);
    }

    if (around.kind == MSF_SEMA_TY_NOMINAL && dynamic_self(bind, around.name)) {
        uint32_t type = dynamic_self_parameter(solver, around.name);
        if (solver->types[type].kind == TYPE_DYNAMIC_SELF) {
            solver->types[type].as.dyn_self.seen_at = opt_from(leaf);
        }
        return make_metatype(solver, type, MSF_SEMA_METATYPE_TYPE);
    }

    return NONE;
}

uint32_t chain_declared_metatype(Solver *solver, uint32_t target, uint32_t used_in, uint32_t leaf) {
    Bind *bind = solver->bind;
    MsfSemaTy type = alias_named_type(bind, target, ty_of_target(bind, solver->chains, target, 1));

    if (!msf_sema_ty_is_metatype(type) || type.calls) {
        return NONE;
    }

    MsfSemaTy inner = msf_sema_ty_inner(bind->out->tyargs, type);
    MsfSemaTy around = enclosing_ty(bind, used_in);

    if (inner.kind == MSF_SEMA_TY_NOMINAL && !inner.nargs && around.kind == MSF_SEMA_TY_NOMINAL &&
        around.name == inner.name && concrete_name(bind, around.name)) {
        uint32_t own = around_type(solver, around.name, leaf);
        return make_metatype(solver, own, type.metatype_kind);
    }

    return instantiate_written(solver, type, NONE);
}

/*
 * Returns the metatype (`TYPE_METATYPE`) that `leaf` stands for when it
 * uniquely names a type (`S`, `Self`, or a type parameter `T`), or `NONE` when
 * `leaf` names values or an ambiguous overload set.
 */
uint32_t named_type(Solver *solver, uint32_t leaf) {
    Bind *bind = solver->bind;
    MsfSemaRef ref;
    uint32_t target = named_target(bind, leaf, &ref);

    if (target == NONE) {
        return NONE;
    }

    bool of_file = target != MSF_SEMA_OUTSIDE && !msf_sema_is_place(target);

    if (of_file && bind->out->decls[target].implicit &&
        bind->out->decls[target].name == self_name(bind)) {
        uint32_t self = self_metatype(solver, bind->out->decls[target].scope, ref.scope, leaf);
        if (self != NONE) {
            return self;
        }
    }

    if (of_file && bind->out->decls[target].parameter) {
        return parameter_metatype(solver, target);
    }

    return chain_declared_metatype(solver, target, ref.scope, leaf);
}


/* ============================================================================
 * BARE GENERIC TYPES AND MODULE-QUALIFIED METATYPES
 * ============================================================================ */

bool bare_generic_type(Solver *solver, uint32_t type) {
    type = follow_bindings(solver, type);
    return solver->types[type].kind == TYPE_NOMINAL && !solver->types[type].nargs &&
           params_of(solver->bind, solver->types[type].name, NULL) > 0;
}

uint32_t open_bare_generic(Solver *solver, uint32_t type) {
    Bind *bind = solver->bind;
    uint32_t count;

    type = follow_bindings(solver, type);
    if (solver->types[type].kind != TYPE_NOMINAL || solver->types[type].nargs ||
        (count = params_of(bind, solver->types[type].name, NULL)) == 0) {
        return type;
    }

    U32Buf args = { 0 };
    if (!u32_buf_reserve(&args, count, &solver->out_of_memory)) {
        return solver->error_type;
    }
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t i = 0; i < count; i++) {
        arg_items[i] = new_variable(solver);
    }

    uint32_t made = solver->types[type].name == optional_type_name(bind) && count == 1
                        ? make_optional(solver, arg_items[0])
                        : make_type(solver, TYPE_NOMINAL, solver->types[type].name, arg_items, count);
    u32_buf_free(&args);
    return made;
}

uint32_t bare_generic(Solver *solver, uint32_t meta) {
    meta = follow_bindings(solver, meta);
    if (solver->types[meta].kind != TYPE_METATYPE || !solver->types[meta].nargs) {
        return meta;
    }
    uint32_t type = follow_bindings(solver, type_arg(solver, meta, 0));
    uint32_t applied = open_bare_generic(solver, type);

    if (applied == type) {
        return meta;
    }

    return make_type(solver, TYPE_METATYPE, 0, &applied, 1);
}

bool targets_name_one_metatype(
    Solver *solver, const MsfSemaRef *ref, uint32_t *out_target, MsfSemaTy *out_meta_ty
) {
    Bind *bind = solver->bind;
    if (!ref->count || ref->first >= bind->out->ntargets) {
        return false;
    }
    uint32_t first_target = bind->out->targets[ref->first];
    if (first_target == MSF_SEMA_OUTSIDE) {
        return false;
    }
    MsfSemaTy first_ty = ty_of_target(bind, solver->chains, first_target, 1);
    if (!msf_sema_ty_is_metatype(first_ty) || first_ty.calls) {
        return false;
    }
    for (uint32_t idx = 1; idx < ref->count; idx++) {
        uint32_t target = bind->out->targets[ref->first + idx];
        if (target == MSF_SEMA_OUTSIDE) {
            return false;
        }
        MsfSemaTy other = ty_of_target(bind, solver->chains, target, 1);
        if (!msf_sema_ty_is_metatype(other) || other.calls ||
            same_ty(bind, first_ty, other) != SAME_YES) {
            return false;
        }
    }
    *out_target = first_target;
    if (out_meta_ty) {
        *out_meta_ty = first_ty;
    }
    return true;
}

bool lookup_module_top_member(
    Bind *bind,
    uint32_t module_idx,
    uint32_t step_id,
    bool reject_itself,
    uint32_t *out_leaf,
    MsfSemaRef *out_ref,
    size_t *out_mark
) {
    const MsfParserNode *step_node = node(bind, step_id);
    const MsfSemaStep *step = step_rule(bind, step_node->kind);
    uint32_t member_name = 0;
    if (!step || step->how != MSF_SEMA_STEP_MEMBER) {
        return false;
    }
    uint32_t leaf = kid_in(bind, step_node, step->field);
    if (leaf == UINT32_MAX ||
        (reject_itself && step->itself.n &&
         spelled_as(bind, &bind->tokens[node(bind, leaf)->first], step->itself)) ||
        !name_leaf(bind, leaf, &member_name)) {
        return false;
    }
    MsfSemaResult *out = bind->out;
    size_t mark = out->ntargets;
    *out_ref = (MsfSemaRef){
        .token = node(bind, leaf)->first,
        .name = member_name,
        .scope = 0,
        .first = (uint32_t)mark,
        .count = 0,
        .leaf = UINT32_MAX,
    };
    if (!look_in_module_tops(bind, module_idx, out_ref) || !out_ref->count) {
        out->ntargets = mark;
        return false;
    }
    *out_leaf = leaf;
    *out_mark = mark;
    return true;
}

uint32_t wrap_metatype_target(Solver *solver, uint32_t inner_type, uint8_t metatype_kind) {
    uint32_t inner = follow_bindings(solver, inner_type);
    if (metatype_kind == MSF_SEMA_METATYPE_PROTOCOL && solver->types[inner].kind == TYPE_NOMINAL &&
        type_is_protocol(solver->bind, solver->types[inner].name)) {
        inner = make_existential(solver, &inner, 1, solver->types[inner].name);
    }
    return make_metatype(solver, inner, metatype_kind);
}
