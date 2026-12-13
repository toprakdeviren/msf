/*
 * overrides.c
 *
 * Class member override verification (`check_member_overrides`) and `MsfSemaResult.overrides`
 * decision recording (`record_overrides`) across file-local and imported superclass chains.
 */

#include "internal.h"


enum {
    MAX_OVERRIDE_DEPTH = 8
};

typedef struct {
    MsfSemaFacts facts;
    uint32_t name;
    bool implicit;
    bool has_signature;
    ParamBuf params;
    MsfSemaTy type;
} OverrideMember;

static void override_member_free(OverrideMember *member) {
    param_buf_free(&member->params);
}


/* ============================================================================
 * MEMBER NORMALIZATION AND SIGNATURE COMPARISON
 * ============================================================================ */

static bool load_file_member(Bind *bind, const MsfDecl *decl, OverrideMember *out_member) {
    *out_member = (OverrideMember) {
        .facts = decl->facts,
        .name = decl->name,
        .implicit = decl->implicit,
        .has_signature = decl->sig != MSF_SEMA_NO_NAME,
        .type = nested_in_scope(bind, decl->scope, decl->type),
    };
    if (!out_member->has_signature) {
        return true;
    }
    if (!param_buf_reserve(&out_member->params, decl->nsig, &bind->out->out_of_memory)) {
        return false;
    }

    MsfSemaParam *params = param_buf_data(&out_member->params);
    for (uint32_t idx = 0; idx < decl->nsig; idx++) {
        params[idx] = bind->out->sigs[decl->sig + idx];
        params[idx].type = nested_in_scope(bind, decl->scope, params[idx].type);
    }
    out_member->params.count = decl->nsig;
    return true;
}

static bool load_module_member(
    Bind *bind,
    size_t module_index,
    const MsfModule *module,
    const ModuleDecl *mod_decl,
    OverrideMember *out_member
) {
    *out_member = (OverrideMember) {
        .facts = module_decl_facts(bind, module_index, mod_decl),
        .implicit = mod_decl->twin,
        .has_signature = mod_decl->sig != MSF_SEMA_NO_NAME,
        .type = mod_decl->type,
    };
    out_member->name = msf_names_add_from(bind->names, &module->names, mod_decl->name);
    if (out_member->name == UINT32_MAX ||
        (out_member->has_signature &&
         !module_signature(bind, module, mod_decl, &out_member->params))) {
        override_member_free(out_member);
        return false;
    }
    if (out_member->type.kind != MSF_SEMA_TY_NONE &&
        !import_ty(bind, module, &out_member->type, 0)) {
        override_member_free(out_member);
        return false;
    }
    return true;
}

static bool same_member_ty(Bind *bind, MsfSemaTy one, MsfSemaTy other, int depth) {
    if (same_ty(bind, one, other) == SAME_YES) {
        return true;
    }
    if (depth > MAX_OVERRIDE_DEPTH || one.calls || other.calls) {
        return false;
    }
    if (one.kind != other.kind ||
        one.nargs != other.nargs ||
        one.effects != other.effects ||
        one.iuo != other.iuo ||
        one.metatype_kind != other.metatype_kind ||
        one.thrown != other.thrown ||
        one.concurrent != other.concurrent ||
        one.isolated != other.isolated ||
        one.name != other.name ||
        !ty_is_resolved(one)) {
        return false;
    }

    for (uint32_t idx = 0; idx < one.nargs; idx++) {
        if (!same_member_ty(
                bind,
                bind->out->tyargs[one.args + idx],
                bind->out->tyargs[other.args + idx],
                depth + 1
            )) {
            return false;
        }
    }
    return true;
}

static bool same_member_parameters(
    Bind *bind,
    const OverrideMember *own,
    const OverrideMember *inherited
) {
    if (own->has_signature != inherited->has_signature ||
        own->params.count != inherited->params.count) {
        return false;
    }

    const MsfSemaParam *own_params = param_buf_cdata(&own->params);
    const MsfSemaParam *inh_params = param_buf_cdata(&inherited->params);
    for (uint32_t idx = 0; idx < own->params.count; idx++) {
        const MsfSemaParam *one = &own_params[idx];
        const MsfSemaParam *other = &inh_params[idx];
        uint32_t flag_mask = ~MSF_SEMA_PARAM_DEFAULT;
        if (one->label != other->label ||
            (one->flags & flag_mask) != (other->flags & flag_mask) ||
            !same_member_ty(bind, one->type, other->type, 0)) {
            return false;
        }
    }
    return true;
}

static bool same_member_declared_type(
    Bind *bind,
    const OverrideMember *own,
    const OverrideMember *inherited
) {
    MsfSemaTy one = own->type;
    MsfSemaTy other = inherited->type;
    one.calls = false;
    other.calls = false;
    return same_member_ty(bind, one, other, 0);
}

static bool is_covariant_narrowing(
    Bind *bind,
    const MsfSemaOverrides *rule,
    MsfSemaTy own,
    MsfSemaTy inherited
) {
    own.calls = false;
    inherited.calls = false;
    uint32_t own_opt = 0;
    uint32_t inh_opt = 0;
    MsfSemaTy own_base = msf_sema_ty_peel_optionals(bind->out->tyargs, own, &own_opt, NULL);
    MsfSemaTy inh_base = msf_sema_ty_peel_optionals(bind->out->tyargs, inherited, &inh_opt, NULL);
    if (own_opt > inh_opt) {
        return false;
    }
    if (same_ty(bind, own_base, inh_base) == SAME_YES) {
        return true;
    }
    if (own_base.kind != MSF_SEMA_TY_NOMINAL ||
        inh_base.kind != MSF_SEMA_TY_NOMINAL ||
        own_base.nargs != 0 ||
        inh_base.nargs != 0) {
        return false;
    }

    bool local = false;
    uint32_t above = own_base.name;
    for (int depth = 0; depth < MAX_OVERRIDE_DEPTH; depth++) {
        above = superclass_of_kinds(bind, rule->kinds, above, &local);
        if (above == MSF_SEMA_NO_NAME) {
            return false;
        }
        if (above == inh_base.name) {
            return true;
        }
    }
    return false;
}

static bool member_matches_inherited(
    Bind *bind,
    const MsfSemaOverrides *rule,
    const OverrideMember *own,
    const OverrideMember *inherited,
    bool recording
) {
    bool takes_part = msf_sema_facts_has(inherited->facts, rule->overridable) ||
                      (recording && msf_sema_facts_some(inherited->facts, rule->records));
    if (inherited->implicit ||
        inherited->name != own->name ||
        !takes_part ||
        msf_sema_facts_some(inherited->facts, rule->but)) {
        return false;
    }

    bool untyped = recording &&
                   msf_sema_facts_some(own->facts, rule->untyped) &&
                   msf_sema_facts_some(inherited->facts, rule->untyped);
    MsfSemaFacts sym_diff = msf_sema_facts_or(
        msf_sema_facts_and(own->facts, msf_sema_facts_not(inherited->facts)),
        msf_sema_facts_and(inherited->facts, msf_sema_facts_not(own->facts))
    );
    MsfSemaFacts differing = msf_sema_facts_and(sym_diff, rule->agree);
    MsfSemaFacts narrowed_only = msf_sema_facts_and(
        msf_sema_facts_and(own->facts, msf_sema_facts_not(inherited->facts)),
        rule->only
    );
    bool covariant = recording &&
                     msf_sema_facts_some(own->facts, rule->covariant) &&
                     msf_sema_facts_some(inherited->facts, rule->covariant);

    return !msf_sema_facts_any(differing) &&
           !msf_sema_facts_any(narrowed_only) &&
           same_member_parameters(bind, own, inherited) &&
           (untyped ||
            same_member_declared_type(bind, own, inherited) ||
            (covariant && is_covariant_narrowing(bind, rule, own->type, inherited->type)));
}


/* ============================================================================
 * SUPERCLASS CHAIN SEARCH AND GENERIC ARGUMENT SUBSTITUTION
 * ============================================================================ */

static const MsfSemaType *find_file_class_declared(
    Bind *bind,
    const MsfSemaOverrides *rule,
    uint32_t name
) {
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        const MsfSemaType *type = &bind->out->types[type_idx];
        if (type->name == name && !type->extends && type->scope >= 0) {
            return (type->kind != MSF_SEMA_NO_NAME && spelled_name(bind, type->kind, rule->kinds))
                ? type
                : NULL;
        }
    }
    return NULL;
}

static bool project_member_into_scope(
    Bind *bind,
    uint32_t scope,
    const OverrideMember *src,
    OverrideMember *dst
) {
    *dst = (OverrideMember) {
        .facts = src->facts,
        .name = src->name,
        .implicit = src->implicit,
        .has_signature = src->has_signature,
        .type = nested_in_scope(bind, scope, src->type),
    };
    if (!param_buf_copy(&dst->params, &src->params, &bind->out->out_of_memory)) {
        return false;
    }

    MsfSemaParam *params = param_buf_data(&dst->params);
    for (uint32_t idx = 0; idx < dst->params.count; idx++) {
        params[idx].type = nested_in_scope(bind, scope, params[idx].type);
    }
    return true;
}

typedef struct {
    uint32_t decl;
    size_t module_index;
    uint32_t member;
    uint8_t where;
} OverriddenTarget;

static const OverriddenTarget OVERRIDDEN_NONE = {
    UINT32_MAX,
    0,
    UINT32_MAX,
    MSF_DECL_NONE
};

static void substitute_member_arguments(
    Bind *bind,
    const Substitution *arguments,
    OverrideMember *member
) {
    if (substitution_count(arguments) == 0) {
        return;
    }
    MsfSemaParam *params = param_buf_data(&member->params);
    for (uint32_t idx = 0; idx < member->params.count; idx++) {
        params[idx].type = put_arguments(bind, arguments, params[idx].type, 0);
    }
    member->type = put_arguments(bind, arguments, member->type, 0);
}

static void collect_superclass_arguments(
    Bind *bind,
    uint32_t class_name,
    const Substitution *below_sub,
    Substitution *out_sub
) {
    substitution_clear(out_sub);
    uint32_t written_node = superclass_written(bind, class_name);
    if (written_node == UINT32_MAX) {
        return;
    }

    MsfSemaTy super_ty = type_node_ty(bind, bind->decl_chains, written_node, 0);
    substitution_free(out_sub);
    *out_sub = substitution_of(bind, &super_ty);
    MsfSemaTy *args = substitution_args(out_sub);
    for (uint32_t idx = 0; idx < substitution_count(out_sub); idx++) {
        args[idx] = put_arguments(bind, below_sub, args[idx], 0);
    }
}

static int match_module_class_member(
    Bind *bind,
    const MsfSemaOverrides *rule,
    uint32_t class_name,
    const Substitution *arguments,
    const OverrideMember *own,
    bool recording,
    OverriddenTarget *found_out
) {
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        for (int32_t idx = chain_in_module(bind, mod_idx, &module->types_by_name, class_name);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (mod_type->extends) {
                continue;
            }

            uint32_t kind = mod_type->kind == MSF_SEMA_NO_NAME
                ? MSF_SEMA_NO_NAME
                : msf_names_add_from(bind->names, &module->names, mod_type->kind);
            if (kind == MSF_SEMA_NO_NAME ||
                kind == UINT32_MAX ||
                !spelled_name(bind, kind, rule->kinds) ||
                (mod_type->nparams > 0 && substitution_count(arguments) != mod_type->nparams)) {
                return -1;
            }

            uint32_t own_name = in_module(bind, mod_idx, own->name);
            for (uint32_t mem_idx = 0;
                 own_name != UINT32_MAX && mem_idx < mod_type->nmembers;
                 mem_idx++) {
                const ModuleDecl *mod_decl = &module->members.v[mod_type->members + mem_idx];
                OverrideMember inherited;
                if (mod_decl->name != own_name ||
                    !load_module_member(bind, mod_idx, module, mod_decl, &inherited)) {
                    continue;
                }
                substitute_member_arguments(bind, arguments, &inherited);
                bool matched = member_matches_inherited(bind, rule, own, &inherited, recording);
                override_member_free(&inherited);
                if (matched) {
                    *found_out = (OverriddenTarget) {
                        UINT32_MAX,
                        mod_idx,
                        mod_type->members + mem_idx,
                        MSF_DECL_MEMBER,
                    };
                    return 1;
                }
            }
            return 0;
        }
    }
    return -1;
}

static OverriddenTarget find_overridden_member(
    Bind *bind,
    const MsfSemaOverrides *rule,
    const MsfSemaType *class_type,
    const MsfDecl *own_decl,
    bool recording
) {
    OverrideMember own;
    if (!load_file_member(bind, own_decl, &own)) {
        return OVERRIDDEN_NONE;
    }

    bool local = false;
    uint32_t below_name = class_type->name;
    uint32_t super_name = superclass_of_kinds(bind, rule->kinds, below_name, &local);
    int32_t from_scope = class_type->scope;
    Substitution arguments = { 0 };
    OverriddenTarget result = OVERRIDDEN_NONE;

    for (int depth = 0;
         super_name != MSF_SEMA_NO_NAME &&
         super_name != class_type->name &&
         depth < MAX_OVERRIDE_DEPTH;
         depth++) {
        Substitution written = { 0 };
        collect_superclass_arguments(bind, below_name, &arguments, &written);
        substitution_free(&arguments);
        arguments = written;

        const MsfSemaType *above = find_file_class_declared(bind, rule, super_name);
        if (above == NULL && from_scope >= 0) {
            uint32_t path_name = nested_in_scope(
                bind,
                (uint32_t)from_scope,
                ty_nominal(super_name)
            ).name;
            if (path_name != super_name) {
                above = find_file_class_declared(bind, rule, path_name);
                if (above != NULL) {
                    super_name = path_name;
                }
            }
        }

        if (above != NULL &&
            above->nparams > 0 &&
            substitution_count(&arguments) != above->nparams) {
            break;
        }

        bool matched = false;
        if (above != NULL) {
            OverrideMember own_in_super = { 0 };
            if (!project_member_into_scope(bind, (uint32_t)above->scope, &own, &own_in_super)) {
                break;
            }
            for (size_t decl_idx = 0; decl_idx < bind->out->ndecls; decl_idx++) {
                OverrideMember inherited;
                if (bind->out->decls[decl_idx].scope != (uint32_t)above->scope ||
                    !load_file_member(bind, &bind->out->decls[decl_idx], &inherited)) {
                    continue;
                }
                substitute_member_arguments(bind, &arguments, &inherited);
                if (member_matches_inherited(bind, rule, &own, &inherited, recording) ||
                    member_matches_inherited(bind, rule, &own_in_super, &inherited, recording)) {
                    result = (OverriddenTarget) {
                        (uint32_t)decl_idx,
                        0,
                        UINT32_MAX,
                        MSF_DECL_NONE,
                    };
                    matched = true;
                    override_member_free(&inherited);
                    break;
                }
                override_member_free(&inherited);
            }
            override_member_free(&own_in_super);
        }
        if (matched) {
            break;
        }

        bool is_empty_init = recording &&
                             bind->rules->initializers.init >= 0 &&
                             msf_sema_facts_has(own_decl->facts, bind->rules->initializers.init) &&
                             own.has_signature &&
                             own.params.count == 0;
        if (above != NULL && is_empty_init && above->decl != UINT32_MAX) {
            ParamBuf implicit_params = { 0 };
            bool has_empty =
                implicit_init_of(
                    bind,
                    super_name,
                    (int32_t)(above - bind->out->types),
                    &implicit_params
                ) == 1 &&
                implicit_params.count == 0;
            param_buf_free(&implicit_params);
            if (has_empty) {
                result = (OverriddenTarget) { above->decl, 0, UINT32_MAX, MSF_DECL_NONE };
                break;
            }
        }

        OverriddenTarget mod_found = OVERRIDDEN_NONE;
        int mod_match = above == NULL
            ? match_module_class_member(
                  bind,
                  rule,
                  super_name,
                  &arguments,
                  &own,
                  recording,
                  &mod_found
              )
            : 0;
        if (above == NULL && mod_match != 0) {
            result = mod_found.member != UINT32_MAX ? mod_found : OVERRIDDEN_NONE;
            break;
        }

        if (above == NULL && mod_match == 0 && is_empty_init && bind->nuniverse != 0) {
            ParamBuf implicit_params = { 0 };
            bool has_empty = implicit_init(bind, super_name, &implicit_params) == 1 &&
                             implicit_params.count == 0;
            param_buf_free(&implicit_params);
            if (has_empty) {
                const MsfModule *own_mod = bind->universe[0];
                for (int32_t idx = chain_in_module(bind, 0, &own_mod->types_by_name, super_name);
                     idx >= 0;
                     idx = own_mod->types_by_name.next[idx]) {
                    const ModuleType *mod_type = &own_mod->types.v[idx];
                    if (!mod_type->extends && mod_type->decl_where != MSF_DECL_NONE) {
                        result = (OverriddenTarget) {
                            UINT32_MAX,
                            0,
                            mod_type->decl,
                            mod_type->decl_where,
                        };
                        matched = true;
                        break;
                    }
                }
                if (matched) {
                    break;
                }
            }
        }

        below_name = super_name;
        from_scope = above != NULL ? above->scope : -1;
        super_name = superclass_of_kinds(bind, rule->kinds, super_name, &local);
    }

    substitution_free(&arguments);
    override_member_free(&own);
    return result;
}


/* ============================================================================
 * DIAGNOSTIC PASS AND OVERRIDE DECISION RECORDING
 * ============================================================================ */

static void check_class_member_overrides(
    Bind *bind,
    const MsfSemaOverrides *rule,
    const MsfSemaType *class_type
) {
    MsfSemaResult *out = bind->out;
    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        const MsfDecl *own = &out->decls[decl_idx];
        if (own->implicit ||
            own->scope != (uint32_t)class_type->scope ||
            !msf_sema_facts_has(own->facts, rule->overridable) ||
            msf_sema_facts_has(own->facts, rule->override_) ||
            msf_sema_facts_some(own->facts, rule->but)) {
            continue;
        }

        OverriddenTarget found = find_overridden_member(bind, rule, class_type, own, false);
        if (found.decl == UINT32_MAX && found.member == UINT32_MAX) {
            continue;
        }
        PUSH(
            out,
            out->diags,
            out->ndiags,
            out->diags_cap,
            ((MsfSemaDiag) {
                (uint32_t)rule->diag,
                own->token,
                own->name,
                MSF_SEMA_NO_NAME,
                MSF_SEMA_NO_NAME,
            })
        );
    }
}

static bool is_override_rule_class(
    Bind *bind,
    const MsfSemaOverrides *rule,
    const MsfSemaType *type
) {
    return !type->extends &&
           type->scope >= 0 &&
           type->kind != MSF_SEMA_NO_NAME &&
           spelled_name(bind, type->kind, rule->kinds);
}

static void record_class_overrides(
    Bind *bind,
    const MsfSemaOverrides *rule,
    const MsfSemaType *class_type
) {
    MsfSemaResult *out = bind->out;
    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        const MsfDecl *own = &out->decls[decl_idx];
        if (own->implicit ||
            own->scope != (uint32_t)class_type->scope ||
            !msf_sema_facts_some(own->facts, rule->records)) {
            continue;
        }

        OverriddenTarget found = find_overridden_member(bind, rule, class_type, own, true);
        MsfSemaOverride kept = {
            .decl = (uint32_t)decl_idx,
            .overridden = { .where = MSF_DECL_NONE },
        };
        if (found.decl != UINT32_MAX) {
            kept.overridden = msf_sema_file_decl(out, found.decl);
            kept.known = true;
        } else if (found.member != UINT32_MAX) {
            kept.overridden = (MsfDeclId) {
                .module = bind->universe[found.module_index],
                .index = found.member,
                .where = found.where,
            };
            kept.known = true;
        } else if (!msf_sema_facts_has(own->facts, rule->override_)) {
            continue;
        }
        PUSH(out, out->overrides, out->noverrides, out->overrides_cap, kept);
    }
}

static int compare_override_by_decl(const void *lhs, const void *rhs) {
    uint32_t a = ((const MsfSemaOverride *)lhs)->decl;
    uint32_t b = ((const MsfSemaOverride *)rhs)->decl;
    return (a > b) - (a < b);
}

bool record_overrides(Bind *bind) {
    const MsfSemaOverrides *rule = &bind->rules->overrides;
    if (rule->overridable < 0 || !msf_sema_facts_any(rule->records)) {
        return true;
    }
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        if (is_override_rule_class(bind, rule, &bind->out->types[type_idx])) {
            record_class_overrides(bind, rule, &bind->out->types[type_idx]);
        }
    }
    if (bind->out->noverrides > 1) {
        qsort(
            bind->out->overrides,
            bind->out->noverrides,
            sizeof *bind->out->overrides,
            compare_override_by_decl
        );
    }
    return !bind->out->out_of_memory;
}

bool check_member_overrides(Bind *bind) {
    const MsfSemaOverrides *rule = &bind->rules->overrides;
    if (rule->override_ < 0 || rule->overridable < 0 || rule->diag < 0 || !bind->closed) {
        return true;
    }
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        if (is_override_rule_class(bind, rule, &bind->out->types[type_idx])) {
            check_class_member_overrides(bind, rule, &bind->out->types[type_idx]);
        }
    }
    return true;
}
