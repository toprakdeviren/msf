/*
 * witnesses.c
 *
 * Protocol requirement-vs-witness matching (`facts_witness_record`, `requirement_witness`,
 * `facts_check_requirement`) and protocol-extension default specialization ranking
 * (`compare_protocol_defaults`).
 *
 * Core question: which declaration witnesses a single protocol requirement, and when do label
 * or plain-type mismatches produce a requirement diagnostic?
 *
 * Conformance decision materialization (`MsfSemaConformance`, `MsfSemaAssocBinding`),
 * cross-conformance binding sharing, and type-argument bound checking live in
 * `facts/conformance_records.c`. Associated-type inference during type resolution lives in
 * `types/witness.c`, and structural/synthesized conformance queries live in `facts/conforms.c`.
 */

#include "internal.h"


static void report_witness_diag(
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
 * PLAIN-TYPE AND SIGNATURE COMPATIBILITY BETWEEN REQUIREMENT AND WITNESS
 * ============================================================================ */

/*
 * Returns true when `text` names a concrete non-protocol top-level nominal type that has no
 * typealias of the same name anywhere in the active module universe. Two distinct plain types
 * cannot unify through associated-type inference (`Bool` vs `String`).
 */
bool facts_is_plain_type(Bind *bind, const uint8_t *text, uint32_t length) {
    if (requirement_self(bind, text, length)) {
        return false;
    }

    bool is_qualified = memchr(text, '.', length) != NULL;
    bool is_declared = false;

    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t in_table = msf_names_find(&module->names, text, length);
        if (in_table == UINT32_MAX) {
            continue;
        }
        if (chain(&module->aliases_by_name, in_table) >= 0) {
            return false;
        }

        for (int32_t idx = chain(&module->types_by_name, in_table);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (mod_type->extends) {
                continue;
            }
            if ((!is_qualified && mod_type->nested) ||
                mod_type->kind == MSF_SEMA_NO_NAME ||
                is_protocol_kind(bind, module, mod_type->kind)) {
                return false;
            }
            is_declared = true;
        }
    }

    return is_declared;
}

static bool is_protocol_member_named(
    const Protocol *protocol,
    const uint8_t *text,
    uint32_t length
) {
    const MsfModule *module = protocol->module;
    for (uint32_t idx = 0; idx < protocol->type->nmembers; idx++) {
        uint32_t member_len = 0;
        const uint8_t *member_text = msf_names_text(
            &module->names,
            module->members.v[protocol->type->members + idx].name,
            &member_len
        );
        if (same_bytes(member_text, member_len, text, length)) {
            return true;
        }
    }
    return false;
}

/*
 * Resolves the concrete nominal type bound to `associated` on `type_name` via witness inference
 * (`Index` -> `Int` on a collection whose `startIndex` is `Int`), returning `MSF_SEMA_NO_NAME`
 * when unknown.
 */
static uint32_t bound_associated_type(
    Bind *bind,
    const Protocol *protocol,
    uint32_t type_name,
    uint32_t associated
) {
    if (bind->decl_chains == NULL || type_name == MSF_SEMA_NO_NAME) {
        return MSF_SEMA_NO_NAME;
    }

    uint32_t local_name = msf_names_add_from(bind->names, &protocol->module->names, associated);
    if (local_name == UINT32_MAX) {
        return MSF_SEMA_NO_NAME;
    }

    MsfSemaTy bound = witness_alias(
        bind,
        bind->decl_chains,
        ty_nominal(type_name),
        ty_nominal(local_name)
    );
    return bound.kind == MSF_SEMA_TY_NOMINAL && bound.name != local_name
        ? bound.name
        : MSF_SEMA_NO_NAME;
}

/*
 * Returns true when a requirement type (in `protocol->module`) and a candidate witness type (in
 * `witness_module`) are provably incompatible concrete plain types.
 */
static bool plain_types_differ(
    Bind *bind,
    const Protocol *protocol,
    uint32_t type_name,
    const MsfSemaTy *raw_req,
    const MsfModule *witness_module,
    const MsfSemaTy *raw_wit
) {
    uint32_t req_opt = 0;
    uint32_t wit_opt = 0;
    MsfSemaTy req_peeled = msf_sema_ty_peel_optionals(
        protocol->module->tyargs.v,
        *raw_req,
        &req_opt,
        NULL
    );
    MsfSemaTy wit_peeled = msf_sema_ty_peel_optionals(
        witness_module->tyargs.v,
        *raw_wit,
        &wit_opt,
        NULL
    );
    if (req_opt != wit_opt) {
        return false;
    }

    const MsfSemaTy *req = &req_peeled;
    const MsfSemaTy *wit = &wit_peeled;
    bool req_is_assoc_param =
        (req->kind == MSF_SEMA_TY_GENERIC_PARAM && req->nargs == 0 && !req->protocol_self) ||
        (msf_sema_ty_is_dependent_member(*req) &&
         protocol->module->tyargs.v[req->args].kind == MSF_SEMA_TY_GENERIC_PARAM &&
         protocol->module->tyargs.v[req->args].protocol_self);

    if (req_is_assoc_param && wit->kind == MSF_SEMA_TY_NOMINAL) {
        uint32_t bound = bound_associated_type(bind, protocol, type_name, req->name);
        if (bound == MSF_SEMA_NO_NAME) {
            return false;
        }
        uint32_t req_len = 0;
        uint32_t wit_len = 0;
        const uint8_t *req_text = msf_names_text(bind->names, bound, &req_len);
        const uint8_t *wit_text = msf_names_text(&witness_module->names, wit->name, &wit_len);
        return !same_bytes(req_text, req_len, wit_text, wit_len) &&
               facts_is_plain_type(bind, req_text, req_len) &&
               facts_is_plain_type(bind, wit_text, wit_len);
    }

    bool req_is_fn = msf_sema_ty_is_function(*req);
    bool wit_is_fn = msf_sema_ty_is_function(*wit);
    if (req_is_fn != wit_is_fn &&
        ((req_is_fn && wit->kind == MSF_SEMA_TY_NOMINAL) ||
         (wit_is_fn && req->kind == MSF_SEMA_TY_NOMINAL))) {
        const MsfSemaTy *nominal_side = req_is_fn ? wit : req;
        const MsfModule *nominal_mod = req_is_fn ? witness_module : protocol->module;
        uint32_t text_len = 0;
        const uint8_t *text = msf_names_text(&nominal_mod->names, nominal_side->name, &text_len);
        return !nominal_side->outer &&
               !is_protocol_member_named(protocol, text, text_len) &&
               facts_is_plain_type(bind, text, text_len);
    }

    if (msf_sema_ty_is_metatype(*req) && msf_sema_ty_is_metatype(*wit)) {
        MsfSemaTy req_inner = msf_sema_ty_inner(protocol->module->tyargs.v, *req);
        MsfSemaTy wit_inner = msf_sema_ty_inner(witness_module->tyargs.v, *wit);
        return plain_types_differ(
            bind,
            protocol,
            type_name,
            &req_inner,
            witness_module,
            &wit_inner
        );
    }

    if (req->kind != MSF_SEMA_TY_NOMINAL || wit->kind != MSF_SEMA_TY_NOMINAL) {
        return false;
    }

    uint32_t req_len = 0;
    uint32_t wit_len = 0;
    const uint8_t *req_text = msf_names_text(&protocol->module->names, req->name, &req_len);
    const uint8_t *wit_text = msf_names_text(&witness_module->names, wit->name, &wit_len);
    if (same_bytes(req_text, req_len, wit_text, wit_len)) {
        return false;
    }

    if (is_protocol_member_named(protocol, req_text, req_len)) {
        uint32_t bound = req->nargs != 0
            ? MSF_SEMA_NO_NAME
            : bound_associated_type(bind, protocol, type_name, req->name);
        if (bound == MSF_SEMA_NO_NAME) {
            return false;
        }
        req_text = msf_names_text(bind->names, bound, &req_len);
        if (same_bytes(req_text, req_len, wit_text, wit_len)) {
            return false;
        }
    }

    return facts_is_plain_type(bind, req_text, req_len) &&
           facts_is_plain_type(bind, wit_text, wit_len);
}

static bool results_differ(
    Bind *bind,
    const Protocol *protocol,
    uint32_t type_name,
    const ModuleDecl *requirement,
    const MsfModule *witness_module,
    const ModuleDecl *witness
) {
    const MsfSemaTy *req_ty = &requirement->type;
    const MsfSemaTy *wit_ty = &witness->type;
    return req_ty->calls == wit_ty->calls &&
           ty_is_resolved(*req_ty) &&
           ty_is_resolved(*wit_ty) &&
           plain_types_differ(bind, protocol, type_name, req_ty, witness_module, wit_ty);
}

static bool params_differ(
    Bind *bind,
    const Protocol *protocol,
    uint32_t type_name,
    const ModuleDecl *requirement,
    const MsfModule *witness_module,
    const ModuleDecl *witness
) {
    if (requirement->sig == MSF_SEMA_NO_NAME ||
        witness->sig == MSF_SEMA_NO_NAME ||
        requirement->nsig != witness->nsig) {
        return false;
    }

    for (uint32_t idx = 0; idx < requirement->nsig; idx++) {
        const MsfSemaTy *req_param = &protocol->module->sigs.v[requirement->sig + idx].type;
        const MsfSemaTy *wit_param = &witness_module->sigs.v[witness->sig + idx].type;
        if (plain_types_differ(bind, protocol, type_name, req_param, witness_module, wit_param)) {
            return true;
        }
    }
    return false;
}

static bool same_param_labels(
    const MsfModule *first_mod,
    const ModuleDecl *first_decl,
    const MsfModule *second_mod,
    const ModuleDecl *second_decl
) {
    if (first_decl->nsig != second_decl->nsig) {
        return false;
    }

    for (uint32_t idx = 0; idx < first_decl->nsig; idx++) {
        uint32_t first_lbl = first_mod->sigs.v[first_decl->sig + idx].label;
        uint32_t second_lbl = second_mod->sigs.v[second_decl->sig + idx].label;
        if ((first_lbl == MSF_SEMA_NO_NAME) != (second_lbl == MSF_SEMA_NO_NAME)) {
            return false;
        }
        if (first_lbl == MSF_SEMA_NO_NAME) {
            continue;
        }

        uint32_t first_len = 0;
        uint32_t second_len = 0;
        const uint8_t *first_text = msf_names_text(&first_mod->names, first_lbl, &first_len);
        const uint8_t *second_text = msf_names_text(&second_mod->names, second_lbl, &second_len);
        if (!same_bytes(first_text, first_len, second_text, second_len)) {
            return false;
        }
    }
    return true;
}

static bool witness_meets_requirement(
    const Conformance *conformance,
    const ModuleDecl *requirement,
    const MsfModule *witness_module,
    const ModuleDecl *witness,
    bool is_op
) {
    Bind *bind = conformance->bind;
    if (requirement->sig == MSF_SEMA_NO_NAME && witness->sig == MSF_SEMA_NO_NAME) {
        return !results_differ(
            bind,
            &conformance->protocol,
            conformance->type_name,
            requirement,
            witness_module,
            witness
        );
    }

    /* Properties are only satisfied by properties, and functions by functions. */
    if ((requirement->sig == MSF_SEMA_NO_NAME) != (witness->sig == MSF_SEMA_NO_NAME)) {
        return false;
    }

    /* A non-generic overload cannot satisfy a generic protocol requirement. */
    if (requirement->nparams != 0 && witness->nparams == 0) {
        return false;
    }

    return (is_op || same_param_labels(
                         conformance->protocol.module,
                         requirement,
                         witness_module,
                         witness
                     )) &&
           !results_differ(
               bind,
               &conformance->protocol,
               conformance->type_name,
               requirement,
               witness_module,
               witness
           ) &&
           !params_differ(
               bind,
               &conformance->protocol,
               conformance->type_name,
               requirement,
               witness_module,
               witness
           );
}


/* ============================================================================
 * WITNESS SEARCH AND DEFAULT SPECIALIZATION RANKING
 * ============================================================================ */

typedef struct {
    uint8_t status;
    Witness first;
    uint32_t meeting;
    uint32_t n;
    bool open;
    Witness found[MAX_WITNESSES];
} WitnessFound;

bool facts_of_protocol_extension(Bind *bind, const MsfModule *module, uint32_t member_index) {
    uint32_t owner = module->members.v[member_index].owner;
    if (owner == UINT32_MAX || !module->types.v[owner].extends) {
        return false;
    }
    uint32_t owner_name = msf_names_add_from(
        bind->names,
        &module->names,
        module->types.v[owner].name
    );
    return owner_name != UINT32_MAX && type_is_protocol(bind, owner_name);
}

static bool ranks_by_measure(const Bind *bind, uint8_t measure) {
    for (uint32_t idx = 0; idx < bind->rules->nrank_by; idx++) {
        if (bind->rules->rank_by[idx] == measure) {
            return true;
        }
    }
    return false;
}

static uint32_t declared_extension_requirements(const MsfModule *module, const ModuleDecl *member) {
    if (member->owner == UINT32_MAX) {
        return 0;
    }
    const ModuleType *owner = &module->types.v[member->owner];
    return owner->nconditions + owner->nmember_conditions + owner->nequates;
}

/*
 * Compares specialization of two protocol-extension default members (also used by `solve/choose.c`):
 * returns `< 0` when `(proto1, reqs1)` is strictly more specialized than `(proto2, reqs2)`,
 * `> 0` when the second is more specialized, and `0` when incomparable or tied.
 */
int compare_protocol_defaults(
    Bind *bind,
    uint32_t proto1,
    uint32_t reqs1,
    uint32_t proto2,
    uint32_t reqs2
) {
    if (proto1 == UINT32_MAX ||
        proto2 == UINT32_MAX ||
        proto1 == MSF_SEMA_NO_NAME ||
        proto2 == MSF_SEMA_NO_NAME) {
        return 0;
    }

    if (proto1 != proto2) {
        bool open = false;
        bool first_refines = type_reaches_name(bind, proto1, proto2, &open) && !open;
        bool second_refines = type_reaches_name(bind, proto2, proto1, &open) && !open;
        if (first_refines == second_refines) {
            return 0;
        }
        return first_refines ? -1 : 1;
    }

    if (reqs1 == reqs2) {
        return 0;
    }
    return reqs1 > reqs2 ? -1 : 1;
}

static int compare_default_witnesses(Bind *bind, const Witness *one, const Witness *other) {
    const MsfModule *mod1 = bind->universe[one->module];
    const MsfModule *mod2 = bind->universe[other->module];
    const ModuleDecl *decl1 = &mod1->members.v[one->index];
    const ModuleDecl *decl2 = &mod2->members.v[other->index];
    uint32_t proto1 = msf_names_add_from(
        bind->names,
        &mod1->names,
        mod1->types.v[decl1->owner].name
    );
    uint32_t proto2 = msf_names_add_from(
        bind->names,
        &mod2->names,
        mod2->types.v[decl2->owner].name
    );
    return compare_protocol_defaults(
        bind,
        proto1,
        declared_extension_requirements(mod1, decl1),
        proto2,
        declared_extension_requirements(mod2, decl2)
    );
}

static void select_most_specialized_default(
    Conformance *conformance,
    const ModuleDecl *requirement,
    bool is_op,
    WitnessFound *out_found
) {
    Bind *bind = conformance->bind;
    uint32_t best = UINT32_MAX;

    for (uint32_t idx = 0; idx < out_found->n; idx++) {
        const MsfModule *module = bind->universe[out_found->found[idx].module];
        const ModuleDecl *member = &module->members.v[out_found->found[idx].index];
        if (!witness_meets_requirement(conformance, requirement, module, member, is_op)) {
            continue;
        }
        if (best == UINT32_MAX ||
            compare_default_witnesses(bind, &out_found->found[idx], &out_found->found[best]) < 0) {
            best = idx;
        }
    }

    for (uint32_t idx = 0; best != UINT32_MAX && idx < out_found->n; idx++) {
        if (idx == best) {
            continue;
        }
        const MsfModule *module = bind->universe[out_found->found[idx].module];
        const ModuleDecl *member = &module->members.v[out_found->found[idx].index];
        if (witness_meets_requirement(conformance, requirement, module, member, is_op) &&
            compare_default_witnesses(bind, &out_found->found[best], &out_found->found[idx]) >= 0) {
            return;
        }
    }

    if (best != UINT32_MAX) {
        out_found->first = out_found->found[best];
        out_found->meeting = 1;
    }
}

static bool is_declared_at_top(Bind *bind, uint32_t name) {
    for (size_t decl_idx = 0; decl_idx < bind->out->ndecls; decl_idx++) {
        if (bind->out->decls[decl_idx].name == name && bind->out->decls[decl_idx].scope == 0) {
            return true;
        }
    }
    return bind->nuniverse != 0 &&
           chain_in_module(bind, 0, &bind->universe[0]->top_by_name, name) >= 0;
}

static bool is_requirement_left_unchecked(
    Bind *bind,
    const Conformance *conformance,
    const ModuleDecl *requirement
) {
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    if (requirement->twin ||
        requirement->parameter ||
        (reqs->optional >= 0 && msf_sema_facts_has(requirement->facts, reqs->optional))) {
        return true;
    }
    if (msf_sema_facts_some(requirement->facts, reqs->unchecked)) {
        return !synthesis_blocked_by_member(
            bind,
            conformance->type_name,
            conformance->protocol_name
        );
    }
    return requirement->type.kind == MSF_SEMA_TY_METATYPE ||
           requirement->type.kind == MSF_SEMA_TY_GENERIC_PARAM ||
           requirement->type.kind == MSF_SEMA_TY_DEPENDENT_MEMBER ||
           requirement->type.kind == MSF_SEMA_TY_DYNAMIC_SELF;
}

static void find_witness(
    Conformance *conformance,
    const ModuleDecl *requirement,
    uint32_t req_name,
    bool is_op,
    WitnessFound *out_found
) {
    Bind *bind = conformance->bind;
    out_found->meeting = 0;
    out_found->n = 0;
    out_found->open = false;

    if (is_op && is_declared_at_top(bind, req_name)) {
        out_found->status = MSF_SEMA_WITNESS_OPERATOR;
        return;
    }

    out_found->n = witnesses_of(
        bind,
        conformance->type_name,
        req_name,
        out_found->found,
        MAX_WITNESSES,
        &out_found->open
    );

    uint32_t own_count = 0;
    uint32_t plain_count = 0;
    uint32_t unconstrained_count = 0;
    Witness first_own = { 0 };
    Witness first_plain = { 0 };
    Witness first_unconstrained = { 0 };

    for (uint32_t idx = 0; idx < out_found->n; idx++) {
        const MsfModule *module = bind->universe[out_found->found[idx].module];
        const ModuleDecl *member = &module->members.v[out_found->found[idx].index];
        if (!witness_meets_requirement(conformance, requirement, module, member, is_op)) {
            continue;
        }

        if (out_found->meeting++ == 0) {
            out_found->first = out_found->found[idx];
        }
        if (!facts_of_protocol_extension(bind, module, out_found->found[idx].index) &&
            own_count++ == 0) {
            first_own = out_found->found[idx];
        }
        if (member->nparams == 0 && plain_count++ == 0) {
            first_plain = out_found->found[idx];
        }
        if (requirement->nparams != 0 &&
            member->nparams == requirement->nparams &&
            member->nequates <= requirement->nequates &&
            unconstrained_count++ == 0) {
            first_unconstrained = out_found->found[idx];
        }
    }

    if (own_count == 0 &&
        synthesized(bind, conformance->type_name, conformance->protocol_name, req_name)) {
        out_found->meeting = 0;
        out_found->status = MSF_SEMA_WITNESS_SYNTHESIZED;
        return;
    }

    if (out_found->meeting > 1 &&
        plain_count == 1 &&
        requirement->nparams == 0 &&
        ranks_by_measure(bind, MSF_SEMA_BY_PLAIN)) {
        out_found->first = first_plain;
        out_found->meeting = 1;
        own_count = !facts_of_protocol_extension(
            bind,
            bind->universe[first_plain.module],
            first_plain.index
        );
    }

    if (out_found->meeting > 1 && requirement->nparams != 0 && unconstrained_count == 1) {
        out_found->first = first_unconstrained;
        out_found->meeting = 1;
        own_count = !facts_of_protocol_extension(
            bind,
            bind->universe[first_unconstrained.module],
            first_unconstrained.index
        );
    }

    if (out_found->meeting > 1 &&
        own_count == 1 &&
        ranks_by_measure(bind, MSF_SEMA_BY_SPECIALIZED)) {
        out_found->first = first_own;
        out_found->meeting = 1;
    }

    if (out_found->meeting > 1 &&
        own_count == 0 &&
        ranks_by_measure(bind, MSF_SEMA_BY_SPECIALIZED)) {
        select_most_specialized_default(conformance, requirement, is_op, out_found);
    }

    if (out_found->meeting == 1) {
        out_found->status = MSF_SEMA_WITNESS_FOUND;
    } else if (out_found->meeting != 0) {
        out_found->status = MSF_SEMA_WITNESS_SEVERAL;
    } else if (out_found->open) {
        out_found->status = MSF_SEMA_WITNESS_OPEN;
    } else {
        out_found->status = MSF_SEMA_WITNESS_NONE;
    }
}


/* ============================================================================
 * REQUIREMENT CHECKING AND WITNESS HANDLES
 * ============================================================================ */

uint32_t facts_requirement_name(Conformance *conformance, const ModuleDecl *requirement) {
    uint32_t name = msf_names_add_from(
        conformance->bind->names,
        &conformance->protocol.module->names,
        requirement->name
    );
    if (name == UINT32_MAX) {
        conformance->bind->out->out_of_memory = true;
    }
    return name;
}

static int32_t find_single_label_mismatch_here(
    Bind *bind,
    uint32_t type_name,
    uint32_t name,
    const ModuleDecl *requirement
) {
    const MsfSemaResult *out = bind->out;
    int32_t single_decl = -1;

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        const MsfDecl *decl = &out->decls[decl_idx];
        if (decl->name != name ||
            decl->sig == MSF_SEMA_NO_NAME ||
            decl->nsig != requirement->nsig ||
            decl->implicit) {
            continue;
        }
        int32_t owner_type = bind->scope_kept.v[decl->scope].type_of;
        if (owner_type < 0 || out->types[owner_type].name != type_name) {
            continue;
        }
        if (single_decl >= 0) {
            return -1;
        }
        single_decl = (int32_t)decl_idx;
    }
    return single_decl;
}

static bool labels_matched_among_candidates(
    const Conformance *conformance,
    const ModuleDecl *requirement,
    const Witness *candidates,
    uint32_t candidate_count,
    const MsfDecl *decl
) {
    const Bind *bind = conformance->bind;
    for (uint32_t idx = 0; idx < candidate_count; idx++) {
        if (candidates[idx].module == 0 &&
            bind->universe[0]->members.v[candidates[idx].index].nsig == decl->nsig &&
            same_param_labels(
                conformance->protocol.module,
                requirement,
                bind->universe[0],
                &bind->universe[0]->members.v[candidates[idx].index]
            )) {
            return true;
        }
    }
    return false;
}

void facts_check_requirement(Conformance *conformance, const ModuleDecl *requirement) {
    Bind *bind = conformance->bind;
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    if (is_requirement_left_unchecked(bind, conformance, requirement)) {
        return;
    }

    uint32_t req_name = facts_requirement_name(conformance, requirement);
    if (req_name == UINT32_MAX) {
        return;
    }

    bool is_op = reqs->operator_name >= 0 &&
                 msf_sema_facts_has(requirement->facts, reqs->operator_name);
    WitnessFound found;
    find_witness(conformance, requirement, req_name, is_op, &found);
    if (found.status != MSF_SEMA_WITNESS_NONE && found.status != MSF_SEMA_WITNESS_OPEN) {
        return;
    }
    if (found.open) {
        conformance->open = true;
        return;
    }

    int32_t mismatched_decl = (requirement->sig == MSF_SEMA_NO_NAME || is_op)
        ? -1
        : find_single_label_mismatch_here(bind, conformance->type_name, req_name, requirement);
    if (mismatched_decl < 0 ||
        labels_matched_among_candidates(
            conformance,
            requirement,
            found.found,
            found.n,
            &bind->out->decls[mismatched_decl]
        )) {
        if (!conformance->unmet) {
            conformance->unmet_operator = is_op;
        }
        conformance->unmet = true;
        return;
    }

    const MsfDecl *decl = &bind->out->decls[mismatched_decl];
    report_witness_diag(
        bind,
        reqs->labels_differ,
        decl->token,
        name_with_labels(bind, decl),
        conformance->protocol_name,
        module_labels_name(bind, conformance->protocol.module, requirement)
    );
}

MsfDeclId member_handle(const Bind *bind, uint32_t module_index, uint32_t index) {
    if (module_index == 0 &&
        bind->module == NULL &&
        bind->own_types != UINT32_MAX &&
        index - bind->own_members < bind->nown_members) {
        return (MsfDeclId) {
            .file = bind->file,
            .index = bind->own_decl[index - bind->own_members],
            .where = MSF_DECL_FILE,
        };
    }
    return (MsfDeclId) {
        .module = bind->universe[module_index],
        .index = index,
        .where = MSF_DECL_MEMBER,
    };
}

MsfSemaWitness facts_witness_record(
    Conformance *conformance,
    uint32_t member_index,
    const ModuleDecl *requirement,
    uint32_t req_name,
    Witness *first_out,
    bool *met_out
) {
    Bind *bind = conformance->bind;
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    MsfSemaWitness record = {
        .requirement = conformance->protocol.module == bind->universe[0]
            ? member_handle(bind, 0, member_index)
            : (MsfDeclId) {
                .module = conformance->protocol.module,
                .index = member_index,
                .where = MSF_DECL_MEMBER,
            },
    };

    bool is_op = reqs->operator_name >= 0 &&
                 msf_sema_facts_has(requirement->facts, reqs->operator_name);
    WitnessFound found;
    find_witness(conformance, requirement, req_name, is_op, &found);
    record.status = found.status;
    if (is_requirement_left_unchecked(bind, conformance, requirement) &&
        (found.status == MSF_SEMA_WITNESS_NONE || requirement->twin)) {
        record.status = MSF_SEMA_WITNESS_UNCHECKED;
    }

    *met_out = found.meeting > 0 && record.status != MSF_SEMA_WITNESS_UNCHECKED;
    if (*met_out) {
        *first_out = found.first;
        record.witness = member_handle(bind, found.first.module, found.first.index);
        record.from_protocol_extension = facts_of_protocol_extension(
            bind,
            bind->universe[found.first.module],
            found.first.index
        );
    }
    return record;
}

MsfSemaWitness requirement_witness(
    Bind *bind,
    uint32_t type_name,
    uint32_t module_index,
    uint32_t index
) {
    const MsfModule *module = bind->universe[module_index];
    const ModuleDecl *requirement = &module->members.v[index];
    MsfSemaWitness open_record = {
        .requirement = member_handle(bind, module_index, index),
        .status = MSF_SEMA_WITNESS_OPEN,
    };
    if (requirement->owner == UINT32_MAX) {
        return open_record;
    }

    Conformance conformance = { .bind = bind, .type_name = type_name };
    conformance.protocol_name = msf_names_add_from(
        bind->names,
        &module->names,
        module->types.v[requirement->owner].name
    );
    if (conformance.protocol_name == UINT32_MAX ||
        !protocol_named(bind, conformance.protocol_name, &conformance.protocol) ||
        conformance.protocol.module != module ||
        conformance.protocol.type != &module->types.v[requirement->owner]) {
        return open_record;
    }

    uint32_t req_name = facts_requirement_name(&conformance, requirement);
    if (req_name == UINT32_MAX) {
        return open_record;
    }

    Witness first_witness;
    bool is_met = false;
    MsfSemaWitness record = facts_witness_record(
        &conformance,
        index,
        requirement,
        req_name,
        &first_witness,
        &is_met
    );
    record.requirement = open_record.requirement;
    return record;
}
