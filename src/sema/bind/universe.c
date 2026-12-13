/*
 * universe.c
 *
 * Hash chains (`Chains`), lazy file-local declaration/type/equation indices (`file_types`,
 * `file_decls`, `file_equates`), sealed module-universe setup (`universe_init`, `universe_free`),
 * cross-module top-level lookup (`look_in_tops`, `look_in_module_tops`), and universe nominal/alias
 * type collection (`types_named`, `types_seen`, `aliased_type_name`).
 *
 * Separated from `bind/lookup.c` and `bind/type_walk.c` so module-universe indexing and alias
 * collection stay self-contained.
 */

#include "internal.h"


/* ============================================================
 * OPEN-ADDRESSED HASH CHAINS (`Chains`)
 * ============================================================ */

static uint64_t mix64(uint64_t value) {
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdull;
    value ^= value >> 33;
    return value;
}


static size_t find_chain_slot(const Chains *chains, uint64_t stored_key) {
    size_t slot = mix64(stored_key) & chains->mask;
    while (chains->keys[slot] != 0 && chains->keys[slot] != stored_key) {
        slot = (slot + 1) & chains->mask;
    }
    return slot;
}


int32_t chain(const Chains *chains, uint64_t key) {
    if (chains->keys == NULL) {
        return -1;
    }
    size_t slot = find_chain_slot(chains, key + 1);
    return chains->keys[slot] != 0 ? chains->heads[slot] : -1;
}


bool chains_init(Chains *chains, size_t nkeys, size_t nitems) {
    size_t capacity = 16;
    while (capacity < 2 * nkeys) {
        capacity *= 2;
    }

    chains->keys = calloc(capacity, sizeof *chains->keys);
    chains->heads = malloc(capacity * sizeof *chains->heads);
    chains->next = new_array(nitems, sizeof *chains->next);
    chains->mask = capacity - 1;
    if (chains->keys == NULL || chains->heads == NULL || chains->next == NULL) {
        chains_free(chains);
        return false;
    }
    return true;
}


void chains_free(Chains *chains) {
    free(chains->keys);
    free(chains->heads);
    free(chains->next);
    memset(chains, 0, sizeof *chains);
}


void chains_push(Chains *chains, uint64_t key, int32_t item) {
    size_t slot = find_chain_slot(chains, key + 1);
    chains->next[item] = chains->keys[slot] != 0 ? chains->heads[slot] : -1;
    chains->keys[slot] = key + 1;
    chains->heads[slot] = item;
}


bool chain_decls(MsfSemaResult *out, Chains *chains) {
    if (!chains_init(chains, out->ndecls, out->ndecls)) {
        return false;
    }

    for (size_t d = out->ndecls; d-- > 0;) {
        MsfDecl *decl = &out->decls[d];
        if (decl->scope == UINT32_MAX) {
            continue;
        }
        chains_push(chains, chain_key(decl->scope, decl->name), (int32_t)d);
        decl->next = chains->next[d];
    }

    return true;
}


/* ============================================================
 * LAZY FILE-LOCAL INDICES (`file_types`, `file_decls`, `file_equates`)
 * ============================================================ */

static bool extract_last_dotted_part(Bind *bind, uint32_t name, uint32_t *last_out) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    uint32_t start = len;

    while (text != NULL && start > 0 && text[start - 1] != '.') {
        start--;
    }

    *last_out = MSF_SEMA_NO_NAME;
    if (text == NULL || start == 0 || start == len || len - start > 256) {
        return true;
    }

    uint8_t part[256];
    memcpy(part, text + start, len - start);
    *last_out = msf_names_add(bind->names, part, len - start);
    return *last_out != UINT32_MAX;
}


const FileTypes *file_types(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    FileTypes *index = &bind->file_types;
    if (index->by_name.keys != NULL && index->ntypes == out->ntypes) {
        return index;
    }

    chains_free(&index->by_name);
    chains_free(&index->by_last);
    index->nested = false;
    index->ntypes = 0;

    if (!chains_init(&index->by_name, out->ntypes, out->ntypes) ||
        !chains_init(&index->by_last, out->ntypes, out->ntypes)) {
        bind->out->out_of_memory = true;
        return NULL;
    }

    for (size_t t = out->ntypes; t-- > 0;) {
        chains_push(&index->by_name, out->types[t].name, (int32_t)t);

        uint32_t last = MSF_SEMA_NO_NAME;
        if (!extract_last_dotted_part(bind, out->types[t].name, &last)) {
            bind->out->out_of_memory = true;
            return NULL;
        }
        if (last != MSF_SEMA_NO_NAME) {
            chains_push(&index->by_last, last, (int32_t)t);
        }
        index->nested |= out->types[t].nested;
    }

    index->ntypes = out->ntypes;
    return index;
}


const FileDecls *file_decls(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    FileDecls *index = &bind->file_decls;
    if (index->by_scope.keys != NULL && index->ndecls == out->ndecls) {
        return index;
    }

    chains_free(&index->by_scope);
    index->ndecls = 0;
    if (!chains_init(&index->by_scope, out->nscopes, out->ndecls)) {
        bind->out->out_of_memory = true;
        return NULL;
    }

    for (size_t d = out->ndecls; d-- > 0;) {
        chains_push(&index->by_scope, out->decls[d].scope, (int32_t)d);
    }

    index->ndecls = out->ndecls;
    return index;
}


const FileEquates *file_equates(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    FileEquates *index = &bind->file_equates;
    if (index->by_scope.keys != NULL && index->nequates == out->nequates) {
        return index;
    }

    chains_free(&index->by_scope);
    index->nequates = 0;
    if (!chains_init(&index->by_scope, out->nscopes, out->nequates)) {
        bind->out->out_of_memory = true;
        return NULL;
    }

    for (size_t i = out->nequates; i-- > 0;) {
        chains_push(&index->by_scope, out->equates[i].scope, (int32_t)i);
    }

    index->nequates = out->nequates;
    return index;
}


/* ============================================================
 * MODULE UNIVERSE LIFECYCLE (`universe_init`, `universe_free`)
 * ============================================================ */

/*
 * Matches the current file's types and members against `universe[0]` (`own_types`, `own_type_of`,
 * `own_decl`, `body_type`) so lookups over `universe[0]` yield file-local declaration indices
 * rather than external places.
 */
static bool match_own_file_in_module(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    const MsfModule *own_module = bind->universe[0];
    bind->own_types = UINT32_MAX;

    size_t first = 0;
    while (first < own_module->types.n && own_module->types.v[first].file != bind->file) {
        first++;
    }

    size_t end = first;
    while (end < own_module->types.n && own_module->types.v[end].file == bind->file) {
        end++;
    }

    if (first == end) {
        bind->own_types = 0;
        bind->nown_types = 0;
        bind->body_type = new_zeroed_array(out->ntypes, sizeof *bind->body_type);
        if (bind->body_type != NULL) {
            for (size_t t = 0; t < out->ntypes; t++) {
                bind->body_type[t] = true;
            }
        }
        return bind->body_type != NULL;
    }

    int32_t *type_of = new_array(end - first, sizeof *type_of);
    int32_t *local_slot = new_array(out->ntypes, sizeof *local_slot);
    if (type_of == NULL || local_slot == NULL) {
        free(type_of);
        free(local_slot);
        return false;
    }

    for (size_t t = 0; t < out->ntypes; t++) {
        local_slot[t] = -1;
    }

    size_t cursor = 0;
    bool matches = true;
    for (size_t i = first; i < end && matches; i++) {
        uint32_t len = 0;
        while (cursor < out->ntypes) {
            const uint8_t *text = msf_names_text(bind->names, out->types[cursor].name, &len);
            if (own_module->types.v[i].name == msf_names_find(&own_module->names, text, len)) {
                break;
            }
            cursor++;
        }
        matches = cursor < out->ntypes;
        if (matches) {
            type_of[i - first] = (int32_t)cursor;
            local_slot[cursor++] = (int32_t)(i - first);
        }
    }

    const ModuleType *first_type = &own_module->types.v[first];
    const ModuleType *last_type = &own_module->types.v[end - 1];
    uint32_t nmembers =
        last_type->members + last_type->nmembers + last_type->ngenerics - first_type->members;

    uint32_t *own_decl = new_array(nmembers, sizeof *own_decl);
    uint32_t *seen_counts = new_zeroed_array(2 * (end - first), sizeof *seen_counts);
    if (own_decl == NULL || seen_counts == NULL) {
        free(type_of);
        free(local_slot);
        free(own_decl);
        free(seen_counts);
        return false;
    }

    for (size_t d = 0; d < out->ndecls && matches; d++) {
        const MsfDecl *decl = &out->decls[d];
        if (decl->scope == 0 ||
            decl->scope >= out->nscopes ||
            (decl->implicit && !decl->twin)) {
            continue;
        }

        int32_t t = bind->scope_kept.v[decl->scope].type_of;
        bool is_generic = false;
        if (t < 0 || out->types[t].scope != (int32_t)decl->scope) {
            t = bind->scope_kept.v[decl->scope].type_around;
            is_generic =
                t >= 0 &&
                out->types[t].own == (int32_t)decl->scope &&
                out->types[t].own != out->types[t].scope;
        }
        if (t < 0 ||
            (!is_generic && out->types[t].scope != (int32_t)decl->scope) ||
            local_slot[t] < 0) {
            continue;
        }

        const ModuleType *mod_type = &own_module->types.v[first + (size_t)local_slot[t]];
        uint32_t *met = &seen_counts[2 * (uint32_t)local_slot[t] + is_generic];
        uint32_t expected = is_generic ? mod_type->ngenerics : mod_type->nmembers;
        matches = *met < expected;
        if (matches) {
            uint32_t offset =
                mod_type->members + (is_generic ? mod_type->nmembers : 0) + (*met)++ -
                first_type->members;
            own_decl[offset] = (uint32_t)d;
        }
    }

    for (size_t i = first; i < end && matches; i++) {
        matches =
            seen_counts[2 * (i - first)] == own_module->types.v[i].nmembers &&
            seen_counts[2 * (i - first) + 1] == own_module->types.v[i].ngenerics;
    }
    free(seen_counts);

    if (matches) {
        bind->body_type = new_zeroed_array(out->ntypes, sizeof *bind->body_type);
        if (bind->body_type != NULL) {
            for (size_t t = 0; t < out->ntypes; t++) {
                bind->body_type[t] = local_slot[t] < 0;
            }
        }
    }
    free(local_slot);

    if (!matches) {
        free(type_of);
        free(own_decl);
        return true;
    }

    bind->own_types = (uint32_t)first;
    bind->nown_types = (uint32_t)(end - first);
    bind->own_type_of = type_of;
    bind->own_members = first_type->members;
    bind->nown_members = nmembers;
    bind->own_decl = own_decl;
    return true;
}


bool universe_init(Bind *bind) {
    const MsfSemaResult *out = bind->out;
    const MsfModule *module = bind->module;

    if (module == NULL) {
        bind->alone = msf_module_new();
        if (bind->alone == NULL ||
            !msf_module_add(bind->alone, bind->file, out, bind->names, bind->tokens) ||
            !msf_module_seal(bind->alone)) {
            return false;
        }
        module = bind->alone;
    }

    size_t mod_count = 1 + bind->noutside;
    bind->universe = new_zeroed_array(mod_count, sizeof *bind->universe);
    bind->names_in = new_zeroed_array(mod_count, sizeof *bind->names_in);
    bind->type_base = new_zeroed_array(mod_count, sizeof *bind->type_base);
    bind->alias_base = new_zeroed_array(mod_count, sizeof *bind->alias_base);
    if (bind->universe == NULL ||
        bind->names_in == NULL ||
        bind->type_base == NULL ||
        bind->alias_base == NULL) {
        return false;
    }

    size_t total_types = 0;
    size_t total_aliases = 0;
    for (size_t u = 0; u < mod_count; u++) {
        bind->universe[u] = u == 0 ? module : bind->outside[u - 1];
        bind->type_base[u] = (uint32_t)total_types;
        total_types += bind->universe[u]->types.n;
        bind->alias_base[u] = (uint32_t)total_aliases;
        total_aliases += bind->universe[u]->aliases.n;
    }

    bind->nuniverse = mod_count;
    bind->nnames = bind->names->count;
    for (size_t u = 0; u < mod_count; u++) {
        bind->names_in[u] = new_array(bind->nnames, sizeof *bind->names_in[u]);
        if (bind->names_in[u] == NULL) {
            return false;
        }
        for (size_t i = 0; i < bind->nnames; i++) {
            bind->names_in[u][i] = NOT_LOOKED_UP;
        }
    }

    bind->nested_cand = new_zeroed_array(bind->nnames + 1, 1);
    bind->own_hides = new_zeroed_array(bind->nnames + 1, 1);
    if (bind->nested_cand == NULL || bind->own_hides == NULL) {
        return false;
    }
    bind->nown_hides = bind->nnames;

    bind->seen = new_zeroed_array(total_types, sizeof *bind->seen);
    bind->alias_collected = new_zeroed_array(total_aliases, sizeof *bind->alias_collected);
    bind->queue = new_array(total_types, sizeof *bind->queue);
    msf_names_init(&bind->type_names);

    return bind->seen != NULL &&
           bind->alias_collected != NULL &&
           bind->queue != NULL &&
           match_own_file_in_module(bind);
}


void universe_free(Bind *bind) {
    for (size_t u = 0; bind->names_in != NULL && u < bind->nuniverse; u++) {
        free(bind->names_in[u]);
    }
    free(bind->names_in);
    free(bind->nested_cand);
    bind->nested_cand = NULL;
    free(bind->own_hides);
    bind->own_hides = NULL;
    bind->nown_hides = 0;
    free(bind->universe);
    free(bind->type_base);
    free(bind->alias_base);
    free(bind->seen);
    free(bind->queue);
    free(bind->alias_collected);
    msf_names_free(&bind->type_names);
    free(bind->types_of_name.v);
    free(bind->declared_of.v);
    pair_memo_free(&bind->associated_memo);
    pair_memo_free(&bind->reaches_memo);
    pair_memo_free(&bind->reaches_list_memo);
    pair_memo_free(&bind->own_members_memo);
    free(bind->own_members_found.v);
    pair_memo_free(&bind->places_kept);
    pair_memo_free(&bind->attr_facts_memo);
    free(bind->declared_names.v);
    free(bind->type_hits.v);
    free(bind->own_decl);
    free(bind->own_type_of);
    free(bind->body_type);
    chains_free(&bind->file_types.by_name);
    chains_free(&bind->file_types.by_last);
    chains_free(&bind->file_decls.by_scope);
    chains_free(&bind->file_equates.by_scope);
    msf_module_free(bind->alone);
}


/* ============================================================
 * MODULE NAME TRANSLATION AND TOP-LEVEL LOOKUP
 * ============================================================ */

uint32_t in_module(Bind *bind, size_t module_index, uint32_t name) {
    uint32_t *cached = name < bind->nnames ? &bind->names_in[module_index][name] : NULL;
    if (cached != NULL && *cached != NOT_LOOKED_UP) {
        return *cached;
    }

    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    const uint8_t *type_text = NULL;
    const uint8_t *module_text = NULL;
    uint32_t type_len = 0;
    uint32_t module_len = 0;

    if (identity_parts(text, len, &type_text, &type_len, &module_text, &module_len)) {
        const char *own_name = bind->universe[module_index]->name;
        bool is_target_module =
            own_name != NULL &&
            same_bytes(own_name, strlen(own_name), module_text, module_len);
        text = is_target_module ? type_text : NULL;
        len = text != NULL ? type_len : 0;
    }

    uint32_t found = text != NULL
        ? msf_names_find(&bind->universe[module_index]->names, text, len)
        : UINT32_MAX;
    if (cached != NULL) {
        *cached = found;
    }
    return found;
}


bool nested_candidate(Bind *bind, uint32_t name) {
    uint8_t *cached = (bind->nested_cand != NULL && name < bind->nnames)
        ? &bind->nested_cand[name]
        : NULL;
    if (cached != NULL && *cached != 0) {
        return *cached == 2;
    }

    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    const uint8_t *last = text;
    uint32_t last_len = len;

    for (uint32_t i = len; text != NULL && i-- > 0;) {
        if (text[i] == '.') {
            last = text + i + 1;
            last_len = len - i - 1;
            break;
        }
    }

    bool matches = false;
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse && !matches; mod_idx++) {
        const MsfModule *module = bind->universe[mod_idx];
        uint32_t mod_name = last == text
            ? in_module(bind, mod_idx, name)
            : (last_len != 0 ? msf_names_find(&module->names, last, last_len) : UINT32_MAX);

        matches = mod_name != UINT32_MAX && chain(&module->nested_by_last, mod_name) >= 0;

        for (int32_t a = (mod_name == UINT32_MAX || matches)
                 ? -1
                 : chain(&module->aliases_by_name, mod_name);
             a >= 0 && !matches;
             a = module->aliases_by_name.next[a]) {
            matches = module->aliases.v[a].nested;
        }
    }

    if (cached != NULL) {
        *cached = matches ? 2 : 1;
    }
    return matches;
}


int32_t chain_in_module(
    Bind *bind,
    size_t module_index,
    const Chains *by_name,
    uint32_t name
) {
    uint32_t found = in_module(bind, module_index, name);
    return found == UINT32_MAX ? -1 : chain(by_name, found);
}


bool bind_add_place_from(
    Bind *bind,
    MsfSemaPlace place,
    size_t module_index,
    uint32_t from,
    uint32_t index,
    MsfSemaRef *ref
) {
    MsfSemaResult *out = bind->out;
    uint32_t origin = ((uint32_t)module_index << 2) | from;
    uint32_t kept = 0;

    if (!pair_memo_get(&bind->places_kept, origin, index, &kept)) {
        APPEND(out, out->places, out->nplaces, out->places_cap, place);
        PlaceFrom pf = { (uint32_t)module_index, from, index };
        VEC_APPEND(out, bind->place_from, pf);
        if (out->out_of_memory) {
            return false;
        }
        kept = (uint32_t)(out->nplaces - 1);
        pair_memo_put(&bind->places_kept, origin, index, kept);
    }

    return bind_add_target(out, MSF_SEMA_PLACE | kept, ref);
}


static uint32_t find_own_member_decl(const Bind *bind, size_t module_index, uint32_t index) {
    if (module_index == 0 && index - bind->own_members < bind->nown_members) {
        return bind->own_decl[index - bind->own_members];
    }
    return UINT32_MAX;
}


bool add_place(
    Bind *bind,
    size_t module_index,
    uint32_t from,
    uint32_t index,
    MsfSemaRef *ref
) {
    const MsfModule *module = bind->universe[module_index];
    uint32_t own = from == FROM_MEMBER
        ? find_own_member_decl(bind, module_index, index)
        : UINT32_MAX;
    if (own != UINT32_MAX) {
        return bind_add_target(bind->out, own, ref);
    }

    const ModuleDecl *decl = module_decl_at(module, from, index);
    return bind_add_place_from(bind, module->places.v[decl->place], module_index, from, index, ref);
}


bool bind_hidden_outside(const Bind *bind, size_t module_index, const ModuleDecl *decl) {
    bool sees_internal =
        module_index > 0 &&
        bind->outside_flags != NULL &&
        (bind->outside_flags[module_index - 1] & MSF_SEMA_OUTSIDE_INTERNAL) != 0;

    return module_index != 0 &&
           bind->universe[module_index]->source &&
           !bind->testable &&
           !sees_internal &&
           msf_sema_facts_any(bind->rules->moduleonly) &&
           !decl->outside;
}


bool look_in_tops(Bind *bind, size_t module_index, MsfSemaRef *ref, bool *overloads) {
    const MsfModule *module = bind->universe[module_index];

    for (int32_t i = chain_in_module(bind, module_index, &module->top_by_name, ref->name);
         i >= 0;
         i = module->top_by_name.next[i]) {
        const ModuleDecl *decl = &module->top.v[i];
        if ((module_index == 0 && module->places.v[decl->place].file == bind->file) ||
            bind_hidden_outside(bind, module_index, decl)) {
            continue;
        }
        *overloads |= decl->overloads;
        if (!add_place(bind, module_index, FROM_TOP, (uint32_t)i, ref)) {
            return false;
        }
    }

    return true;
}


bool look_in_module_tops(Bind *bind, size_t module_index, MsfSemaRef *ref) {
    size_t *queue = new_array(bind->nuniverse, sizeof *queue);
    bool *queued = new_zeroed_array(bind->nuniverse, sizeof *queued);
    bool ok = queue != NULL && queued != NULL;
    size_t head = 0;
    size_t tail = 0;

    if (ok) {
        queue[tail++] = module_index;
        queued[module_index] = true;
    }

    while (ok && head < tail) {
        size_t cur = queue[head++];
        bool overloads = false;
        ok = look_in_tops(bind, cur, ref, &overloads);

        const MsfModule *module = bind->universe[cur];
        for (size_t i = 0; ok && i < module->exports.n; i++) {
            for (size_t v = 0; v < bind->nuniverse; v++) {
                if (bind->universe[v] == module->exports.v[i] && !queued[v]) {
                    queued[v] = true;
                    queue[tail++] = v;
                }
            }
        }
    }

    free(queue);
    free(queued);
    return ok;
}


/* ============================================================
 * UNIVERSE TYPE AND ALIAS COLLECTION
 * ============================================================ */

static bool mark_seen_in_generation(const Bind *bind, uint32_t *mark) {
    if (*mark == bind->generation) {
        return true;
    }
    *mark = bind->generation;
    return false;
}


static bool seen_universe_type(Bind *bind, size_t module_index, uint32_t type_index) {
    return mark_seen_in_generation(bind, &bind->seen[bind->type_base[module_index] + type_index]);
}


static void collect_universe_types(
    Bind *bind,
    const uint8_t *text,
    uint32_t len,
    bool *found,
    int depth
);


static void collect_nested_aliases(
    Bind *bind,
    size_t module_index,
    const uint8_t *text,
    uint32_t len,
    bool *found,
    int depth
) {
    const MsfModule *module = bind->universe[module_index];
    uint32_t dot = len;
    while (dot > 0 && text[dot - 1] != '.') {
        dot--;
    }

    uint32_t inner = dot != 0
        ? msf_names_find(&module->names, text + dot, len - dot)
        : UINT32_MAX;

    for (int32_t a = inner == UINT32_MAX ? -1 : chain(&module->aliases_by_name, inner);
         a >= 0;
         a = module->aliases_by_name.next[a]) {
        const MsfSemaTypeAlias *alias = &module->aliases.v[a];
        uint32_t owner_len = 0;
        const uint8_t *owner = (alias->nested && alias->owner != MSF_SEMA_NO_NAME)
            ? msf_names_text(&module->names, alias->owner, &owner_len)
            : NULL;

        if (owner == NULL || !same_bytes(owner, owner_len, text, dot - 1)) {
            continue;
        }

        uint32_t *mark = &bind->alias_collected[bind->alias_base[module_index] + (uint32_t)a];
        if (*mark == bind->collect_generation) {
            continue;
        }
        *mark = bind->collect_generation;

        if (alias->type == MSF_SEMA_NO_NAME) {
            continue;
        }

        uint32_t target_len = 0;
        const uint8_t *target = msf_names_text(&module->names, alias->type, &target_len);
        collect_universe_types(bind, target, target_len, found, depth + 1);
    }
}


static void collect_universe_types(
    Bind *bind,
    const uint8_t *text,
    uint32_t len,
    bool *found,
    int depth
) {
    for (size_t u = 0; u < bind->nuniverse; u++) {
        const MsfModule *module = bind->universe[u];
        if (depth < ALIAS_DEPTH && memchr(text, '.', len) != NULL) {
            collect_nested_aliases(bind, u, text, len, found, depth);
        }

        uint32_t name = msf_names_find(&module->names, text, len);
        if (name == UINT32_MAX) {
            continue;
        }

        for (int32_t t = chain(&module->types_by_name, name);
             t >= 0;
             t = module->types_by_name.next[t]) {
            bool bare_extension =
                module->types.v[t].extends &&
                u > 0 &&
                bind->outside_flags != NULL &&
                (bind->outside_flags[u - 1] & MSF_SEMA_OUTSIDE_BARE) != 0;
            if (bare_extension) {
                continue;
            }
            *found = true;
            QueuedType hit = { (uint32_t)u, (uint32_t)t };
            PUSH(bind->out, bind->type_hits.v, bind->type_hits.n, bind->type_hits.cap, hit);
        }

        if (depth >= ALIAS_DEPTH) {
            continue;
        }

        const uint8_t *dot = memchr(text, '.', len);
        if (depth == 0 && dot != NULL) {
            uint32_t prefix_len = (uint32_t)(dot - text);
            uint32_t prefix_id = msf_names_find(&module->names, text, prefix_len);

            for (int32_t a = prefix_id == UINT32_MAX ? -1 : chain(&module->aliases_by_type, prefix_id);
                 a >= 0;
                 a = module->aliases_by_type.next[a]) {
                if (module->aliases.v[a].nested) {
                    continue;
                }

                uint32_t alias_len = 0;
                const uint8_t *alias_text = msf_names_text(
                    &module->names,
                    module->aliases.v[a].name,
                    &alias_len
                );
                char qbuf[512];
                uint32_t suffix_len = len - prefix_len;
                if (alias_text == NULL || alias_len + suffix_len >= sizeof qbuf) {
                    continue;
                }

                memcpy(qbuf, alias_text, alias_len);
                memcpy(qbuf + alias_len, dot, suffix_len);

                for (size_t v = 0; v < bind->nuniverse; v++) {
                    const MsfModule *other_mod = bind->universe[v];
                    uint32_t qn = msf_names_find(
                        &other_mod->names,
                        (const uint8_t *)qbuf,
                        alias_len + suffix_len
                    );
                    bool declares_root = false;

                    if (v != u) {
                        uint32_t rn = msf_names_find(&other_mod->names, alias_text, alias_len);
                        for (int32_t rt = rn == UINT32_MAX ? -1 : chain(&other_mod->types_by_name, rn);
                             rt >= 0;
                             rt = other_mod->types_by_name.next[rt]) {
                            declares_root |= !other_mod->types.v[rt].extends;
                        }
                    }
                    if (declares_root) {
                        continue;
                    }

                    for (int32_t t = qn == UINT32_MAX ? -1 : chain(&other_mod->types_by_name, qn);
                         t >= 0;
                         t = other_mod->types_by_name.next[t]) {
                        if (other_mod->types.v[t].extends) {
                            QueuedType hit = { (uint32_t)v, (uint32_t)t };
                            PUSH(
                                bind->out,
                                bind->type_hits.v,
                                bind->type_hits.n,
                                bind->type_hits.cap,
                                hit
                            );
                        }
                    }
                }
            }
        }

        for (int32_t a = depth != 0 ? -1 : chain(&module->aliases_by_type, name);
             a >= 0;
             a = module->aliases_by_type.next[a]) {
            if (module->aliases.v[a].nested && dot == NULL) {
                continue;
            }

            uint32_t alias_len = 0;
            uint32_t owner_len = 0;
            uint32_t lookup_len = 0;
            const uint8_t *alias_text = msf_names_text(
                &module->names,
                module->aliases.v[a].name,
                &alias_len
            );
            const uint8_t *owner_text =
                (module->aliases.v[a].nested && module->aliases.v[a].owner != MSF_SEMA_NO_NAME)
                    ? msf_names_text(&module->names, module->aliases.v[a].owner, &owner_len)
                    : NULL;

            char qalias[512];
            const uint8_t *lookup_txt = alias_text;
            const uint8_t *root_txt = alias_text;
            uint32_t root_len = alias_len;

            if (module->aliases.v[a].nested) {
                if (owner_text == NULL ||
                    alias_text == NULL ||
                    owner_len + 1 + alias_len >= sizeof qalias) {
                    continue;
                }
                memcpy(qalias, owner_text, owner_len);
                qalias[owner_len] = '.';
                memcpy(qalias + owner_len + 1, alias_text, alias_len);
                lookup_txt = (const uint8_t *)qalias;
                lookup_len = owner_len + 1 + alias_len;
                root_txt = owner_text;
                root_len = owner_len;
            } else {
                if (alias_text == NULL) {
                    continue;
                }
                lookup_len = alias_len;
            }

            for (size_t v = 0; v < bind->nuniverse; v++) {
                const MsfModule *other_mod = bind->universe[v];
                uint32_t an = msf_names_find(&other_mod->names, lookup_txt, lookup_len);
                bool declares_own = false;

                if (v != u) {
                    uint32_t rn = msf_names_find(&other_mod->names, root_txt, root_len);
                    for (int32_t t = rn == UINT32_MAX ? -1 : chain(&other_mod->types_by_name, rn);
                         t >= 0;
                         t = other_mod->types_by_name.next[t]) {
                        declares_own |= !other_mod->types.v[t].extends;
                    }
                }
                if (declares_own) {
                    continue;
                }

                for (int32_t t = an == UINT32_MAX ? -1 : chain(&other_mod->types_by_name, an);
                     t >= 0;
                     t = other_mod->types_by_name.next[t]) {
                    if (other_mod->types.v[t].extends) {
                        QueuedType hit = { (uint32_t)v, (uint32_t)t };
                        PUSH(
                            bind->out,
                            bind->type_hits.v,
                            bind->type_hits.n,
                            bind->type_hits.cap,
                            hit
                        );
                    }
                }
            }
        }

        for (int32_t a = chain(&module->aliases_by_name, name);
             a >= 0;
             a = module->aliases_by_name.next[a]) {
            if (module->aliases.v[a].nested || module->aliases.v[a].type == MSF_SEMA_NO_NAME) {
                continue;
            }

            uint32_t *mark = &bind->alias_collected[bind->alias_base[u] + (uint32_t)a];
            if (*mark == bind->collect_generation) {
                continue;
            }
            *mark = bind->collect_generation;

            uint32_t target_len = 0;
            const uint8_t *target = msf_names_text(
                &module->names,
                module->aliases.v[a].type,
                &target_len
            );
            collect_universe_types(bind, target, target_len, found, depth + 1);
        }
    }
}


static bool collect_identity_types(
    Bind *bind,
    const uint8_t *text,
    uint32_t len,
    TypesOfName *entry
) {
    const uint8_t *type_text = NULL;
    const uint8_t *module_text = NULL;
    uint32_t type_len = 0;
    uint32_t module_len = 0;

    if (!identity_parts(text, len, &type_text, &type_len, &module_text, &module_len)) {
        return false;
    }

    int32_t target_mod = universe_named(bind, module_text, module_len);
    for (size_t u = 0; target_mod >= 0 && u < bind->nuniverse; u++) {
        const MsfModule *module = bind->universe[u];
        uint32_t name = msf_names_find(&module->names, type_text, type_len);
        bool declares_own = false;

        for (int32_t t = name == UINT32_MAX ? -1 : chain(&module->types_by_name, name);
             t >= 0;
             t = module->types_by_name.next[t]) {
            declares_own |= !module->types.v[t].extends;
        }

        for (int32_t t = name == UINT32_MAX ? -1 : chain(&module->types_by_name, name);
             t >= 0;
             t = module->types_by_name.next[t]) {
            const ModuleType *mod_type = &module->types.v[t];
            if (u != (size_t)target_mod && (!mod_type->extends || declares_own)) {
                continue;
            }
            bool bare_extension =
                mod_type->extends &&
                u > 0 &&
                bind->outside_flags != NULL &&
                (bind->outside_flags[u - 1] & MSF_SEMA_OUTSIDE_BARE) != 0;
            if (bare_extension) {
                continue;
            }

            entry->found = true;
            QueuedType hit = { (uint32_t)u, (uint32_t)t };
            PUSH(bind->out, bind->type_hits.v, bind->type_hits.n, bind->type_hits.cap, hit);
        }
    }

    return true;
}


static void collect_plain_types(
    Bind *bind,
    const uint8_t *text,
    uint32_t len,
    TypesOfName *entry
) {
    bind->collect_generation++;
    collect_universe_types(bind, text, len, &entry->found, 0);

    const uint8_t *dot = memchr(text, '.', len);
    bool own_shadows = false;
    bool has_own_declared_nested = false;

    for (size_t i = entry->first; i < bind->type_hits.n && !own_shadows; i++) {
        if (bind->type_hits.v[i].module != 0) {
            continue;
        }
        const ModuleType *mod_type = &bind->universe[0]->types.v[bind->type_hits.v[i].type];
        if (dot == NULL) {
            own_shadows = !mod_type->extends && !mod_type->nested && !mod_type->overloads;
        } else if (!mod_type->extends && !mod_type->overloads) {
            uint32_t tlen = 0;
            const uint8_t *ttext = msf_names_text(&bind->universe[0]->names, mod_type->name, &tlen);
            if (ttext != NULL && same_bytes(ttext, tlen, text, len)) {
                has_own_declared_nested = true;
            }
        }
    }

    if (!own_shadows && dot != NULL && has_own_declared_nested) {
        uint32_t root = msf_names_find(&bind->universe[0]->names, text, (uint32_t)(dot - text));
        for (int32_t rt = root == UINT32_MAX ? -1 : chain(&bind->universe[0]->types_by_name, root);
             rt >= 0 && !own_shadows;
             rt = bind->universe[0]->types_by_name.next[rt]) {
            const ModuleType *mod_type = &bind->universe[0]->types.v[rt];
            own_shadows = !mod_type->extends && !mod_type->nested && !mod_type->overloads;
        }
    }

    if (own_shadows) {
        size_t write_pos = entry->first;
        for (size_t i = entry->first; i < bind->type_hits.n; i++) {
            if (bind->type_hits.v[i].module == 0) {
                bind->type_hits.v[write_pos++] = bind->type_hits.v[i];
            }
        }
        bind->type_hits.n = write_pos;
    }
}


static TypesOfName *lookup_types_of_text(Bind *bind, const uint8_t *text, uint32_t len) {
    uint32_t id = msf_names_add(&bind->type_names, text, len);
    if (id == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return NULL;
    }

    if (id == bind->types_of_name.n) {
        TypesOfName entry = {
            .first = (uint32_t)bind->type_hits.n,
            .count = 0,
            .found = false,
            .aliased = 0
        };
        if (!collect_identity_types(bind, text, len, &entry)) {
            collect_plain_types(bind, text, len, &entry);
        }
        entry.count = (uint32_t)(bind->type_hits.n - entry.first);
        PUSH(
            bind->out,
            bind->types_of_name.v,
            bind->types_of_name.n,
            bind->types_of_name.cap,
            entry
        );
    }

    return id < bind->types_of_name.n ? &bind->types_of_name.v[id] : NULL;
}


void bind_queue_name(
    Bind *bind,
    const uint8_t *text,
    uint32_t length,
    size_t *tail,
    bool *found
) {
    const TypesOfName *entry = lookup_types_of_text(bind, text, length);
    if (entry == NULL) {
        return;
    }

    *found |= entry->found;
    for (uint32_t i = 0; i < entry->count; i++) {
        QueuedType hit = bind->type_hits.v[entry->first + i];
        if (!seen_universe_type(bind, hit.module, hit.type)) {
            bind->queue[(*tail)++] = hit;
        }
    }
}


/* A slice into type_hits. Indices stay valid when a nested lookup grows either cache. */
TypesOfName types_named(Bind *bind, const uint8_t *text, uint32_t length) {
    uint8_t copy[256];
    if (bind->nuniverse == 0 || bind->alias_base == NULL || length > sizeof copy) {
        return (TypesOfName){ 0 };
    }

    memcpy(copy, text, length);
    const TypesOfName *entry = lookup_types_of_text(bind, copy, length);
    return entry ? *entry : (TypesOfName){ 0 };
}


uint32_t types_seen(
    Bind *bind,
    const uint8_t *text,
    uint32_t length,
    QueuedType *hits,
    uint32_t room
) {
    uint32_t count = 0;
    TypesOfName named = types_named(bind, text, length);

    for (uint32_t i = 0; i < named.count && count < room; i++) {
        QueuedType hit = bind->type_hits.v[named.first + i];
        if (!bind->universe[hit.module]->types.v[hit.type].extends) {
            hits[count++] = hit;
        }
    }
    return count;
}


uint32_t aliased_type_name(Bind *bind, uint32_t name) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    uint8_t copy[256];
    if (text == NULL || len > sizeof copy) {
        return name;
    }

    memcpy(copy, text, len);
    TypesOfName *entry = lookup_types_of_text(bind, copy, len);
    if (entry == NULL) {
        return name;
    }
    if (entry->aliased != 0) {
        return entry->aliased - 1;
    }

    const uint8_t *target_text = NULL;
    uint32_t target_len = 0;
    bool unique_alias = true;

    for (uint32_t i = 0; i < entry->count && unique_alias; i++) {
        QueuedType hit = bind->type_hits.v[entry->first + i];
        const ModuleType *mod_type = &bind->universe[hit.module]->types.v[hit.type];
        if (mod_type->extends) {
            continue;
        }

        uint32_t own_len = 0;
        const uint8_t *own_text = msf_names_text(
            &bind->universe[hit.module]->names,
            mod_type->name,
            &own_len
        );
        unique_alias =
            own_text != NULL &&
            !type_text_is(own_text, own_len, copy, len) &&
            (target_text == NULL || same_bytes(own_text, own_len, target_text, target_len));
        target_text = own_text;
        target_len = own_len;
    }

    uint32_t resolved = (unique_alias && target_text != NULL)
        ? msf_names_add(bind->names, target_text, target_len)
        : name;
    if (resolved == UINT32_MAX) {
        bind->out->out_of_memory = true;
        resolved = name;
    }

    entry = lookup_types_of_text(bind, copy, len);
    if (entry != NULL) {
        entry->aliased = resolved + 1;
    }
    return resolved;
}
