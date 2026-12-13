/*
 * relates.c
 *
 * Evaluates structural/inheritance relations (`MSF_SEMA_RELATES_*`: `alike`, `sub`, `super`)
 * between the solved types of a call's first two generic-parameter arguments (e.g.
 * `unsafeBitCast(a, to: B.self)` under `check calls ... kinds 'class'`).
 */

#include "internal.h"


static bool is_generic_param_or_metatype(const Bind *bind, MsfSemaTy param_ty) {
    if (param_ty.guess) {
        return false;
    }
    if (msf_sema_ty_is_metatype(param_ty)) {
        param_ty = msf_sema_ty_inner(bind->out->tyargs, param_ty);
    }
    return param_ty.kind == MSF_SEMA_TY_GENERIC_PARAM &&
           param_ty.nargs == 0 &&
           !param_ty.pack;
}

static MsfSemaTy extract_parameter_argument_type(Bind *bind, MsfSemaTy param_ty, uint32_t arg_node) {
    bool is_metatype = msf_sema_ty_is_metatype(param_ty);
    MsfSemaTy solved = solved_ty(bind, arg_node);
    if (solved.guess || (is_metatype && !msf_sema_ty_is_metatype(solved))) {
        return ty_none();
    }
    if (is_metatype) {
        solved = msf_sema_ty_inner(bind->out->tyargs, solved);
    }
    return ty_is_resolved(solved) ? solved : ty_none();
}

static uint32_t declared_type_name(MsfSemaTy type) {
    if (type.kind == MSF_SEMA_TY_NOMINAL) {
        return type.name;
    }
    if (type.kind == MSF_SEMA_TY_GENERIC_PARAM || type.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        return type.bound;
    }
    return MSF_SEMA_NO_NAME;
}

static bool is_type_of_kinds(Bind *bind, uint32_t name, MsfSemaList kinds) {
    uint32_t kind = MSF_SEMA_NO_NAME;
    bool is_final = false;
    return name != MSF_SEMA_NO_NAME &&
           kind_of_type(bind, name, &kind, &is_final) &&
           spelled_name(bind, kind, kinds);
}

static bool type_strictly_inherits(
    Bind *bind,
    uint32_t name,
    uint32_t ancestor,
    MsfSemaList kinds
) {
    bool open = false;
    return name != ancestor &&
           is_type_of_kinds(bind, name, kinds) &&
           is_type_of_kinds(bind, ancestor, kinds) &&
           type_reaches_name(bind, name, ancestor, &open) &&
           !open;
}

static bool are_type_arguments_open(const Bind *bind, MsfSemaTy type) {
    for (uint32_t idx = 0; idx < type.nargs; idx++) {
        if (bind->out->tyargs[type.args + idx].kind != MSF_SEMA_TY_GENERIC_PARAM) {
            return false;
        }
    }
    return true;
}

static bool read_solved_call_pair(Bind *bind, const Subject *subject, MsfSemaTy out_types[2]) {
    const MsfParserNode *chain_node = node(bind, subject->place);
    uint32_t step_pos = 0;
    while (step_pos < chain_node->nkids && kid(bind, chain_node, step_pos) != subject->call_step) {
        step_pos++;
    }
    if (step_pos == chain_node->nkids || subject->ref == NULL || subject->ref->count != 1) {
        return false;
    }

    uint32_t leaf_id = callee_leaf(bind, subject->place, step_pos);
    if (leaf_id == UINT32_MAX || bind->solved_calls == NULL) {
        return false;
    }

    const SolvedCall *matched = NULL;
    for (int32_t idx = chain(&bind->calls_by_node, leaf_id);
         idx >= 0;
         idx = bind->calls_by_node.next[idx]) {
        if (matched != NULL) {
            return false;
        }
        matched = &bind->solved_calls[idx];
    }
    if (matched == NULL) {
        return false;
    }

    uint32_t found = 0;
    for (uint32_t idx = 0; idx < matched->nargs && found < 2; idx++) {
        const SolvedCallArg *call_arg = &bind->solved_call_args[matched->args_first + idx];
        if (!is_generic_param_or_metatype(bind, call_arg->param_declared)) {
            continue;
        }
        out_types[found] = extract_parameter_argument_type(
            bind,
            call_arg->param_declared,
            call_arg->arg_node
        );
        if (out_types[found++].kind == MSF_SEMA_TY_NONE) {
            return false;
        }
    }
    return found == 2;
}

uint8_t call_relations(
    Bind *bind,
    const Subject *subject,
    MsfSemaList kinds,
    uint32_t spelled_out[2]
) {
    MsfSemaTy types[2];
    spelled_out[0] = MSF_SEMA_NO_NAME;
    spelled_out[1] = MSF_SEMA_NO_NAME;
    if (!read_solved_call_pair(bind, subject, types)) {
        return 0;
    }

    spelled_out[0] = ty_spelled(bind, types[0], true);
    spelled_out[1] = ty_spelled(bind, types[1], true);
    if (same_ty(bind, types[0], types[1]) == SAME_YES) {
        return MSF_SEMA_RELATES_ALIKE;
    }

    uint32_t first_name = declared_type_name(types[0]);
    uint32_t second_name = declared_type_name(types[1]);
    uint8_t relates = 0;

    if (first_name != MSF_SEMA_NO_NAME &&
        are_type_arguments_open(bind, types[0]) &&
        ((first_name == second_name && is_type_of_kinds(bind, first_name, kinds)) ||
         type_strictly_inherits(bind, second_name, first_name, kinds))) {
        relates |= MSF_SEMA_RELATES_SUB;
    }
    if (types[1].kind == MSF_SEMA_TY_NOMINAL &&
        types[1].nargs == 0 &&
        type_strictly_inherits(bind, first_name, second_name, kinds)) {
        relates |= MSF_SEMA_RELATES_SUPER;
    }
    return relates;
}
