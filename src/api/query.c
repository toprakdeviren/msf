/* src/api/query.c — public semantic query API implementation over MsfResult / MsfFile. */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>

/* ============================================================================
 * Internal Helpers
 * ============================================================================ */

static const MsfFileContext *file_ctx(const MsfFile *file) {
    return file != NULL ? file->_context : NULL;
}

static const MsfSemaResult *file_sema(const MsfFile *file) {
    const MsfFileContext *fc = file_ctx(file);
    if (fc == NULL || fc->job == NULL || !fc->job->bind_made) {
        return NULL;
    }
    return &fc->job->bound;
}

static const MsfFileContext *storage_file_ctx(const MsfResultStorage *storage, uint32_t file_idx) {
    if (storage == NULL || file_idx >= storage->pub.file_count) {
        return NULL;
    }
    return &storage->file_contexts[file_idx];
}

static MsfSemaTy ctx_tyarg(const MsfTypeContext *ctx, uint32_t at) {
    if (ctx == NULL) {
        MsfSemaTy none = {0};
        none.name = MSF_SEMA_NO_NAME;
        none.bound = MSF_SEMA_NO_NAME;
        return none;
    }
    if (ctx->tyargs != NULL) {
        return ctx->tyargs[at];
    }
    if (ctx->module != NULL) {
        return msf_module_tyarg(ctx->module, at);
    }
    MsfSemaTy none = {0};
    none.name = MSF_SEMA_NO_NAME;
    none.bound = MSF_SEMA_NO_NAME;
    return none;
}

static MsfType type_none(void) {
    MsfSemaTy raw = {0};
    raw.kind = MSF_SEMA_TY_NONE;
    raw.name = MSF_SEMA_NO_NAME;
    raw.bound = MSF_SEMA_NO_NAME;
    return msf_type_wrap(raw, NULL);
}

static MsfAccessLevel map_access_level(bool known, int8_t level) {
    if (!known || level < 0) {
        return MSF_ACCESS_UNKNOWN;
    }
    switch (level) {
        case 0:  return MSF_ACCESS_PRIVATE;
        case 1:  return MSF_ACCESS_FILEPRIVATE;
        case 2:  return MSF_ACCESS_INTERNAL;
        case 3:  return MSF_ACCESS_PACKAGE;
        case 4:  return MSF_ACCESS_PUBLIC;
        case 5:  return MSF_ACCESS_OPEN;
        default: return MSF_ACCESS_UNKNOWN;
    }
}

static bool has_fact(MsfSemaFacts facts, int32_t id) {
    return id >= 0 && msf_sema_facts_has(facts, id);
}

static uint32_t map_decl_flags(const MsfResultStorage *st, MsfSemaFacts facts, bool implicit) {
    uint32_t out = MSF_DECL_FLAG_NONE;
    if (st != NULL) {
        if (has_fact(facts, st->fact_static))       out |= MSF_DECL_FLAG_STATIC;
        if (has_fact(facts, st->fact_class_member)) out |= MSF_DECL_FLAG_CLASS_MEMBER;
        if (has_fact(facts, st->fact_final))        out |= MSF_DECL_FLAG_FINAL;
        if (has_fact(facts, st->fact_mutating))     out |= MSF_DECL_FLAG_MUTATING;
        if (has_fact(facts, st->fact_nonmutating))  out |= MSF_DECL_FLAG_NONMUTATING;
        if (has_fact(facts, st->fact_override))     out |= MSF_DECL_FLAG_OVERRIDE;
        if (has_fact(facts, st->fact_optional))     out |= MSF_DECL_FLAG_OPTIONAL;
        if (has_fact(facts, st->fact_computed))     out |= MSF_DECL_FLAG_COMPUTED;
        if (has_fact(facts, st->fact_observed))     out |= MSF_DECL_FLAG_OBSERVED;
    }
    if (implicit) {
        out |= MSF_DECL_FLAG_IMPLICIT;
    }
    return out;
}

static MsfDeclKind map_type_kind_word(MsfString word) {
    if (word.data == NULL || word.length == 0) {
        return MSF_DECL_KIND_UNKNOWN;
    }
    if (word.length == 6 && memcmp(word.data, "struct", 6) == 0)   return MSF_DECL_KIND_STRUCT;
    if (word.length == 5 && memcmp(word.data, "class", 5) == 0)    return MSF_DECL_KIND_CLASS;
    if (word.length == 4 && memcmp(word.data, "enum", 4) == 0)     return MSF_DECL_KIND_ENUM;
    if (word.length == 8 && memcmp(word.data, "protocol", 8) == 0) return MSF_DECL_KIND_PROTOCOL;
    if (word.length == 5 && memcmp(word.data, "actor", 5) == 0)    return MSF_DECL_KIND_ACTOR;
    return MSF_DECL_KIND_UNKNOWN;
}

static MsfDeclKind map_decl_kind_from_node(int16_t node_kind, bool is_param) {
    if (is_param) {
        return MSF_DECL_KIND_GENERIC_PARAM;
    }
    switch (node_kind) {
        case SWIFTN_Func:           return MSF_DECL_KIND_FUNC;
        case SWIFTN_Init:           return MSF_DECL_KIND_INIT;
        case SWIFTN_Deinit:         return MSF_DECL_KIND_DEINIT;
        case SWIFTN_SubscriptDecl:  return MSF_DECL_KIND_SUBSCRIPT;
        case SWIFTN_Var:
        case SWIFTN_Binding:        return MSF_DECL_KIND_VAR;
        case SWIFTN_Param:          return MSF_DECL_KIND_PARAM;
        case SWIFTN_Typealias:      return MSF_DECL_KIND_TYPEALIAS;
        case SWIFTN_AssociatedType: return MSF_DECL_KIND_ASSOCIATEDTYPE;
        case SWIFTN_GenericParam:   return MSF_DECL_KIND_GENERIC_PARAM;
        case SWIFTN_EnumCase:
        case SWIFTN_EnumElement:    return MSF_DECL_KIND_ENUM_CASE;
        case SWIFTN_OperatorDecl:   return MSF_DECL_KIND_OPERATOR;
        default:                    return MSF_DECL_KIND_UNKNOWN;
    }
}

static MsfAvailability map_availability(const MsfNames *names, MsfSemaVersion v) {
    MsfAvailability out = {0};
    if (v.nparts > 0) {
        out.platform = msf_string_from_name(names, v.platform);
        out.part_count = v.nparts > 3 ? 3 : v.nparts;
        for (uint8_t i = 0; i < out.part_count; i++) {
            out.parts[i] = v.parts[i];
        }
    }
    return out;
}

static uint32_t map_param_flags(uint8_t raw) {
    uint32_t out = MSF_PARAM_FLAG_NONE;
    if (raw & MSF_SEMA_PARAM_DEFAULT)      out |= MSF_PARAM_FLAG_DEFAULT;
    if (raw & MSF_SEMA_PARAM_VARIADIC)     out |= MSF_PARAM_FLAG_VARIADIC;
    if (raw & MSF_SEMA_PARAM_INOUT)        out |= MSF_PARAM_FLAG_INOUT;
    if (raw & MSF_SEMA_PARAM_FUNCTION)     out |= MSF_PARAM_FLAG_FUNCTION;
    if (raw & MSF_SEMA_PARAM_ESCAPING)     out |= MSF_PARAM_FLAG_ESCAPING;
    if (raw & MSF_SEMA_PARAM_SELF_UNKNOWN) out |= MSF_PARAM_FLAG_SELF_UNKNOWN;
    if (raw & MSF_SEMA_PARAM_BYNAME)       out |= MSF_PARAM_FLAG_AUTOCLOSURE;
    if (raw & MSF_SEMA_PARAM_COLLECTED)    out |= MSF_PARAM_FLAG_COLLECTED;
    return out;
}

static MsfDeclId target_to_decl(const MsfSemaResult *sema, uint32_t target) {
    if (sema == NULL || target == UINT32_MAX) {
        return msf_decl_none();
    }
    return msf_sema_target_decl(sema, target);
}

/* ============================================================================
 * 8. Type Queries (MsfType)
 * ============================================================================ */

MSF_API MsfTypeKind msf_type_kind(MsfType type) {
    if (type._context == NULL) {
        return MSF_TYPE_NONE;
    }
    MsfSemaTy raw = msf_type_unwrap(type);
    switch ((MsfSemaTyKind)raw.kind) {
        case MSF_SEMA_TY_NOMINAL:          return MSF_TYPE_NOMINAL;
        case MSF_SEMA_TY_OPTIONAL:         return MSF_TYPE_OPTIONAL;
        case MSF_SEMA_TY_METATYPE:         return MSF_TYPE_METATYPE;
        case MSF_SEMA_TY_TUPLE:            return MSF_TYPE_TUPLE;
        case MSF_SEMA_TY_FUNCTION:         return MSF_TYPE_FUNCTION;
        case MSF_SEMA_TY_EXISTENTIAL:      return MSF_TYPE_EXISTENTIAL;
        case MSF_SEMA_TY_OPAQUE:           return MSF_TYPE_OPAQUE;
        case MSF_SEMA_TY_GENERIC_PARAM:    return MSF_TYPE_GENERIC_PARAM;
        case MSF_SEMA_TY_DYNAMIC_SELF:     return MSF_TYPE_DYNAMIC_SELF;
        case MSF_SEMA_TY_DEPENDENT_MEMBER: return MSF_TYPE_DEPENDENT_MEMBER;
        case MSF_SEMA_TY_PACK_EXPANSION:   return MSF_TYPE_PACK_EXPANSION;
        case MSF_SEMA_TY_NONE:
        case MSF_SEMA_TY_UNRESOLVED_REF:
        case MSF_SEMA_TY_UNRESOLVED_CALL:
        default:                           return MSF_TYPE_NONE;
    }
}

MSF_API bool msf_type_is_guess(MsfType type) {
    return type._context != NULL && msf_type_unwrap(type).guess;
}

MSF_API bool msf_type_is_iuo(MsfType type) {
    if (type._context == NULL) return false;
    MsfSemaTy raw = msf_type_unwrap(type);
    return raw.kind == MSF_SEMA_TY_OPTIONAL && raw.iuo;
}

MSF_API bool msf_type_is_explicit_optional(MsfType type) {
    if (type._context == NULL) return false;
    MsfSemaTy raw = msf_type_unwrap(type);
    return raw.kind == MSF_SEMA_TY_OPTIONAL && raw.explicit_optional;
}

MSF_API bool msf_type_is_pack(MsfType type) {
    return type._context != NULL && msf_type_unwrap(type).pack;
}

MSF_API MsfMetatypeKind msf_type_metatype_kind(MsfType type) {
    if (type._context == NULL) return MSF_METATYPE_TYPE;
    MsfSemaTy raw = msf_type_unwrap(type);
    return (raw.kind == MSF_SEMA_TY_METATYPE && raw.metatype_kind == MSF_SEMA_METATYPE_PROTOCOL)
               ? MSF_METATYPE_PROTOCOL
               : MSF_METATYPE_TYPE;
}

MSF_API MsfString msf_type_name(MsfType type) {
    if (type._context == NULL) return msf_string_empty();
    MsfSemaTy raw = msf_type_unwrap(type);
    if (raw.kind == MSF_SEMA_TY_TUPLE || raw.kind == MSF_SEMA_TY_FUNCTION) {
        return msf_string_empty();
    }
    return msf_string_from_shown(type._context->names, raw.name);
}

MSF_API MsfString msf_type_written_name(MsfType type) {
    if (type._context == NULL) return msf_string_empty();
    MsfSemaTy raw = msf_type_unwrap(type);
    if (raw.written == 0) return msf_string_empty();
    return msf_string_from_shown(type._context->names, raw.written - 1);
}

MSF_API uint32_t msf_type_arg_count(MsfType type) {
    if (type._context == NULL) return 0;
    return msf_type_unwrap(type).nargs;
}

MSF_API MsfType msf_type_arg(MsfType type, uint32_t index) {
    if (type._context == NULL) return type_none();
    MsfSemaTy raw = msf_type_unwrap(type);
    if (index >= raw.nargs) return type_none();
    return msf_type_wrap(ctx_tyarg(type._context, raw.args + index), type._context);
}

MSF_API uint32_t msf_type_outer_arg_count(MsfType nominal) {
    if (nominal._context == NULL) return 0;
    MsfSemaTy raw = msf_type_unwrap(nominal);
    return raw.kind == MSF_SEMA_TY_NOMINAL ? raw.outer : 0;
}

MSF_API MsfString msf_type_tuple_label(MsfType tuple, uint32_t index) {
    if (tuple._context == NULL) return msf_string_empty();
    MsfSemaTy raw = msf_type_unwrap(tuple);
    if (raw.kind != MSF_SEMA_TY_TUPLE || index >= raw.nargs) return msf_string_empty();
    uint32_t len = 0;
    const uint8_t *bytes = msf_sema_tuple_label(tuple._context->names, raw, index, &len);
    if (bytes == NULL) return msf_string_empty();
    MsfString s = { (const char *)bytes, (size_t)len };
    return s;
}

MSF_API bool msf_type_function_info(MsfType fn_type, MsfFunctionTypeInfo *out) {
    if (out == NULL || fn_type._context == NULL) return false;
    MsfSemaTy raw = msf_type_unwrap(fn_type);
    if (raw.kind != MSF_SEMA_TY_FUNCTION) return false;

    memset(out, 0, sizeof *out);
    switch ((MsfSemaConvention)raw.convention) {
        case MSF_SEMA_CONVENTION_C:       out->convention = MSF_CONVENTION_C; break;
        case MSF_SEMA_CONVENTION_BLOCK:   out->convention = MSF_CONVENTION_BLOCK; break;
        case MSF_SEMA_CONVENTION_THIN:    out->convention = MSF_CONVENTION_THIN; break;
        case MSF_SEMA_CONVENTION_DEFAULT:
        default:                          out->convention = MSF_CONVENTION_DEFAULT; break;
    }

    const MsfResultStorage *st = fn_type._context->storage;
    uint32_t eff = MSF_EFFECT_NONE;
    if (st != NULL) {
        if (st->effect_async >= 0 && (raw.effects & (1u << st->effect_async))) {
            eff |= MSF_EFFECT_ASYNC;
        }
        if (st->effect_throws >= 0 && (raw.effects & (1u << st->effect_throws))) {
            eff |= MSF_EFFECT_THROWS;
        }
    }
    out->effects = eff;
    out->effects_known = raw.effects_known;
    out->has_thrown_error = raw.thrown;
    out->is_sendable = raw.concurrent;
    out->is_isolated = raw.isolated;
    out->isolation_attr = raw.isolated_attr
                              ? msf_string_from_name(fn_type._context->names, raw.isolated_attr - 1)
                              : msf_string_empty();
    out->is_non_escaping = raw.non_escaping;

    /* Layout in tyargs: [params..., result] or [params..., result, thrown_error]. */
    uint32_t tail = raw.thrown ? 2u : 1u;
    if (raw.nargs >= tail) {
        out->param_count = raw.nargs - tail;
        out->result = msf_type_wrap(ctx_tyarg(fn_type._context, raw.args + out->param_count),
                                    fn_type._context);
        out->thrown_error = raw.thrown
                                ? msf_type_wrap(ctx_tyarg(fn_type._context, raw.args + raw.nargs - 1),
                                                fn_type._context)
                                : type_none();
    } else {
        out->param_count = 0;
        out->result = type_none();
        out->thrown_error = type_none();
    }
    return true;
}

MSF_API MsfType msf_type_function_param(MsfType fn_type, uint32_t index, uint32_t *out_flags) {
    if (out_flags != NULL) *out_flags = MSF_TYPE_PARAM_FLAG_NONE;
    if (fn_type._context == NULL) return type_none();
    MsfSemaTy raw = msf_type_unwrap(fn_type);
    if (raw.kind != MSF_SEMA_TY_FUNCTION) return type_none();
    uint32_t tail = raw.thrown ? 2u : 1u;
    if (raw.nargs < tail || index >= raw.nargs - tail) return type_none();

    MsfSemaTy p = ctx_tyarg(fn_type._context, raw.args + index);
    if (out_flags != NULL) {
        uint32_t f = MSF_TYPE_PARAM_FLAG_NONE;
        if (p.param_flags & MSF_SEMA_TY_PARAM_MARKED) f |= MSF_TYPE_PARAM_FLAG_MARKED;
        if (p.param_flags & MSF_SEMA_TY_PARAM_TAIL)   f |= MSF_TYPE_PARAM_FLAG_TAIL;
        *out_flags = f;
    }
    return msf_type_wrap(p, fn_type._context);
}

MSF_API MsfString msf_type_function_param_words(MsfType fn_type, uint32_t index, bool after) {
    if (fn_type._context == NULL) return msf_string_empty();
    MsfSemaTy raw = msf_type_unwrap(fn_type);
    if (raw.kind != MSF_SEMA_TY_FUNCTION) return msf_string_empty();
    uint32_t len = 0;
    const uint8_t *bytes = msf_sema_param_words(fn_type._context->names, raw, index, after, &len);
    if (bytes == NULL) return msf_string_empty();
    MsfString s = { (const char *)bytes, (size_t)len };
    return s;
}

MSF_API bool msf_type_generic_param_info(MsfType gp_type, MsfGenericParamInfo *out) {
    if (out == NULL || gp_type._context == NULL) return false;
    MsfSemaTy raw = msf_type_unwrap(gp_type);
    if (raw.kind != MSF_SEMA_TY_GENERIC_PARAM) return false;

    out->name = msf_string_from_name(gp_type._context->names, raw.name);
    out->bound = msf_string_from_name(gp_type._context->names, raw.bound);
    out->depth = raw.param_depth;
    out->index = raw.param_index;
    out->is_protocol_self = raw.protocol_self;
    out->is_implicit_some = raw.implicit_some;
    out->is_pack = raw.pack;
    return true;
}

MSF_API bool msf_type_dependent_member_info(MsfType dm_type, MsfDependentMemberInfo *out) {
    if (out == NULL || dm_type._context == NULL) return false;
    MsfSemaTy raw = msf_type_unwrap(dm_type);
    if (raw.kind != MSF_SEMA_TY_DEPENDENT_MEMBER || raw.nargs < 1) return false;

    out->base = msf_type_wrap(ctx_tyarg(dm_type._context, raw.args), dm_type._context);
    out->name = msf_string_from_name(dm_type._context->names, raw.name);
    out->bound = msf_string_from_name(dm_type._context->names, raw.bound);
    out->assoc_protocol = msf_string_from_name(dm_type._context->names, raw.assoc_protocol);
    out->assoc_decl = (raw.assoc_decl > 0 && dm_type._context->sema != NULL)
                          ? target_to_decl(dm_type._context->sema, raw.assoc_decl - 1)
                          : msf_decl_none();
    return true;
}

MSF_API MsfDeclId msf_type_opaque_origin(MsfType opaque_type) {
    if (opaque_type._context == NULL || opaque_type._context->sema == NULL) {
        return msf_decl_none();
    }
    MsfSemaTy raw = msf_type_unwrap(opaque_type);
    if (raw.kind != MSF_SEMA_TY_OPAQUE || raw.hidden_by == 0) {
        return msf_decl_none();
    }
    return target_to_decl(opaque_type._context->sema, raw.hidden_by - 1);
}

MSF_API bool msf_type_resolve(const MsfResult *result, MsfType type, MsfTypeTarget *out) {
    if (out == NULL) return false;
    memset(out, 0, sizeof *out);
    out->status = MSF_TYPE_RESOLUTION_UNKNOWN;
    out->decl = msf_decl_none();
    out->aliased = type_none();

    if (result == NULL || type._context == NULL) return false;
    MsfSemaTy raw = msf_type_unwrap(type);
    const MsfSemaResult *sema = type._context->sema;

    if (raw.kind == MSF_SEMA_TY_GENERIC_PARAM && sema != NULL && raw.param_scope > 0) {
        MsfDeclId d = msf_sema_param_decl(sema, raw.param_scope - 1, raw.name);
        if (!msf_decl_is_none(d)) {
            out->status = MSF_TYPE_RESOLUTION_DECLARED;
            out->decl = d;
            return true;
        }
        return false;
    }

    if (sema != NULL) {
        MsfSemaTypeDecl td = msf_sema_ty_decl(sema, raw);
        switch (td.status) {
            case MSF_SEMA_TYPE_DECLARED:
                out->status = MSF_TYPE_RESOLUTION_DECLARED;
                out->decl = td.decl;
                return true;
            case MSF_SEMA_TYPE_SEVERAL:
                out->status = MSF_TYPE_RESOLUTION_AMBIGUOUS;
                out->candidate_count = td.count;
                return true;
            case MSF_SEMA_TYPE_BUILTIN:
                out->status = MSF_TYPE_RESOLUTION_BUILTIN;
                return true;
            case MSF_SEMA_TYPE_ALIAS:
                out->status = MSF_TYPE_RESOLUTION_ALIAS;
                out->decl = td.decl;
                out->aliased = msf_type_wrap(td.aliased, type._context);
                return true;
            case MSF_SEMA_TYPE_UNKNOWN:
            default:
                return false;
        }
    }

    /* Module-context nominal lookup by name. */
    if (raw.kind == MSF_SEMA_TY_NOMINAL && type._context->module != NULL) {
        MsfString name = msf_string_from_name(type._context->names, raw.name);
        if (name.data != NULL && name.length > 0) {
            uint32_t hits[4];
            uint32_t n = msf_module_types_named(type._context->module, name.data,
                                                (uint32_t)name.length, hits, 4);
            for (uint32_t i = 0; i < n && i < 4; i++) {
                MsfSemaTypeInfo ti;
                if (msf_module_type(type._context->module, hits[i], &ti) &&
                    !ti.extends && !msf_decl_is_none(ti.decl)) {
                    out->status = MSF_TYPE_RESOLUTION_DECLARED;
                    out->decl = ti.decl;
                    return true;
                }
            }
        }
    }
    return false;
}

MSF_API MsfTriState msf_type_conforms(const MsfResult *result, MsfType type, MsfDeclId protocol) {
    if (result == NULL || type._context == NULL || msf_decl_is_none(protocol)) {
        return MSF_UNKNOWN;
    }
    const MsfSemaResult *sema = type._context->sema;
    if (sema == NULL) {
        return MSF_UNKNOWN;
    }
    int r = msf_sema_conforms(&msf_sema_tables_swift, sema, msf_type_unwrap(type), protocol);
    return r > 0 ? MSF_YES : (r == 0 ? MSF_NO : MSF_UNKNOWN);
}

MSF_API MsfTriState msf_type_conforms_at_node(const MsfFile *file, uint32_t node,
                                              MsfType type, MsfDeclId protocol) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || type._context == NULL || msf_decl_is_none(protocol)) {
        return MSF_UNKNOWN;
    }
    uint32_t sc = msf_sema_node_scope(sema, node);
    int32_t scope = sc == UINT32_MAX ? -1 : (int32_t)sc;
    int r = msf_sema_conforms_in_scope(&msf_sema_tables_swift, sema, scope,
                                       msf_type_unwrap(type), protocol);
    return r > 0 ? MSF_YES : (r == 0 ? MSF_NO : MSF_UNKNOWN);
}

MSF_API size_t msf_type_spell(MsfType type, char *buf, size_t cap) {
    if (buf != NULL && cap > 0) buf[0] = '\0';
    if (type._context == NULL) return 0;
    MsfSemaTy raw = msf_type_unwrap(type);
    const MsfTypeContext *ctx = type._context;

    if (ctx->tyargs != NULL) {
        return msf_sema_ty_spelled(&msf_sema_tables_swift, ctx->names, ctx->tyargs,
                                   ctx->module, raw, buf, cap);
    }

    /* Module-owned type: materialize its local tyarg subtree into a small buffer if needed. */
    if (ctx->module != NULL) {
        /* For module types, pass NULL tyargs if nargs == 0; otherwise copy module's arena slice. */
        if (raw.nargs == 0) {
            return msf_sema_ty_spelled(&msf_sema_tables_swift, ctx->names, NULL,
                                       ctx->module, raw, buf, cap);
        }
        /* Find highest index referenced in raw's subtree (bounded walk). */
        uint32_t max_idx = raw.args + raw.nargs;
        MsfSemaTy *tmp = malloc(max_idx * sizeof *tmp);
        if (tmp == NULL) return 0;
        for (uint32_t i = 0; i < max_idx; i++) {
            tmp[i] = msf_module_tyarg(ctx->module, i);
            if (tmp[i].nargs > 0 && tmp[i].args + tmp[i].nargs > max_idx) {
                uint32_t next_max = tmp[i].args + tmp[i].nargs;
                MsfSemaTy *grown = realloc(tmp, next_max * sizeof *grown);
                if (grown == NULL) {
                    free(tmp);
                    return 0;
                }
                tmp = grown;
                max_idx = next_max;
            }
        }
        size_t n = msf_sema_ty_spelled(&msf_sema_tables_swift, ctx->names, tmp,
                                       ctx->module, raw, buf, cap);
        free(tmp);
        return n;
    }
    return 0;
}

/* ============================================================================
 * 9. Declaration and Nominal Type Queries
 * ============================================================================ */

static const MsfSemaType *find_file_type_for_decl(const MsfSemaResult *sema, uint32_t decl_idx) {
    if (sema == NULL) return NULL;
    for (size_t i = 0; i < sema->ntypes; i++) {
        if (!sema->types[i].extends && sema->types[i].decl == decl_idx) {
            return &sema->types[i];
        }
    }
    return NULL;
}

static bool find_module_type_for_decl(const MsfModule *mod, MsfDeclId id,
                                      uint32_t *out_type_idx, MsfSemaTypeInfo *out_info) {
    if (mod == NULL || msf_decl_is_none(id)) return false;
    uint32_t nt = msf_module_ntypes(mod);
    for (uint32_t i = 0; i < nt; i++) {
        MsfSemaTypeInfo ti;
        if (msf_module_type(mod, i, &ti) && !ti.extends && msf_decl_equal(ti.decl, id)) {
            if (out_type_idx != NULL) *out_type_idx = i;
            if (out_info != NULL) *out_info = ti;
            return true;
        }
    }
    return false;
}

MSF_API MsfDeclId msf_file_decl(const MsfFile *file, size_t index) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || index >= sema->ndecls) {
        return msf_decl_none();
    }
    return msf_sema_file_decl(sema, (uint32_t)index);
}

MSF_API bool msf_decl_get(const MsfResult *result, MsfDeclId id, MsfDecl *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) {
        return false;
    }
    const MsfResultStorage *st = msf_storage_of(result);
    memset(out, 0, sizeof *out);
    out->id = id;
    out->owner = msf_decl_none();
    out->type = type_none();

    if (id.where == MSF_DECL_MODULE) {
        out->kind = MSF_DECL_KIND_MODULE;
        const char *mname = msf_module_name(id.module);
        out->module = mname;
        if (mname != NULL) {
            out->name = (MsfString){ mname, strlen(mname) };
        }
        return true;
    }

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        if (id.index >= sema->ndecls) return false;

        const MsfSemaDecl *d = &sema->decls[id.index];
        out->name = msf_string_from_name(&fc->job->names, d->name);
        out->module = st->files[id.file].module;
        out->location.path = st->files[id.file].path;
        if (d->token < fc->job->lexed.ntoks) {
            out->location.line = fc->job->lexed.toks[d->token].line;
            out->location.column = fc->job->lexed.toks[d->token].col;
        }
        out->access = map_access_level(d->level_known, d->level);
        out->visible_outside_module = d->outside;
        out->flags = map_decl_flags(st, d->facts, d->implicit);
        out->availability = map_availability(&fc->job->names, d->avail_version);

        const MsfSemaType *td = find_file_type_for_decl(sema, id.index);
        if (td != NULL) {
            out->kind = map_type_kind_word(msf_string_from_name(&fc->job->names, td->kind));
        } else {
            out->kind = map_decl_kind_from_node(d->node_kind, d->parameter);
        }

        MsfSemaTy ty = (sema->decl_tys != NULL && id.index < sema->ndecls &&
                        sema->decl_tys[id.index].kind != MSF_SEMA_TY_NONE)
                           ? sema->decl_tys[id.index]
                           : d->type;
        out->type = msf_type_wrap(ty, &fc->type_ctx);

        out->param_count = d->sig != MSF_SEMA_NO_NAME ? d->nsig : 0;
        out->condition_count = d->nconditions;
        if (d->own >= 0) {
            for (size_t e = 0; e < sema->nequates; e++) {
                if (sema->equates[e].scope == (uint32_t)d->own) {
                    out->equate_count++;
                }
            }
            for (size_t p = 0; p < sema->nparam_decls; p++) {
                if (sema->param_decls[p].scope == (uint32_t)d->own) {
                    out->type_param_count++;
                }
            }
        }
        return true;
    }

    /* Module-level declaration (MSF_DECL_TOP or MSF_DECL_MEMBER). */
    MsfDeclInfo info;
    if (!msf_decl_info(id, &info)) {
        return false;
    }
    const MsfNames *mnames = msf_module_names(id.module);
    const MsfTypeContext *mctx = msf_storage_module_context(st, id.module);

    out->name = msf_string_from_name(mnames, info.name);
    out->module = msf_module_name(id.module);
    out->location.path = msf_session_place_path(st->session, info.place.file);
    out->location.line = info.place.line;
    out->location.column = info.place.col;
    out->access = map_access_level(info.level_known, info.level);
    out->visible_outside_module = info.outside;
    out->flags = map_decl_flags(st, info.facts, false);
    out->availability = map_availability(mnames, info.avail_version);
    out->type = msf_type_wrap(info.type, mctx);
    out->param_count = info.nsig != MSF_SEMA_NO_NAME ? info.nsig : 0;
    out->type_param_count = info.nparams;
    out->condition_count = info.nconditions;
    out->equate_count = info.nequates;

    if (id.where == MSF_DECL_MEMBER && info.owner != UINT32_MAX) {
        MsfSemaTypeInfo owner_ti;
        if (msf_module_type(id.module, info.owner, &owner_ti)) {
            out->owner = owner_ti.decl;
        }
    }

    /* Determine kind: check nominal type table first, then alias/param/facts. */
    MsfSemaTypeInfo self_ti;
    if (find_module_type_for_decl(id.module, id, NULL, &self_ti)) {
        out->kind = map_type_kind_word(msf_string_from_name(mnames, self_ti.kind));
    } else if (info.generic) {
        out->kind = MSF_DECL_KIND_GENERIC_PARAM;
    } else if (info.parameter) {
        out->kind = MSF_DECL_KIND_ASSOCIATEDTYPE;
    } else if (info.aliased != MSF_SEMA_NO_NAME || info.alias_written.kind != MSF_SEMA_TY_NONE) {
        out->kind = MSF_DECL_KIND_TYPEALIAS;
    } else if (has_fact(info.facts, st->fact_protocol)) {
        out->kind = MSF_DECL_KIND_PROTOCOL;
    } else if (info.nsig != MSF_SEMA_NO_NAME || has_fact(info.facts, st->fact_instance_func)) {
        out->kind = MSF_DECL_KIND_FUNC;
    } else if (has_fact(info.facts, st->fact_binding)) {
        out->kind = MSF_DECL_KIND_VAR;
    } else {
        out->kind = MSF_DECL_KIND_UNKNOWN;
    }
    return true;
}

MSF_API bool msf_decl_param(const MsfResult *result, MsfDeclId id, uint32_t index, MsfParam *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    const MsfResultStorage *st = msf_storage_of(result);
    memset(out, 0, sizeof *out);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        if (id.index >= sema->ndecls) return false;
        const MsfSemaDecl *d = &sema->decls[id.index];
        if (d->sig == MSF_SEMA_NO_NAME || index >= d->nsig) return false;
        const MsfSemaParam *p = &sema->sigs[d->sig + index];
        out->label = msf_string_from_name(&fc->job->names, p->label);
        out->flags = map_param_flags(p->flags);
        out->type = msf_type_wrap(p->type, &fc->type_ctx);
        out->attribute = p->attribute ? msf_string_from_name(&fc->job->names, p->attribute - 1)
                                      : msf_string_empty();
        return true;
    }

    MsfSemaParam p;
    if (!msf_sema_decl_param(id, index, &p)) return false;
    const MsfNames *mnames = msf_module_names(id.module);
    const MsfTypeContext *mctx = msf_storage_module_context(st, id.module);
    out->label = msf_string_from_name(mnames, p.label);
    out->flags = map_param_flags(p.flags);
    out->type = msf_type_wrap(p.type, mctx);
    out->attribute = p.attribute ? msf_string_from_name(mnames, p.attribute - 1)
                                 : msf_string_empty();
    return true;
}

MSF_API bool msf_decl_type_param(const MsfResult *result, MsfDeclId id, uint32_t index, MsfString *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    *out = msf_string_empty();
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        if (id.index >= sema->ndecls) return false;
        const MsfSemaDecl *d = &sema->decls[id.index];
        if (d->own < 0) return false;
        uint32_t seen = 0;
        for (size_t p = 0; p < sema->nparam_decls; p++) {
            if (sema->param_decls[p].scope == (uint32_t)d->own) {
                if (seen == index) {
                    *out = msf_string_from_name(&fc->job->names, sema->param_decls[p].name);
                    return true;
                }
                seen++;
            }
        }
        return false;
    }

    uint32_t name = msf_sema_decl_type_param(id, index);
    if (name == MSF_SEMA_NO_NAME) return false;
    *out = msf_string_from_name(msf_module_names(id.module), name);
    return true;
}

MSF_API bool msf_decl_condition(const MsfResult *result, MsfDeclId id, uint32_t index,
                                MsfGenericCondition *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    memset(out, 0, sizeof *out);
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        if (id.index >= sema->ndecls) return false;
        const MsfSemaDecl *d = &sema->decls[id.index];
        if (index >= d->nconditions) return false;
        MsfSemaCondition c = sema->conditions[d->conditions + index];
        out->param_name = msf_string_from_name(&fc->job->names, c.name);
        out->bound_name = msf_string_from_name(&fc->job->names, c.bound);
        return true;
    }

    MsfSemaCondition c;
    if (!msf_sema_decl_condition(id, index, &c)) return false;
    const MsfNames *mnames = msf_module_names(id.module);
    out->param_name = msf_string_from_name(mnames, c.name);
    out->bound_name = msf_string_from_name(mnames, c.bound);
    return true;
}

MSF_API bool msf_decl_equate(const MsfResult *result, MsfDeclId id, uint32_t index,
                             MsfGenericEquate *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    memset(out, 0, sizeof *out);
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        if (id.index >= sema->ndecls) return false;
        const MsfSemaDecl *d = &sema->decls[id.index];
        if (d->own < 0) return false;
        uint32_t seen = 0;
        for (size_t e = 0; e < sema->nequates; e++) {
            if (sema->equates[e].scope == (uint32_t)d->own) {
                if (seen == index) {
                    out->left = msf_type_wrap(sema->equates[e].left, &fc->type_ctx);
                    out->right = msf_type_wrap(sema->equates[e].right, &fc->type_ctx);
                    return true;
                }
                seen++;
            }
        }
        return false;
    }

    MsfSemaEquate eq;
    if (!msf_sema_decl_equate(id, index, &eq)) return false;
    const MsfTypeContext *mctx = msf_storage_module_context(st, id.module);
    out->left = msf_type_wrap(eq.left, mctx);
    out->right = msf_type_wrap(eq.right, mctx);
    return true;
}

MSF_API bool msf_type_decl_get(const MsfResult *result, MsfDeclId id, MsfTypeDecl *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    memset(out, 0, sizeof *out);
    out->id = id;
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        const MsfSemaType *td = find_file_type_for_decl(sema, id.index);
        if (td == NULL) return false;
        out->name = msf_string_from_name(&fc->job->names, td->name);
        out->is_protocol = td->is_protocol;
        out->is_final = td->final;
        out->is_nested = td->nested;
        out->inherit_count = td->ninherits;
        out->type_param_count = td->nparams;
        out->condition_count = td->nconditions;
        out->member_condition_count = td->nmember_conditions;
        if (td->scope >= 0) {
            for (size_t d = 0; d < sema->ndecls; d++) {
                if (sema->decls[d].scope == (uint32_t)td->scope) {
                    out->member_count++;
                }
            }
        }
        if (td->own >= 0) {
            for (size_t e = 0; e < sema->nequates; e++) {
                if (sema->equates[e].scope == (uint32_t)td->own) {
                    out->equate_count++;
                }
            }
        }
        return true;
    }

    MsfSemaTypeInfo ti;
    if (!find_module_type_for_decl(id.module, id, NULL, &ti)) return false;
    const MsfNames *mnames = msf_module_names(id.module);
    out->name = msf_string_from_name(mnames, ti.name);
    out->is_protocol = has_fact(ti.facts, st->fact_protocol) ||
                       map_type_kind_word(msf_string_from_name(mnames, ti.kind)) == MSF_DECL_KIND_PROTOCOL;
    out->is_final = ti.final;
    out->is_nested = ti.nested;
    out->member_count = ti.nmembers;
    out->inherit_count = ti.ninherits;
    out->type_param_count = ti.nparams;
    out->condition_count = ti.nconditions;
    out->member_condition_count = ti.nmember_conditions;
    out->equate_count = ti.nequates;
    return true;
}

MSF_API MsfDeclId msf_type_decl_member(const MsfResult *result, MsfDeclId id, uint32_t index) {
    if (result == NULL || msf_decl_is_none(id)) return msf_decl_none();
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return msf_decl_none();
        const MsfSemaResult *sema = &fc->job->bound;
        const MsfSemaType *td = find_file_type_for_decl(sema, id.index);
        if (td == NULL || td->scope < 0) return msf_decl_none();
        uint32_t seen = 0;
        for (size_t d = 0; d < sema->ndecls; d++) {
            if (sema->decls[d].scope == (uint32_t)td->scope) {
                if (seen == index) {
                    return msf_sema_file_decl(sema, (uint32_t)d);
                }
                seen++;
            }
        }
        return msf_decl_none();
    }

    uint32_t tidx = 0;
    MsfSemaTypeInfo ti;
    if (!find_module_type_for_decl(id.module, id, &tidx, &ti) || index >= ti.nmembers) {
        return msf_decl_none();
    }
    return msf_sema_type_member(id.module, tidx, index);
}

MSF_API MsfString msf_type_decl_inherit(const MsfResult *result, MsfDeclId id, uint32_t index) {
    if (result == NULL || msf_decl_is_none(id)) return msf_string_empty();
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return msf_string_empty();
        const MsfSemaResult *sema = &fc->job->bound;
        const MsfSemaType *td = find_file_type_for_decl(sema, id.index);
        if (td == NULL || index >= td->ninherits) return msf_string_empty();
        return msf_string_from_name(&fc->job->names, sema->inherits[td->inherits + index]);
    }

    uint32_t tidx = 0;
    MsfSemaTypeInfo ti;
    if (!find_module_type_for_decl(id.module, id, &tidx, &ti) || index >= ti.ninherits) {
        return msf_string_empty();
    }
    return msf_string_from_name(msf_module_names(id.module),
                                msf_sema_type_inherit(id.module, tidx, index));
}

MSF_API bool msf_type_decl_type_param(const MsfResult *result, MsfDeclId id, uint32_t index,
                                      MsfString *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    *out = msf_string_empty();
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        const MsfSemaType *td = find_file_type_for_decl(sema, id.index);
        if (td == NULL || index >= td->nparams) return false;
        *out = msf_string_from_name(&fc->job->names, sema->params[td->params + index]);
        return true;
    }

    uint32_t tidx = 0;
    MsfSemaTypeInfo ti;
    if (!find_module_type_for_decl(id.module, id, &tidx, &ti) || index >= ti.nparams) {
        return false;
    }
    *out = msf_string_from_name(msf_module_names(id.module),
                                msf_sema_type_param(id.module, tidx, index));
    return true;
}

static bool type_decl_condition_impl(const MsfResult *result, MsfDeclId id, uint32_t index,
                                     bool member, MsfGenericCondition *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    memset(out, 0, sizeof *out);
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        const MsfSemaType *td = find_file_type_for_decl(sema, id.index);
        if (td == NULL) return false;
        uint32_t start = member ? td->member_conditions : td->conditions;
        uint32_t count = member ? td->nmember_conditions : td->nconditions;
        if (index >= count) return false;
        MsfSemaCondition c = sema->conditions[start + index];
        out->param_name = msf_string_from_name(&fc->job->names, c.name);
        out->bound_name = msf_string_from_name(&fc->job->names, c.bound);
        return true;
    }

    uint32_t tidx = 0;
    MsfSemaTypeInfo ti;
    if (!find_module_type_for_decl(id.module, id, &tidx, &ti)) return false;
    MsfSemaCondition c;
    if (!msf_sema_type_condition(id.module, tidx, index, member, &c)) return false;
    const MsfNames *mnames = msf_module_names(id.module);
    out->param_name = msf_string_from_name(mnames, c.name);
    out->bound_name = msf_string_from_name(mnames, c.bound);
    return true;
}

MSF_API bool msf_type_decl_condition(const MsfResult *result, MsfDeclId id, uint32_t index,
                                     MsfGenericCondition *out) {
    return type_decl_condition_impl(result, id, index, false, out);
}

MSF_API bool msf_type_decl_member_condition(const MsfResult *result, MsfDeclId id, uint32_t index,
                                            MsfGenericCondition *out) {
    return type_decl_condition_impl(result, id, index, true, out);
}

MSF_API bool msf_type_decl_equate(const MsfResult *result, MsfDeclId id, uint32_t index,
                                  MsfGenericEquate *out) {
    if (result == NULL || out == NULL || msf_decl_is_none(id)) return false;
    memset(out, 0, sizeof *out);
    const MsfResultStorage *st = msf_storage_of(result);

    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return false;
        const MsfSemaResult *sema = &fc->job->bound;
        const MsfSemaType *td = find_file_type_for_decl(sema, id.index);
        if (td == NULL || td->own < 0) return false;
        uint32_t seen = 0;
        for (size_t e = 0; e < sema->nequates; e++) {
            if (sema->equates[e].scope == (uint32_t)td->own) {
                if (seen == index) {
                    out->left = msf_type_wrap(sema->equates[e].left, &fc->type_ctx);
                    out->right = msf_type_wrap(sema->equates[e].right, &fc->type_ctx);
                    return true;
                }
                seen++;
            }
        }
        return false;
    }

    uint32_t tidx = 0;
    MsfSemaTypeInfo ti;
    if (!find_module_type_for_decl(id.module, id, &tidx, &ti)) return false;
    MsfSemaEquate eq;
    if (!msf_sema_type_equate(id.module, tidx, index, &eq)) return false;
    const MsfTypeContext *mctx = msf_storage_module_context(st, id.module);
    out->left = msf_type_wrap(eq.left, mctx);
    out->right = msf_type_wrap(eq.right, mctx);
    return true;
}

MSF_API size_t msf_decl_spell(const MsfResult *result, MsfDeclId id, bool with_type,
                              char *buf, size_t cap) {
    if (buf != NULL && cap > 0) buf[0] = '\0';
    if (result == NULL || msf_decl_is_none(id)) return 0;
    const MsfResultStorage *st = msf_storage_of(result);
    const MsfSemaResult *sema = NULL;
    if (id.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, id.file);
        if (fc != NULL && fc->job != NULL && fc->job->bind_made) {
            sema = &fc->job->bound;
        }
    }
    return msf_decl_spelled(&msf_sema_tables_swift, sema, id,
                            with_type ? MSF_SEMA_SPELL_TYPE : 0u, buf, cap);
}

/* ============================================================================
 * 10. Semantic Resolution Records
 * ============================================================================ */

/* --- 10.1 Reference ------------------------------------------------------ */

MSF_API bool msf_reference_get(const MsfFile *file, size_t index, MsfReference *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->nrefs) return false;

    const MsfSemaRef *r = &sema->refs[index];
    memset(out, 0, sizeof *out);
    out->token = r->token;
    out->leaf_node = r->leaf;
    out->name = msf_string_from_name(&fc->job->names, r->name);
    out->is_tuple_element = r->element;
    out->tuple_element_index = r->element_index;
    out->is_builtin = r->builtin;
    out->is_guess = r->guess;
    out->is_open = r->open;
    out->is_recovered = r->recovered;

    size_t known = 0;
    for (uint32_t i = 0; i < r->count; i++) {
        uint32_t t = sema->targets[r->first + i];
        if (t == MSF_SEMA_OUTSIDE) {
            out->has_unknown_candidates = true;
        } else {
            known++;
        }
    }
    out->candidate_count = known;
    return true;
}

MSF_API MsfDeclId msf_reference_candidate(const MsfFile *file, size_t ref_index, size_t cand_index) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || ref_index >= sema->nrefs) return msf_decl_none();
    const MsfSemaRef *r = &sema->refs[ref_index];
    size_t seen = 0;
    for (uint32_t i = 0; i < r->count; i++) {
        uint32_t t = sema->targets[r->first + i];
        if (t == MSF_SEMA_OUTSIDE) continue;
        if (seen == cand_index) {
            return msf_sema_target_decl(sema, t);
        }
        seen++;
    }
    return msf_decl_none();
}

/* --- 10.2 Decision ------------------------------------------------------- */

static void fill_decision(const MsfFileContext *fc, const MsfSemaDecision *d, MsfDecision *out) {
    memset(out, 0, sizeof *out);
    out->node = d->node;
    out->token = d->token;
    out->status = (MsfDecisionStatus)d->how;
    out->had_multiple_candidates = d->several;
    out->on_guess = d->on_guess;
    out->unsure = d->unsure;
    out->is_call = d->call;
    out->is_implicit_initializer = d->initializer;
    out->truncated = d->cut;
    out->has_external_open_target = (d->target_kind == MSF_SEMA_TARGET_OUTSIDE);
    out->chosen = d->chosen;
    out->requirement = d->requirement;
    out->witness_status = (MsfWitnessStatus)d->witness;
    out->type = msf_type_wrap(d->type, &fc->type_ctx);
    out->substitution_count = d->nsubs;
    out->argument_count = d->nargs;
    out->param_count = d->nparams;
}

MSF_API bool msf_decision_get(const MsfFile *file, size_t index, MsfDecision *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->ndecisions) return false;
    fill_decision(fc, &sema->decisions[index], out);
    return true;
}

MSF_API bool msf_decision_at_node(const MsfFile *file, uint32_t node, MsfDecision *out,
                                  size_t *out_index) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL) return false;
    const MsfSemaDecision *d = msf_sema_decision_at(sema, node);
    if (d == NULL) return false;
    fill_decision(fc, d, out);
    if (out_index != NULL) {
        *out_index = (size_t)(d - sema->decisions);
    }
    return true;
}

MSF_API bool msf_decision_substitution(const MsfFile *file, size_t dec_index, uint32_t sub_index,
                                       MsfSubstitution *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || dec_index >= sema->ndecisions) return false;
    const MsfSemaDecision *d = &sema->decisions[dec_index];
    if (sub_index >= d->nsubs) return false;
    const MsfSemaSubstitution *s = &sema->substitutions[d->subs + sub_index];
    out->param_name = msf_string_from_name(&fc->job->names, s->name);
    out->is_own_param = s->own;
    out->known = s->known;
    out->type = msf_type_wrap(s->type, &fc->type_ctx);
    return true;
}

MSF_API bool msf_decision_argument(const MsfFile *file, size_t dec_index, uint32_t arg_index,
                                   MsfCallArgument *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || dec_index >= sema->ndecisions) return false;
    const MsfSemaDecision *d = &sema->decisions[dec_index];
    if (arg_index >= d->nargs) return false;
    const MsfSemaArgument *a = &sema->arguments[d->args + arg_index];
    out->node = a->node;
    out->label = (a->label == MSF_SEMA_NO_NAME || a->label == MSF_SEMA_ANY_LABEL)
                     ? msf_string_empty()
                     : msf_string_from_name(&fc->job->names, a->label);
    out->param = a->param;
    out->is_trailing_closure = a->trailing;
    return true;
}

MSF_API bool msf_decision_param(const MsfFile *file, size_t dec_index, uint32_t param_index,
                                MsfCallParam *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || dec_index >= sema->ndecisions) return false;
    const MsfSemaDecision *d = &sema->decisions[dec_index];
    if (param_index >= d->nparams) return false;
    const MsfSemaCallParam *p = &sema->call_params[d->params + param_index];
    out->label = msf_string_from_name(&fc->job->names, p->label);
    out->flags = map_param_flags(p->flags);
    out->arg_count = p->nargs;
    out->known = p->known;
    out->type = msf_type_wrap(p->type, &fc->type_ctx);
    return true;
}

/* --- 10.3 Conversion ----------------------------------------------------- */

static MsfConversionKind map_conversion_kind(uint8_t by, uint8_t says) {
    switch (by) {
        case MSF_SEMA_CONVERTED_BY_IUO:     return MSF_CONVERSION_IUO;
        case MSF_SEMA_CONVERTED_BY_POINTER: return MSF_CONVERSION_POINTER;
        case MSF_SEMA_CONVERTED_BY_KEYPATH: return MSF_CONVERSION_KEYPATH;
        case MSF_SEMA_CONVERTED_BY_LINE:
        default:
            switch (says) {
                case MSF_SEMA_SAYS_UNWRAP:   return MSF_CONVERSION_UNWRAP;
                case MSF_SEMA_SAYS_REACHES:  return MSF_CONVERSION_REACHES;
                case MSF_SEMA_SAYS_PARTS:    return MSF_CONVERSION_PARTS;
                case MSF_SEMA_SAYS_ELEMENTS: return MSF_CONVERSION_ELEMENTS;
                case MSF_SEMA_SAYS_ADOPTS:   return MSF_CONVERSION_ADOPTS;
                case MSF_SEMA_SAYS_ERASES:   return MSF_CONVERSION_ERASES;
                case MSF_SEMA_SAYS_REORDER:  return MSF_CONVERSION_REORDER;
                default:                     return MSF_CONVERSION_RULE;
            }
    }
}

MSF_API bool msf_conversion_get(const MsfFile *file, size_t index, MsfConversion *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->nconversions) return false;

    const MsfSemaConversion *c = &sema->conversions[index];
    memset(out, 0, sizeof *out);
    out->node = c->node;
    out->is_member_base = c->base;
    out->first_token = c->first;
    out->parent = c->parent > 0 ? (c->parent - 1) : MSF_NO_INDEX;
    out->part = c->part;
    out->kind = map_conversion_kind(c->by, c->says);
    out->converts = c->converts > 0 ? MSF_YES : (c->converts == 0 ? MSF_NO : MSF_UNKNOWN);
    out->known = c->known;
    out->have = msf_type_wrap(c->have, &fc->type_ctx);
    out->want = msf_type_wrap(c->want, &fc->type_ctx);
    if (c->nsources > 0 && sema->conversion_sources != NULL) {
        out->reorder_sources = &sema->conversion_sources[c->sources];
        out->reorder_source_count = c->nsources;
    }
    if (out->kind == MSF_CONVERSION_RULE &&
        c->by == MSF_SEMA_CONVERTED_BY_LINE &&
        c->line < msf_sema_tables_swift.nwhens) {
        const MsfSemaWhen *w = &msf_sema_tables_swift.whens[c->line];
        if (w->nwhere > 0) {
            out->rule_description = (MsfString){
                msf_sema_tables_swift.text + w->where,
                (size_t)w->nwhere
            };
        }
    }
    return true;
}

MSF_API uint32_t msf_conversions_at_node(const MsfFile *file, uint32_t node, size_t *out_first) {
    if (out_first != NULL) *out_first = 0;
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL) return 0;
    uint32_t first = 0;
    uint32_t n = msf_sema_conversions_at(sema, node, &first);
    if (n > 0 && out_first != NULL) {
        *out_first = (size_t)first;
    }
    return n;
}

/* --- 10.4 Conformance & Witness ------------------------------------------ */

MSF_API bool msf_conformance_get(const MsfFile *file, size_t index, MsfConformance *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->nconformances) return false;

    const MsfSemaConformance *c = &sema->conformances[index];
    memset(out, 0, sizeof *out);
    out->type_decl = msf_decl_none();
    out->protocol_decl = c->protocol_decl;
    out->protocol_name = msf_string_from_name(&fc->job->names, c->protocol);
    out->is_refined = c->refined;
    out->is_open = c->open;

    if (c->type < sema->ntypes) {
        const MsfSemaType *td = &sema->types[c->type];
        out->via_extension = td->extends;
        if (td->extends) {
            out->type_decl = td->target;
        } else if (td->decl < sema->ndecls) {
            out->type_decl = msf_sema_file_decl(sema, td->decl);
            uint32_t tok = sema->decls[td->decl].token;
            if (tok < fc->job->lexed.ntoks) {
                out->declared_at.path = file->path;
                out->declared_at.line = fc->job->lexed.toks[tok].line;
                out->declared_at.column = fc->job->lexed.toks[tok].col;
            }
        }
        out->condition_count = td->nconditions;
        if (td->own >= 0) {
            for (size_t e = 0; e < sema->nequates; e++) {
                if (sema->equates[e].scope == (uint32_t)td->own) {
                    out->equate_count++;
                }
            }
        }
    }

    if (c->nwitnesses > 0 && sema->witnesses != NULL) {
        out->witnesses = &sema->witnesses[c->witnesses];
        out->witness_count = c->nwitnesses;
    }
    out->assoc_binding_count = c->nbindings;
    return true;
}

MSF_API bool msf_conformance_assoc_binding(const MsfFile *file, size_t conf_index,
                                           size_t bind_index, MsfAssocBinding *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || conf_index >= sema->nconformances) return false;
    const MsfSemaConformance *c = &sema->conformances[conf_index];
    if (bind_index >= c->nbindings) return false;
    const MsfSemaAssocBinding *b = &sema->assoc_bindings[c->bindings + bind_index];
    out->name = msf_string_from_name(&fc->job->names, b->name);
    out->known = b->known;
    out->type = msf_type_wrap(b->type, &fc->type_ctx);
    return true;
}

MSF_API bool msf_conformance_condition(const MsfFile *file, size_t conf_index,
                                       size_t cond_index, MsfGenericCondition *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || conf_index >= sema->nconformances) return false;
    const MsfSemaConformance *c = &sema->conformances[conf_index];
    if (c->type >= sema->ntypes) return false;
    const MsfSemaType *td = &sema->types[c->type];
    if (cond_index >= td->nconditions) return false;
    MsfSemaCondition cond = sema->conditions[td->conditions + cond_index];
    out->param_name = msf_string_from_name(&fc->job->names, cond.name);
    out->bound_name = msf_string_from_name(&fc->job->names, cond.bound);
    return true;
}

MSF_API bool msf_conformance_equate(const MsfFile *file, size_t conf_index,
                                    size_t eq_index, MsfGenericEquate *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || conf_index >= sema->nconformances) return false;
    const MsfSemaConformance *c = &sema->conformances[conf_index];
    if (c->type >= sema->ntypes) return false;
    const MsfSemaType *td = &sema->types[c->type];
    if (td->own < 0) return false;
    size_t seen = 0;
    for (size_t e = 0; e < sema->nequates; e++) {
        if (sema->equates[e].scope == (uint32_t)td->own) {
            if (seen == eq_index) {
                out->left = msf_type_wrap(sema->equates[e].left, &fc->type_ctx);
                out->right = msf_type_wrap(sema->equates[e].right, &fc->type_ctx);
                return true;
            }
            seen++;
        }
    }
    return false;
}

/* --- 10.5 Literals, Accesses, Captures, Opaques, Wrappers, etc. ---------- */

static void fill_literal(const MsfFileContext *fc, const MsfSemaResult *sema,
                         const MsfSemaLiteralValue *l, MsfLiteral *out) {
    memset(out, 0, sizeof *out);
    out->node = l->node;
    out->kind = (MsfLiteralKind)l->kind;
    out->known = l->known;
    out->is_integer = l->integer;
    out->is_negative = l->negative;
    out->overflow = l->overflow;
    out->is_multiline = l->multiline;
    out->magnitude = l->magnitude;
    out->value = l->value;
    out->part_count = l->nparts;
    out->init_decl = target_to_decl(sema, l->init_target);
    out->interpolation_type = msf_type_wrap(l->interpolation, &fc->type_ctx);
    out->append_literal_decl = target_to_decl(sema, l->append_literal);
}

MSF_API bool msf_literal_get(const MsfFile *file, size_t index, MsfLiteral *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->nliterals) return false;
    fill_literal(fc, sema, &sema->literals[index], out);
    return true;
}

MSF_API bool msf_literal_at_node(const MsfFile *file, uint32_t node, MsfLiteral *out,
                                 size_t *out_index) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL) return false;
    const MsfSemaLiteralValue *l = msf_sema_literal_at(sema, node);
    if (l == NULL) return false;
    fill_literal(fc, sema, l, out);
    if (out_index != NULL) {
        *out_index = (size_t)(l - sema->literals);
    }
    return true;
}

MSF_API bool msf_literal_part(const MsfFile *file, size_t lit_index, uint32_t part_index,
                              MsfStringPart *out) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || out == NULL || lit_index >= sema->nliterals) return false;
    const MsfSemaLiteralValue *l = &sema->literals[lit_index];
    if (part_index >= l->nparts) return false;
    const MsfSemaStringPart *p = &sema->string_parts[l->parts + part_index];
    out->is_interpolation = p->interpolation;
    out->node = p->node;
    if (!p->interpolation && sema->literal_text != NULL) {
        out->text = (MsfString){ &sema->literal_text[p->text], p->length };
    } else {
        out->text = msf_string_empty();
    }
    return true;
}

static void fill_access(const MsfSemaResult *sema, const MsfSemaAccess *a, MsfAccess *out) {
    out->kind = (MsfWriteKind)a->how;
    out->node = a->node;
    out->token = a->at;
    out->steps = (a->nsteps > 0 && sema->access_steps != NULL) ? &sema->access_steps[a->steps] : NULL;
    out->step_count = a->nsteps;
}

MSF_API bool msf_access_get(const MsfFile *file, size_t index, MsfAccess *out) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || out == NULL || index >= sema->naccesses) return false;
    fill_access(sema, &sema->accesses[index], out);
    return true;
}

MSF_API bool msf_access_at_node(const MsfFile *file, uint32_t node, MsfAccess *out) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || out == NULL) return false;
    const MsfSemaAccess *a = msf_sema_access_at(sema, node);
    if (a == NULL) return false;
    fill_access(sema, a, out);
    return true;
}

MSF_API bool msf_capture_get(const MsfFile *file, size_t index, MsfCapture *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->ncaptures) return false;
    const MsfSemaCapture *c = &sema->captures[index];
    const MsfResultStorage *st = fc->storage;

    out->closure_node = c->closure;
    out->decl = c->decl;
    out->item_node = c->item;
    out->first_use_token = c->first_use;
    if (has_fact(c->facts, st->fact_weak_capture)) {
        out->kind = MSF_CAPTURE_WEAK;
    } else if (has_fact(c->facts, st->fact_unowned_unsafe)) {
        out->kind = MSF_CAPTURE_UNOWNED_UNSAFE;
    } else if (has_fact(c->facts, st->fact_unowned_safe)) {
        out->kind = MSF_CAPTURE_UNOWNED_SAFE;
    } else if (has_fact(c->facts, st->fact_unowned_capture)) {
        out->kind = MSF_CAPTURE_UNOWNED;
    } else {
        out->kind = MSF_CAPTURE_STRONG;
    }
    return true;
}

MSF_API uint32_t msf_captures_of_node(const MsfFile *file, uint32_t closure_node,
                                      size_t *out_first) {
    if (out_first != NULL) *out_first = 0;
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL) return 0;
    uint32_t first = 0;
    uint32_t n = msf_sema_captures_of(sema, closure_node, &first);
    if (n > 0 && out_first != NULL) {
        *out_first = (size_t)first;
    }
    return n;
}

MSF_API bool msf_opaque_get(const MsfFile *file, size_t index, MsfOpaque *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->nopaques) return false;
    const MsfSemaOpaque *o = &sema->opaques[index];
    out->decl = msf_sema_file_decl(sema, o->decl);
    out->underlying = msf_type_wrap(o->underlying, &fc->type_ctx);
    out->known = o->known;
    return true;
}

MSF_API bool msf_opaque_of_decl(const MsfFile *file, MsfDeclId decl, MsfOpaque *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || msf_decl_is_none(decl)) return false;
    uint32_t local = msf_sema_entry_decl(sema, decl);
    if (local == UINT32_MAX) return false;
    const MsfSemaOpaque *o = msf_sema_opaque_of(sema, local);
    if (o == NULL) return false;
    out->decl = decl;
    out->underlying = msf_type_wrap(o->underlying, &fc->type_ctx);
    out->known = o->known;
    return true;
}

static void fill_wrapper(const MsfFileContext *fc, const MsfSemaResult *sema,
                         const MsfSemaWrapper *w, MsfWrapper *out) {
    out->decl = msf_sema_file_decl(sema, w->decl);
    out->storage_decl = w->storage != UINT32_MAX ? msf_sema_file_decl(sema, w->storage) : msf_decl_none();
    out->projection_decl = w->projection != UINT32_MAX ? msf_sema_file_decl(sema, w->projection) : msf_decl_none();
    out->wrapper_type = msf_type_wrap(w->wrapper, &fc->type_ctx);
    out->projected_type = msf_type_wrap(w->projected, &fc->type_ctx);
    out->wrapped_value_decl = target_to_decl(sema, w->wrapped_value);
    out->projected_value_decl = target_to_decl(sema, w->projected_value);
    out->init_decl = target_to_decl(sema, w->init);
    out->uses_memberwise_init = w->memberwise;
}

MSF_API bool msf_wrapper_get(const MsfFile *file, size_t index, MsfWrapper *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->nwrappers) return false;
    fill_wrapper(fc, sema, &sema->wrappers[index], out);
    return true;
}

MSF_API bool msf_wrapper_of_decl(const MsfFile *file, MsfDeclId decl, MsfWrapper *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || msf_decl_is_none(decl)) return false;
    uint32_t local = msf_sema_entry_decl(sema, decl);
    if (local == UINT32_MAX) return false;
    for (size_t i = 0; i < sema->nwrappers; i++) {
        if (sema->wrappers[i].decl == local) {
            fill_wrapper(fc, sema, &sema->wrappers[i], out);
            return true;
        }
    }
    return false;
}

MSF_API bool msf_pattern_test_get(const MsfFile *file, size_t index, MsfPatternTest *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->ntests) return false;
    const MsfSemaPatternTest *t = &sema->tests[index];
    out->node = t->node;
    out->kind = (MsfPatternTestKind)t->how;
    out->subject = msf_type_wrap(t->subject, &fc->type_ctx);
    out->target_type = msf_type_wrap(t->type, &fc->type_ctx);
    return true;
}

MSF_API bool msf_pattern_test_at_node(const MsfFile *file, uint32_t node, MsfPatternTest *out) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || out == NULL) return false;
    for (size_t i = 0; i < sema->ntests; i++) {
        if (sema->tests[i].node == node) {
            return msf_pattern_test_get(file, i, out);
        }
    }
    return false;
}

MSF_API bool msf_override_get(const MsfFile *file, size_t index, MsfOverride *out) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || out == NULL || index >= sema->noverrides) return false;
    const MsfSemaOverride *o = &sema->overrides[index];
    out->decl = msf_sema_file_decl(sema, o->decl);
    out->overridden = o->overridden;
    out->known = o->known;
    return true;
}

MSF_API bool msf_override_of_decl(const MsfFile *file, MsfDeclId decl, MsfOverride *out) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL || out == NULL || msf_decl_is_none(decl)) return false;
    uint32_t local = msf_sema_entry_decl(sema, decl);
    if (local == UINT32_MAX) return false;
    const MsfSemaOverride *o = msf_sema_override_of(sema, local);
    if (o == NULL) return false;
    out->decl = decl;
    out->overridden = o->overridden;
    out->known = o->known;
    return true;
}

MSF_API bool msf_unknown_get(const MsfFile *file, size_t index, MsfUnknown *out) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || out == NULL || index >= sema->nunknowns) return false;
    const MsfSemaUnknown *u = &sema->unknowns[index];
    out->reason = (MsfUnknownReason)u->why;
    out->token = u->token;
    out->name = msf_string_from_name(&fc->job->names, u->name);
    return true;
}

/* ============================================================================
 * 11. Expression, Search, and Syntax Helpers
 * ============================================================================ */

MSF_API MsfType msf_node_type(const MsfFile *file, uint32_t node) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || sema->expr_tys == NULL || node >= sema->nexpr_tys) {
        return type_none();
    }
    return msf_type_wrap(sema->expr_tys[node], &fc->type_ctx);
}

MSF_API MsfType msf_node_thrown_type(const MsfFile *file, uint32_t node) {
    const MsfSemaResult *sema = file_sema(file);
    const MsfFileContext *fc = file_ctx(file);
    if (sema == NULL || sema->thrown_tys == NULL || sema->nthrown_tys == 0) {
        return type_none();
    }
    size_t lo = 0, hi = sema->nthrown_tys;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (sema->thrown_tys[mid].node < node) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < sema->nthrown_tys && sema->thrown_tys[lo].node == node) {
        return msf_type_wrap(sema->thrown_tys[lo].type, &fc->type_ctx);
    }
    return type_none();
}

MSF_API MsfDeclId msf_node_opaque_origin(const MsfFile *file, uint32_t node) {
    const MsfSemaResult *sema = file_sema(file);
    if (sema == NULL) return msf_decl_none();
    return msf_sema_hidden_by(sema, node);
}

static const MsfModule *find_module_by_name(const MsfResultStorage *st, const char *name) {
    if (st == NULL || name == NULL || name[0] == '\0') return NULL;
    const MsfModule *m = msf_session_module(st->session, name);
    if (m != NULL) return m;
    for (size_t i = 0; i < st->module_context_count; i++) {
        const MsfModule *cand = st->module_contexts[i].module;
        const char *cname = msf_module_name(cand);
        if (cname != NULL && strcmp(cname, name) == 0) {
            return cand;
        }
    }
    return NULL;
}

MSF_API uint32_t msf_find_decls(const MsfResult *result, const char *module, const char *name,
                                MsfDeclId *out, uint32_t cap) {
    if (result == NULL || name == NULL || name[0] == '\0') return 0;
    const MsfResultStorage *st = msf_storage_of(result);
    uint32_t len = (uint32_t)strlen(name);

    if (module != NULL && module[0] != '\0') {
        const MsfModule *m = find_module_by_name(st, module);
        if (m == NULL) return 0;
        return msf_module_tops_named(m, name, len, out, cap);
    }

    /* Search across all top-level file declarations when module == NULL. */
    uint32_t total = 0;
    for (size_t fi = 0; fi < st->pub.file_count; fi++) {
        const MsfFile *f = &st->files[fi];
        const MsfSemaResult *sema = file_sema(f);
        const MsfFileContext *fc = file_ctx(f);
        if (sema == NULL) continue;
        uint32_t nid = msf_names_find(&fc->job->names, (const uint8_t *)name, len);
        if (nid == UINT32_MAX) continue;
        for (size_t d = 0; d < sema->ndecls; d++) {
            if (sema->decls[d].scope == 0 && sema->decls[d].name == nid) {
                if (out != NULL && total < cap) {
                    out[total] = msf_sema_file_decl(sema, (uint32_t)d);
                }
                total++;
            }
        }
    }
    return total;
}

MSF_API uint32_t msf_find_members(const MsfResult *result, MsfDeclId type_decl, const char *name,
                                  MsfDeclId *out, uint32_t cap) {
    if (result == NULL || msf_decl_is_none(type_decl) || name == NULL || name[0] == '\0') {
        return 0;
    }
    const MsfResultStorage *st = msf_storage_of(result);
    uint32_t len = (uint32_t)strlen(name);

    if (type_decl.where == MSF_DECL_FILE) {
        const MsfFileContext *fc = storage_file_ctx(st, type_decl.file);
        if (fc == NULL || fc->job == NULL || !fc->job->bind_made) return 0;
        const MsfSemaResult *sema = &fc->job->bound;
        const MsfSemaType *td = find_file_type_for_decl(sema, type_decl.index);
        if (td == NULL || td->scope < 0) return 0;
        uint32_t nid = msf_names_find(&fc->job->names, (const uint8_t *)name, len);
        if (nid == UINT32_MAX) return 0;
        uint32_t total = 0;
        for (size_t d = 0; d < sema->ndecls; d++) {
            if (sema->decls[d].scope == (uint32_t)td->scope && sema->decls[d].name == nid) {
                if (out != NULL && total < cap) {
                    out[total] = msf_sema_file_decl(sema, (uint32_t)d);
                }
                total++;
            }
        }
        return total;
    }

    uint32_t tidx = 0;
    if (!find_module_type_for_decl(type_decl.module, type_decl, &tidx, NULL)) return 0;
    return msf_sema_type_members_named(type_decl.module, tidx, name, len, out, cap);
}

MSF_API MsfString msf_token_text(const MsfFile *file, uint32_t token) {
    if (file == NULL || file->source == NULL || token >= file->tokens.count) {
        return msf_string_empty();
    }
    const MsfToken *tok = &file->tokens.items[token];
    if ((size_t)tok->pos + (size_t)tok->len > file->source_length) {
        return msf_string_empty();
    }
    MsfString s = { file->source + tok->pos, (size_t)tok->len };
    return s;
}

MSF_API const char *msf_token_kind_name(uint16_t kind) {
    if (kind >= msf_lexer_tables_swift.nkinds) {
        return NULL;
    }
    return msf_lexer_tables_swift.kinds[kind].name;
}

MSF_API const char *msf_token_form_name(uint16_t kind, uint16_t form) {
    if (kind >= msf_lexer_tables_swift.nkinds || form == 0) {
        return NULL;
    }
    const MsfLexerKind *k = &msf_lexer_tables_swift.kinds[kind];
    return form < k->nforms ? k->forms[form] : NULL;
}

MSF_API const char *msf_node_kind_name(int32_t kind) {
    if (kind == MSF_NODE_LEAF) {
        return "Leaf";
    }
    if (kind < 0 || (uint32_t)kind >= msf_parser_tables_swift.nnodes) {
        return NULL;
    }
    return msf_parser_tables_swift.nodes[kind];
}

MSF_API bool msf_node_span(const MsfFile *file, uint32_t node, MsfSpan *out) {
    if (file == NULL || out == NULL || node >= file->syntax.node_count) {
        return false;
    }
    const MsfNode *n = &file->syntax.nodes[node];
    memset(out, 0, sizeof *out);
    if (n->first >= file->tokens.count || n->end == 0 || n->end > file->tokens.count ||
        n->first >= n->end) {
        return false;
    }
    const MsfToken *first = &file->tokens.items[n->first];
    const MsfToken *last = &file->tokens.items[n->end - 1];
    uint32_t last_len = (n->kind == MSF_NODE_LEAF && n->length > 0) ? n->length : last->len;
    out->start = first->pos;
    out->end = last->pos + last_len;
    out->start_line = first->line;
    out->start_column = first->col;
    out->end_line = last->line;
    out->end_column = last->col + last_len;
    return true;
}

