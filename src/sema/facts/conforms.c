/*
 * conforms.c
 *
 * Bind-time conformance entry wrappers (`type_conforms`, `type_conforms_name`,
 * `type_conforms_list`, `decl_lacks`), owner generic-parameter bound queries
 * (`declared_parameter_bounds`, `bind_owner_param_conforms`), AST-level compiler-synthesized
 * conformance eligibility (`synthesized`, `synthesis_blocked_by_member`,
 * `bind_implied_conformance`), protocol-name resolution (`protocols_meant`, `protocol_named`,
 * `add_refined`), and enum raw-type diagnostics (`check_raw_types`).
 *
 * Graph traversal and structural/nominal conformance evaluation live in the shared read-only
 * `query/conforms_query.c` engine.
 */

#include "internal.h"


bool is_protocol_kind(const Bind *bind, const MsfModule *module, uint32_t kind) {
    return names_is_protocol_kind(bind->rules, &module->names, kind);
}

static uint32_t refs_from_protocol_set(
    const Bind *bind,
    const ProtocolSet *set,
    SemaNameRef out_refs[MAX_PROTOCOLS]
) {
    uint32_t count = set->n < MAX_PROTOCOLS ? set->n : MAX_PROTOCOLS;
    for (uint32_t idx = 0; idx < count; idx++) {
        out_refs[idx] = name_ref_id(bind->names, set->names[idx]);
    }
    return count;
}

static uint32_t refs_from_spelling_list(
    const MsfSemaTables *rules,
    MsfSemaList list,
    SemaNameRef out_refs[MAX_PROTOCOLS]
) {
    uint32_t count = list.n < MAX_PROTOCOLS ? list.n : MAX_PROTOCOLS;
    for (uint32_t idx = 0; idx < count; idx++) {
        out_refs[idx] = name_ref_spelling(rules, list, idx);
    }
    return count;
}

static int32_t find_primary_type_here(const Bind *bind, uint32_t name) {
    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        if (bind->out->types[type_idx].name == name && !bind->out->types[type_idx].extends) {
            return (int32_t)type_idx;
        }
    }
    return -1;
}


/* ============================================================================
 * COMPILER-SYNTHESIZED CONFORMANCE ELIGIBILITY
 * ============================================================================ */

static bool has_under_rec(
    const Bind *bind,
    uint32_t node_id,
    uint32_t root_id,
    int32_t target_kind,
    int32_t kid_kind
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (node_id != root_id &&
        cur_node->kind != MSF_PARSER_LEAF &&
        msf_sema_chain_first(&bind->rules->by_members, cur_node->kind) >= 0) {
        return false;
    }
    if (cur_node->kind == target_kind && has_kid_of_kind(bind, cur_node, kid_kind)) {
        return true;
    }

    for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
        uint32_t child_id = kid(bind, cur_node, idx);
        if (node(bind, child_id)->kind != MSF_PARSER_LEAF &&
            has_under_rec(bind, child_id, root_id, target_kind, kid_kind)) {
            return true;
        }
    }
    return false;
}

bool has_under(const Bind *bind, uint32_t node_id, int32_t has_kind, int32_t kid_kind) {
    return has_under_rec(bind, node_id, node_id, has_kind, kid_kind);
}

static bool node_declares_type(const Bind *bind, uint32_t node_id) {
    for (size_t type_idx = 0;
         type_idx < bind->out->ntypes && type_idx < bind->type_kept.n;
         type_idx++) {
        if (bind->type_kept.v[type_idx].node == node_id) {
            return true;
        }
    }
    return false;
}

static bool is_plain_known_type(Bind *bind, uint32_t name) {
    return declared_once(bind, name) && !type_is_protocol(bind, name);
}

enum {
    FIRST_NOT_RAW,
    FIRST_RAW,
    FIRST_UNKNOWN
};

static int classify_first_inherited(Bind *bind, const MsfSemaType *type) {
    if (type->ninherits == 0) {
        return FIRST_NOT_RAW;
    }

    uint32_t parts[4];
    uint32_t part_count = protocols_meant(bind, bind->out->inherits[type->inherits], parts, 4);
    bool all_protocols = part_count > 0;
    for (uint32_t idx = 0; idx < part_count; idx++) {
        all_protocols &= type_is_protocol(bind, parts[idx]);
    }
    if (all_protocols) {
        return FIRST_NOT_RAW;
    }
    return (part_count == 1 && is_plain_known_type(bind, parts[0])) ? FIRST_RAW : FIRST_UNKNOWN;
}

static bool synthesis_rule_applies(
    Bind *bind,
    const MsfSemaSynthesizes *rule,
    int32_t decl_type_idx
) {
    if (rule->with >= 0 &&
        (decl_type_idx < 0 ||
         !msf_sema_facts_has(bind->out->types[decl_type_idx].facts, (unsigned)rule->with))) {
        return false;
    }
    if (rule->when == MSF_SEMA_SYNTH_ALWAYS || decl_type_idx < 0) {
        return true;
    }
    if (rule->when == MSF_SEMA_SYNTH_NOT_HAS) {
        return !has_under(bind, bind->type_kept.v[decl_type_idx].node, rule->has, rule->has_kid);
    }

    int first = classify_first_inherited(bind, &bind->out->types[decl_type_idx]);
    if (first == FIRST_UNKNOWN) {
        return true;
    }
    return (rule->when == MSF_SEMA_SYNTH_RAW) == (first == FIRST_RAW);
}


/* ============================================================================
 * OWNER GENERIC PARAMETER BOUNDS
 * ============================================================================ */

int declared_parameter_bounds(
    Bind *bind,
    const MsfSemaType *owner,
    uint32_t param_name,
    uint32_t *bounds_out
) {
    size_t type_idx = (size_t)(owner - bind->out->types);
    int32_t own_scope = type_idx < bind->type_kept.n
        ? bind->opened[bind->type_kept.v[type_idx].node]
        : -1;
    if (own_scope < 0) {
        return -1;
    }

    uint32_t count = 0;
    for (size_t decl_idx = 0;
         decl_idx < bind->out->ndecls && count < MAX_PROTOCOLS;
         decl_idx++) {
        const MsfDecl *decl = &bind->out->decls[decl_idx];
        if (!decl->parameter ||
            decl->scope != (uint32_t)own_scope ||
            decl->name != param_name ||
            decl->typed_node == UINT32_MAX ||
            decl->typed_node == decl->node ||
            decl->typed_node == bind->parent[decl->node] ||
            names_no_type(bind, decl->typed_node)) {
            continue;
        }

        uint32_t named = each_type_names(
            bind,
            decl->typed_node,
            bounds_out + count,
            MAX_PROTOCOLS - count
        );
        count += named;
        if (named == 0) {
            MsfSemaTy decl_type = msf_sema_ty_is_metatype(decl->type)
                ? msf_sema_ty_inner(bind->out->tyargs, decl->type)
                : decl->type;
            if (decl_type.kind == MSF_SEMA_TY_GENERIC_PARAM) {
                bounds_out[count++] = decl_type.bound;
            } else if ((decl_type.kind == MSF_SEMA_TY_NOMINAL ||
                        decl_type.kind == MSF_SEMA_TY_EXISTENTIAL) &&
                       decl_type.name != param_name) {
                bounds_out[count++] = decl_type.name;
            } else {
                bounds_out[count++] = MSF_SEMA_NO_NAME;
            }
        }
    }

    uint32_t extra = where_bounds(
        bind,
        (uint32_t)own_scope,
        param_name,
        bounds_out + count,
        MAX_PROTOCOLS - count
    );
    return (int)(count + extra);
}

int bind_owner_param_conforms(
    Bind *bind,
    const MsfSemaType *owner,
    uint32_t param_name,
    const SemaNameRef *wanted,
    uint32_t nwanted,
    uint16_t unknown_fact,
    uint16_t skip_fact
) {
    uint32_t bounds[MAX_PROTOCOLS];
    int declared = declared_parameter_bounds(bind, owner, param_name, bounds);
    if (declared < 0) {
        return -1;
    }

    uint32_t count = (uint32_t)declared;
    CondBuf conds = { 0 };
    for (uint32_t want_idx = 0; want_idx < nwanted; want_idx++) {
        if (conditional_conformance_ref(bind, owner->name, wanted[want_idx], &conds) != 1) {
            continue;
        }
        const MsfSemaCondition *items = cond_buf_cdata(&conds);
        for (uint32_t cond_idx = 0; cond_idx < conds.count && count < MAX_PROTOCOLS; cond_idx++) {
            if (items[cond_idx].name == param_name) {
                bounds[count++] = items[cond_idx].bound;
            }
        }
    }
    cond_buf_free(&conds);

    ConformsQueryOpts opts = {
        .bind = bind,
        .wanted = wanted,
        .nwanted = nwanted,
        .unknown_fact = unknown_fact,
        .skip_fact = skip_fact,
    };

    int result = 0;
    for (uint32_t idx = 0; idx < count; idx++) {
        int one = bounds[idx] == MSF_SEMA_NO_NAME
            ? -1
            : conforms_query_name(&opts, name_ref_id(bind->names, bounds[idx]), true, 0);
        if (one > 0) {
            return 1;
        }
        if (one < 0) {
            result = -1;
        }
    }
    return result;
}


/* ============================================================================
 * MEMBER AND CASE PAYLOAD CONFORMANCE FOR SYNTHESIS
 * ============================================================================ */

int type_conforms(
    Bind *bind,
    const MsfSemaType *owner,
    MsfSemaTy ty,
    const ProtocolSet *wanted,
    int depth
) {
    SemaNameRef refs[MAX_PROTOCOLS];
    uint32_t ref_count = refs_from_protocol_set(bind, wanted, refs);
    ConformsQueryOpts opts = {
        .bind = bind,
        .owner = owner,
        .wanted = refs,
        .nwanted = ref_count,
        .unknown_fact = wanted->unknown,
        .skip_fact = wanted->skip_fact,
        .force_structural = wanted->force_structural,
        .seen = wanted->seen,
    };
    return conforms_query_ty(&opts, ty, depth);
}

static int member_type_conforms(
    Bind *bind,
    uint32_t type_node,
    const ConformsQueryOpts *opts,
    int depth
) {
    size_t saved_args = bind->out->ntyargs;
    int result = conforms_query_ty(opts, type_node_ty(bind, NULL, type_node, 0), depth);
    bind->out->ntyargs = saved_args;
    return result;
}

void each_element(
    Bind *bind,
    size_t type_idx,
    int16_t element_kind,
    ElementVisit visit,
    void *ctx
) {
    SemaWalkFrame stack[MSF_SEMA_MAX_DEPTH + 16];
    uint32_t depth = 0;
    uint32_t root_id = bind->type_kept.v[type_idx].node;
    const MsfParserNode *root_node = node(bind, root_id);

    if (root_node->kind == element_kind) {
        (void)visit(bind, root_node, ctx);
        return;
    }
    if (root_node->kind == MSF_PARSER_LEAF) {
        return;
    }
    stack[depth++] = (SemaWalkFrame){.node = root_id, .next_child = 0, .flag = false};

    while (depth > 0) {
        SemaWalkFrame *frame = &stack[depth - 1];
        const MsfParserNode *cur_node = node(bind, frame->node);
        if (frame->next_child >= cur_node->nkids) {
            depth--;
            continue;
        }
        uint32_t child_id = kid(bind, cur_node, frame->next_child++);
        const MsfParserNode *child_node = node(bind, child_id);
        if (child_node->kind == element_kind) {
            if (!visit(bind, child_node, ctx)) {
                return;
            }
            continue;
        }
        if (child_node->kind != MSF_PARSER_LEAF && !node_declares_type(bind, child_id)) {
            if (depth < sizeof(stack) / sizeof(stack[0])) {
                stack[depth++] = (SemaWalkFrame){.node = child_id, .next_child = 0, .flag = false};
            } else {
                note_limit_at_node(bind, child_id);
            }
        }
    }
}

typedef struct {
    const ConformsQueryOpts *opts;
    int conforms;
    int depth;
} CaseTypes;

static bool case_types_conform(Bind *bind, const MsfParserNode *element, void *ctx) {
    CaseTypes *cases = ctx;
    uint32_t params_id = kid_in(bind, element, bind->rules->membertypes.params_field);
    const MsfParserNode *tuple = params_id == UINT32_MAX ? NULL : node(bind, params_id);
    const MsfSemaTupleOf *rule = tuple != NULL ? tuple_rule(bind, tuple->kind) : NULL;
    if (rule == NULL) {
        return true;
    }

    U32Buf values = { 0 };
    U32Buf labels = { 0 };
    uint32_t count = tuple_elements(bind, tuple, rule, &values, &labels);
    const uint32_t *val_items = u32_buf_cdata(&values);
    bool keep_going = true;

    for (uint32_t idx = 0; idx < count; idx++) {
        int one = val_items[idx] == UINT32_MAX
            ? 1
            : member_type_conforms(bind, val_items[idx], cases->opts, cases->depth);
        if (one == 0) {
            cases->conforms = 0;
            keep_going = false;
            break;
        }
        if (one < 0) {
            cases->conforms = -1;
        }
    }

    u32_buf_free(&values);
    u32_buf_free(&labels);
    return keep_going;
}

bool bound_by(Bind *bind, uint32_t holder_node, uint32_t declared_node) {
    uint32_t value_node = kid_in(bind, node(bind, holder_node), bind->rules->stored.value);
    for (uint32_t anc = bind->parent[declared_node];
         anc != UINT32_MAX && anc != value_node;
         anc = bind->parent[anc]) {
        if (anc == holder_node) {
            return true;
        }
    }
    return false;
}

static int bound_types_conform(
    Bind *bind,
    int32_t member_scope,
    uint32_t holder_node,
    const ConformsQueryOpts *opts,
    int depth
) {
    int result = 1;
    size_t saved_args = bind->out->ntyargs;
    const FileDecls *fd = member_scope >= 0 ? file_decls(bind) : NULL;

    for (int32_t decl_id = fd != NULL ? chain(&fd->by_scope, (uint32_t)member_scope) : -1;
         decl_id >= 0 && result != 0;
         decl_id = fd->by_scope.next[decl_id]) {
        const MsfDecl *decl = &bind->out->decls[decl_id];
        if (decl->implicit || !bound_by(bind, holder_node, decl->node)) {
            continue;
        }
        int one = conforms_query_ty(opts, decl_ty(bind, (uint32_t)decl_id), depth);
        if (one < 0 && result > 0) {
            result = -1;
        }
        if (one == 0) {
            result = 0;
        }
    }

    bind->out->ntyargs = saved_args;
    return result;
}

static int members_conformance(
    Bind *bind,
    size_t type_idx,
    SemaNameRef protocol_ref,
    uint16_t unknown_fact,
    ConformsSeenRef *seen,
    int depth
) {
    const MsfSemaMemberTypes *rule_types = &bind->rules->membertypes;
    const MsfSemaType *type = &bind->out->types[type_idx];
    if (rule_types->element < 0) {
        return -1;
    }

    ConformsQueryOpts opts = {
        .bind = bind,
        .owner = type,
        .wanted = &protocol_ref,
        .nwanted = 1,
        .unknown_fact = unknown_fact,
        .seen = seen,
    };

    int result = 1;
    U32Buf holders = { 0 };
    uint32_t count = member_holders(
        bind,
        bind->type_kept.v[type_idx].node,
        rule_types->in,
        rule_types->facts,
        rule_types->but,
        &holders
    );
    const uint32_t *holder_items = u32_buf_cdata(&holders);
    const FileDecls *fd = (count != 0 && type->scope >= 0) ? file_decls(bind) : NULL;

    for (uint32_t idx = 0; idx < count; idx++) {
        uint32_t holder = holder_items[idx];
        uint32_t written = kid_in(bind, node(bind, holder), rule_types->by);
        bool is_pattern = false;

        for (int32_t decl_id = fd != NULL ? chain(&fd->by_scope, (uint32_t)type->scope) : -1;
             decl_id >= 0 && !is_pattern;
             decl_id = fd->by_scope.next[decl_id]) {
            is_pattern = !bind->out->decls[decl_id].implicit &&
                         bind->parent[bind->out->decls[decl_id].node] != holder &&
                         bound_by(bind, holder, bind->out->decls[decl_id].node);
        }

        int one = (written != UINT32_MAX && !is_pattern)
            ? member_type_conforms(bind, written, &opts, depth)
            : bound_types_conform(bind, type->scope, holder, &opts, depth);
        if (one == 0) {
            u32_buf_free(&holders);
            return 0;
        }
        if (one < 0) {
            result = -1;
        }
    }
    u32_buf_free(&holders);

    CaseTypes cases = { &opts, 1, depth };
    each_element(bind, type_idx, rule_types->element, case_types_conform, &cases);
    if (cases.conforms == 0) {
        return 0;
    }
    return cases.conforms < 0 ? -1 : result;
}

static bool members_conform(Bind *bind, size_t type_idx, uint32_t protocol) {
    return members_conformance(bind, type_idx, name_ref_id(bind->names, protocol), 0, NULL, 0) != 0;
}

static uint32_t synth_candidate_mask(const Bind *bind, uint32_t protocol) {
    const MsfSemaTables *rules = bind->rules;
    uint32_t mask = rules->synth_proto_wildcard_mask;
    if (rules->nsynth_proto == 0 && rules->nsynthesizes > 0 && mask == 0) {
        return rules->nsynthesizes >= 32 ? UINT32_MAX : ((1u << rules->nsynthesizes) - 1u);
    }
    for (uint32_t i = 0; i < rules->nsynth_proto; i++) {
        if (vocab_equals_name(bind, rules->synth_proto_vocab[i], protocol)) {
            mask |= rules->synth_proto_mask[i];
            break;
        }
    }
    return mask;
}

bool synthesized(Bind *bind, uint32_t type_name, uint32_t protocol, uint32_t requirement) {
    uint32_t kind = MSF_SEMA_NO_NAME;
    bool is_final = false;
    if (!kind_of_type(bind, type_name, &kind, &is_final)) {
        return true;
    }

    uint32_t candidates = synth_candidate_mask(bind, protocol);
    if (candidates == 0) {
        return false;
    }
    uint32_t wildcard_mask = bind->rules->synth_proto_wildcard_mask;
    int32_t decl_type_idx = find_primary_type_here(bind, type_name);
    while (candidates != 0) {
        uint32_t rule_idx = (uint32_t)__builtin_ctz(candidates);
        candidates &= candidates - 1u;
        const MsfSemaSynthesizes *rule = &bind->rules->synthesizes[rule_idx];
        if (((wildcard_mask & (1u << rule_idx)) != 0 &&
             !spelled_in(bind, rule->protocols, protocol)) ||
            !spelled_in(bind, rule->kinds, kind) ||
            (rule->only.n != 0 && !spelled_in(bind, rule->only, requirement))) {
            continue;
        }
        if (!synthesis_rule_applies(bind, rule, decl_type_idx)) {
            continue;
        }
        if (!rule->members || decl_type_idx < 0 || members_conform(bind, (size_t)decl_type_idx, protocol)) {
            return true;
        }
    }
    return false;
}

bool synthesis_blocked_by_member(Bind *bind, uint32_t type_name, uint32_t protocol) {
    uint32_t kind = MSF_SEMA_NO_NAME;
    bool is_final = false;
    int32_t decl_type_idx = find_primary_type_here(bind, type_name);
    if (decl_type_idx < 0 || !kind_of_type(bind, type_name, &kind, &is_final)) {
        return false;
    }

    uint32_t candidates = synth_candidate_mask(bind, protocol) & bind->rules->synth_members_mask;
    uint32_t wildcard_mask = bind->rules->synth_proto_wildcard_mask;
    while (candidates != 0) {
        uint32_t rule_idx = (uint32_t)__builtin_ctz(candidates);
        candidates &= candidates - 1u;
        const MsfSemaSynthesizes *rule = &bind->rules->synthesizes[rule_idx];
        if (((wildcard_mask & (1u << rule_idx)) == 0 ||
             spelled_in(bind, rule->protocols, protocol)) &&
            spelled_in(bind, rule->kinds, kind) &&
            synthesis_rule_applies(bind, rule, decl_type_idx)) {
            return !members_conform(bind, (size_t)decl_type_idx, protocol);
        }
    }
    return false;
}

static TextSlice name_ref_raw_slice(SemaNameRef ref) {
    if (ref.names == NULL) {
        return (TextSlice) { ref.u.raw, ref.len };
    }
    if (ref.u.id == MSF_SEMA_NO_NAME) {
        return (TextSlice) { NULL, 0 };
    }
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(ref.names, ref.u.id, &length);
    return (TextSlice) { text, text != NULL ? length : 0 };
}

int bind_implied_conformance(
    Bind *bind,
    const SemaNameRef *wanted,
    uint32_t nwanted,
    TextSlice kind,
    int32_t decl_type_idx,
    uint16_t unknown_fact,
    uint16_t skip_fact,
    ConformsSeenRef *seen,
    int depth
) {
    int result = 0;
    for (uint32_t idx = 0; idx < bind->rules->nimplied_synthesizes; idx++) {
        const MsfSemaSynthesizes *rule =
            &bind->rules->synthesizes[bind->rules->implied_synthesizes[idx]];
        if (!slice_in_list(bind->rules, rule->kinds, kind)) {
            continue;
        }
        for (uint32_t want_idx = 0; want_idx < nwanted; want_idx++) {
            TextSlice want_slice = name_ref_raw_slice(wanted[want_idx]);
            if (!slice_in_list(bind->rules, rule->protocols, want_slice) ||
                (decl_type_idx >= 0 && !synthesis_rule_applies(bind, rule, decl_type_idx))) {
                continue;
            }

            int members = (!rule->members || decl_type_idx < 0)
                ? 1
                : members_conformance(
                      bind,
                      (size_t)decl_type_idx,
                      wanted[want_idx],
                      unknown_fact,
                      (nwanted == 1 && skip_fact == 0) ? seen : NULL,
                      depth + 1
                  );
            if (members > 0) {
                return 1;
            }
            if (members < 0) {
                result = -1;
            }
        }
    }
    return result;
}


/* ============================================================================
 * BIND-TIME CONFORMANCE ENTRY POINTS AND PROTOCOL RESOLUTION
 * ============================================================================ */

bool type_conforms_name(Bind *bind, uint32_t name, uint32_t protocol) {
    SemaNameRef want_ref = name_ref_id(bind->names, protocol);
    ConformsQueryOpts opts = { .bind = bind, .wanted = &want_ref, .nwanted = 1 };
    return conforms_query_name(&opts, name_ref_id(bind->names, name), false, 0) > 0;
}

bool type_conforms_list(
    Bind *bind,
    MsfSemaTy ty,
    MsfSemaList names,
    MsfSemaFactId unless_fact,
    bool structural
) {
    SemaNameRef refs[MAX_PROTOCOLS];
    uint32_t ref_count = refs_from_spelling_list(bind->rules, names, refs);
    ConformsQueryOpts opts = {
        .bind = bind,
        .wanted = refs,
        .nwanted = ref_count,
        .skip_fact = unless_fact >= 0 ? (uint16_t)(unless_fact + 1) : 0,
        .force_structural = structural,
    };
    return conforms_query_ty(&opts, ty, 0) > 0;
}

bool decl_lacks(Bind *bind, uint32_t decl_idx, const MsfSemaFact *rule, uint32_t *type_spelled) {
    if (decl_idx == UINT32_MAX || decl_idx >= bind->out->ndecls) {
        return false;
    }

    MsfSemaTy ty = decl_ty(bind, decl_idx);
    if (ty.calls) {
        ty = function_value_ty(bind, decl_idx);
    }
    if (ty.kind == MSF_SEMA_TY_NONE && bind->out->decl_tys != NULL) {
        ty = bind->out->decl_tys[decl_idx];
    }
    if (!ty_is_resolved(ty) || ty.guess || ty.calls) {
        return false;
    }

    SemaNameRef refs[MAX_PROTOCOLS];
    uint32_t ref_count = refs_from_spelling_list(bind->rules, rule->lacks, refs);
    ConformsQueryOpts opts = {
        .bind = bind,
        .wanted = refs,
        .nwanted = ref_count,
        .unknown_fact = rule->lacks_unless >= 0 ? (uint16_t)(rule->lacks_unless + 1) : 0,
    };
    if (conforms_query_ty(&opts, ty, 0) != 0) {
        return false;
    }

    *type_spelled = ty_spelled(bind, ty, true);
    return *type_spelled != MSF_SEMA_NO_NAME;
}

static bool copy_name_bytes(
    const Bind *bind,
    uint32_t name,
    uint8_t copy[MAX_NAME],
    uint32_t *length_out
) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    if (text == NULL || length > MAX_NAME) {
        return false;
    }
    memcpy(copy, text, length);
    *length_out = length;
    return true;
}

uint32_t protocols_meant(Bind *bind, uint32_t name, uint32_t *out_parts, uint32_t room) {
    uint32_t length = 0;
    uint32_t count = 0;
    uint8_t copy[MAX_NAME];
    if (!copy_name_bytes(bind, name, copy, &length)) {
        return 0;
    }

    SemaNameRef refs[MAX_MEANT];
    uint32_t ref_count = protocols_meant_refs(
        bind,
        (TextSlice) { copy, length },
        refs,
        room < MAX_MEANT ? room : MAX_MEANT
    );
    for (uint32_t idx = 0; idx < ref_count; idx++) {
        uint32_t part = msf_names_add_from(bind->names, refs[idx].names, refs[idx].u.id);
        if (part != UINT32_MAX) {
            out_parts[count++] = part;
        }
    }
    if (count == 0 && room != 0) {
        out_parts[count++] = name;
    }
    return count;
}

bool protocol_named(Bind *bind, uint32_t name, Protocol *found) {
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &length);
    if (text == NULL) {
        return false;
    }

    uint8_t copy_inline[MAX_NAME];
    uint8_t *copy_heap = NULL;
    uint8_t *copy = copy_inline;
    if (length > sizeof copy_inline) {
        copy_heap = malloc(length);
        if (copy_heap == NULL) {
            bind->out->out_of_memory = true;
            return false;
        }
        copy = copy_heap;
    }
    if (length != 0) {
        memcpy(copy, text, length);
    }

    found->type = NULL;
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t in_table = msf_names_find(&module->names, copy, length);
        for (int32_t idx = in_table == UINT32_MAX ? -1 : chain(&module->types_by_name, in_table);
             idx >= 0;
             idx = module->types_by_name.next[idx]) {
            const ModuleType *mod_type = &module->types.v[idx];
            if (mod_type->extends) {
                continue;
            }
            if (found->type != NULL || mod_type->nested) {
                free(copy_heap);
                return false;
            }
            *found = (Protocol) { module, mod_type };
        }
    }
    free(copy_heap);
    return found->type != NULL && is_protocol_kind(bind, found->module, found->type->kind);
}

static bool is_synthesized_by_members(Bind *bind, uint32_t protocol) {
    uint32_t candidates = synth_candidate_mask(bind, protocol) & bind->rules->synth_members_mask;
    if (candidates == 0) {
        return false;
    }
    uint32_t wildcard_mask = bind->rules->synth_proto_wildcard_mask;
    if ((candidates & ~wildcard_mask) != 0) {
        return true;
    }
    while (candidates != 0) {
        uint32_t rule_idx = (uint32_t)__builtin_ctz(candidates);
        candidates &= candidates - 1u;
        if (spelled_in(bind, bind->rules->synthesizes[rule_idx].protocols, protocol)) {
            return true;
        }
    }
    return false;
}

uint32_t add_refined(Bind *bind, uint32_t *protocols, uint32_t count, uint32_t room) {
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
            bool already_seen = false;
            for (uint32_t seen_idx = 0; seen_idx < count && !already_seen; seen_idx++) {
                already_seen = protocols[seen_idx] == refined;
            }
            if (refined != UINT32_MAX && !already_seen && is_synthesized_by_members(bind, refined)) {
                protocols[count++] = refined;
            }
        }
    }
    return count;
}


/* ============================================================================
 * ENUM RAW-TYPE DIAGNOSTICS
 * ============================================================================ */

static uint32_t find_raw_type_token(Bind *bind, size_t type_idx, uint32_t raw_name) {
    const TypeKept *kept = &bind->type_kept.v[type_idx];
    const MsfParserNode *declaration = node(bind, kept->node);
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(bind->names, raw_name, &length);

    for (uint32_t tok_idx = kept->name_token + 1; tok_idx < declaration->end; tok_idx++) {
        if (same_bytes(
                bind->src + bind->tokens[tok_idx].pos,
                bind->tokens[tok_idx].len,
                text,
                length
            )) {
            return tok_idx;
        }
    }
    return UINT32_MAX;
}

static void report_raw_type_diag(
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

typedef struct {
    const MsfSemaRawType *rule;
    bool has_arguments;
} CaseArguments;

static bool report_case_with_arguments(Bind *bind, const MsfParserNode *element, void *ctx) {
    CaseArguments *cases = ctx;
    if (kid_in(bind, element, cases->rule->params_field) != UINT32_MAX) {
        cases->has_arguments = true;
        report_raw_type_diag(
            bind,
            cases->rule->arguments,
            element->first,
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME
        );
    }
    return true;
}

static bool report_case_arguments(Bind *bind, size_t type_idx) {
    CaseArguments cases = { &bind->rules->rawtype, false };
    each_element(bind, type_idx, cases.rule->element, report_case_with_arguments, &cases);
    return cases.has_arguments;
}

static void check_raw_type(
    Bind *bind,
    size_t type_idx,
    const ConformsQueryOpts *literal_opts,
    const ConformsQueryOpts *equatable_opts
) {
    const MsfSemaRawType *raw_rule = &bind->rules->rawtype;
    const MsfSemaType *type = &bind->out->types[type_idx];
    if (type->extends ||
        type->ninherits == 0 ||
        type->kind == MSF_SEMA_NO_NAME ||
        !spelled_in(bind, bind->rules->requirements.raw, type->kind) ||
        classify_first_inherited(bind, type) != FIRST_RAW) {
        return;
    }

    uint32_t raw_name = bind->out->inherits[type->inherits];
    uint32_t at_tok = find_raw_type_token(bind, type_idx, raw_name);
    if (at_tok == UINT32_MAX) {
        return;
    }

    SemaNameRef raw_ref = name_ref_id(bind->names, raw_name);
    int is_literal = conforms_query_name(literal_opts, raw_ref, false, 0);
    int is_equatable = conforms_query_name(equatable_opts, raw_ref, false, 0);
    bool has_arguments = report_case_arguments(bind, type_idx);

    if (is_literal == 0) {
        report_raw_type_diag(
            bind,
            raw_rule->not_literal,
            at_tok,
            raw_name,
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME
        );
    }
    if (is_literal == 0 || is_equatable == 0 || has_arguments) {
        report_raw_type_diag(
            bind,
            raw_rule->not_raw,
            at_tok,
            type->name,
            raw_name,
            MSF_SEMA_NO_NAME
        );
    }
    if (is_equatable == 0) {
        report_raw_type_diag(
            bind,
            raw_rule->not_equatable,
            at_tok,
            raw_name,
            MSF_SEMA_NO_NAME,
            MSF_SEMA_NO_NAME
        );
    }
}

void check_raw_types(Bind *bind) {
    const MsfSemaRawType *raw_rule = &bind->rules->rawtype;
    if (raw_rule->element < 0) {
        return;
    }

    SemaNameRef literal_refs[MAX_PROTOCOLS];
    uint32_t literal_count = refs_from_spelling_list(bind->rules, raw_rule->literal, literal_refs);
    SemaNameRef eq_ref = name_ref_raw(
        (const uint8_t *)bind->rules->text + raw_rule->equatable,
        raw_rule->nequatable
    );
    ConformsQueryOpts literal_opts = {
        .bind = bind,
        .wanted = literal_refs,
        .nwanted = literal_count,
    };
    ConformsQueryOpts equatable_opts = {
        .bind = bind,
        .wanted = &eq_ref,
        .nwanted = 1,
    };

    for (size_t type_idx = 0; type_idx < bind->out->ntypes; type_idx++) {
        check_raw_type(bind, type_idx, &literal_opts, &equatable_opts);
    }
}
