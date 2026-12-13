/*
 * witness.c — Associated-type witness deduction.
 *
 * Resolves what concrete or dependent type `ConformingType.Assoc` witnesses via:
 *   1. Explicit `typealias` or nested nominal declarations (`witness_by`,
 *      `witness_alias`),
 *   2. `associatedtype` defaults (`witness_default`), or
 *   3. Structural matching of value witnesses (`subscript`, `makeIterator`,
 *      literal initializers, or constrained protocol-extension defaults) against
 *      protocol requirements (`inferred_assoc_ty`, `witness_inferred_default`).
 *
 * Invariants:
 *   - Bounds recursive witness deduction depth (`bind->inferring < 3`) and
 *     memoizes `(self, name)` own-member lookups in `bind->own_members_memo`.
 */

#include "internal.h"

typedef struct {
    const MsfNames *pool;
    uint32_t name_id;
    uint32_t labeled;
    uint32_t opt;
    bool calls;
    bool assoc;
    int8_t param;
    uint32_t first_param_assoc;
} AssocUse;

/* Resolves an AssocUse's requirement name into bind->names without interning. */
static uint32_t assoc_use_find_name(const Bind *bind, const AssocUse *use) {
    if (!use->pool) {
        return UINT32_MAX;
    }
    if (use->pool == bind->names) {
        return use->name_id;
    }
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(use->pool, use->name_id, &len);
    return text ? msf_names_find(bind->names, text, len) : UINT32_MAX;
}

/* ============================================================================
 * PROTOCOL REQUIREMENT USES OF AN ASSOCIATED TYPE
 * ============================================================================ */

/*
 * Returns true if `type` (peeling outer `MSF_SEMA_TY_OPTIONAL` wrappers into
 * `*opt_out`) names `assoc` either bare (`Element`) or as `Self.Element`.
 */
static bool ty_names_assoc(
    const MsfNames *names,
    const MsfSemaTy *tyargs,
    MsfSemaTy type,
    const uint8_t *self_text,
    uint32_t self_len,
    const uint8_t *assoc_text,
    uint32_t assoc_len,
    uint32_t *opt_out
) {
    uint32_t opt_depth = 0;
    MsfSemaTy inner = msf_sema_ty_peel_optionals(tyargs, type, &opt_depth, NULL);
    if (opt_out) {
        *opt_out = opt_depth;
    }

    if ((inner.kind == MSF_SEMA_TY_NOMINAL || inner.kind == MSF_SEMA_TY_GENERIC_PARAM) &&
        !inner.nargs) {
        uint32_t inner_len = 0;
        const uint8_t *inner_text = msf_names_text(names, inner.name, &inner_len);
        return inner_text && same_bytes(inner_text, inner_len, assoc_text, assoc_len);
    }

    if (inner.kind == MSF_SEMA_TY_DEPENDENT_MEMBER && inner.nargs == 1 && tyargs) {
        uint32_t mem_len = 0;
        uint32_t base_len = 0;
        const uint8_t *mem_text = msf_names_text(names, inner.name, &mem_len);
        MsfSemaTy base = tyargs[inner.args];
        bool base_is_named = base.kind == MSF_SEMA_TY_GENERIC_PARAM ||
                             base.kind == MSF_SEMA_TY_DYNAMIC_SELF ||
                             base.kind == MSF_SEMA_TY_NOMINAL;
        const uint8_t *base_text =
            base_is_named ? msf_names_text(names, base.name, &base_len) : NULL;
        return mem_text && base_text && self_text &&
               same_bytes(mem_text, mem_len, assoc_text, assoc_len) &&
               same_bytes(base_text, base_len, self_text, self_len);
    }
    return false;
}

static int8_t parameter_naming(
    const MsfSemaParam *sig,
    uint32_t sig_count,
    const MsfNames *names,
    const MsfSemaTy *tyargs,
    const uint8_t *self_text,
    uint32_t self_len,
    const uint8_t *assoc_text,
    uint32_t assoc_len
) {
    for (uint32_t idx = 0; sig && idx < sig_count && idx < 64; idx++) {
        uint32_t opt_depth = 0;
        if (ty_names_assoc(
                names,
                tyargs,
                sig[idx].type,
                self_text,
                self_len,
                assoc_text,
                assoc_len,
                &opt_depth
            ) &&
            opt_depth == 0) {
            return (int8_t)idx;
        }
    }
    return -1;
}

static uint32_t assoc_uses(
    Bind *bind,
    const Chains *chains,
    uint32_t self_type_name,
    uint32_t assoc_name,
    AssocUse *uses,
    uint32_t cap
) {
    MsfSemaResult *out = bind->out;
    size_t target_mark = out->ntargets;
    MsfSemaRef ref = {
        .name = assoc_name,
        .first = (uint32_t)target_mark,
        .leaf = UINT32_MAX,
    };
    bool open = false;
    bool known = false;
    uint32_t use_count = 0;
    uint32_t self_id = self_name(bind);
    uint32_t assoc_len = 0;
    const uint8_t *assoc_text = msf_names_text(bind->names, assoc_name, &assoc_len);

    if (!assoc_text || !look_in_types(bind, chains, self_type_name, &ref, &open, &known) || open) {
        out->ntargets = target_mark;
        return 0;
    }

    uint32_t targets[8];
    uint32_t target_count = 0;
    for (uint32_t idx = 0; idx < ref.count && target_count < 8; idx++) {
        if (out->targets[ref.first + idx] != MSF_SEMA_OUTSIDE) {
            targets[target_count++] = out->targets[ref.first + idx];
        }
    }
    out->ntargets = target_mark;

    for (uint32_t idx = 0; idx < target_count; idx++) {
        uint32_t target = targets[idx];
        if (!msf_sema_is_place(target)) {
            uint32_t proto_scope = out->decls[target].scope;
            for (size_t decl_id = 0; decl_id < out->ndecls && use_count < cap; decl_id++) {
                const MsfDecl *req = &out->decls[decl_id];
                if (decl_id == target || req->scope != proto_scope || req->implicit) {
                    continue;
                }

                /* Re-fetch name slices before reading because name_with_labels may grow bind->names. */
                uint32_t self_len = 0;
                const uint8_t *self_text =
                    self_id != MSF_SEMA_NO_NAME ? msf_names_text(bind->names, self_id, &self_len)
                                                : NULL;
                assoc_text = msf_names_text(bind->names, assoc_name, &assoc_len);

                uint32_t opt_depth = 0;
                if (!req->parameter &&
                    ty_names_assoc(
                        bind->names,
                        out->tyargs,
                        req->type,
                        self_text,
                        self_len,
                        assoc_text,
                        assoc_len,
                        &opt_depth
                    )) {
                    uint32_t labeled = name_with_labels(bind, req);
                    for (size_t other_id = 0;
                         other_id < out->ndecls && labeled != MSF_SEMA_NO_NAME;
                         other_id++) {
                        if (other_id != decl_id &&
                            out->decls[other_id].scope == proto_scope &&
                            out->decls[other_id].name == req->name &&
                            name_with_labels(bind, &out->decls[other_id]) == labeled) {
                            labeled = MSF_SEMA_NO_NAME;
                        }
                    }
                    uses[use_count++] = (AssocUse){
                        .pool = bind->names,
                        .name_id = req->name,
                        .labeled = labeled,
                        .opt = opt_depth,
                        .calls = req->type.calls,
                        .assoc = false,
                        .param = -1,
                        .first_param_assoc = MSF_SEMA_NO_NAME,
                    };
                } else if (req->parameter && use_count < cap) {
                    uses[use_count++] = (AssocUse){
                        .pool = bind->names,
                        .name_id = req->name,
                        .labeled = MSF_SEMA_NO_NAME,
                        .opt = 0,
                        .calls = false,
                        .assoc = true,
                        .param = -1,
                        .first_param_assoc = MSF_SEMA_NO_NAME,
                    };
                } else if (req->sig != MSF_SEMA_NO_NAME && out->sigs && use_count < cap) {
                    int8_t param_ord = parameter_naming(
                        out->sigs + req->sig,
                        req->nsig,
                        bind->names,
                        out->tyargs,
                        self_text,
                        self_len,
                        assoc_text,
                        assoc_len
                    );
                    uint32_t labeled = (param_ord < 0) ? MSF_SEMA_NO_NAME
                                                       : name_with_labels(bind, req);
                    for (size_t other_id = 0;
                         other_id < out->ndecls && labeled != MSF_SEMA_NO_NAME;
                         other_id++) {
                        if (other_id != decl_id &&
                            out->decls[other_id].scope == proto_scope &&
                            out->decls[other_id].name == req->name &&
                            name_with_labels(bind, &out->decls[other_id]) == labeled) {
                            labeled = MSF_SEMA_NO_NAME;
                        }
                    }
                    if (labeled != MSF_SEMA_NO_NAME) {
                        uses[use_count++] = (AssocUse){
                            .pool = bind->names,
                            .name_id = req->name,
                            .labeled = labeled,
                            .opt = 0,
                            .calls = false,
                            .assoc = false,
                            .param = param_ord,
                            .first_param_assoc = MSF_SEMA_NO_NAME,
                        };
                    }
                }
            }
            continue;
        }

        const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
        if (place->from != FROM_MEMBER) {
            continue;
        }
        const MsfModule *module = bind->universe[place->module];
        const ModuleDecl *assoc_decl = module_decl_at(module, place->from, place->index);
        if (assoc_decl->owner == UINT32_MAX) {
            continue;
        }

        const ModuleType *mod_type = &module->types.v[assoc_decl->owner];
        for (uint32_t mem_idx = 0; mem_idx < mod_type->nmembers && use_count < cap; mem_idx++) {
            const ModuleDecl *req = &module->members.v[mod_type->members + mem_idx];
            if (req == assoc_decl) {
                continue;
            }

            uint32_t self_len = 0;
            const uint8_t *self_text =
                self_id != MSF_SEMA_NO_NAME ? msf_names_text(bind->names, self_id, &self_len)
                                            : NULL;
            assoc_text = msf_names_text(bind->names, assoc_name, &assoc_len);

            uint32_t opt_depth = 0;
            if (!req->parameter &&
                ty_names_assoc(
                    &module->names,
                    module->tyargs.v,
                    req->type,
                    self_text,
                    self_len,
                    assoc_text,
                    assoc_len,
                    &opt_depth
                )) {
                uint32_t labeled = module_labels_name(bind, module, req);
                uint32_t first_param_assoc = MSF_SEMA_NO_NAME;
                bool dup_label = false;

                for (uint32_t other_idx = 0;
                     other_idx < mod_type->nmembers && !dup_label;
                     other_idx++) {
                    const ModuleDecl *other = &module->members.v[mod_type->members + other_idx];
                    if (other != req && other->name == req->name &&
                        module_labels_name(bind, module, other) == labeled) {
                        dup_label = true;
                    }
                }

                if (dup_label) {
                    if (req->sig != MSF_SEMA_NO_NAME && req->nsig == 1 && module->sigs.v) {
                        MsfSemaTy param0 = module->sigs.v[req->sig].type;
                        if (param0.kind == MSF_SEMA_TY_DEPENDENT_MEMBER &&
                            param0.nargs == 1 && module->tyargs.v) {
                            MsfSemaTy base = module->tyargs.v[param0.args];
                            uint32_t base_len = 0;
                            bool self_like = base.kind == MSF_SEMA_TY_GENERIC_PARAM ||
                                             base.kind == MSF_SEMA_TY_DYNAMIC_SELF;
                            const uint8_t *base_text =
                                self_like ? msf_names_text(&module->names, base.name, &base_len)
                                          : NULL;
                            self_text = self_id != MSF_SEMA_NO_NAME
                                            ? msf_names_text(bind->names, self_id, &self_len)
                                            : NULL;
                            if (base_text && self_text &&
                                same_bytes(base_text, base_len, self_text, self_len)) {
                                bool other_same = false;
                                for (uint32_t other_idx = 0;
                                     other_idx < mod_type->nmembers && !other_same;
                                     other_idx++) {
                                    const ModuleDecl *other =
                                        &module->members.v[mod_type->members + other_idx];
                                    if (other != req && other->name == req->name &&
                                        module_labels_name(bind, module, other) == labeled &&
                                        other->sig != MSF_SEMA_NO_NAME && other->nsig == 1 &&
                                        module->sigs.v) {
                                        MsfSemaTy other_p0 = module->sigs.v[other->sig].type;
                                        other_same =
                                            other_p0.kind == MSF_SEMA_TY_DEPENDENT_MEMBER &&
                                            other_p0.name == param0.name;
                                    }
                                }
                                if (!other_same) {
                                    first_param_assoc = msf_names_add_from(
                                        bind->names,
                                        &module->names,
                                        param0.name
                                    );
                                }
                            }
                        }
                    }
                    if (first_param_assoc == MSF_SEMA_NO_NAME ||
                        first_param_assoc == UINT32_MAX) {
                        labeled = MSF_SEMA_NO_NAME;
                        first_param_assoc = MSF_SEMA_NO_NAME;
                    }
                }

                uses[use_count++] = (AssocUse){
                    .pool = &module->names,
                    .name_id = req->name,
                    .labeled = labeled,
                    .opt = opt_depth,
                    .calls = req->type.calls,
                    .assoc = false,
                    .param = -1,
                    .first_param_assoc = first_param_assoc,
                };
            } else if (req->parameter) {
                uses[use_count++] = (AssocUse){
                    .pool = &module->names,
                    .name_id = req->name,
                    .labeled = MSF_SEMA_NO_NAME,
                    .opt = 0,
                    .calls = false,
                    .assoc = true,
                    .param = -1,
                    .first_param_assoc = MSF_SEMA_NO_NAME,
                };
            } else if (req->sig != MSF_SEMA_NO_NAME && module->sigs.v) {
                int8_t param_ord = parameter_naming(
                    module->sigs.v + req->sig,
                    req->nsig,
                    &module->names,
                    module->tyargs.v,
                    self_text,
                    self_len,
                    assoc_text,
                    assoc_len
                );
                uint32_t labeled = (param_ord < 0) ? MSF_SEMA_NO_NAME
                                                   : module_labels_name(bind, module, req);
                for (uint32_t other_idx = 0;
                     other_idx < mod_type->nmembers && labeled != MSF_SEMA_NO_NAME;
                     other_idx++) {
                    const ModuleDecl *other = &module->members.v[mod_type->members + other_idx];
                    if (other != req && other->name == req->name &&
                        module_labels_name(bind, module, other) == labeled) {
                        labeled = MSF_SEMA_NO_NAME;
                    }
                }
                if (labeled != MSF_SEMA_NO_NAME) {
                    uses[use_count++] = (AssocUse){
                        .pool = &module->names,
                        .name_id = req->name,
                        .labeled = labeled,
                        .opt = 0,
                        .calls = false,
                        .assoc = false,
                        .param = param_ord,
                        .first_param_assoc = MSF_SEMA_NO_NAME,
                    };
                }
            }
        }
    }
    return use_count;
}

/* ============================================================================
 * VALUE-WITNESS ASSOCIATED TYPE INFERENCE
 * ============================================================================ */

static bool equated_through(
    Bind *bind,
    uint32_t self_type_name,
    uint32_t other_assoc,
    uint32_t assoc_name
) {
    uint32_t query[2] = {other_assoc, assoc_name};
    uint32_t shorter[DEP_MAX_PARTS];
    uint32_t shorter_len = 0;
    return equated_member_chain(bind, self_type_name, query, 2, shorter, &shorter_len) &&
           shorter_len == 1 && shorter[0] == assoc_name;
}

MsfSemaTy inferred_assoc_ty(
    Bind *bind,
    const Chains *chains,
    uint32_t self_type_name,
    uint32_t assoc_name
) {
    if (bind->inferring >= 3) {
        return ty_none();
    }

    AssocUse uses[16];
    bind->inferring++;
    uint32_t use_count = assoc_uses(bind, chains, self_type_name, assoc_name, uses, 16);
    MsfSemaTy found = ty_none();
    MsfSemaResult *out = bind->out;

    for (uint32_t idx = 0; idx < use_count && found.kind == MSF_SEMA_TY_NONE; idx++) {
        if (!uses[idx].pool || uses[idx].assoc || uses[idx].labeled == MSF_SEMA_NO_NAME) {
            continue;
        }
        uint32_t req_name = assoc_use_find_name(bind, &uses[idx]);
        if (req_name == UINT32_MAX) {
            continue;
        }

        size_t target_mark = out->ntargets;
        MsfSemaRef ref = {
            .name = req_name,
            .first = (uint32_t)target_mark,
            .leaf = UINT32_MAX,
        };
        bool open = false;
        bool known = false;
        uint32_t own_target = UINT32_MAX;
        uint32_t match_count = 0;

        MsfSemaTy expected_p0 =
            (uses[idx].first_param_assoc != MSF_SEMA_NO_NAME)
                ? witness_alias(
                      bind,
                      chains,
                      ty_nominal(self_type_name),
                      ty_generic_param(uses[idx].first_param_assoc, MSF_SEMA_NO_NAME)
                  )
                : ty_none();
        if (uses[idx].first_param_assoc != MSF_SEMA_NO_NAME &&
            expected_p0.kind != MSF_SEMA_TY_NOMINAL) {
            continue;
        }

        if (look_in_types(bind, chains, self_type_name, &ref, &open, &known) && !open) {
            for (uint32_t hit = 0; hit < ref.count; hit++) {
                uint32_t target = out->targets[ref.first + hit];
                if (target != MSF_SEMA_OUTSIDE && target_owned_by(bind, target, self_type_name) &&
                    target_labels_name(bind, target) == uses[idx].labeled) {
                    if (uses[idx].first_param_assoc != MSF_SEMA_NO_NAME) {
                        ParamBuf pbuf = {0};
                        bool param_matches =
                            target_signature(bind, target, &pbuf) && pbuf.count == 1 &&
                            param_buf_cdata(&pbuf)[0].type.kind == MSF_SEMA_TY_NOMINAL &&
                            param_buf_cdata(&pbuf)[0].type.name == expected_p0.name &&
                            param_buf_cdata(&pbuf)[0].type.nargs == expected_p0.nargs;
                        param_buf_free(&pbuf);
                        if (!param_matches) {
                            continue;
                        }
                    }
                    own_target = target;
                    match_count++;
                }
            }
        }
        out->ntargets = target_mark;
        if (match_count != 1) {
            continue;
        }

        if (uses[idx].param >= 0) {
            ParamBuf params = {0};
            bool has_sig = target_signature(bind, own_target, &params) &&
                           (uint32_t)uses[idx].param < params.count;
            MsfSemaParam param =
                has_sig ? param_buf_cdata(&params)[uses[idx].param] : (MsfSemaParam){0};
            param_buf_free(&params);
            if (!has_sig) {
                continue;
            }
            MsfSemaTy param_ty = param.type;
            if (param.flags & MSF_SEMA_PARAM_COLLECTED) {
                param_ty.guess = false;
            }
            bool valid_kind =
                param_ty.kind == MSF_SEMA_TY_NOMINAL ||
                (param_ty.kind == MSF_SEMA_TY_GENERIC_PARAM &&
                 type_has_param(bind, self_type_name, param_ty.name));
            if (valid_kind && !param_ty.guess && !(!param_ty.nargs && param_ty.name == assoc_name)) {
                found = param_ty;
            }
            continue;
        }

        MsfSemaTy raw_witness_ty = ty_of_target(bind, chains, own_target, 1);
        bool raw_calls = raw_witness_ty.calls;
        uint32_t witness_opt = 0;
        MsfSemaTy witness_ty =
            msf_sema_ty_peel_optionals(out->tyargs, raw_witness_ty, &witness_opt, NULL);
        bool valid_kind =
            witness_ty.kind == MSF_SEMA_TY_NOMINAL ||
            (witness_ty.kind == MSF_SEMA_TY_GENERIC_PARAM &&
             type_has_param(bind, self_type_name, witness_ty.name));
        if (!valid_kind || raw_witness_ty.guess || raw_calls != uses[idx].calls ||
            witness_opt != uses[idx].opt || (!witness_ty.nargs && witness_ty.name == assoc_name)) {
            continue;
        }
        witness_ty.calls = false;
        found = witness_ty;
    }

    if (found.kind == MSF_SEMA_TY_NONE && bind->inferring == 1) {
        bool conflict = false;
        for (uint32_t idx = 0; idx < use_count && !conflict; idx++) {
            if (!uses[idx].pool || uses[idx].calls || !uses[idx].assoc) {
                continue;
            }
            uint32_t other = (uses[idx].pool == bind->names)
                                 ? uses[idx].name_id
                                 : msf_names_add_from(bind->names, uses[idx].pool, uses[idx].name_id);
            if (other == UINT32_MAX) {
                bind->out->out_of_memory = true;
                break;
            }
            if (other == assoc_name ||
                !equated_through(bind, self_type_name, other, assoc_name)) {
                continue;
            }

            MsfSemaTy via = witness_alias(
                bind,
                chains,
                ty_nominal(self_type_name),
                ty_generic_param(other, MSF_SEMA_NO_NAME)
            );
            if (via.kind != MSF_SEMA_TY_NOMINAL || via.name == other || via.guess) {
                via = inferred_assoc_ty(bind, chains, self_type_name, other);
            }
            if (via.kind != MSF_SEMA_TY_NOMINAL || via.name == other || via.guess) {
                continue;
            }

            MsfSemaTy derived =
                via.nargs
                    ? member_type_named(bind, via, assoc_name)
                    : witness_alias(
                          bind,
                          chains,
                          via,
                          ty_generic_param(assoc_name, MSF_SEMA_NO_NAME)
                      );
            if (derived.kind != MSF_SEMA_TY_NOMINAL || derived.name == assoc_name ||
                derived.nargs || derived.guess) {
                continue;
            }
            conflict = (found.kind != MSF_SEMA_TY_NONE && found.name != derived.name);
            found = derived;
        }
        if (conflict) {
            found = ty_none();
        }
    }

    bind->inferring--;
    return found;
}

static uint32_t inferred_assoc(
    Bind *bind,
    const Chains *chains,
    uint32_t self_type_name,
    uint32_t assoc_name
) {
    MsfSemaTy found = inferred_assoc_ty(bind, chains, self_type_name, assoc_name);
    if ((found.kind == MSF_SEMA_TY_NOMINAL || found.kind == MSF_SEMA_TY_GENERIC_PARAM) &&
        !found.nargs) {
        return found.name;
    }
    return MSF_SEMA_NO_NAME;
}

/* ============================================================================
 * EXPLICIT, NESTED & DEFAULT ASSOCIATED-TYPE WITNESSES
 * ============================================================================ */

static uint32_t own_members(
    Bind *bind,
    const Chains *chains,
    uint32_t self_type_name,
    uint32_t member_name,
    uint32_t *last_target_out,
    bool *open_out
) {
    uint32_t cached_idx = 0;
    if (pair_memo_get(&bind->own_members_memo, self_type_name, member_name, &cached_idx)) {
        const OwnMembers *found = &bind->own_members_found.v[cached_idx];
        *last_target_out = found->last;
        *open_out = found->open;
        return found->count;
    }

    MsfSemaResult *out = bind->out;
    size_t target_mark = out->ntargets;
    MsfSemaRef ref = {
        .name = member_name,
        .first = (uint32_t)target_mark,
        .leaf = UINT32_MAX,
    };
    bool known = false;
    uint32_t count = 0;
    *open_out = false;
    *last_target_out = MSF_SEMA_OUTSIDE;

    if (look_in_types(bind, chains, self_type_name, &ref, open_out, &known)) {
        for (uint32_t idx = 0; idx < ref.count; idx++) {
            uint32_t target = out->targets[ref.first + idx];
            if (target != MSF_SEMA_OUTSIDE && target_owned_by(bind, target, self_type_name)) {
                count++;
                *last_target_out = target;
            }
        }
    }
    out->ntargets = target_mark;

    VEC_APPEND(out, bind->own_members_found, ((OwnMembers){count, *last_target_out, *open_out}));
    if (!out->out_of_memory) {
        pair_memo_put(
            &bind->own_members_memo,
            self_type_name,
            member_name,
            (uint32_t)(bind->own_members_found.n - 1)
        );
    }
    return count;
}

MsfSemaTy alias_member(
    Bind *bind,
    const Chains *chains,
    uint32_t self_type_name,
    uint32_t member_name
) {
    if (!declared_once(bind, self_type_name)) {
        return ty_none();
    }
    uint32_t target = MSF_SEMA_OUTSIDE;
    bool open = false;
    if (own_members(bind, chains, self_type_name, member_name, &target, &open) == 1) {
        return alias_written_of(bind, target);
    }
    return ty_none();
}

bool witnessable(Bind *bind, const Chains *chains, uint32_t self_type_name, uint32_t member_name) {
    uint32_t target = MSF_SEMA_OUTSIDE;
    bool open = false;
    return associated_of(bind, chains, self_type_name, member_name) ||
           own_members(bind, chains, self_type_name, member_name, &target, &open) > 0;
}

WitnessOf witness_of(
    Bind *bind,
    const Chains *chains,
    uint32_t self_type_name,
    uint32_t member_name
) {
    WitnessOf witness = {self_type_name, member_name, 0, MSF_SEMA_OUTSIDE, false, false};
    U32Buf params = {0};
    uint32_t param_count = params_of(bind, self_type_name, &params);
    const uint32_t *param_items = u32_buf_cdata(&params);
    for (uint32_t idx = 0; idx < param_count && !witness.own_parameter; idx++) {
        witness.own_parameter = (param_items[idx] == member_name);
    }
    u32_buf_free(&params);
    witness.count =
        own_members(bind, chains, self_type_name, member_name, &witness.target, &witness.open);
    return witness;
}

static uint32_t raw_witness(Bind *bind, uint32_t self_type_name, uint32_t assoc_name) {
    const MsfSemaResult *out = bind->out;
    for (size_t type_idx = 0; type_idx < out->ntypes; type_idx++) {
        const MsfSemaType *type = &out->types[type_idx];
        if (type->name != self_type_name || type->extends || !type->required_first) {
            continue;
        }
        uint32_t first_inherit = out->inherits[type->inherits];
        MsfSemaList conforms_names = bind->rules->all_conforms_names;
        for (uint32_t idx = 0; idx < conforms_names.n; idx++) {
            uint32_t added = spelling_name(bind, conforms_names, idx);
            if (added == UINT32_MAX || added == first_inherit ||
                !type_has_param(bind, added, assoc_name)) {
                continue;
            }
            for (uint32_t inh_idx = 0; inh_idx < type->ninherits; inh_idx++) {
                if (out->inherits[type->inherits + inh_idx] == added) {
                    return type_is_protocol(bind, first_inherit) ? MSF_SEMA_NO_NAME
                                                                 : first_inherit;
                }
            }
        }
    }
    return MSF_SEMA_NO_NAME;
}

uint32_t witness_by(Bind *bind, const Chains *chains, const WitnessOf *witness, uint8_t measure) {
    switch (measure) {
    case MSF_SEMA_WITNESS_ALIAS:
        return (witness->count == 1) ? aliased_of(bind, witness->target) : MSF_SEMA_NO_NAME;
    case MSF_SEMA_WITNESS_NESTED: {
        uint32_t nested =
            (witness->count == 1 && aliased_of(bind, witness->target) == MSF_SEMA_NO_NAME)
                ? nested_named_once(bind, witness->self, witness->name)
                : MSF_SEMA_NO_NAME;
        return (nested != MSF_SEMA_NO_NAME && nominal_named(bind, nested))
                   ? nested
                   : MSF_SEMA_NO_NAME;
    }
    case MSF_SEMA_WITNESS_INFERRED:
        return (witness->count == 0 && !witness->open)
                   ? inferred_assoc(bind, chains, witness->self, witness->name)
                   : MSF_SEMA_NO_NAME;
    case MSF_SEMA_WITNESS_RAW:
        return (witness->count == 0 && !witness->open)
                   ? raw_witness(bind, witness->self, witness->name)
                   : MSF_SEMA_NO_NAME;
    }
    return MSF_SEMA_NO_NAME;
}

MsfSemaTy witness_alias(Bind *bind, const Chains *chains, MsfSemaTy self_type, MsfSemaTy type) {
    uint32_t opt_depth = 0;
    bool outer_iuo = false;
    MsfSemaTy inner = msf_sema_ty_peel_optionals(bind->out->tyargs, type, &opt_depth, &outer_iuo);

    if (inner.nargs ||
        (inner.kind != MSF_SEMA_TY_NOMINAL && inner.kind != MSF_SEMA_TY_GENERIC_PARAM) ||
        self_type.kind != MSF_SEMA_TY_NOMINAL || self_type.calls || self_type.nargs ||
        inner.name == self_type.name || !witnessable(bind, chains, self_type.name, inner.name) ||
        !declared_once(bind, self_type.name)) {
        return type;
    }

    WitnessOf witness = witness_of(bind, chains, self_type.name, inner.name);
    uint32_t aliased = MSF_SEMA_NO_NAME;
    for (uint8_t idx = 0; idx < bind->rules->nwitness_by && aliased == MSF_SEMA_NO_NAME; idx++) {
        if (bind->rules->witness_by[idx] == MSF_SEMA_WITNESS_PARAMETER && witness.own_parameter) {
            return type;
        }
        aliased = witness_by(bind, chains, &witness, bind->rules->witness_by[idx]);
    }
    if (aliased == MSF_SEMA_NO_NAME || aliased == inner.name) {
        return type;
    }

    MsfSemaTy resolved = named_ty(bind, MSF_SEMA_TY_NOMINAL, aliased);
    resolved = upgrade_protocol_value(bind, resolved);
    if (opt_depth) {
        resolved = ty_wrap_optionals(bind, resolved, opt_depth, outer_iuo);
    }
    resolved.calls = type.calls;
    resolved.guess = type.guess;
    return resolved;
}

MsfSemaTy witness_default(
    Bind *bind,
    const Chains *chains,
    MsfSemaTy self_type,
    uint32_t assoc_name
) {
    bool enabled = false;
    for (uint8_t idx = 0; idx < bind->rules->nwitness_by; idx++) {
        if (bind->rules->witness_by[idx] == MSF_SEMA_WITNESS_DEFAULT) {
            enabled = true;
        }
    }
    if (!enabled || self_type.kind != MSF_SEMA_TY_NOMINAL || self_type.calls ||
        !declared_once(bind, self_type.name)) {
        return ty_none();
    }

    MsfSemaResult *out = bind->out;
    size_t target_mark = out->ntargets;
    MsfSemaRef ref = {
        .name = assoc_name,
        .first = (uint32_t)target_mark,
        .leaf = UINT32_MAX,
    };
    bool open = false;
    bool known = false;
    if (!look_in_types(bind, chains, self_type.name, &ref, &open, &known)) {
        out->ntargets = target_mark;
        return ty_none();
    }

    uint32_t targets[8];
    uint32_t target_count = 0;
    for (uint32_t idx = 0; idx < ref.count && target_count < 8; idx++) {
        if (out->targets[ref.first + idx] != MSF_SEMA_OUTSIDE) {
            targets[target_count++] = out->targets[ref.first + idx];
        }
    }
    out->ntargets = target_mark;

    for (uint32_t idx = 0; idx < target_count; idx++) {
        uint32_t target = targets[idx];
        MsfSemaTy default_ty = ty_none();
        if (!msf_sema_is_place(target)) {
            if (!out->decls[target].parameter) {
                continue;
            }
            for (size_t def_idx = 0; def_idx < out->nassoc_defaults; def_idx++) {
                if (out->assoc_defaults[def_idx].decl == target) {
                    default_ty = out->assoc_defaults[def_idx].type;
                    break;
                }
            }
        } else {
            const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
            if (place->from != FROM_MEMBER) {
                continue;
            }
            const MsfModule *module = bind->universe[place->module];
            const ModuleDecl *mod_decl = module_decl_at(module, place->from, place->index);
            if (!mod_decl->parameter || mod_decl->written_ty == 0) {
                continue;
            }
            default_ty = module_decl_written(module, mod_decl);
            if (!import_ty(bind, module, &default_ty, 0)) {
                return ty_none();
            }
        }

        if (default_ty.kind == MSF_SEMA_TY_NONE) {
            continue;
        }
        Substitution sub = {0};
        if (!substitution_push(&sub, self_name(bind), self_type, &bind->out->out_of_memory)) {
            return ty_none();
        }
        MsfSemaTy instantiated = put_arguments(bind, &sub, default_ty, 0);
        substitution_free(&sub);
        if (instantiated.kind != MSF_SEMA_TY_NONE) {
            return instantiated;
        }
    }
    return ty_none();
}

/* ============================================================================
 * PROTOCOL-EXTENSION CONSTRAINED DEFAULT WITNESS INFERENCE
 * ============================================================================ */

static uint32_t target_protocol_extension_info(
    Bind *bind,
    uint32_t target,
    uint32_t *req_count_out
) {
    *req_count_out = 0;
    if (target == MSF_SEMA_OUTSIDE) {
        return MSF_SEMA_NO_NAME;
    }
    if (!msf_sema_is_place(target)) {
        uint32_t scope = bind->out->decls[target].scope;
        for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
            const MsfSemaType *type = &bind->out->types[type_idx];
            if (type->scope >= 0 && (uint32_t)type->scope == scope) {
                if (!type->extends || !type_is_protocol(bind, type->name)) {
                    return MSF_SEMA_NO_NAME;
                }
                uint32_t eq_count = 0;
                for (size_t eq_idx = 0; eq_idx < bind->out->nequates; eq_idx++) {
                    if (bind->out->equates[eq_idx].scope == scope) {
                        eq_count++;
                    }
                }
                *req_count_out = type->nconditions + type->nmember_conditions + eq_count;
                return type->name;
            }
        }
        return MSF_SEMA_NO_NAME;
    }

    const PlaceFrom *place = &bind->place_from.v[msf_sema_place_index(target)];
    if (place->from != FROM_MEMBER) {
        return MSF_SEMA_NO_NAME;
    }
    const MsfModule *module = bind->universe[place->module];
    const ModuleDecl *mod_decl = module_decl_at(module, place->from, place->index);
    if (mod_decl->owner == UINT32_MAX || !module->types.v[mod_decl->owner].extends) {
        return MSF_SEMA_NO_NAME;
    }

    uint32_t owner_name =
        msf_names_add_from(bind->names, &module->names, module->types.v[mod_decl->owner].name);
    if (owner_name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return MSF_SEMA_NO_NAME;
    }
    if (!type_is_protocol(bind, owner_name)) {
        return MSF_SEMA_NO_NAME;
    }

    const ModuleType *owner_type = &module->types.v[mod_decl->owner];
    *req_count_out =
        owner_type->nconditions + owner_type->nmember_conditions + owner_type->nequates;
    return owner_name;
}

static uint32_t most_specialized_ext_default(
    Bind *bind,
    const uint32_t *targets,
    const uint32_t *owners,
    const uint32_t *reqs,
    uint32_t count
) {
    if (count == 1) {
        return targets[0];
    }
    uint32_t best = 0;
    for (uint32_t idx = 1; idx < count; idx++) {
        if (compare_protocol_defaults(bind, owners[idx], reqs[idx], owners[best], reqs[best]) < 0) {
            best = idx;
        }
    }
    for (uint32_t idx = 0; idx < count; idx++) {
        if (idx != best &&
            compare_protocol_defaults(bind, owners[best], reqs[best], owners[idx], reqs[idx]) >= 0) {
            return UINT32_MAX;
        }
    }
    return targets[best];
}

MsfSemaTy witness_inferred_default(
    Bind *bind,
    const Chains *chains,
    MsfSemaTy self_type,
    uint32_t assoc_name
) {
    bool enabled = false;
    for (uint8_t idx = 0; idx < bind->rules->nwitness_by; idx++) {
        if (bind->rules->witness_by[idx] == MSF_SEMA_WITNESS_INFERRED) {
            enabled = true;
        }
    }
    if (!enabled || bind->inferring >= 3 || self_type.kind != MSF_SEMA_TY_NOMINAL ||
        self_type.calls || !declared_once(bind, self_type.name)) {
        return ty_none();
    }

    AssocUse uses[16];
    bind->inferring++;
    uint32_t use_count = assoc_uses(bind, chains, self_type.name, assoc_name, uses, 16);
    MsfSemaResult *out = bind->out;
    MsfSemaTy found = ty_none();

    for (uint32_t idx = 0;
         idx < use_count && found.kind == MSF_SEMA_TY_NONE && !out->out_of_memory;
         idx++) {
        if (!uses[idx].pool || uses[idx].assoc || uses[idx].labeled == MSF_SEMA_NO_NAME) {
            continue;
        }
        uint32_t req_name = assoc_use_find_name(bind, &uses[idx]);
        if (req_name == UINT32_MAX) {
            continue;
        }

        size_t target_mark = out->ntargets;
        MsfSemaRef ref = {
            .name = req_name,
            .first = (uint32_t)target_mark,
            .leaf = UINT32_MAX,
        };
        bool open = false;
        bool known = false;
        bool has_own = false;
        uint32_t defs[8];
        uint32_t owners[8];
        uint32_t reqs[8];
        uint32_t def_count = 0;

        if (look_in_types(bind, chains, self_type.name, &ref, &open, &known) && !open) {
            for (uint32_t hit = 0; hit < ref.count && !out->out_of_memory; hit++) {
                uint32_t target = out->targets[ref.first + hit];
                if (target == MSF_SEMA_OUTSIDE ||
                    target_labels_name(bind, target) != uses[idx].labeled) {
                    continue;
                }
                if (target_owned_by(bind, target, self_type.name)) {
                    has_own = true;
                    break;
                }
                uint32_t req_count = 0;
                uint32_t owner = target_protocol_extension_info(bind, target, &req_count);
                if (owner != MSF_SEMA_NO_NAME) {
                    if (def_count < 8) {
                        defs[def_count] = target;
                        owners[def_count] = owner;
                        reqs[def_count] = req_count;
                    }
                    def_count++;
                }
            }
        }
        out->ntargets = target_mark;
        if (has_own || !def_count || def_count > 8 || out->out_of_memory) {
            continue;
        }

        uint32_t chosen = most_specialized_ext_default(bind, defs, owners, reqs, def_count);
        if (chosen == UINT32_MAX) {
            continue;
        }

        MsfSemaTy witness_ty = ty_none();
        if (uses[idx].param >= 0) {
            ParamBuf params = {0};
            bool has_sig = target_signature(bind, chosen, &params) &&
                           (uint32_t)uses[idx].param < params.count;
            MsfSemaParam param =
                has_sig ? param_buf_cdata(&params)[uses[idx].param] : (MsfSemaParam){0};
            param_buf_free(&params);
            if (!has_sig) {
                continue;
            }
            witness_ty = param.type;
            if (param.flags & MSF_SEMA_PARAM_COLLECTED) {
                witness_ty.guess = false;
            }
            if (witness_ty.guess || witness_ty.kind == MSF_SEMA_TY_OPTIONAL) {
                continue;
            }
        } else {
            MsfSemaTy raw_witness_ty = ty_of_target(bind, chains, chosen, 1);
            uint32_t witness_opt = 0;
            witness_ty =
                msf_sema_ty_peel_optionals(out->tyargs, raw_witness_ty, &witness_opt, NULL);
            if (raw_witness_ty.guess || raw_witness_ty.calls != uses[idx].calls ||
                witness_opt != uses[idx].opt) {
                continue;
            }
            witness_ty.calls = false;
        }

        if (witness_ty.kind == MSF_SEMA_TY_DEPENDENT_MEMBER && witness_ty.nargs == 1) {
            MsfSemaTy base = out->tyargs[witness_ty.args];
            if ((base.kind == MSF_SEMA_TY_GENERIC_PARAM || base.kind == MSF_SEMA_TY_DYNAMIC_SELF) &&
                base.name == self_name(bind)) {
                if (witness_ty.name == assoc_name) {
                    continue;
                }
                if (type_has_param(bind, self_type.name, witness_ty.name) ||
                    witnessable(bind, chains, self_type.name, witness_ty.name)) {
                    found = ty_generic_param(witness_ty.name, MSF_SEMA_NO_NAME);
                }
                continue;
            }
        }

        if ((witness_ty.kind == MSF_SEMA_TY_NOMINAL ||
             witness_ty.kind == MSF_SEMA_TY_GENERIC_PARAM) &&
            !witness_ty.nargs) {
            if (witness_ty.name == self_name(bind)) {
                found = self_type;
                continue;
            }
            if (witness_ty.name == assoc_name) {
                continue;
            }
            if (type_has_param(bind, self_type.name, witness_ty.name) ||
                witnessable(bind, chains, self_type.name, witness_ty.name)) {
                found = ty_generic_param(witness_ty.name, MSF_SEMA_NO_NAME);
            } else if (witness_ty.kind == MSF_SEMA_TY_NOMINAL) {
                found = witness_ty;
            }
            continue;
        }

        Substitution sub = {0};
        if (!substitution_push(&sub, self_name(bind), self_type, &out->out_of_memory)) {
            continue;
        }
        MsfSemaTy instantiated = put_arguments(bind, &sub, witness_ty, 0);
        substitution_free(&sub);
        if (instantiated.kind != MSF_SEMA_TY_NONE) {
            found = instantiated;
        }
    }

    bind->inferring--;
    return found;
}
