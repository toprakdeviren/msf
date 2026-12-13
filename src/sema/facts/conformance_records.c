/*
 * conformance_records.c
 *
 * Conformance decision materialization (`MsfSemaResult.conformances`, `witnesses`,
 * `assoc_bindings`), cross-conformance associated-type binding propagation (`share_bindings`),
 * written type-argument protocol bound checking (`check_argument_bounds`), and the post-solve
 * conformance pass (`check_conformances`).
 */

#include "internal.h"


static void report_conformance_diag(
    Bind *bind,
    int16_t diag,
    uint32_t token,
    uint32_t name,
    uint32_t other,
    uint32_t third
) {
    if (diag >= 0) {
        PUSH(
            bind->out,
            bind->out->diags,
            bind->out->ndiags,
            bind->out->diags_cap,
            (MsfSemaDiag) { (uint32_t)diag, token, name, other, third }
        );
    }
}


/* ============================================================================
 * ASSOCIATED-TYPE INFERENCE FROM RECORDED WITNESSES
 * ============================================================================ */

static MsfDeclId own_type_handle(const Bind *bind, uint32_t name) {
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        const MsfSemaType *type = &bind->out->types[type_idx];
        if (type->name == name && !type->extends && type->decl != UINT32_MAX) {
            return (MsfDeclId) {
                .file = bind->file,
                .index = type->decl,
                .where = MSF_DECL_FILE,
            };
        }
    }
    return (MsfDeclId) { .where = MSF_DECL_NONE };
}

static bool split_self_member_text(
    Bind *bind,
    const uint8_t *text,
    uint32_t length,
    const uint8_t **member_out,
    uint32_t *member_len_out
) {
    uint32_t self_len = 0;
    const uint8_t *self_text = msf_names_text(bind->names, self_name(bind), &self_len);
    *member_out = text;
    *member_len_out = length;

    if (self_text != NULL &&
        length > self_len + 1 &&
        memcmp(text, self_text, self_len) == 0 &&
        text[self_len] == '.') {
        *member_out = text + self_len + 1;
        *member_len_out = length - self_len - 1;
        return true;
    }
    return false;
}

/*
 * Structurally matches `req_ty` (from `proto_mod`) against `wit_ty` (from `wit_mod`) to extract
 * the type occupying `assoc_text`. When `from_default` is true (a protocol-extension default
 * witness), records a pending generic-parameter reference to the conforming type's own associated
 * member (`Self.Element`) so `share_bindings` can resolve it across conformances.
 */
static bool match_assoc_in_type(
    Bind *bind,
    const MsfModule *proto_mod,
    MsfSemaTy req_ty,
    const MsfModule *wit_mod,
    MsfSemaTy wit_ty,
    const uint8_t *assoc_text,
    uint32_t assoc_len,
    bool from_default,
    MsfSemaTy *found_out,
    int depth
) {
    if (depth > 8 || req_ty.kind == MSF_SEMA_TY_NONE || wit_ty.kind == MSF_SEMA_TY_NONE) {
        return false;
    }

    while (msf_sema_ty_is_optional(req_ty) && msf_sema_ty_is_optional(wit_ty)) {
        req_ty = proto_mod->tyargs.v[req_ty.args];
        wit_ty = wit_mod->tyargs.v[wit_ty.args];
    }

    bool req_is_assoc = false;
    if (req_ty.kind == MSF_SEMA_TY_GENERIC_PARAM && req_ty.nargs == 0 && !req_ty.protocol_self) {
        uint32_t req_len = 0;
        const uint8_t *req_text = msf_names_text(&proto_mod->names, req_ty.name, &req_len);
        req_is_assoc = req_text != NULL && same_bytes(req_text, req_len, assoc_text, assoc_len);
    } else if (msf_sema_ty_is_dependent_member(req_ty)) {
        MsfSemaTy base = proto_mod->tyargs.v[req_ty.args];
        uint32_t base_len = 0;
        uint32_t member_len = 0;
        const uint8_t *base_text = base.kind == MSF_SEMA_TY_GENERIC_PARAM
            ? msf_names_text(&proto_mod->names, base.name, &base_len)
            : NULL;
        const uint8_t *member_text = msf_names_text(&proto_mod->names, req_ty.name, &member_len);
        if ((base.protocol_self ||
             (base_text != NULL && requirement_self(bind, base_text, base_len))) &&
            member_text != NULL &&
            same_bytes(member_text, member_len, assoc_text, assoc_len)) {
            req_is_assoc = true;
        }
    }

    if (req_is_assoc) {
        if (from_default) {
            const uint8_t *member_text = NULL;
            uint32_t member_len = 0;

            if (msf_sema_ty_is_dependent_member(wit_ty)) {
                MsfSemaTy wit_base = wit_mod->tyargs.v[wit_ty.args];
                uint32_t base_len = 0;
                const uint8_t *base_text = wit_base.kind == MSF_SEMA_TY_GENERIC_PARAM
                    ? msf_names_text(&wit_mod->names, wit_base.name, &base_len)
                    : NULL;
                if (wit_base.protocol_self ||
                    (base_text != NULL && requirement_self(bind, base_text, base_len))) {
                    member_text = msf_names_text(&wit_mod->names, wit_ty.name, &member_len);
                }
            } else if (wit_ty.kind == MSF_SEMA_TY_GENERIC_PARAM && wit_ty.nargs == 0) {
                member_text = msf_names_text(&wit_mod->names, wit_ty.name, &member_len);
            } else if (wit_ty.kind == MSF_SEMA_TY_NOMINAL && wit_ty.nargs == 0) {
                uint32_t wit_len = 0;
                const uint8_t *wit_text = msf_names_text(&wit_mod->names, wit_ty.name, &wit_len);
                if (wit_text != NULL &&
                    !split_self_member_text(bind, wit_text, wit_len, &member_text, &member_len) &&
                    !facts_is_plain_type(bind, wit_text, wit_len)) {
                    member_text = wit_text;
                    member_len = wit_len;
                }
            }

            if (member_text == NULL ||
                same_bytes(member_text, member_len, assoc_text, assoc_len)) {
                return false;
            }

            uint8_t copy_inline[MAX_NAME];
            uint8_t *copy_heap = NULL;
            uint8_t *copy = copy_inline;
            if (member_len > sizeof copy_inline) {
                copy_heap = malloc(member_len);
                if (copy_heap == NULL) {
                    bind->out->out_of_memory = true;
                    return false;
                }
                copy = copy_heap;
            }
            if (member_len != 0) {
                memcpy(copy, member_text, member_len);
            }
            uint32_t member_id = msf_names_add(bind->names, copy, member_len);
            free(copy_heap);
            if (member_id == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return false;
            }
            *found_out = ty_generic_param(member_id, MSF_SEMA_NO_NAME);
            return true;
        }

        uint32_t wit_len = 0;
        const uint8_t *wit_text = wit_ty.name != MSF_SEMA_NO_NAME
            ? msf_names_text(&wit_mod->names, wit_ty.name, &wit_len)
            : NULL;
        if (wit_ty.kind == MSF_SEMA_TY_GENERIC_PARAM ||
            msf_sema_ty_is_dependent_member(wit_ty) ||
            (wit_ty.kind == MSF_SEMA_TY_NOMINAL &&
             wit_ty.nargs == 0 &&
             wit_text != NULL &&
             same_bytes(wit_text, wit_len, assoc_text, assoc_len))) {
            return false;
        }

        *found_out = wit_ty;
        found_out->calls = false;
        return import_ty(bind, wit_mod, found_out, 0);
    }

    if (req_ty.kind != wit_ty.kind || req_ty.nargs != wit_ty.nargs) {
        return false;
    }

    for (uint32_t idx = 0; idx < req_ty.nargs; idx++) {
        if (match_assoc_in_type(
                bind,
                proto_mod,
                proto_mod->tyargs.v[req_ty.args + idx],
                wit_mod,
                wit_mod->tyargs.v[wit_ty.args + idx],
                assoc_text,
                assoc_len,
                from_default,
                found_out,
                depth + 1
            )) {
            return true;
        }
    }
    return false;
}

static bool infer_assoc_from_witness(
    Conformance *conformance,
    const ModuleDecl *requirement,
    Witness witness,
    const uint8_t *assoc_text,
    uint32_t assoc_len,
    MsfSemaTy *found_out,
    bool *pending_out
) {
    Bind *bind = conformance->bind;
    const MsfModule *proto_mod = conformance->protocol.module;
    const MsfModule *wit_mod = bind->universe[witness.module];
    const ModuleDecl *wit_decl = &wit_mod->members.v[witness.index];
    bool from_default = facts_of_protocol_extension(bind, wit_mod, witness.index);

    MsfSemaTy req_ty = requirement->type;
    MsfSemaTy wit_ty = wit_decl->type;
    req_ty.calls = false;
    wit_ty.calls = false;
    *pending_out = from_default;

    if (match_assoc_in_type(
            bind,
            proto_mod,
            req_ty,
            wit_mod,
            wit_ty,
            assoc_text,
            assoc_len,
            from_default,
            found_out,
            0
        )) {
        return true;
    }

    if (requirement->sig == MSF_SEMA_NO_NAME ||
        wit_decl->sig == MSF_SEMA_NO_NAME ||
        requirement->nsig != wit_decl->nsig) {
        return false;
    }

    for (uint32_t idx = 0; idx < requirement->nsig; idx++) {
        if (match_assoc_in_type(
                bind,
                proto_mod,
                proto_mod->sigs.v[requirement->sig + idx].type,
                wit_mod,
                wit_mod->sigs.v[wit_decl->sig + idx].type,
                assoc_text,
                assoc_len,
                from_default,
                found_out,
                0
            )) {
            return true;
        }
    }
    return false;
}

static bool ranks_witness_by_measure(const Bind *bind, uint8_t measure) {
    for (uint8_t idx = 0; idx < bind->rules->nwitness_by; idx++) {
        if (bind->rules->witness_by[idx] == measure) {
            return true;
        }
    }
    return false;
}

static MsfSemaTy build_conforming_self_type(Bind *bind, uint32_t type_name) {
    MsfSemaTy self_ty = ty_nominal(type_name);
    U32Buf params = { 0 };
    uint32_t param_count = params_of(bind, type_name, &params);
    if (param_count == 0) {
        u32_buf_free(&params);
        return self_ty;
    }

    TyBuf args = { 0 };
    if (!ty_buf_reserve(&args, param_count, &bind->out->out_of_memory)) {
        u32_buf_free(&params);
        return ty_none();
    }

    const uint32_t *param_items = u32_buf_cdata(&params);
    MsfSemaTy *arg_items = ty_buf_data(&args);
    for (uint32_t idx = 0; idx < param_count; idx++) {
        arg_items[idx] = ty_generic_param(param_items[idx], MSF_SEMA_NO_NAME);
    }

    bool ok = set_args(bind, &self_ty, arg_items, param_count);
    u32_buf_free(&params);
    ty_buf_free(&args);
    return ok ? self_ty : ty_none();
}

static MsfSemaTy resolve_assoc_default(Conformance *conformance, const ModuleDecl *assoc) {
    Bind *bind = conformance->bind;
    MsfSemaTy default_ty = module_decl_written(conformance->protocol.module, assoc);
    if (default_ty.kind == MSF_SEMA_TY_NONE ||
        !import_ty(bind, conformance->protocol.module, &default_ty, 0)) {
        return ty_none();
    }

    MsfSemaTy self_ty = build_conforming_self_type(bind, conformance->type_name);
    if (self_ty.kind == MSF_SEMA_TY_NONE) {
        return ty_none();
    }

    Substitution sub = { 0 };
    if (!substitution_push(&sub, self_name(bind), self_ty, &bind->out->out_of_memory)) {
        return ty_none();
    }

    MsfSemaTy result = put_arguments(bind, &sub, default_ty, 0);
    substitution_free(&sub);
    return result;
}

static MsfSemaAssocBinding build_assoc_binding(
    Conformance *conformance,
    uint32_t name,
    const ModuleDecl *assoc,
    const Witness *witnesses,
    const bool *met
) {
    Bind *bind = conformance->bind;
    MsfSemaAssocBinding binding = { .name = name };

    U32Buf params = { 0 };
    uint32_t param_count = params_of(bind, conformance->type_name, &params);
    const uint32_t *param_items = u32_buf_cdata(&params);
    for (uint32_t idx = 0; idx < param_count; idx++) {
        if (param_items[idx] == name) {
            u32_buf_free(&params);
            binding.known = true;
            binding.type = ty_generic_param(name, MSF_SEMA_NO_NAME);
            return binding;
        }
    }
    u32_buf_free(&params);

    MsfSemaTy given = bind->decl_chains != NULL
        ? witness_alias(
              bind,
              bind->decl_chains,
              ty_nominal(conformance->type_name),
              ty_nominal(name)
          )
        : ty_none();
    uint32_t assoc_len = 0;
    uint32_t given_len = 0;
    const uint8_t *assoc_text = msf_names_text(
        &conformance->protocol.module->names,
        assoc->name,
        &assoc_len
    );
    const uint8_t *given_text = given.kind == MSF_SEMA_TY_NONE
        ? NULL
        : msf_sema_name_shown(bind->names, given.name, &given_len);
    if (given_text != NULL &&
        assoc_text != NULL &&
        !same_bytes(given_text, given_len, assoc_text, assoc_len)) {
        binding.known = true;
        binding.type = given;
        return binding;
    }

    MsfSemaTy written = bind->decl_chains != NULL
        ? alias_member(bind, bind->decl_chains, conformance->type_name, name)
        : ty_none();
    if (written.kind != MSF_SEMA_TY_NONE) {
        binding.known = true;
        binding.type = written;
        return binding;
    }

    MsfSemaTy pending_type = ty_none();
    for (uint32_t idx = 0; assoc_text != NULL && idx < conformance->protocol.type->nmembers; idx++) {
        const ModuleDecl *requirement =
            &conformance->protocol.module->members.v[conformance->protocol.type->members + idx];
        MsfSemaTy found;
        bool is_pending = false;
        if (met[idx] &&
            !requirement->parameter &&
            infer_assoc_from_witness(
                conformance,
                requirement,
                witnesses[idx],
                assoc_text,
                assoc_len,
                &found,
                &is_pending
            )) {
            if (is_pending) {
                pending_type = found;
                continue;
            }
            binding.known = true;
            binding.type = found;
            return binding;
        }
    }

    if (pending_type.kind != MSF_SEMA_TY_NONE && pending_type.name == self_name(bind)) {
        binding.type = build_conforming_self_type(bind, conformance->type_name);
        binding.known = binding.type.kind != MSF_SEMA_TY_NONE;
        return binding;
    }

    binding.type = ranks_witness_by_measure(bind, MSF_SEMA_WITNESS_DEFAULT)
        ? resolve_assoc_default(conformance, assoc)
        : ty_none();
    binding.known = binding.type.kind != MSF_SEMA_TY_NONE;
    if (!binding.known && pending_type.kind != MSF_SEMA_TY_NONE) {
        binding.type = pending_type;
    }
    return binding;
}


/* ============================================================================
 * CONFORMANCE RECORDING AND CROSS-CONFORMANCE BINDING PROPAGATION
 * ============================================================================ */

static void record_protocol_conformance(Conformance *conformance, size_t type_idx, bool refined) {
    Bind *bind = conformance->bind;
    MsfSemaConformance record = {
        .type = (uint32_t)type_idx,
        .protocol = conformance->protocol_name,
        .refined = refined,
        .witnesses = (uint32_t)bind->witnesses.n,
        .bindings = (uint32_t)bind->bindings.n,
    };

    const ModuleType *proto_type = conformance->protocol.type;
    if (proto_type->decl_where != MSF_DECL_NONE) {
        record.protocol_decl = (MsfDeclId) {
            .module = conformance->protocol.module,
            .index = proto_type->decl,
            .where = proto_type->decl_where,
        };
    }
    if (proto_type->decl_where != MSF_DECL_NONE &&
        bind->module == NULL &&
        conformance->protocol.module == bind->universe[0]) {
        record.protocol_decl = own_type_handle(bind, conformance->protocol_name);
    }

    Witness *firsts = new_array(proto_type->nmembers + 1, sizeof *firsts);
    bool *met = new_zeroed_array(proto_type->nmembers + 1, sizeof *met);
    if (firsts == NULL || met == NULL) {
        free(firsts);
        free(met);
        bind->out->out_of_memory = true;
        return;
    }

    for (uint32_t idx = 0; idx < proto_type->nmembers && !bind->out->out_of_memory; idx++) {
        const ModuleDecl *requirement =
            &conformance->protocol.module->members.v[proto_type->members + idx];
        uint32_t req_name = facts_requirement_name(conformance, requirement);
        if (req_name == UINT32_MAX || requirement->parameter) {
            continue;
        }
        MsfSemaWitness witness = facts_witness_record(
            conformance,
            proto_type->members + idx,
            requirement,
            req_name,
            &firsts[idx],
            &met[idx]
        );
        record.open |= witness.status == MSF_SEMA_WITNESS_OPEN;
        PUSH(bind->out, bind->witnesses.v, bind->witnesses.n, bind->witnesses.cap, witness);
    }

    for (uint32_t idx = 0; idx < proto_type->nmembers && !bind->out->out_of_memory; idx++) {
        const ModuleDecl *assoc =
            &conformance->protocol.module->members.v[proto_type->members + idx];
        uint32_t assoc_name = assoc->parameter ? facts_requirement_name(conformance, assoc) : UINT32_MAX;
        if (assoc_name == UINT32_MAX) {
            continue;
        }
        MsfSemaAssocBinding binding = build_assoc_binding(
            conformance,
            assoc_name,
            assoc,
            firsts,
            met
        );
        PUSH(bind->out, bind->bindings.v, bind->bindings.n, bind->bindings.cap, binding);
    }

    free(firsts);
    free(met);
    record.nwitnesses = (uint32_t)bind->witnesses.n - record.witnesses;
    record.nbindings = (uint32_t)bind->bindings.n - record.bindings;
    PUSH(bind->out, bind->conformances.v, bind->conformances.n, bind->conformances.cap, record);
}

static void check_protocol_on_type(
    Bind *bind,
    size_t type_idx,
    uint32_t protocol_name,
    bool checked,
    bool refined
) {
    const MsfSemaType *type = &bind->out->types[type_idx];
    Conformance conformance = {
        .bind = bind,
        .type_name = type->name,
        .protocol_name = protocol_name,
    };
    if (!protocol_named(bind, protocol_name, &conformance.protocol)) {
        return;
    }

    if (bind->decisions) {
        record_protocol_conformance(&conformance, type_idx, refined);
    }
    if (!checked) {
        return;
    }

    for (uint32_t idx = 0; idx < conformance.protocol.type->nmembers && !conformance.open; idx++) {
        const ModuleDecl *requirement =
            &conformance.protocol.module->members.v[conformance.protocol.type->members + idx];
        facts_check_requirement(&conformance, requirement);
    }

    if (conformance.unmet && !conformance.open) {
        uint32_t reported_type = conformance.unmet_operator
            ? type_with_params_name(bind, type_idx)
            : bind->out->types[type_idx].name;
        report_conformance_diag(
            bind,
            bind->rules->requirements.not_met,
            bind->type_kept.v[type_idx].name_token,
            reported_type,
            protocol_name,
            MSF_SEMA_NO_NAME
        );
    }
}

static uint32_t add_inherited_protocols(
    Bind *bind,
    uint32_t *protocols,
    uint32_t count,
    uint32_t room
) {
    for (uint32_t idx = 0; idx < count; idx++) {
        Protocol protocol;
        if (!protocol_named(bind, protocols[idx], &protocol)) {
            continue;
        }
        for (uint32_t inh_idx = 0; inh_idx < protocol.type->ninherits && count < room; inh_idx++) {
            uint32_t refined = msf_names_add_from(
                bind->names,
                &protocol.module->names,
                protocol.module->inherits.v[protocol.type->inherits + inh_idx]
            );
            if (refined == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return count;
            }
            bool already_seen = false;
            for (uint32_t seen_idx = 0; seen_idx < count && !already_seen; seen_idx++) {
                already_seen = protocols[seen_idx] == refined;
            }
            if (!already_seen) {
                protocols[count++] = refined;
            }
        }
    }
    return count;
}

static bool is_conforming_declaration(Bind *bind, const MsfSemaType *type) {
    if (name_is_protocol_kind(bind, type->kind)) {
        return false;
    }
    return !type->extends || !type_is_protocol(bind, type->name);
}

static bool name_in_array(const uint32_t *items, uint32_t count, uint32_t name) {
    for (uint32_t i = 0; i < count; i++) {
        if (items[i] == name) {
            return true;
        }
    }
    return false;
}

static uint32_t add_unique_name(uint32_t *items, uint32_t count, uint32_t room, uint32_t name) {
    if (name != MSF_SEMA_NO_NAME && name != UINT32_MAX && count < room &&
        !name_in_array(items, count, name)) {
        items[count++] = name;
    }
    return count;
}


/* ============================================================================
 * IMPLICIT PROTOCOL REFINEMENTS (`protocol 'P' should be declared to refine 'Q'`)
 * ============================================================================ */

static bool module_ty_is_protocol_self(
    const Bind *bind,
    const MsfModule *module,
    MsfSemaTy ty
) {
    if (ty.kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        return true;
    }
    if ((ty.kind == MSF_SEMA_TY_GENERIC_PARAM || ty.kind == MSF_SEMA_TY_NOMINAL) &&
        ty.nargs == 0) {
        if (ty.protocol_self) {
            return true;
        }
        uint32_t len = 0;
        const uint8_t *text = msf_names_text(&module->names, ty.name, &len);
        return text != NULL && requirement_self(bind, text, len);
    }
    return false;
}

/* Extracts `Self.A1.A2...` dependent-member steps (in `bind->names`); returns 0 if not rooted at Self. */
static uint32_t extract_self_dep_steps(
    Bind *bind,
    const MsfModule *module,
    MsfSemaTy ty,
    uint32_t *steps_out,
    uint32_t max_steps
) {
    uint32_t reversed[8];
    uint32_t count = 0;
    MsfSemaTy cur = ty;
    while (msf_sema_ty_is_dependent_member(cur) && cur.nargs >= 1 && count < 8 && count < max_steps) {
        uint32_t step = msf_names_add_from(bind->names, &module->names, cur.name);
        if (step == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return 0;
        }
        reversed[count++] = step;
        cur = module->tyargs.v[cur.args];
    }
    if (count > 0) {
        if (!module_ty_is_protocol_self(bind, module, cur)) {
            return 0;
        }
        for (uint32_t i = 0; i < count; i++) {
            steps_out[i] = reversed[count - 1 - i];
        }
        return count;
    }
    if (cur.kind == MSF_SEMA_TY_GENERIC_PARAM && cur.nargs == 0 && !cur.protocol_self &&
        !module_ty_is_protocol_self(bind, module, cur) && max_steps > 0) {
        uint32_t step = msf_names_add_from(bind->names, &module->names, cur.name);
        if (step == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return 0;
        }
        steps_out[0] = step;
        return 1;
    }
    return 0;
}

static uint32_t add_protocol_cond_bounds(
    Bind *bind,
    const MsfModule *module,
    const MsfSemaCondition *conds,
    uint32_t nconds,
    uint32_t assoc_in_mod,
    uint32_t *out_bounds,
    uint32_t count,
    uint32_t room
) {
    for (uint32_t i = 0; i < nconds && count < room; i++) {
        if (conds[i].name != assoc_in_mod) {
            continue;
        }
        uint32_t bound = msf_names_add_from(bind->names, &module->names, conds[i].bound);
        if (bound == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return count;
        }
        if (type_is_protocol(bind, bound)) {
            count = add_unique_name(out_bounds, count, room, bound);
        }
    }
    return count;
}

static uint32_t collect_assoc_protocol_bounds(
    Bind *bind,
    const Protocol *proto,
    uint32_t assoc_name,
    uint32_t *out_bounds,
    uint32_t count,
    uint32_t room
) {
    uint32_t assoc_len = 0;
    const uint8_t *assoc_text = msf_names_text(bind->names, assoc_name, &assoc_len);
    if (assoc_text == NULL) {
        return count;
    }
    uint32_t assoc_in_mod = msf_names_find(&proto->module->names, assoc_text, assoc_len);
    if (assoc_in_mod == UINT32_MAX) {
        return count;
    }

    const ModuleDecl *proto_decl = NULL;
    if (proto->type->decl_where == MSF_DECL_TOP) {
        proto_decl = &proto->module->top.v[proto->type->decl];
    } else if (proto->type->decl_where == MSF_DECL_MEMBER) {
        proto_decl = &proto->module->members.v[proto->type->decl];
    }
    if (proto_decl != NULL) {
        count = add_protocol_cond_bounds(
            bind, proto->module,
            proto->module->conditions.v + proto_decl->conditions, proto_decl->nconditions,
            assoc_in_mod, out_bounds, count, room
        );
    }
    count = add_protocol_cond_bounds(
        bind, proto->module,
        proto->module->conditions.v + proto->type->conditions, proto->type->nconditions,
        assoc_in_mod, out_bounds, count, room
    );
    count = add_protocol_cond_bounds(
        bind, proto->module,
        proto->module->conditions.v + proto->type->member_conditions, proto->type->nmember_conditions,
        assoc_in_mod, out_bounds, count, room
    );

    for (uint32_t i = 0; i < proto->type->nmembers && count < room; i++) {
        const ModuleDecl *member = &proto->module->members.v[proto->type->members + i];
        if (!member->parameter || member->name != assoc_in_mod) {
            continue;
        }
        count = add_protocol_cond_bounds(
            bind, proto->module,
            proto->module->conditions.v + member->conditions, member->nconditions,
            assoc_in_mod, out_bounds, count, room
        );
        MsfSemaTy member_ty = member->type;
        if (member_ty.kind == MSF_SEMA_TY_METATYPE && member_ty.nargs == 1) {
            member_ty = proto->module->tyargs.v[member_ty.args];
        }
        if (member_ty.bound != MSF_SEMA_NO_NAME) {
            uint32_t bound = msf_names_add_from(bind->names, &proto->module->names, member_ty.bound);
            if (bound == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return count;
            }
            if (type_is_protocol(bind, bound)) {
                count = add_unique_name(out_bounds, count, room, bound);
            }
        }
    }
    return count;
}

static uint32_t resolve_self_dep_protocol_bounds(
    Bind *bind,
    uint32_t root_proto_name,
    const uint32_t *steps,
    uint32_t nsteps,
    uint32_t *out_bounds,
    uint32_t count,
    uint32_t room
) {
    uint32_t cur_protos[MAX_MEANT];
    uint32_t cur_count = 0;
    cur_count = add_unique_name(cur_protos, cur_count, MAX_MEANT, root_proto_name);
    cur_count = add_inherited_protocols(bind, cur_protos, cur_count, MAX_MEANT);

    for (uint32_t step_idx = 0; step_idx < nsteps && cur_count > 0; step_idx++) {
        uint32_t next_protos[MAX_MEANT];
        uint32_t next_count = 0;
        for (uint32_t p = 0; p < cur_count; p++) {
            Protocol proto;
            if (!protocol_named(bind, cur_protos[p], &proto)) {
                continue;
            }
            next_count = collect_assoc_protocol_bounds(
                bind, &proto, steps[step_idx], next_protos, next_count, MAX_MEANT
            );
        }
        if (step_idx + 1 == nsteps) {
            for (uint32_t b = 0; b < next_count && count < room; b++) {
                count = add_unique_name(out_bounds, count, room, next_protos[b]);
            }
            return count;
        }
        next_count = add_inherited_protocols(bind, next_protos, next_count, MAX_MEANT);
        memcpy(cur_protos, next_protos, next_count * sizeof *cur_protos);
        cur_count = next_count;
    }
    return count;
}

static bool protocol_refines_protocol(Bind *bind, uint32_t sub_proto, uint32_t super_proto) {
    uint32_t closure[MAX_MEANT];
    uint32_t count = add_unique_name(closure, 0, MAX_MEANT, sub_proto);
    count = add_inherited_protocols(bind, closure, count, MAX_MEANT);
    return name_in_array(closure + 1, count > 0 ? count - 1 : 0, super_proto);
}

static uint32_t collect_equate_implied_protocols(
    Bind *bind,
    const Protocol *proto,
    uint32_t root_proto_name,
    const MsfSemaEquate *equates,
    uint32_t nequates,
    uint32_t *implied,
    uint32_t imp_count,
    uint32_t room
) {
    for (uint32_t e = 0; e < nequates; e++) {
        const MsfSemaEquate *eq = &equates[e];
        MsfSemaTy dep_side = { .kind = MSF_SEMA_TY_NONE };
        if (module_ty_is_protocol_self(bind, proto->module, eq->left)) {
            dep_side = eq->right;
        } else if (module_ty_is_protocol_self(bind, proto->module, eq->right)) {
            dep_side = eq->left;
        } else {
            continue;
        }
        uint32_t steps[8];
        uint32_t nsteps = extract_self_dep_steps(bind, proto->module, dep_side, steps, 8);
        if (nsteps == 0) {
            continue;
        }
        imp_count = resolve_self_dep_protocol_bounds(
            bind, root_proto_name, steps, nsteps, implied, imp_count, room
        );
    }
    return imp_count;
}

static void check_protocol_refinements(Bind *bind) {
    int16_t diag = bind->rules->requirements.refine;
    if (diag < 0) {
        return;
    }

    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        const MsfSemaType *type = &bind->out->types[type_idx];
        if (type->extends || !name_is_protocol_kind(bind, type->kind)) {
            continue;
        }

        uint32_t inherited[MAX_MEANT];
        uint32_t inh_count = 0;
        for (uint32_t i = 0; i < type->ninherits && inh_count < MAX_MEANT; i++) {
            uint32_t parts[16];
            uint32_t nparts = protocols_meant(
                bind, bind->out->inherits[type->inherits + i], parts, 16
            );
            for (uint32_t p = 0; p < nparts; p++) {
                inh_count = add_unique_name(inherited, inh_count, MAX_MEANT, parts[p]);
            }
        }
        inh_count = add_inherited_protocols(bind, inherited, inh_count, MAX_MEANT);

        uint32_t scan[MAX_MEANT];
        uint32_t scan_count = add_unique_name(scan, 0, MAX_MEANT, type->name);
        for (uint32_t i = 0; i < inh_count && scan_count < MAX_MEANT; i++) {
            scan_count = add_unique_name(scan, scan_count, MAX_MEANT, inherited[i]);
        }

        uint32_t implied[MAX_MEANT];
        uint32_t imp_count = 0;
        for (uint32_t s = 0; s < scan_count; s++) {
            Protocol proto;
            if (!protocol_named(bind, scan[s], &proto)) {
                continue;
            }
            imp_count = collect_equate_implied_protocols(
                bind, &proto, scan[s],
                proto.module->equates.v + proto.type->equates, proto.type->nequates,
                implied, imp_count, MAX_MEANT
            );
            for (uint32_t m = 0; m < proto.type->nmembers; m++) {
                const ModuleDecl *member = &proto.module->members.v[proto.type->members + m];
                if (member->parameter && member->nequates > 0) {
                    imp_count = collect_equate_implied_protocols(
                        bind, &proto, scan[s],
                        proto.module->equates.v + member->equates, member->nequates,
                        implied, imp_count, MAX_MEANT
                    );
                }
            }
        }

        /* Keep only implied protocols not already inherited and not refined by another missing one. */
        uint32_t missing[MAX_MEANT];
        uint32_t miss_count = 0;
        for (uint32_t i = 0; i < imp_count; i++) {
            uint32_t candidate = implied[i];
            if (candidate == type->name || name_in_array(inherited, inh_count, candidate)) {
                continue;
            }
            bool subsumed = false;
            for (uint32_t j = 0; j < imp_count && !subsumed; j++) {
                if (i != j && protocol_refines_protocol(bind, implied[j], candidate)) {
                    subsumed = true;
                }
            }
            if (!subsumed) {
                missing[miss_count++] = candidate;
            }
        }

        /* Sort alphabetically by protocol name for deterministic diagnostic order. */
        for (uint32_t i = 1; i < miss_count; i++) {
            uint32_t key = missing[i];
            uint32_t key_len = 0;
            const uint8_t *key_text = msf_names_text(bind->names, key, &key_len);
            uint32_t j = i;
            while (j > 0) {
                uint32_t prev_len = 0;
                const uint8_t *prev_text = msf_names_text(bind->names, missing[j - 1], &prev_len);
                uint32_t min_len = prev_len < key_len ? prev_len : key_len;
                int cmp = memcmp(prev_text, key_text, min_len);
                if (cmp == 0) {
                    cmp = prev_len < key_len ? -1 : prev_len > key_len ? 1 : 0;
                }
                if (cmp <= 0) {
                    break;
                }
                missing[j] = missing[j - 1];
                j--;
            }
            missing[j] = key;
        }

        for (uint32_t i = 0; i < miss_count; i++) {
            report_conformance_diag(
                bind,
                diag,
                bind->type_kept.v[type_idx].name_token,
                type->name,
                missing[i],
                MSF_SEMA_NO_NAME
            );
        }
    }
}


/* ============================================================================
 * CONFORMANCE EXTENSION NEAR-MISS DIAGNOSTICS
 * ============================================================================ */

static const uint8_t *base_name_slice(const uint8_t *text, uint32_t length, uint32_t *out_len) {
    const uint8_t *paren = memchr(text, '(', length);
    *out_len = paren != NULL ? (uint32_t)(paren - text) : length;
    return text;
}

static uint32_t edit_distance_bounded(
    const uint8_t *left,
    uint32_t left_len,
    const uint8_t *right,
    uint32_t right_len
) {
    if (left_len == 0 || right_len == 0 || left_len > 128 || right_len > 128) {
        return UINT32_MAX;
    }
    uint16_t prev[129];
    uint16_t curr[129];
    for (uint32_t j = 0; j <= right_len; j++) {
        prev[j] = (uint16_t)j;
    }
    for (uint32_t i = 1; i <= left_len; i++) {
        curr[0] = (uint16_t)i;
        for (uint32_t j = 1; j <= right_len; j++) {
            uint16_t cost = left[i - 1] == right[j - 1] ? 0 : 1;
            uint16_t del = (uint16_t)(prev[j] + 1);
            uint16_t ins = (uint16_t)(curr[j - 1] + 1);
            uint16_t sub = (uint16_t)(prev[j - 1] + cost);
            uint16_t best = del < ins ? del : ins;
            curr[j] = sub < best ? sub : best;
        }
        memcpy(prev, curr, (right_len + 1) * sizeof *prev);
    }
    return prev[right_len];
}

static bool base_matches_any_protocol_member(
    Bind *bind,
    const uint32_t *protocols,
    uint32_t proto_count,
    const uint8_t *base_text,
    uint32_t base_len
) {
    for (uint32_t p = 0; p < proto_count; p++) {
        Protocol proto;
        if (!protocol_named(bind, protocols[p], &proto)) {
            continue;
        }
        for (uint32_t m = 0; m < proto.type->nmembers; m++) {
            const ModuleDecl *req = &proto.module->members.v[proto.type->members + m];
            if (req->parameter || req->twin) {
                continue;
            }
            uint32_t req_len = 0;
            const uint8_t *req_text = msf_names_text(&proto.module->names, req->name, &req_len);
            if (req_text == NULL) {
                continue;
            }
            uint32_t req_base_len = 0;
            const uint8_t *req_base = base_name_slice(req_text, req_len, &req_base_len);
            if (same_bytes(req_base, req_base_len, base_text, base_len)) {
                return true;
            }
        }
    }
    return false;
}

typedef struct {
    uint32_t protocol_name;
    const MsfModule *module;
    const ModuleDecl *req;
} DefaultedReq;

static void check_extension_near_misses(
    Bind *bind,
    size_t type_idx,
    const uint32_t *written_protocols,
    uint32_t written_count
) {
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    const MsfSemaType *type = &bind->out->types[type_idx];
    if (reqs->near_miss < 0 || !type->extends || written_count == 0 || type->scope < 0) {
        return;
    }

    /* Collect protocols inherited by other declarations/extensions of this same type. */
    uint32_t prior[MAX_MEANT];
    uint32_t prior_count = 0;
    for (size_t other_idx = 0; other_idx < bind->out->ntypes; other_idx++) {
        if (other_idx == type_idx || bind->out->types[other_idx].name != type->name) {
            continue;
        }
        const MsfSemaType *other = &bind->out->types[other_idx];
        for (uint32_t i = 0; i < other->ninherits; i++) {
            uint32_t parts[16];
            uint32_t nparts = protocols_meant(
                bind, bind->out->inherits[other->inherits + i], parts, 16
            );
            for (uint32_t p = 0; p < nparts; p++) {
                prior_count = add_unique_name(prior, prior_count, MAX_MEANT, parts[p]);
            }
        }
    }
    uint32_t type_name_len = 0;
    const uint8_t *type_name_text = msf_names_text(bind->names, type->name, &type_name_len);
    for (size_t mod_idx = 0; type_name_text != NULL && mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *mod = bind->universe[mod_idx];
        uint32_t in_mod = msf_names_find(&mod->names, type_name_text, type_name_len);
        if (in_mod == UINT32_MAX) {
            continue;
        }
        for (int32_t idx = chain(&mod->types_by_name, in_mod);
             idx >= 0;
             idx = mod->types_by_name.next[idx]) {
            const ModuleType *mt = &mod->types.v[idx];
            if (mod_idx == 0 && mt->file == bind->file) {
                continue;
            }
            for (uint32_t i = 0; i < mt->ninherits; i++) {
                uint32_t inh = msf_names_add_from(
                    bind->names, &mod->names, mod->inherits.v[mt->inherits + i]
                );
                if (inh == UINT32_MAX) {
                    bind->out->out_of_memory = true;
                    return;
                }
                prior_count = add_unique_name(prior, prior_count, MAX_MEANT, inh);
            }
        }
    }
    prior_count = add_inherited_protocols(bind, prior, prior_count, MAX_MEANT);

    /* Protocols newly conformed by this extension (written + their ancestors, excluding prior). */
    uint32_t ext_closure[MAX_MEANT];
    uint32_t ext_count = 0;
    for (uint32_t i = 0; i < written_count; i++) {
        ext_count = add_unique_name(ext_closure, ext_count, MAX_MEANT, written_protocols[i]);
    }
    ext_count = add_inherited_protocols(bind, ext_closure, ext_count, MAX_MEANT);

    uint32_t new_protos[MAX_MEANT];
    uint32_t new_count = 0;
    for (uint32_t i = 0; i < ext_count; i++) {
        if (!name_in_array(prior, prior_count, ext_closure[i])) {
            new_protos[new_count++] = ext_closure[i];
        }
    }

    /* Collect defaulted method requirements of the directly written protocols. */
    DefaultedReq defaulted[128];
    uint32_t ndefaulted = 0;
    for (uint32_t p = 0; p < written_count && ndefaulted < 128; p++) {
        Conformance conformance = {
            .bind = bind,
            .type_name = type->name,
            .protocol_name = written_protocols[p],
        };
        if (!protocol_named(bind, written_protocols[p], &conformance.protocol)) {
            continue;
        }
        for (uint32_t m = 0; m < conformance.protocol.type->nmembers && ndefaulted < 128; m++) {
            const ModuleDecl *req =
                &conformance.protocol.module->members.v[conformance.protocol.type->members + m];
            if (req->parameter || req->twin || req->sig == MSF_SEMA_NO_NAME) {
                continue;
            }
            if (reqs->operator_name >= 0 && msf_sema_facts_has(req->facts, reqs->operator_name)) {
                continue;
            }
            uint32_t req_name = msf_names_add_from(
                bind->names, &conformance.protocol.module->names, req->name
            );
            if (req_name == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return;
            }
            Witness first;
            bool met = false;
            MsfSemaWitness witness = facts_witness_record(
                &conformance, conformance.protocol.type->members + m, req, req_name, &first, &met
            );
            if (met && witness.from_protocol_extension) {
                defaulted[ndefaulted++] = (DefaultedReq) {
                    .protocol_name = written_protocols[p],
                    .module = conformance.protocol.module,
                    .req = req,
                };
            }
        }
    }
    if (ndefaulted == 0) {
        return;
    }

    /* Check non-skipped methods declared directly in this extension's scope. */
    for (size_t d = 0; d < bind->out->ndecls; d++) {
        const MsfDecl *decl = &bind->out->decls[d];
        if (decl->scope != (uint32_t)type->scope || decl->parameter || decl->implicit ||
            decl->sig == MSF_SEMA_NO_NAME) {
            continue;
        }
        if (reqs->near_miss_but >= 0 && msf_sema_facts_has(decl->facts, reqs->near_miss_but)) {
            continue;
        }
        uint32_t cand_len = 0;
        const uint8_t *cand_text = msf_names_text(bind->names, decl->name, &cand_len);
        if (cand_text == NULL) {
            continue;
        }
        uint32_t cand_base_len = 0;
        const uint8_t *cand_base = base_name_slice(cand_text, cand_len, &cand_base_len);
        if (cand_base_len < 4 ||
            base_matches_any_protocol_member(bind, new_protos, new_count, cand_base, cand_base_len)) {
            continue;
        }

        uint32_t best_dist = UINT32_MAX;
        const DefaultedReq *best = NULL;
        for (uint32_t r = 0; r < ndefaulted; r++) {
            const ModuleDecl *req = defaulted[r].req;
            if (req->node_kind != decl->node_kind) {
                continue;
            }
            uint32_t diff_arity = decl->nsig > req->nsig ? decl->nsig - req->nsig : req->nsig - decl->nsig;
            if (diff_arity > 1) {
                continue;
            }
            uint32_t req_len = 0;
            const uint8_t *req_text = msf_names_text(&defaulted[r].module->names, req->name, &req_len);
            if (req_text == NULL) {
                continue;
            }
            uint32_t req_base_len = 0;
            const uint8_t *req_base = base_name_slice(req_text, req_len, &req_base_len);
            if (req_base_len < 4) {
                continue;
            }
            uint32_t max_len = cand_base_len > req_base_len ? cand_base_len : req_base_len;
            uint32_t dist = edit_distance_bounded(cand_base, cand_base_len, req_base, req_base_len);
            if (dist > 0 && dist <= 10 && dist * 3 <= max_len && dist < best_dist) {
                best_dist = dist;
                best = &defaulted[r];
            }
        }

        if (best != NULL) {
            uint32_t req_id = msf_names_add_from(
                bind->names, &best->module->names, best->req->name
            );
            if (req_id == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return;
            }
            report_conformance_diag(
                bind, reqs->near_miss, decl->token, decl->name, req_id, best->protocol_name
            );
        }
    }
}


static void check_type_conformances(Bind *bind, size_t type_idx, bool checked) {
    const MsfSemaType *type = &bind->out->types[type_idx];
    if (!is_conforming_declaration(bind, type) || !declared_once(bind, type->name)) {
        return;
    }

    uint32_t meant[MAX_MEANT];
    uint32_t meant_count = 0;
    for (uint32_t inh_idx = 0; inh_idx < type->ninherits && meant_count < MAX_MEANT; inh_idx++) {
        if (bind->inherit_qualified.v[type->inherits + inh_idx]) {
            continue;
        }
        uint32_t parts[16];
        uint32_t part_count = protocols_meant(
            bind,
            bind->out->inherits[type->inherits + inh_idx],
            parts,
            16
        );
        part_count = add_refined(bind, parts, part_count, 16);
        for (uint32_t part_idx = 0; part_idx < part_count && meant_count < MAX_MEANT; part_idx++) {
            bool already_seen = false;
            for (uint32_t seen_idx = 0; seen_idx < meant_count && !already_seen; seen_idx++) {
                already_seen = meant[seen_idx] == parts[part_idx];
            }
            if (!already_seen) {
                meant[meant_count++] = parts[part_idx];
            }
        }
    }

    uint32_t written_count = meant_count;
    if (bind->decisions) {
        meant_count = add_inherited_protocols(bind, meant, meant_count, MAX_MEANT);
    }
    for (uint32_t idx = 0; idx < meant_count; idx++) {
        check_protocol_on_type(
            bind,
            type_idx,
            meant[idx],
            checked && idx < written_count,
            idx >= written_count
        );
    }
    if (checked) {
        check_extension_near_misses(bind, type_idx, meant, written_count);
    }
}

static const MsfSemaAssocBinding *find_known_binding_of_type(
    const Bind *bind,
    uint32_t type_name,
    uint32_t assoc_name
) {
    const MsfSemaConformance *conformances = bind->conformances.v;
    const MsfSemaAssocBinding *bindings = bind->bindings.v;

    for (size_t conf_idx = 0; conf_idx < bind->conformances.n; conf_idx++) {
        if (bind->out->types[conformances[conf_idx].type].name != type_name) {
            continue;
        }
        uint32_t first = conformances[conf_idx].bindings;
        uint32_t end = first + conformances[conf_idx].nbindings;
        for (uint32_t bind_idx = first; bind_idx < end; bind_idx++) {
            if (bindings[bind_idx].known && bindings[bind_idx].name == assoc_name) {
                return &bindings[bind_idx];
            }
        }
    }
    return NULL;
}

static void share_assoc_bindings(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    MsfSemaConformance *conformances = bind->conformances.v;
    MsfSemaAssocBinding *bindings = bind->bindings.v;
    bool changed = true;

    for (int pass = 0; changed && pass < 8; pass++) {
        changed = false;
        for (size_t conf_idx = 0; conf_idx < bind->conformances.n; conf_idx++) {
            uint32_t first = conformances[conf_idx].bindings;
            uint32_t end = first + conformances[conf_idx].nbindings;
            for (uint32_t bind_idx = first; bind_idx < end; bind_idx++) {
                if (bindings[bind_idx].known) {
                    continue;
                }

                uint32_t type_name = out->types[conformances[conf_idx].type].name;
                bool is_pending = bindings[bind_idx].type.kind == MSF_SEMA_TY_GENERIC_PARAM;
                if (is_pending && bindings[bind_idx].type.name == self_name(bind)) {
                    bindings[bind_idx].type = build_conforming_self_type(bind, type_name);
                    bindings[bind_idx].known = bindings[bind_idx].type.kind != MSF_SEMA_TY_NONE;
                    changed |= bindings[bind_idx].known;
                    continue;
                }

                const MsfSemaAssocBinding *resolved = is_pending
                    ? find_known_binding_of_type(bind, type_name, bindings[bind_idx].type.name)
                    : NULL;
                if (resolved == NULL) {
                    resolved = find_known_binding_of_type(bind, type_name, bindings[bind_idx].name);
                }
                if (resolved != NULL) {
                    uint32_t own_name = bindings[bind_idx].name;
                    bindings[bind_idx] = *resolved;
                    bindings[bind_idx].name = own_name;
                    changed = true;
                }
            }
        }
    }

    for (size_t bind_idx = 0; bind_idx < bind->bindings.n; bind_idx++) {
        if (!bindings[bind_idx].known) {
            bindings[bind_idx].type = ty_none();
        }
    }
}


/* ============================================================================
 * WRITTEN TYPE-ARGUMENT PROTOCOL BOUND CHECKS
 * ============================================================================ */

static const MsfSemaType *declared_once_in_file(Bind *bind, uint32_t name) {
    const MsfSemaType *found = NULL;
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        if (bind->out->types[type_idx].name == name && !bind->out->types[type_idx].extends) {
            if (found != NULL) {
                return NULL;
            }
            found = &bind->out->types[type_idx];
        }
    }
    return found;
}

static uint32_t module_parameter_bounds(
    Bind *bind,
    uint32_t name,
    U32Buf *offs,
    U32Buf *bounds
) {
    u32_buf_clear(offs);
    u32_buf_clear(bounds);
    uint32_t text_len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &text_len);
    TypesOfName hits = text != NULL ? types_named(bind, text, text_len) : (TypesOfName){ 0 };

    const MsfModule *found_mod = NULL;
    uint32_t found_type = 0;
    for (uint32_t idx = 0; idx < hits.count; idx++) {
        QueuedType hit = bind->type_hits.v[hits.first + idx];
        const MsfModule *module = bind->universe[hit.module];
        if (module->types.v[hit.type].extends) {
            continue;
        }
        if (found_mod != NULL) {
            return 0;
        }
        found_mod = module;
        found_type = hit.type;
    }
    if (found_mod == NULL) {
        return 0;
    }

    uint32_t param_count = found_mod->types.v[found_type].nparams;
    if (param_count == 0 ||
        !u32_buf_reserve(offs, param_count + 1, &bind->out->out_of_memory)) {
        return 0;
    }

    const ModuleType *declared = &found_mod->types.v[found_type];
    uint32_t *off_items = u32_buf_data(offs);
    for (uint32_t idx = 0; idx < param_count; idx++) {
        off_items[idx] = bounds->count;
        uint32_t param_name = found_mod->params.v[declared->params + idx];
        for (uint32_t cond_idx = 0; cond_idx < declared->nconditions; cond_idx++) {
            MsfSemaCondition condition = found_mod->conditions.v[declared->conditions + cond_idx];
            if (condition.name != param_name || condition.bound == MSF_SEMA_NO_NAME) {
                continue;
            }
            uint32_t bound_id = msf_names_add_from(bind->names, &found_mod->names, condition.bound);
            if (bound_id == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return 0;
            }
            bool dup = false;
            const uint32_t *existing = u32_buf_cdata(bounds);
            for (uint32_t b = off_items[idx]; b < bounds->count; b++) {
                if (existing[b] == bound_id) {
                    dup = true;
                    break;
                }
            }
            if (!dup && !u32_buf_push(bounds, bound_id, &bind->out->out_of_memory)) {
                return 0;
            }
        }
    }
    off_items[param_count] = bounds->count;
    offs->count = param_count + 1;
    return param_count;
}

static void check_argument_bounds(Bind *bind) {
    static const MsfSemaType no_owner;
    int16_t diag = bind->rules->arguments_reports;

    for (uint32_t node_id = 0; diag >= 0 && node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (node_is_dropped(bind, node_id) ||
            !node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_ARGUMENTS) ||
            bind->parent[node_id] == UINT32_MAX) {
            continue;
        }

        uint32_t written_node = bind->parent[node_id];
        size_t args_before = bind->out->ntyargs;
        MsfSemaTy type = type_node_ty(bind, NULL, written_node, 0);
        if ((type.kind == MSF_SEMA_TY_NOMINAL && type_is_protocol(bind, type.name)) ||
            type.kind == MSF_SEMA_TY_EXISTENTIAL) {
            bind->out->ntyargs = args_before;
            continue;
        }

        const MsfSemaType *declared = (type.kind == MSF_SEMA_TY_NOMINAL && type.nargs != 0)
            ? declared_once_in_file(bind, type.name)
            : NULL;
        U32Buf module_offs = { 0 };
        U32Buf module_bounds = { 0 };
        bool of_file = false;
        for (size_t type_idx = 0; type_idx < bind->out->ntypes && !of_file; type_idx++) {
            of_file = bind->out->types[type_idx].name == type.name;
        }

        uint32_t leaf = UINT32_MAX;
        bool is_qualified = false;
        type_node_name(bind, written_node, &leaf, &is_qualified);
        if (!is_qualified && bind->parent[written_node] != UINT32_MAX) {
            type_node_name(bind, bind->parent[written_node], &leaf, &is_qualified);
        }
        of_file |= is_qualified;

        uint32_t mod_param_count =
            (declared == NULL && !of_file && type.kind == MSF_SEMA_TY_NOMINAL && type.nargs != 0)
            ? module_parameter_bounds(bind, type.name, &module_offs, &module_bounds)
            : 0;
        const uint32_t *mod_off_items = u32_buf_cdata(&module_offs);
        const uint32_t *mod_bound_items = u32_buf_cdata(&module_bounds);
        uint32_t param_limit = declared != NULL ? declared->nparams : mod_param_count;

        for (uint32_t param_idx = 0;
             (declared != NULL || mod_param_count != 0) &&
             param_idx < param_limit &&
             param_idx < type.nargs;
             param_idx++) {
            uint32_t decl_bounds[MAX_PROTOCOLS];
            const uint32_t *bound_items = decl_bounds;
            uint32_t bound_count = 0;
            if (declared != NULL) {
                bound_count = (uint32_t)declared_parameter_bounds(
                    bind,
                    declared,
                    bind->out->params[declared->params + param_idx],
                    decl_bounds
                );
            } else {
                uint32_t start = mod_off_items[param_idx];
                uint32_t end = mod_off_items[param_idx + 1];
                bound_items = mod_bound_items + start;
                bound_count = end - start;
            }

            MsfSemaTy argument = bind->out->tyargs[type.args + param_idx];
            MsfSemaTy meant_arg = argument;
            if (argument.kind == MSF_SEMA_TY_NOMINAL && argument.nargs == 0) {
                MsfSemaTy aliased = written_alias_named(bind, argument.name);
                if (aliased.kind != MSF_SEMA_TY_NONE) {
                    meant_arg = aliased;
                }
            }

            for (uint32_t bound_idx = 0; bound_idx < bound_count; bound_idx++) {
                ProtocolSet wanted = { .names = { bound_items[bound_idx] }, .n = 1 };
                if (bound_items[bound_idx] == MSF_SEMA_NO_NAME ||
                    !type_is_protocol(bind, bound_items[bound_idx]) ||
                    type_conforms(bind, &no_owner, meant_arg, &wanted, 0) != 0) {
                    continue;
                }

                uint32_t spelled = ty_spelled(bind, argument, true);
                if (spelled != MSF_SEMA_NO_NAME) {
                    report_conformance_diag(
                        bind,
                        diag,
                        node(bind, written_node)->first,
                        spelled,
                        bound_items[bound_idx],
                        MSF_SEMA_NO_NAME
                    );
                }
                break;
            }
        }

        u32_buf_free(&module_bounds);
        u32_buf_free(&module_offs);
        if (declared == NULL && mod_param_count == 0) {
            bind->out->ntyargs = args_before;
        }
    }
}

bool check_conformances(Bind *bind) {
    bool checked = bind->rules->requirements.not_met >= 0 && bind->members_closed;
    if ((!checked && !bind->decisions) || bind->nuniverse == 0) {
        return true;
    }

    if (checked) {
        check_raw_types(bind);
        check_argument_bounds(bind);
        check_protocol_refinements(bind);
    }

    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        check_type_conformances(bind, type_idx, checked);
    }

    share_assoc_bindings(bind);

    MsfSemaResult *out = bind->out;
    out->conformances = bind->conformances.v;
    out->nconformances = bind->conformances.n;
    out->witnesses = bind->witnesses.v;
    out->nwitnesses = bind->witnesses.n;
    out->assoc_bindings = bind->bindings.v;
    out->nassoc_bindings = bind->bindings.n;
    memset(&bind->conformances, 0, sizeof bind->conformances);
    memset(&bind->witnesses, 0, sizeof bind->witnesses);
    memset(&bind->bindings, 0, sizeof bind->bindings);
    return !bind->out->out_of_memory;
}
