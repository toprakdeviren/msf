/*
 * bridge_export.c
 *
 * Structural export of solved `SolverType` nodes back into persistent `MsfSemaTy` trees
 * (`export_type`).
 *
 * Returns `false` if any reachable node is still an unbound `TYPE_VARIABLE`, `TYPE_ERROR`, or
 * exceeds `EXPORT_MAX_DEPTH`, ensuring unresolved solver intermediates never leak into
 * `MsfSemaResult`.
 */
#include "internal.h"

enum { EXPORT_MAX_DEPTH = 32 };


static bool export_arguments(Solver *solver, uint32_t type, MsfSemaTy *args, int depth) {
    for (uint32_t i = 0; i < solver->types[type].nargs; i++) {
        if (!export_type(solver, type_arg(solver, type, i), &args[i], depth + 1)) {
            return false;
        }
    }
    return true;
}

bool export_type(Solver *solver, uint32_t type, MsfSemaTy *out, int depth) {
    Bind *bind = solver->bind;
    type = follow_bindings(solver, type);
    if (type == NONE || depth > EXPORT_MAX_DEPTH) {
        return false;
    }

    const SolverType *from = &solver->types[type];
    switch (from->kind) {
    case TYPE_VARIABLE:
    case TYPE_ERROR:
        return false;

    case TYPE_OPTIONAL: {
        MsfSemaTy inner;
        if (!export_type(solver, type_arg(solver, type, 0), &inner, depth + 1)) {
            return false;
        }
        from = &solver->types[type];
        *out = ty_wrap_optional(
            bind, inner, from->as.optional.implicit, from->as.optional.explicit_optional
        );
        if (opt_has(from->written)) {
            out->written = opt_get(from->written) + 1;
        }
        return out->kind != MSF_SEMA_TY_NONE;
    }

    case TYPE_METATYPE: {
        MsfSemaTy inner;
        if (!export_type(solver, type_arg(solver, type, 0), &inner, depth + 1)) {
            return false;
        }
        from = &solver->types[type];
        *out = ty_wrap_metatype(bind, inner, from->as.metatype.metatype_kind);
        if (opt_has(from->written)) {
            out->written = opt_get(from->written) + 1;
        }
        return out->kind != MSF_SEMA_TY_NONE;
    }

    case TYPE_PARAMETER:
        *out = ty_generic_param(from->name, from->as.param.bound);
        out->protocol_self = from->param_protocol_self;
        out->implicit_some = from->param_implicit_some;
        out->pack = from->as.param.pack;
        out->param_scope = from->as.param.param_scope;
        out->param_depth = from->as.param.param_depth;
        out->param_index = from->as.param.param_index;
        out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
        return true;

    case TYPE_DYNAMIC_SELF:
        *out = ty_dynamic_self(from->name, from->as.dyn_self.bound);
        out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
        return true;

    case TYPE_DEPENDENT_MEMBER: {
        MsfSemaTy base;
        if (!export_type(solver, type_arg(solver, type, 0), &base, depth + 1)) {
            return false;
        }
        from = &solver->types[type];
        *out = ty_make_dependent(
            bind, base, from->name, from->as.dep.bound, from->as.dep.assoc_protocol,
            from->as.dep.assoc_decl
        );
        out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
        return out->kind != MSF_SEMA_TY_NONE;
    }

    case TYPE_EXISTENTIAL: {
        if (from->nargs == 0) {
            *out = ty_make_existential(bind, NULL, 0, from->name);
            out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
            return out->kind != MSF_SEMA_TY_NONE;
        }
        TyBuf args = { 0 };
        if (!ty_buf_reserve(&args, from->nargs, &solver->out_of_memory)) {
            return false;
        }
        MsfSemaTy *arg_items = ty_buf_data(&args);
        if (!export_arguments(solver, type, arg_items, depth)) {
            ty_buf_free(&args);
            return false;
        }
        from = &solver->types[type];
        *out = ty_make_existential(bind, arg_items, from->nargs, MSF_SEMA_NO_NAME);
        out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
        ty_buf_free(&args);
        return out->kind != MSF_SEMA_TY_NONE;
    }

    case TYPE_OPAQUE: {
        MsfSemaTy constraint;
        if (!export_type(solver, type_arg(solver, type, 0), &constraint, depth + 1)) {
            return false;
        }
        from = &solver->types[type];
        uint32_t hidden_by =
            opt_has(from->as.opaque.hidden_by) ? opt_get(from->as.opaque.hidden_by) + 1 : 0;
        *out = ty_wrap_opaque(bind, constraint, hidden_by);
        out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
        return out->kind != MSF_SEMA_TY_NONE;
    }

    case TYPE_PACK_EXPANSION: {
        MsfSemaTy pattern;
        if (!export_type(solver, type_arg(solver, type, 0), &pattern, depth + 1)) {
            return false;
        }
        *out = ty_wrap_pack_expansion(bind, pattern);
        return out->kind != MSF_SEMA_TY_NONE;
    }

    case TYPE_NOMINAL:
    case TYPE_TUPLE: {
        TyBuf args = { 0 };
        if (from->nargs && !ty_buf_reserve(&args, from->nargs, &solver->out_of_memory)) {
            return false;
        }
        MsfSemaTy *arg_items = ty_buf_data(&args);
        if (!export_arguments(solver, type, arg_items, depth)) {
            ty_buf_free(&args);
            return false;
        }
        from = &solver->types[type];
        *out = ty_plain(
            from->kind == TYPE_TUPLE ? MSF_SEMA_TY_TUPLE : MSF_SEMA_TY_NOMINAL, from->name
        );
        if (from->kind == TYPE_TUPLE) {
            out->pack = from->as.tuple.pack;
        } else {
            out->top = from->as.nominal.top;
            out->outer = from->as.nominal.outer
                             ? from->as.nominal.outer
                             : (from->nargs ? outer_args_of(bind, from->name, from->nargs) : 0);
        }
        out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
        bool ok = !from->nargs || set_args(bind, out, arg_items, from->nargs);
        ty_buf_free(&args);
        return ok;
    }

    case TYPE_FUNCTION: {
        if (!from->nargs) {
            return false;
        }
        uint32_t needed = from->nargs + (opt_has(from->as.fn.thrown) ? 1u : 0u);
        TyBuf args = { 0 };
        if (!ty_buf_reserve(&args, needed, &solver->out_of_memory)) {
            return false;
        }
        MsfSemaTy *arg_items = ty_buf_data(&args);
        if (!export_arguments(solver, type, arg_items, depth)) {
            ty_buf_free(&args);
            return false;
        }
        from = &solver->types[type];
        for (uint32_t i = 0; i + 1 < from->nargs; i++) {
            arg_items[i].param_flags = fn_param_flag(solver, from, i);
        }
        arg_items[from->nargs - 1].param_flags = 0;
        *out = ty_plain(
            MSF_SEMA_TY_FUNCTION, from->name ? from->name : plain_function_shape(bind)
        );
        bool thrown_bottom = opt_has(from->as.fn.thrown) &&
                             is_bottom_type(solver, opt_get(from->as.fn.thrown));
        out->effects = effective_fn_effects(solver, from);
        out->effects_known = from->as.fn.effects_known;
        out->concurrent = from->as.fn.concurrent;
        out->isolated = from->as.fn.isolated;
        out->non_escaping = from->as.fn.non_escaping;
        out->convention = from->as.fn.convention;
        out->thrown = !thrown_bottom && opt_has(from->as.fn.thrown) &&
                      export_type(
                          solver, opt_get(from->as.fn.thrown), &arg_items[from->nargs], depth + 1
                      ) &&
                      ty_is_resolved(arg_items[from->nargs]);
        if (out->thrown) {
            arg_items[from->nargs].param_flags = 0;
        }
        out->written = opt_has(from->written) ? opt_get(from->written) + 1 : 0;
        bool ok = out->name != MSF_SEMA_NO_NAME &&
                  set_args(bind, out, arg_items, from->nargs + out->thrown);
        ty_buf_free(&args);
        return ok;
    }
    }
    return false;
}
