/*
 * type_walk.c
 *
 * Level-by-level inheritance, extension, and protocol graph traversal (`walk_types`), protocol
 * reachability (`type_reaches`, `type_reaches_name`), `Self`-rooted protocol equations
 * (`equated_member_chain`, `equated_self_type`, `protocol_requirements_collect`), member and
 * outer-generic lookup (`look_in_types`), and conformance witness scanning (`witnesses_of`).
 */

#include "internal.h"


/* ============================================================
 * TYPE GRAPH TRAVERSAL (`walk_types`)
 * ============================================================ */

typedef struct {
    bool (*visit)(Bind *bind, uint32_t mod_idx, uint32_t type_idx, void *ctx);
    bool (*passes)(
        Bind *bind,
        uint32_t mod_idx,
        uint32_t type_idx,
        uint32_t inherit_idx,
        void *ctx
    );
    void *ctx;
    bool declared_only; /* skip `where Self: P` extension requirements */
    bool within_self;   /* walking from inside the root type's own body */
} TypeWalk;

typedef struct {
    uint32_t names[64];
    uint32_t count;
} DeclaredProtocols;


static bool collect_declared_protocol_visit(
    Bind *bind,
    uint32_t mod_idx,
    uint32_t type_idx,
    void *ctx
) {
    DeclaredProtocols *declared = ctx;
    const MsfModule *module = bind->universe[mod_idx];
    uint32_t name = msf_names_add_from(
        bind->names,
        &module->names,
        module->types.v[type_idx].name
    );
    if (name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return false;
    }

    for (uint32_t i = 0; i < declared->count; i++) {
        if (declared->names[i] == name) {
            return true;
        }
    }
    if (declared->count < sizeof declared->names / sizeof *declared->names) {
        declared->names[declared->count++] = name;
    }
    return true;
}


static bool type_declares_member_or_param(
    const Bind *bind,
    const uint8_t *type_text,
    uint32_t type_len,
    const uint8_t *member_text,
    uint32_t member_len
) {
    for (size_t u = 0; u < bind->nuniverse; u++) {
        const MsfModule *module = bind->universe[u];
        uint32_t id = msf_names_find(&module->names, type_text, type_len);

        for (int32_t t = id == UINT32_MAX ? -1 : chain(&module->types_by_name, id);
             t >= 0;
             t = module->types_by_name.next[t]) {
            const ModuleType *mod_type = &module->types.v[t];

            for (uint32_t k = 0; k < mod_type->nmembers; k++) {
                uint32_t len = 0;
                const uint8_t *text = msf_names_text(
                    &module->names,
                    module->members.v[mod_type->members + k].name,
                    &len
                );
                if (same_bytes(text, len, member_text, member_len)) {
                    return true;
                }
            }

            for (uint32_t k = 0; k < mod_type->nparams; k++) {
                uint32_t len = 0;
                const uint8_t *text = msf_names_text(
                    &module->names,
                    module->params.v[mod_type->params + k],
                    &len
                );
                if (same_bytes(text, len, member_text, member_len)) {
                    return true;
                }
            }
        }
    }

    return false;
}


/*
 * Checks whether `root` could conform to `protocol` via an unexposed SDK conformance by verifying
 * that `protocol` is indeed a protocol and `root` provides every associated type `protocol` owns.
 */
static bool root_may_conform_to_protocol(
    const Bind *bind,
    const uint8_t *root_text,
    uint32_t root_len,
    const uint8_t *proto_text,
    uint32_t proto_len
) {
    bool found_protocol = false;

    for (size_t u = 0; u < bind->nuniverse; u++) {
        const MsfModule *module = bind->universe[u];
        uint32_t id = msf_names_find(&module->names, proto_text, proto_len);

        for (int32_t t = id == UINT32_MAX ? -1 : chain(&module->types_by_name, id);
             t >= 0;
             t = module->types_by_name.next[t]) {
            const ModuleType *mod_type = &module->types.v[t];
            if (mod_type->extends) {
                continue;
            }

            if (!mod_type->is_protocol) {
                return false;
            }

            found_protocol = true;
            for (uint32_t k = 0; k < mod_type->nmembers; k++) {
                const ModuleDecl *member = &module->members.v[mod_type->members + k];
                uint32_t len = 0;
                const uint8_t *text = msf_names_text(&module->names, member->name, &len);
                if (member->parameter &&
                    !type_declares_member_or_param(bind, root_text, root_len, text, len)) {
                    return false;
                }
            }
        }
    }

    return found_protocol;
}


static bool walk_types(
    Bind *bind,
    uint32_t type_name,
    const TypeWalk *walk,
    bool *open,
    bool *found
);


static bool name_is_among(const uint32_t *names, uint32_t count, uint32_t name) {
    for (uint32_t i = 0; i < count; i++) {
        if (names[i] == name) {
            return true;
        }
    }
    return false;
}


static bool collect_declared_inherits(
    Bind *bind,
    uint32_t type_name,
    DeclaredProtocols *declared
) {
    for (size_t i = 0; i < bind->declared_of.n; i++) {
        const DeclaredOf *entry = &bind->declared_of.v[i];
        if (entry->type_name != type_name) {
            continue;
        }
        memcpy(
            declared->names,
            &bind->declared_names.v[entry->first],
            entry->count * sizeof *declared->names
        );
        declared->count = entry->count;
        return true;
    }

    TypeWalk walk = {
        .visit = collect_declared_protocol_visit,
        .passes = NULL,
        .ctx = declared,
        .declared_only = true,
        .within_self = false
    };
    bool open = false;
    if (!walk_types(bind, type_name, &walk, &open, NULL)) {
        return false;
    }

    DeclaredOf entry = {
        .type_name = type_name,
        .first = (uint32_t)bind->declared_names.n,
        .count = declared->count
    };
    for (uint32_t i = 0; i < declared->count; i++) {
        VEC_APPEND(bind->out, bind->declared_names, declared->names[i]);
    }
    VEC_APPEND(bind->out, bind->declared_of, entry);
    return true;
}


static bool walk_types(
    Bind *bind,
    uint32_t type_name,
    const TypeWalk *walk,
    bool *open,
    bool *found
) {
    DeclaredProtocols inherited = { { 0 }, 0 };
    bool protocol_root = !walk->declared_only && !walk->within_self && type_is_protocol(bind, type_name);
    if (protocol_root && !collect_declared_inherits(bind, type_name, &inherited)) {
        return false;
    }

    bind->generation++;
    size_t first = 0;
    size_t tail = 0;
    uint32_t len = 0;
    bool any = false;
    const uint8_t *text = msf_names_text(bind->names, type_name, &len);

    uint8_t root_inline[256];
    uint8_t *root_heap = NULL;
    uint8_t *root = root_inline;
    if (len > sizeof root_inline) {
        root_heap = malloc(len);
        if (root_heap == NULL) {
            bind->out->out_of_memory = true;
            return false;
        }
        root = root_heap;
    }
    uint32_t root_len = len;
    if (root_len != 0) {
        memcpy(root, text, root_len);
    }

    bind_queue_name(bind, text, len, &tail, &any);
    *open |= !any;
    if (found != NULL) {
        *found |= any;
    }

    while (first < tail) {
        size_t end = tail;
        bool has_declaration = false;

        for (size_t q = first; q < end; q++) {
            uint32_t u = bind->queue[q].module;
            uint32_t t = bind->queue[q].type;
            has_declaration |= !bind->universe[u]->types.v[t].extends;
            if (!walk->visit(bind, u, t, walk->ctx)) {
                free(root_heap);
                return false;
            }
        }
        *open |= !has_declaration;

        for (size_t q = first; q < end; q++) {
            uint32_t u = bind->queue[q].module;
            uint32_t t = bind->queue[q].type;
            const MsfModule *module = bind->universe[u];
            const ModuleType *mod_type = &module->types.v[t];

            uint32_t own_len = 0;
            const uint8_t *own_text = msf_names_text(&module->names, mod_type->name, &own_len);
            bool self_is_root = same_bytes(own_text, own_len, root, root_len);

            for (uint32_t i = 0; i < mod_type->ninherits; i++) {
                if (walk->passes != NULL && !walk->passes(bind, u, t, i, walk->ctx)) {
                    continue;
                }

                bool is_extension_req =
                    mod_type->extends &&
                    (i - mod_type->required_first < mod_type->nrequired);

                if (is_extension_req) {
                    if (walk->declared_only) {
                        continue;
                    }
                    if (protocol_root && self_is_root) {
                        uint32_t req_id = msf_names_add_from(
                            bind->names,
                            &module->names,
                            module->inherits.v[mod_type->inherits + i]
                        );
                        if (req_id == UINT32_MAX) {
                            bind->out->out_of_memory = true;
                            free(root_heap);
                            return false;
                        }
                        if (!name_is_among(inherited.names, inherited.count, req_id)) {
                            continue;
                        }
                    }
                }

                uint32_t inh_len = 0;
                const uint8_t *inh_text = msf_names_text(
                    &module->names,
                    module->inherits.v[mod_type->inherits + i],
                    &inh_len
                );

                if (is_extension_req &&
                    !self_is_root &&
                    !root_may_conform_to_protocol(bind, root, root_len, inh_text, inh_len)) {
                    continue;
                }

                bool matched_one = false;
                bind_queue_name(bind, inh_text, inh_len, &tail, &matched_one);

                if (!matched_one) {
                    uint32_t fn = msf_names_add(bind->names, inh_text, inh_len);
                    if (fn == UINT32_MAX) {
                        bind->out->out_of_memory = true;
                        free(root_heap);
                        return false;
                    }
                    uint32_t q = nested_one(bind, fn);
                    uint32_t ql = 0;
                    const uint8_t *qt = (q != fn && q != UINT32_MAX)
                        ? msf_names_text(bind->names, q, &ql)
                        : NULL;
                    if (qt != NULL) {
                        bind_queue_name(bind, qt, ql, &tail, &matched_one);
                    }
                }

                if (!matched_one) {
                    const uint8_t *dot = memchr(inh_text, '.', inh_len);
                    if (dot != NULL && dot > inh_text && (size_t)(dot + 1 - inh_text) < inh_len) {
                        size_t prefix_len = (size_t)(dot - inh_text);
                        for (size_t um = 0; um < bind->nuniverse && !matched_one; um++) {
                            const char *mod_name = bind->universe[um]->name;
                            if (mod_name != NULL &&
                                same_bytes(mod_name, strlen(mod_name), inh_text, prefix_len)) {
                                bind_queue_name(
                                    bind,
                                    dot + 1,
                                    (uint32_t)(inh_len - prefix_len - 1),
                                    &tail,
                                    &matched_one
                                );
                            }
                        }
                    }
                }

                *open |=
                    !matched_one &&
                    !requirement_self(bind, inh_text, inh_len) &&
                    !text_spelled_in(bind, bind->rules->tops, inh_text, inh_len);
            }
        }

        first = end;
    }

    free(root_heap);
    return true;
}


static int32_t own_file_type_index(const Bind *bind, size_t mod_idx, uint32_t type_idx) {
    if (mod_idx == 0 &&
        bind->own_types != UINT32_MAX &&
        type_idx - bind->own_types < bind->nown_types) {
        return bind->own_type_of[type_idx - bind->own_types];
    }
    return -1;
}


/* ============================================================
 * PROTOCOL EQUATIONS, REQUIREMENTS, AND REACHABILITY
 * ============================================================ */

typedef struct {
    MsfSemaList names;
    const uint8_t *text;
    uint32_t len;
    bool met;
} Reach;


static bool reach_visit(Bind *bind, uint32_t mod_idx, uint32_t type_idx, void *ctx) {
    Reach *reach = ctx;
    const MsfModule *module = bind->universe[mod_idx];
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(&module->names, module->types.v[type_idx].name, &len);

    reach->met |= reach->text != NULL && same_bytes(text, len, reach->text, reach->len);
    for (uint32_t s = 0; s < reach->names.n && !reach->met; s++) {
        const uint32_t *spelling = &bind->rules->spellings[2 * (reach->names.at + s)];
        reach->met = same_bytes(text, len, bind->rules->text + spelling[0], spelling[1]);
    }
    return true;
}


static bool collect_proto_assocs_visit(
    Bind *bind,
    uint32_t mod_idx,
    uint32_t type_idx,
    void *ctx
) {
    U32Buf *assocs = ctx;
    const MsfModule *module = bind->universe[mod_idx];
    const ModuleType *mod_type = &module->types.v[type_idx];
    if (mod_type->extends) {
        return true;
    }

    for (uint32_t k = 0; k < mod_type->nmembers; k++) {
        const ModuleDecl *member = &module->members.v[mod_type->members + k];
        if (!member->parameter) {
            continue;
        }

        uint32_t file_id = msf_names_add_from(bind->names, &module->names, member->name);
        if (file_id == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
        if (!name_is_among(u32_buf_cdata(assocs), assocs->count, file_id) &&
            !u32_buf_push(assocs, file_id, &bind->out->out_of_memory)) {
            return false;
        }
    }

    return true;
}


static bool collect_proto_assocs(Bind *bind, uint32_t protocol, U32Buf *assocs) {
    TypeWalk walk = {
        .visit = collect_proto_assocs_visit,
        .passes = NULL,
        .ctx = assocs,
        .declared_only = false,
        .within_self = false
    };
    bool open = false;
    return walk_types(bind, protocol, &walk, &open, NULL);
}


static bool is_proto_module_type(
    const Bind *bind,
    const MsfModule *module,
    const ModuleType *mod_type
) {
    return mod_type->is_protocol;
}


static bool extract_self_chain(
    Bind *bind,
    const MsfModule *module,
    const ModuleType *mod_type,
    const U32Buf *assocs,
    const MsfSemaTy *side,
    uint32_t *chain_out,
    uint32_t *count_out
) {
    *count_out = 0;
    if (!is_proto_module_type(bind, module, mod_type)) {
        return false;
    }

    if (side->kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        uint32_t mod_parts[DEP_MAX_PARTS];
        MsfSemaTy root = ty_none();
        uint32_t nparts = ty_dependent_parts(
            module->tyargs.v,
            *side,
            &root,
            mod_parts,
            DEP_MAX_PARTS
        );
        if (nparts == 0) {
            return false;
        }

        uint32_t out_at = 0;
        if (root.kind == MSF_SEMA_TY_GENERIC_PARAM) {
            uint32_t rlen = 0;
            const uint8_t *rtxt = msf_names_text(&module->names, root.name, &rlen);
            if (!root.protocol_self && !(rtxt != NULL && requirement_self(bind, rtxt, rlen))) {
                if (nparts + 1 > DEP_MAX_PARTS) {
                    return false;
                }
                uint32_t first_id = msf_names_add_from(bind->names, &module->names, root.name);
                if (first_id == UINT32_MAX) {
                    bind->out->out_of_memory = true;
                    return false;
                }
                chain_out[out_at++] = first_id;
            }
        } else if (root.kind == MSF_SEMA_TY_NOMINAL && root.nargs == 0 && !root.top) {
            uint32_t rlen = 0;
            const uint8_t *rtxt = msf_names_text(&module->names, root.name, &rlen);
            uint32_t first_id = (rtxt != NULL && memchr(rtxt, '.', rlen) == NULL)
                ? msf_names_find(bind->names, rtxt, rlen)
                : UINT32_MAX;
            if (first_id == UINT32_MAX ||
                !name_is_among(u32_buf_cdata(assocs), assocs->count, first_id) ||
                nparts + 1 > DEP_MAX_PARTS) {
                return false;
            }
            chain_out[out_at++] = first_id;
        } else {
            return false;
        }

        for (uint32_t i = 0; i < nparts; i++) {
            uint32_t id = msf_names_add_from(bind->names, &module->names, mod_parts[i]);
            if (id == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return false;
            }
            chain_out[out_at++] = id;
        }
        *count_out = out_at;
        return true;
    }

    if (side->kind == MSF_SEMA_TY_DYNAMIC_SELF) {
        *count_out = 0;
        return true;
    }

    if (side->kind == MSF_SEMA_TY_GENERIC_PARAM && side->nargs == 0) {
        uint32_t slen = 0;
        const uint8_t *stxt = msf_names_text(&module->names, side->name, &slen);
        if (side->protocol_self || (stxt != NULL && requirement_self(bind, stxt, slen))) {
            *count_out = 0;
            return true;
        }
        uint32_t id = msf_names_add_from(bind->names, &module->names, side->name);
        if (id == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
        chain_out[0] = id;
        *count_out = 1;
        return true;
    }

    if (side->kind == MSF_SEMA_TY_NOMINAL && side->nargs == 0 && !side->top) {
        uint32_t slen = 0;
        const uint8_t *stxt = msf_names_text(&module->names, side->name, &slen);
        if (stxt == NULL || slen > 512) {
            return false;
        }

        uint8_t copy[512];
        memcpy(copy, stxt, slen);

        uint32_t end0 = 0;
        while (end0 < slen && copy[end0] != '.') {
            end0++;
        }
        if (end0 == 0) {
            return false;
        }

        uint32_t first_id = msf_names_find(bind->names, copy, end0);
        if (first_id == UINT32_MAX ||
            !name_is_among(u32_buf_cdata(assocs), assocs->count, first_id)) {
            return false;
        }

        chain_out[0] = first_id;
        uint32_t count = 1;
        uint32_t pos = end0 + 1;
        while (pos <= slen) {
            uint32_t seg_end = pos;
            while (seg_end < slen && copy[seg_end] != '.') {
                seg_end++;
            }
            if (seg_end == pos || count >= DEP_MAX_PARTS) {
                return false;
            }
            uint32_t id = msf_names_add(bind->names, copy + pos, seg_end - pos);
            if (id == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return false;
            }
            chain_out[count++] = id;
            pos = seg_end + 1;
        }
        *count_out = count;
        return true;
    }

    return false;
}


static bool chains_equal(
    const uint32_t *left,
    uint32_t left_len,
    const uint32_t *right,
    uint32_t right_len
) {
    return left_len == right_len &&
           (left_len == 0 || memcmp(left, right, left_len * sizeof *left) == 0);
}


#define EQUATED_PEERS 16

typedef struct {
    const U32Buf *assocs;
    const uint32_t *query;
    uint32_t nquery;
    uint32_t found[DEP_MAX_PARTS];
    uint32_t nfound;
    bool has_found;
    uint32_t peers[EQUATED_PEERS][DEP_MAX_PARTS];
    uint32_t peer_len[EQUATED_PEERS];
    uint32_t npeers;
} EquatedChain;


static void add_chain_peer(EquatedChain *state, const uint32_t *chain_ids, uint32_t count) {
    if (chains_equal(chain_ids, count, state->query, state->nquery)) {
        return;
    }
    for (uint32_t i = 0; i < state->npeers; i++) {
        if (chains_equal(chain_ids, count, state->peers[i], state->peer_len[i])) {
            return;
        }
    }
    if (state->npeers < EQUATED_PEERS) {
        memcpy(state->peers[state->npeers], chain_ids, count * sizeof *chain_ids);
        state->peer_len[state->npeers++] = count;
    }
}


static bool equated_chain_visit(Bind *bind, uint32_t mod_idx, uint32_t type_idx, void *ctx) {
    EquatedChain *state = ctx;
    const MsfModule *module = bind->universe[mod_idx];
    const ModuleType *mod_type = &module->types.v[type_idx];
    if (mod_type->extends) {
        return true;
    }

    for (uint32_t i = 0; i < mod_type->nequates; i++) {
        const MsfSemaEquate *equate = &module->equates.v[mod_type->equates + i];
        uint32_t left[DEP_MAX_PARTS];
        uint32_t right[DEP_MAX_PARTS];
        uint32_t nl = 0;
        uint32_t nr = 0;

        bool ok_l = extract_self_chain(bind, module, mod_type, state->assocs, &equate->left, left, &nl);
        bool ok_r = extract_self_chain(
            bind,
            module,
            mod_type,
            state->assocs,
            &equate->right,
            right,
            &nr
        );
        if (bind->out->out_of_memory) {
            return false;
        }
        if (!ok_l || !ok_r) {
            continue;
        }

        const uint32_t *other = chains_equal(left, nl, state->query, state->nquery)
            ? right
            : (chains_equal(right, nr, state->query, state->nquery) ? left : NULL);
        if (other == NULL) {
            continue;
        }

        uint32_t nother = other == right ? nr : nl;
        if (nother < state->nquery && (!state->has_found || nother < state->nfound)) {
            memcpy(state->found, other, nother * sizeof *other);
            state->nfound = nother;
            state->has_found = true;
        } else if (nother == state->nquery) {
            add_chain_peer(state, other, nother);
        }
    }

    return true;
}


bool equated_member_chain(
    Bind *bind,
    uint32_t protocol,
    const uint32_t *members,
    uint32_t nmembers,
    uint32_t *short_members,
    uint32_t *nshort_out
) {
    *nshort_out = 0;
    if (nmembers == 0 || nmembers > DEP_MAX_PARTS || protocol == MSF_SEMA_NO_NAME) {
        return false;
    }

    U32Buf assocs = { 0 };
    if (!collect_proto_assocs(bind, protocol, &assocs)) {
        u32_buf_free(&assocs);
        return false;
    }

    EquatedChain state = {
        .assocs = &assocs,
        .query = members,
        .nquery = nmembers
    };
    TypeWalk walk = {
        .visit = equated_chain_visit,
        .passes = NULL,
        .ctx = &state,
        .declared_only = false,
        .within_self = false
    };
    bool open = false;
    if (!walk_types(bind, protocol, &walk, &open, NULL)) {
        u32_buf_free(&assocs);
        return false;
    }

    for (uint32_t followed = 0; !state.has_found && followed < state.npeers; followed++) {
        state.query = state.peers[followed];
        state.nquery = state.peer_len[followed];
        if (!walk_types(bind, protocol, &walk, &open, NULL)) {
            u32_buf_free(&assocs);
            return false;
        }
    }

    u32_buf_free(&assocs);
    if (!state.has_found) {
        return false;
    }

    memcpy(short_members, state.found, state.nfound * sizeof *short_members);
    *nshort_out = state.nfound;
    return true;
}


typedef struct {
    const U32Buf *assocs;
    const uint32_t *query;
    uint32_t nquery;
    MsfSemaTy found;
    bool more;
} EquatedSelfType;


static bool equated_self_type_visit(Bind *bind, uint32_t mod_idx, uint32_t type_idx, void *ctx) {
    EquatedSelfType *state = ctx;
    const MsfModule *module = bind->universe[mod_idx];
    const ModuleType *mod_type = &module->types.v[type_idx];
    if (mod_type->extends) {
        return true;
    }

    for (uint32_t i = 0; i < mod_type->nequates && !state->more; i++) {
        const MsfSemaEquate *equate = &module->equates.v[mod_type->equates + i];
        uint32_t left[DEP_MAX_PARTS];
        uint32_t right[DEP_MAX_PARTS];
        uint32_t nl = 0;
        uint32_t nr = 0;

        bool ok_l = extract_self_chain(bind, module, mod_type, state->assocs, &equate->left, left, &nl);
        bool ok_r = extract_self_chain(
            bind,
            module,
            mod_type,
            state->assocs,
            &equate->right,
            right,
            &nr
        );
        if (bind->out->out_of_memory) {
            return false;
        }

        const MsfSemaTy *other = NULL;
        if (ok_l && !ok_r && chains_equal(left, nl, state->query, state->nquery)) {
            other = &equate->right;
        } else if (ok_r && !ok_l && chains_equal(right, nr, state->query, state->nquery)) {
            other = &equate->left;
        }
        if (other == NULL) {
            continue;
        }

        MsfSemaTy imported = *other;
        if (!import_ty(bind, module, &imported, 0)) {
            return false;
        }
        state->more =
            state->found.kind != MSF_SEMA_TY_NONE &&
            same_ty(bind, state->found, imported) != SAME_YES;
        state->found = imported;
    }

    return true;
}


bool equated_self_type(
    Bind *bind,
    uint32_t protocol,
    const uint32_t *members,
    uint32_t nmembers,
    MsfSemaTy *type
) {
    if (nmembers == 0 || nmembers > DEP_MAX_PARTS || protocol == MSF_SEMA_NO_NAME) {
        return false;
    }

    U32Buf assocs = { 0 };
    if (!collect_proto_assocs(bind, protocol, &assocs)) {
        u32_buf_free(&assocs);
        return false;
    }

    EquatedSelfType state = {
        .assocs = &assocs,
        .query = members,
        .nquery = nmembers,
        .found = ty_none()
    };
    TypeWalk walk = {
        .visit = equated_self_type_visit,
        .passes = NULL,
        .ctx = &state,
        .declared_only = false,
        .within_self = false
    };
    bool open = false;
    bool ok =
        walk_types(bind, protocol, &walk, &open, NULL) &&
        !state.more &&
        state.found.kind != MSF_SEMA_TY_NONE;

    u32_buf_free(&assocs);
    if (!ok) {
        return false;
    }

    *type = state.found;
    return true;
}


typedef struct {
    CondBuf *member_conds;
    EquateBuf *equates;
} ProtoReqCollect;


static bool proto_req_collect_visit(Bind *bind, uint32_t mod_idx, uint32_t type_idx, void *ctx) {
    ProtoReqCollect *out = ctx;
    const MsfModule *module = bind->universe[mod_idx];
    const ModuleType *mod_type = &module->types.v[type_idx];
    if (mod_type->extends) {
        return true;
    }

    for (uint32_t i = 0; i < mod_type->nconditions && !bind->out->out_of_memory; i++) {
        MsfSemaCondition cond = module->conditions.v[mod_type->conditions + i];
        cond.name = msf_names_add_from(bind->names, &module->names, cond.name);
        if (cond.name == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
        if (cond.bound != MSF_SEMA_NO_NAME) {
            cond.bound = msf_names_add_from(bind->names, &module->names, cond.bound);
            if (cond.bound == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return false;
            }
        }
        if (cond.name != MSF_SEMA_NO_NAME &&
            cond.bound != MSF_SEMA_NO_NAME &&
            cond.name != self_name(bind)) {
            cond_buf_push(out->member_conds, cond, &bind->out->out_of_memory);
        }
    }

    for (uint32_t i = 0; i < mod_type->nmember_conditions && !bind->out->out_of_memory; i++) {
        MsfSemaCondition cond = module->conditions.v[mod_type->member_conditions + i];
        cond.name = msf_names_add_from(bind->names, &module->names, cond.name);
        if (cond.name == UINT32_MAX) {
            bind->out->out_of_memory = true;
            return false;
        }
        if (cond.bound != MSF_SEMA_NO_NAME) {
            cond.bound = msf_names_add_from(bind->names, &module->names, cond.bound);
            if (cond.bound == UINT32_MAX) {
                bind->out->out_of_memory = true;
                return false;
            }
        }
        if (cond.name != MSF_SEMA_NO_NAME && cond.bound != MSF_SEMA_NO_NAME) {
            cond_buf_push(out->member_conds, cond, &bind->out->out_of_memory);
        }
    }

    for (uint32_t i = 0; i < mod_type->nequates && !bind->out->out_of_memory; i++) {
        MsfSemaEquate eq = module->equates.v[mod_type->equates + i];
        if (!import_ty(bind, module, &eq.left, 0) || !import_ty(bind, module, &eq.right, 0)) {
            return false;
        }
        equate_buf_push(out->equates, eq, &bind->out->out_of_memory);
    }

    for (uint32_t i = 0; i < mod_type->nmembers && !bind->out->out_of_memory; i++) {
        const ModuleDecl *member = &module->members.v[mod_type->members + i];
        if (!member->parameter) {
            continue;
        }
        for (uint32_t k = 0; k < member->nequates && !bind->out->out_of_memory; k++) {
            MsfSemaEquate eq = module->equates.v[member->equates + k];
            if (!import_ty(bind, module, &eq.left, 0) || !import_ty(bind, module, &eq.right, 0)) {
                return false;
            }
            equate_buf_push(out->equates, eq, &bind->out->out_of_memory);
        }
    }

    return !bind->out->out_of_memory;
}


bool protocol_requirements_collect(
    Bind *bind,
    uint32_t protocol,
    CondBuf *member_conds,
    EquateBuf *equates
) {
    cond_buf_clear(member_conds);
    equate_buf_clear(equates);
    if (bind == NULL ||
        bind->nuniverse == 0 ||
        protocol == MSF_SEMA_NO_NAME ||
        !type_is_protocol(bind, protocol)) {
        return true;
    }

    ProtoReqCollect ctx = { member_conds, equates };
    TypeWalk walk = {
        .visit = proto_req_collect_visit,
        .passes = NULL,
        .ctx = &ctx,
        .declared_only = false,
        .within_self = false
    };
    bool open = false;
    return walk_types(bind, protocol, &walk, &open, NULL);
}


bool type_reaches(Bind *bind, uint32_t name, MsfSemaList names, bool *open) {
    uint32_t kept = 0;
    if (pair_memo_get(&bind->reaches_list_memo, name, names.at, &kept) && (kept >> 2) == names.n) {
        *open |= (kept & 2) != 0;
        return (kept & 1) != 0;
    }

    Reach reach = { names, NULL, 0, false };
    TypeWalk walk = {
        .visit = reach_visit,
        .passes = NULL,
        .ctx = &reach,
        .declared_only = false,
        .within_self = false
    };
    bool walked_open = false;
    walk_types(bind, name, &walk, &walked_open, NULL);

    uint32_t packed = (names.n << 2) | (walked_open ? 2u : 0u) | (reach.met ? 1u : 0u);
    pair_memo_put(&bind->reaches_list_memo, name, names.at, packed);
    *open |= walked_open;
    return reach.met;
}


static bool walk_type_reaches_name(Bind *bind, uint32_t name, uint32_t target_name, bool *open) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, target_name, &len);
    uint8_t copy[256];
    if (len > sizeof copy) {
        *open = true;
        return false;
    }

    memcpy(copy, text, len);
    Reach reach = { { 0, 0 }, copy, len, false };
    TypeWalk walk = {
        .visit = reach_visit,
        .passes = NULL,
        .ctx = &reach,
        .declared_only = false,
        .within_self = false
    };
    walk_types(bind, name, &walk, open, NULL);
    return reach.met;
}


bool type_reaches_name(Bind *bind, uint32_t name, uint32_t target_name, bool *open) {
    uint32_t kept = 0;
    if (pair_memo_get(&bind->reaches_memo, name, target_name, &kept)) {
        *open |= (kept & 2) != 0;
        return (kept & 1) != 0;
    }

    bool walked_open = false;
    bool met = walk_type_reaches_name(bind, name, target_name, &walked_open);
    pair_memo_put(&bind->reaches_memo, name, target_name, (met ? 1u : 0u) | (walked_open ? 2u : 0u));
    *open |= walked_open;
    return met;
}


/* ============================================================
 * TYPE MEMBER, EXTENSION, AND WITNESS LOOKUP
 * ============================================================ */

typedef struct {
    MsfSemaRef *ref;
    const Chains *decl_chains;
    bool include_generics;
} MembersOf;


static bool collect_members_visit(Bind *bind, uint32_t mod_idx, uint32_t type_idx, void *ctx) {
    const MembersOf *query = ctx;
    MsfSemaRef *ref = query->ref;
    int32_t own = own_file_type_index(bind, mod_idx, type_idx);

    if (own >= 0) {
        bool overloads = false;
        int32_t member_scope = bind->out->types[own].scope;
        int32_t header_scope = bind->out->types[own].own;

        if (member_scope >= 0 &&
            !look_in(bind, query->decl_chains, (uint32_t)member_scope, ref, &overloads)) {
            return false;
        }
        if (!query->include_generics || header_scope < 0 || header_scope == member_scope) {
            return true;
        }

        uint32_t before = ref->count;
        if (!look_in(bind, query->decl_chains, (uint32_t)header_scope, ref, &overloads)) {
            return false;
        }
        bind_keep_only_generics(bind, ref, before);
        return true;
    }

    const MsfModule *module = bind->universe[mod_idx];
    uint32_t name = in_module(bind, mod_idx, ref->name);

    for (int32_t i = name == UINT32_MAX ? -1 : chain(&module->members_by_type, chain_key(type_idx, name));
         i >= 0;
         i = module->members_by_type.next[i]) {
        const ModuleDecl *member = &module->members.v[i];
        if (!bind_hidden_outside(bind, mod_idx, member) &&
            (!member->generic || query->include_generics) &&
            !add_place(bind, mod_idx, FROM_MEMBER, (uint32_t)i, ref)) {
            return false;
        }
    }

    return true;
}


static bool member_inherit_passes(
    Bind *bind,
    uint32_t mod_idx,
    uint32_t type_idx,
    uint32_t inherit_idx,
    void *ctx
);


bool look_in_types(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t type_name,
    MsfSemaRef *ref,
    bool *open,
    bool *known
) {
    return bind_look_in_types_at(bind, decl_chains, type_name, ref, open, known, false, 0);
}


static bool look_in_implied_protocols(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t type_name,
    MsfSemaRef *ref,
    bool *open,
    bool within_self,
    int depth
) {
    MsfSemaList protocols = bind->rules->implied_synth_protocols;

    for (uint32_t p = 0; p < protocols.n; p++) {
        uint32_t protocol = spelling_name(bind, protocols, p);
        if (protocol == UINT32_MAX) {
            return false;
        }
        if (type_conforms_name(bind, type_name, protocol) &&
            !bind_look_in_types_at(
                bind,
                decl_chains,
                protocol,
                ref,
                open,
                NULL,
                within_self,
                depth + 1)) {
            return false;
        }
    }

    return true;
}


bool bind_look_in_outer_generics(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t type_name,
    MsfSemaRef *ref
) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, type_name, &len);
    uint8_t copy[256];
    if (text == NULL || len > sizeof copy) {
        return true;
    }

    memcpy(copy, text, len);
    for (uint32_t end = len; end-- > 0;) {
        if (copy[end] != '.') {
            continue;
        }

        uint32_t outer = msf_names_find(bind->names, copy, end);
        if (outer == UINT32_MAX) {
            continue;
        }

        bool open = false;
        uint32_t before = ref->count;
        if (!bind_look_in_types_at(bind, decl_chains, outer, ref, &open, NULL, true, 1)) {
            return false;
        }
        bind_keep_only_generics(bind, ref, before);
        if (ref->count > before) {
            return true;
        }
    }

    return true;
}


bool bind_look_in_types_at(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t type_name,
    MsfSemaRef *ref,
    bool *open,
    bool *known,
    bool within_self,
    int depth
) {
    const MsfSemaResult *out = bind->out;
    uint32_t before = ref->count;

    MembersOf query = {
        .ref = ref,
        .decl_chains = decl_chains,
        .include_generics = within_self
    };
    TypeWalk walk = {
        .visit = collect_members_visit,
        .passes = member_inherit_passes,
        .ctx = &query,
        .declared_only = false,
        .within_self = within_self
    };

    bool walked_open = false;
    bool found = false;
    bool has_body_type = false;
    if (!walk_types(bind, type_name, &walk, &walked_open, &found)) {
        return false;
    }

    const FileTypes *local_types = bind->body_type != NULL ? file_types(bind) : NULL;
    for (int32_t t = local_types != NULL ? chain(&local_types->by_name, type_name) : -1;
         t >= 0;
         t = local_types->by_name.next[t]) {
        if (!bind->body_type[t]) {
            continue;
        }

        has_body_type = true;
        bool overloads = false;
        if (out->types[t].scope >= 0 &&
            !look_in(bind, decl_chains, (uint32_t)out->types[t].scope, ref, &overloads)) {
            return false;
        }

        for (uint32_t i = 0; i < out->types[t].ninherits && depth < 8; i++) {
            uint32_t inh = out->inherits[out->types[t].inherits + i];
            if (inh != type_name &&
                !bind_look_in_types_at(
                    bind,
                    decl_chains,
                    inh,
                    ref,
                    open,
                    NULL,
                    within_self,
                    depth + 1)) {
                return false;
            }
        }
    }

    if (ref->count == before &&
        depth < 8 &&
        !type_is_protocol(bind, type_name) &&
        !look_in_implied_protocols(bind, decl_chains, type_name, ref, open, within_self, depth)) {
        return false;
    }

    if (found || !has_body_type) {
        *open |= walked_open;
    }
    if (known != NULL) {
        *known |= found || has_body_type;
    }

    drop_repeats(bind->out, ref, before);
    bind_drop_hidden_nested_types(bind, ref, type_name, before);
    bind_drop_twins(bind, ref);

    if (within_self && depth == 0) {
        bool has_own = false;
        for (uint32_t k = before; k < ref->count && !has_own; k++) {
            uint32_t target = bind->out->targets[ref->first + k];
            has_own = generic_target(bind, target) || target_owned_by(bind, target, type_name);
        }
        if (!has_own && !bind_look_in_outer_generics(bind, decl_chains, type_name, ref)) {
            return false;
        }
    }

    bind_drop_hidden_by_generic(bind, ref);
    if (!type_is_protocol(bind, type_name)) {
        bind_drop_witnessed_associated(bind, ref);
    }

    return true;
}


static bool module_name_equals_text(
    const MsfModule *module,
    uint32_t id,
    const char *text,
    uint32_t len
) {
    if (id == MSF_SEMA_NO_NAME) {
        return false;
    }
    uint32_t actual_len = 0;
    const uint8_t *actual = msf_names_text(&module->names, id, &actual_len);
    return same_bytes(actual, actual_len, text, len);
}


bool named_kind_is(
    Bind *bind,
    const uint8_t *text,
    uint32_t length,
    const char *kind,
    uint32_t kind_length
) {
    QueuedType hits[64];
    uint32_t count = types_seen(bind, text, length, hits, 64);

    for (uint32_t i = 0; i < count; i++) {
        const MsfModule *module = bind->universe[hits[i].module];
        if (module_name_equals_text(
                module,
                module->types.v[hits[i].type].kind,
                kind,
                kind_length)) {
            return true;
        }
    }
    return false;
}


typedef struct {
    Witness *found;
    uint32_t n;
    uint32_t room;
    uint32_t name;
    bool *open;
} Witnesses;


static bool is_requirements_kind(
    const Bind *bind,
    const MsfModule *module,
    const ModuleType *mod_type
) {
    return !mod_type->extends && mod_type->is_protocol;
}


static bool collect_witness_members_visit(
    Bind *bind,
    uint32_t mod_idx,
    uint32_t type_idx,
    void *ctx
) {
    Witnesses *ws = ctx;
    const MsfModule *module = bind->universe[mod_idx];
    if (is_requirements_kind(bind, module, &module->types.v[type_idx])) {
        return true;
    }

    uint32_t name = in_module(bind, mod_idx, ws->name);
    for (int32_t i = name == UINT32_MAX ? -1 : chain(&module->members_by_type, chain_key(type_idx, name));
         i >= 0;
         i = module->members_by_type.next[i]) {
        if (module->members.v[i].generic) {
            continue;
        }
        if (ws->n < ws->room) {
            ws->found[ws->n++] = (Witness) { mod_idx, (uint32_t)i };
        } else {
            *ws->open = true;
        }
    }

    return true;
}


static int classify_inherited_alias(
    Bind *bind,
    const uint8_t *text,
    uint32_t len,
    const char *protocol_word,
    uint32_t protocol_len
) {
    for (size_t v = 0; v < bind->nuniverse; v++) {
        const MsfModule *module = bind->universe[v];
        uint32_t name = msf_names_find(&module->names, text, len);
        int32_t a = name == UINT32_MAX ? -1 : chain(&module->aliases_by_name, name);
        if (a < 0) {
            continue;
        }

        for (; a >= 0; a = module->aliases_by_name.next[a]) {
            if (module->aliases.v[a].type == MSF_SEMA_NO_NAME) {
                return 0;
            }
            uint32_t part_len = 0;
            const uint8_t *part = msf_names_text(
                &module->names,
                module->aliases.v[a].type,
                &part_len
            );
            if (part == NULL ||
                !named_kind_is(bind, part, part_len, protocol_word, protocol_len)) {
                return 0;
            }
        }
        return 1;
    }

    return -1;
}


static bool is_of_raw_kind(
    const Bind *bind,
    const MsfModule *module,
    const ModuleType *mod_type
) {
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    for (uint32_t s = 0; s < reqs->raw.n; s++) {
        const uint32_t *spelling = &bind->rules->spellings[2 * (reqs->raw.at + s)];
        if (module_name_equals_text(
                module,
                mod_type->kind,
                bind->rules->text + spelling[0],
                spelling[1])) {
            return true;
        }
    }
    return false;
}


static bool first_inherit_is_protocol(
    Bind *bind,
    const MsfModule *module,
    const ModuleType *mod_type
) {
    const MsfSemaRequirements *reqs = &bind->rules->requirements;
    uint32_t len = 0;
    const uint8_t *first = msf_names_text(
        &module->names,
        module->inherits.v[mod_type->inherits],
        &len
    );
    const char *proto_word = bind->rules->text + reqs->kind;

    return named_kind_is(bind, first, len, proto_word, reqs->nkind) ||
           classify_inherited_alias(bind, first, len, proto_word, reqs->nkind) == 1;
}


static bool is_conforms_added_inherit(const ModuleType *mod_type, uint32_t index) {
    return index >= (uint32_t)mod_type->required_first + mod_type->nrequired;
}


static bool witness_inherit_passes(
    Bind *bind,
    uint32_t mod_idx,
    uint32_t type_idx,
    uint32_t inherit_idx,
    void *ctx
) {
    (void)ctx;
    const MsfModule *module = bind->universe[mod_idx];
    const ModuleType *mod_type = &module->types.v[type_idx];
    bool added = is_conforms_added_inherit(mod_type, inherit_idx);

    if ((inherit_idx != 0 && !added) || !is_of_raw_kind(bind, module, mod_type)) {
        return true;
    }
    return first_inherit_is_protocol(bind, module, mod_type) ? !added : added;
}


static bool member_inherit_passes(
    Bind *bind,
    uint32_t mod_idx,
    uint32_t type_idx,
    uint32_t inherit_idx,
    void *ctx
) {
    (void)ctx;
    const MsfModule *module = bind->universe[mod_idx];
    const ModuleType *mod_type = &module->types.v[type_idx];
    return !is_conforms_added_inherit(mod_type, inherit_idx) ||
           !is_of_raw_kind(bind, module, mod_type) ||
           !first_inherit_is_protocol(bind, module, mod_type);
}


uint32_t witnesses_of(
    Bind *bind,
    uint32_t type_name,
    uint32_t name,
    Witness *found,
    uint32_t room,
    bool *open
) {
    Witnesses ws = { found, 0, room, name, open };
    TypeWalk walk = {
        .visit = collect_witness_members_visit,
        .passes = witness_inherit_passes,
        .ctx = &ws,
        .declared_only = false,
        .within_self = false
    };
    walk_types(bind, type_name, &walk, open, NULL);
    return ws.n;
}
