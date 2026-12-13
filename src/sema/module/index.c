/*
 * index.c
 *
 * Binary serialization and deserialization of sealed `MsfModule` symbol tables (`msf_module_save`,
 * `msf_module_load`, `msf_module_fingerprint`).
 *
 * Allows precompiled SDK or upstream module interfaces to be loaded directly into sealed
 * `MsfModule` structures without re-lexing or re-parsing `.swiftinterface` files. Every serialized
 * blob carries an `IndexHeader` keyed by struct sizes, spec rule text, and fact count (`index_key`)
 * plus a 64-bit FNV-1a payload fingerprint so stale or truncated module caches are rejected.
 */

#include "../internal.h"


enum { INDEX_VERSION = 13 };

static const char INDEX_MAGIC[8] = { 'L', 'X', 'M', 'O', 'D', 'U', 'L', 'E' };
static const uint64_t FNV_OFFSET_BASIS = 14695981039346656037ull;
static const uint64_t FNV_PRIME = 1099511628211ull;


/* ============================================================
 * FINGERPRINTING AND COMPATIBILITY KEY
 * ============================================================ */

static uint64_t hash_bytes(uint64_t hash, const void *bytes, size_t count) {
    const uint8_t *cursor = bytes;
    for (size_t i = 0; i < count; i++) {
        hash = (hash ^ cursor[i]) * FNV_PRIME;
    }
    return hash;
}


static uint64_t compute_index_key(const MsfSemaTables *rules) {
    const uint32_t layout_sizes[] = {
        sizeof(ModuleDecl),
        sizeof(ModuleType),
        sizeof(MsfSemaTy),
        sizeof(MsfSemaPlace),
        sizeof(MsfSemaTypeAlias),
        sizeof(MsfSemaParam),
        sizeof(MsfSemaEquate),
        sizeof(MsfSemaCondition),
        sizeof(MsfModuleImport),
        sizeof(MsfSemaVersion),
        sizeof(MsfSemaFacts)
    };

    uint64_t hash = hash_bytes(FNV_OFFSET_BASIS, layout_sizes, sizeof layout_sizes);
    return hash_bytes(hash, &rules->table_fingerprint, sizeof rules->table_fingerprint);
}


typedef struct {
    uint32_t version;
    uint64_t key;
    uint64_t source;
    uint64_t fingerprint;
    uint32_t nnames;
    uint32_t nplaces;
    uint32_t ntop;
    uint32_t nmembers;
    uint32_t ntypes;
    uint32_t ninherits;
    uint32_t nconditions;
    uint32_t naliases;
    uint32_t nparams;
    uint32_t ntyargs;
    uint32_t nsigs;
    uint32_t nequates;
    uint32_t nimports;
    uint32_t nversions;
    uint32_t name_length;
    uint32_t nfiles;
    uint32_t name_file;
    uint8_t foreign;
    uint8_t is_source;
} IndexHeader;


/* ============================================================
 * SERIALIZATION
 * ============================================================ */

typedef struct {
    uint8_t *bytes; /* NULL when `keep` is false (fingerprint-only pass) */
    size_t n;
    size_t cap;
    bool keep;
    bool out_of_memory;
    uint64_t hash;
} Sink;


static void sink_put(Sink *sink, const void *bytes, size_t count) {
    sink->hash = hash_bytes(sink->hash, bytes, count);
    if (!sink->keep || count == 0) {
        return;
    }

    MAKE_ROOM_FOR(sink, sink->bytes, sink->n, sink->cap, count);
    if (sink->out_of_memory) {
        return;
    }

    memcpy(sink->bytes + sink->n, bytes, count);
    sink->n += count;
}


static bool push_unique_file(U32Buf *files, uint32_t file_id) {
    bool oom = false;
    const uint32_t *items = u32_buf_cdata(files);
    uint32_t pos = 0;
    while (pos < files->count && items[pos] != file_id) {
        pos++;
    }
    if (pos == files->count && !u32_buf_push(files, file_id, &oom)) {
        return false;
    }
    return true;
}


static uint32_t relative_file_index(const uint32_t *files, uint32_t file_count, uint32_t file_id) {
    uint32_t pos = 0;
    while (pos < file_count && files[pos] != file_id) {
        pos++;
    }
    return pos;
}


/* Collects the module's distinct file ids in first-encounter order. */
static bool collect_own_files(const MsfModule *module, U32Buf *files) {
    for (size_t i = 0; i < module->places.n; i++) {
        if (!push_unique_file(files, module->places.v[i].file)) {
            return false;
        }
    }

    for (size_t i = 0; i < module->types.n; i++) {
        if (!push_unique_file(files, module->types.v[i].file)) {
            return false;
        }
    }

    if (module->name_file != UINT32_MAX && !push_unique_file(files, module->name_file)) {
        return false;
    }

    return true;
}


static void write_payload(
    Sink *sink,
    const MsfModule *module,
    const uint32_t *files,
    uint32_t file_count
) {
    if (module->name != NULL) {
        sink_put(sink, module->name, strlen(module->name));
    }

    for (size_t i = 0; i < module->names.count; i++) {
        uint32_t length = 0;
        const uint8_t *text = msf_names_text(&module->names, (uint32_t)i, &length);
        sink_put(sink, &length, sizeof length);
        sink_put(sink, text, length);
    }

    for (size_t i = 0; i < module->places.n; i++) {
        MsfSemaPlace place;
        memset(&place, 0, sizeof place);
        place = module->places.v[i];
        place.file = relative_file_index(files, file_count, place.file);
        sink_put(sink, &place, sizeof place);
    }

    sink_put(sink, module->top.v, module->top.n * sizeof *module->top.v);
    sink_put(sink, module->members.v, module->members.n * sizeof *module->members.v);

    for (size_t i = 0; i < module->types.n; i++) {
        ModuleType mod_type;
        memset(&mod_type, 0, sizeof mod_type);
        mod_type = module->types.v[i];
        mod_type.file = relative_file_index(files, file_count, mod_type.file);
        sink_put(sink, &mod_type, sizeof mod_type);
    }

    sink_put(sink, module->inherits.v, module->inherits.n * sizeof *module->inherits.v);
    sink_put(sink, module->conditions.v, module->conditions.n * sizeof *module->conditions.v);
    sink_put(sink, module->aliases.v, module->aliases.n * sizeof *module->aliases.v);
    sink_put(sink, module->params.v, module->params.n * sizeof *module->params.v);
    sink_put(sink, module->tyargs.v, module->tyargs.n * sizeof *module->tyargs.v);
    sink_put(sink, module->sigs.v, module->sigs.n * sizeof *module->sigs.v);
    sink_put(sink, module->equates.v, module->equates.n * sizeof *module->equates.v);
    sink_put(sink, module->imports.v, module->imports.n * sizeof *module->imports.v);
    sink_put(sink, module->versions.v, module->versions.n * sizeof *module->versions.v);
}


uint64_t msf_module_fingerprint(const MsfModule *module) {
    U32Buf files = { 0 };
    if (!collect_own_files(module, &files)) {
        u32_buf_free(&files);
        return 0;
    }

    Sink sink = { .hash = FNV_OFFSET_BASIS };
    write_payload(&sink, module, u32_buf_cdata(&files), files.count);
    u32_buf_free(&files);
    return sink.hash;
}


size_t msf_module_save(
    const MsfModule *module,
    const MsfSemaTables *rules,
    uint64_t source,
    uint8_t **bytes
) {
    U32Buf files = { 0 };
    if (!collect_own_files(module, &files)) {
        u32_buf_free(&files);
        *bytes = NULL;
        return 0;
    }

    const uint32_t *file_items = u32_buf_cdata(&files);
    uint32_t file_count = files.count;

    Sink fingerprint_sink = { .hash = FNV_OFFSET_BASIS };
    write_payload(&fingerprint_sink, module, file_items, file_count);

    IndexHeader header;
    memset(&header, 0, sizeof header);
    header.version = INDEX_VERSION;
    header.key = compute_index_key(rules);
    header.source = source;
    header.fingerprint = fingerprint_sink.hash;
    header.nnames = (uint32_t)module->names.count;
    header.nplaces = (uint32_t)module->places.n;
    header.ntop = (uint32_t)module->top.n;
    header.nmembers = (uint32_t)module->members.n;
    header.ntypes = (uint32_t)module->types.n;
    header.ninherits = (uint32_t)module->inherits.n;
    header.nconditions = (uint32_t)module->conditions.n;
    header.naliases = (uint32_t)module->aliases.n;
    header.nparams = (uint32_t)module->params.n;
    header.ntyargs = (uint32_t)module->tyargs.n;
    header.nsigs = (uint32_t)module->sigs.n;
    header.nequates = (uint32_t)module->equates.n;
    header.nimports = (uint32_t)module->imports.n;
    header.nversions = (uint32_t)module->versions.n;
    header.name_length = module->name != NULL ? (uint32_t)strlen(module->name) : 0;
    header.nfiles = file_count;
    header.name_file = UINT32_MAX;
    header.foreign = module->foreign;
    header.is_source = module->source;

    if (module->name_file != UINT32_MAX) {
        header.name_file = relative_file_index(file_items, file_count, module->name_file);
    }

    Sink sink = { .keep = true, .hash = FNV_OFFSET_BASIS };
    sink_put(&sink, INDEX_MAGIC, sizeof INDEX_MAGIC);
    sink_put(&sink, &header, sizeof header);
    write_payload(&sink, module, file_items, file_count);
    u32_buf_free(&files);

    if (sink.out_of_memory) {
        free(sink.bytes);
        *bytes = NULL;
        return 0;
    }

    *bytes = sink.bytes;
    return sink.n;
}


/* ============================================================
 * DESERIALIZATION
 * ============================================================ */

typedef struct {
    const uint8_t *at;
    const uint8_t *end;
} Source;


static bool source_take(Source *source, void *dst, size_t count) {
    if ((size_t)(source->end - source->at) < count) {
        return false;
    }

    memcpy(dst, source->at, count);
    source->at += count;
    return true;
}


static bool read_array_items(
    Source *source,
    void **items_out,
    size_t *count_out,
    size_t *cap_out,
    size_t count,
    size_t elem_size,
    uint64_t *hash
) {
    if (count != 0) {
        if (elem_size == 0 || count > SIZE_MAX / elem_size) {
            return false;
        }
        size_t bytes = count * elem_size;
        if (bytes > (size_t)(source->end - source->at)) {
            return false;
        }
        *items_out = malloc(bytes);
        if (*items_out == NULL || !source_take(source, *items_out, bytes)) {
            return false;
        }
        *hash = hash_bytes(*hash, *items_out, bytes);
    } else {
        *items_out = NULL;
    }

    *count_out = count;
    *cap_out = count;
    return true;
}

#define READ_VEC(source, vec, count, hash) \
    read_array_items(source, (void **)&(vec).v, &(vec).n, &(vec).cap, count, sizeof *(vec).v, hash)


static bool range_ok(uint32_t start, uint32_t count, size_t limit) {
    return (size_t)start <= limit && (size_t)count <= limit - (size_t)start;
}


static bool opt_name_ok(uint32_t name, size_t nnames) {
    return name == MSF_SEMA_NO_NAME || (size_t)name < nnames;
}


static bool plus1_name_ok(uint32_t encoded, size_t nnames) {
    return encoded == 0 || (size_t)(encoded - 1) < nnames;
}


static bool ty_ok(const MsfSemaTy *ty, size_t nnames, size_t ntyargs) {
    if (!opt_name_ok(ty->name, nnames) ||
        !opt_name_ok(ty->bound, nnames) ||
        !plus1_name_ok(ty->written, nnames) ||
        !range_ok(ty->args, ty->nargs, ntyargs)) {
        return false;
    }
    if (ty->kind == MSF_SEMA_TY_DEPENDENT_MEMBER &&
        !opt_name_ok(ty->assoc_protocol, nnames)) {
        return false;
    }
    if (ty->kind == MSF_SEMA_TY_FUNCTION && !plus1_name_ok(ty->isolated_attr, nnames)) {
        return false;
    }
    return true;
}


static bool decl_ok(const MsfModule *module, const ModuleDecl *decl) {
    size_t nnames = module->names.count;
    size_t ntyargs = module->tyargs.n;
    if ((size_t)decl->name >= nnames || (size_t)decl->place >= module->places.n) {
        return false;
    }
    if (decl->sig == MSF_SEMA_NO_NAME) {
        if (decl->nsig != 0) {
            return false;
        }
    } else if (!range_ok(decl->sig, decl->nsig, module->sigs.n)) {
        return false;
    }
    if (decl->owner != UINT32_MAX && (size_t)decl->owner >= module->types.n) {
        return false;
    }
    if (!plus1_name_ok(decl->said, nnames) ||
        !opt_name_ok(decl->aliased, nnames) ||
        (size_t)decl->written_ty > ntyargs ||
        !range_ok(decl->equates, decl->nequates, module->equates.n) ||
        !plus1_name_ok(decl->version, nnames) ||
        (size_t)decl->avail_version > module->versions.n ||
        !range_ok(decl->attrs, decl->nattrs, module->params.n) ||
        !range_ok(decl->params, decl->nparams, module->params.n) ||
        !range_ok(decl->conditions, decl->nconditions, module->conditions.n) ||
        (size_t)decl->attributes_ty > ntyargs ||
        (size_t)decl->wrapped_ty > ntyargs ||
        !ty_ok(&decl->type, nnames, ntyargs)) {
        return false;
    }
    return true;
}


static bool validate_loaded_module(const MsfModule *module) {
    size_t nnames = module->names.count;
    size_t ntyargs = module->tyargs.n;

    for (size_t i = 0; i < module->inherits.n; i++) {
        if ((size_t)module->inherits.v[i] >= nnames) {
            return false;
        }
    }
    for (size_t i = 0; i < module->params.n; i++) {
        if ((size_t)module->params.v[i] >= nnames) {
            return false;
        }
    }
    for (size_t i = 0; i < module->conditions.n; i++) {
        if ((size_t)module->conditions.v[i].name >= nnames ||
            (size_t)module->conditions.v[i].bound >= nnames) {
            return false;
        }
    }
    for (size_t i = 0; i < module->versions.n; i++) {
        if (!opt_name_ok(module->versions.v[i].platform, nnames)) {
            return false;
        }
    }
    for (size_t i = 0; i < module->imports.n; i++) {
        if ((size_t)module->imports.v[i].name >= nnames) {
            return false;
        }
    }
    for (size_t i = 0; i < ntyargs; i++) {
        if (!ty_ok(&module->tyargs.v[i], nnames, ntyargs)) {
            return false;
        }
    }
    for (size_t i = 0; i < module->sigs.n; i++) {
        const MsfSemaParam *param = &module->sigs.v[i];
        if (!opt_name_ok(param->label, nnames) ||
            !plus1_name_ok(param->attribute, nnames) ||
            !ty_ok(&param->type, nnames, ntyargs)) {
            return false;
        }
    }
    for (size_t i = 0; i < module->equates.n; i++) {
        if (!ty_ok(&module->equates.v[i].left, nnames, ntyargs) ||
            !ty_ok(&module->equates.v[i].right, nnames, ntyargs)) {
            return false;
        }
    }
    for (size_t i = 0; i < module->aliases.n; i++) {
        const MsfSemaTypeAlias *alias = &module->aliases.v[i];
        if ((size_t)alias->name >= nnames ||
            !opt_name_ok(alias->type, nnames) ||
            !opt_name_ok(alias->owner, nnames) ||
            !ty_ok(&alias->written, nnames, ntyargs)) {
            return false;
        }
    }
    for (size_t i = 0; i < module->top.n; i++) {
        if (!decl_ok(module, &module->top.v[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < module->members.n; i++) {
        if (!decl_ok(module, &module->members.v[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < module->types.n; i++) {
        const ModuleType *type = &module->types.v[i];
        if ((size_t)type->name >= nnames ||
            !opt_name_ok(type->kind, nnames) ||
            !range_ok(type->members, type->nmembers, module->members.n) ||
            !range_ok(type->members + type->nmembers, type->ngenerics, module->members.n) ||
            !range_ok(type->inherits, type->ninherits, module->inherits.n) ||
            !range_ok(type->required_first, type->nrequired, type->ninherits) ||
            !range_ok(type->params, type->nparams, module->params.n) ||
            !range_ok(type->conditions, type->nconditions, module->conditions.n) ||
            !range_ok(type->member_conditions, type->nmember_conditions, module->conditions.n) ||
            !range_ok(type->equates, type->nequates, module->equates.n) ||
            !range_ok(type->attrs, type->nattrs, module->params.n)) {
            return false;
        }
        if (type->decl_where == MSF_DECL_TOP) {
            if ((size_t)type->decl >= module->top.n) {
                return false;
            }
        } else if (type->decl_where == MSF_DECL_MEMBER) {
            if ((size_t)type->decl >= module->members.n) {
                return false;
            }
        } else if (type->decl_where != MSF_DECL_NONE) {
            return false;
        }
    }

    return true;
}


static bool read_payload(
    Source *source,
    const IndexHeader *header,
    uint32_t file_base,
    MsfModule *module,
    uint64_t *hash
) {
    if (header->name_length != 0) {
        if (header->name_length > (size_t)(source->end - source->at)) {
            return false;
        }
        char *name = malloc(header->name_length + 1);
        if (name == NULL || !source_take(source, name, header->name_length)) {
            free(name);
            return false;
        }
        name[header->name_length] = '\0';
        *hash = hash_bytes(*hash, name, header->name_length);
        module->name = name;
    }

    for (uint32_t i = 0; i < header->nnames; i++) {
        uint32_t length = 0;
        if (!source_take(source, &length, sizeof length) ||
            (size_t)(source->end - source->at) < length) {
            return false;
        }

        *hash = hash_bytes(*hash, &length, sizeof length);
        *hash = hash_bytes(*hash, source->at, length);
        uint32_t id = msf_names_add(&module->names, source->at, length);
        source->at += length;
        if (id != i) {
            return false;
        }
    }

    if (!READ_VEC(source, module->places, header->nplaces, hash)) {
        return false;
    }
    for (size_t i = 0; i < module->places.n; i++) {
        uint32_t rel = module->places.v[i].file;
        if (rel >= header->nfiles || rel > UINT32_MAX - file_base) {
            return false;
        }
        module->places.v[i].file = file_base + rel;
    }

    if (!READ_VEC(source, module->top, header->ntop, hash) ||
        !READ_VEC(source, module->members, header->nmembers, hash) ||
        !READ_VEC(source, module->types, header->ntypes, hash)) {
        return false;
    }
    for (size_t i = 0; i < module->types.n; i++) {
        uint32_t rel = module->types.v[i].file;
        if (rel >= header->nfiles || rel > UINT32_MAX - file_base) {
            return false;
        }
        module->types.v[i].file = file_base + rel;
    }

    return READ_VEC(source, module->inherits, header->ninherits, hash) &&
           READ_VEC(source, module->conditions, header->nconditions, hash) &&
           READ_VEC(source, module->aliases, header->naliases, hash) &&
           READ_VEC(source, module->params, header->nparams, hash) &&
           READ_VEC(source, module->tyargs, header->ntyargs, hash) &&
           READ_VEC(source, module->sigs, header->nsigs, hash) &&
           READ_VEC(source, module->equates, header->nequates, hash) &&
           READ_VEC(source, module->imports, header->nimports, hash) &&
           READ_VEC(source, module->versions, header->nversions, hash);
}


MsfModule *msf_module_load(
    const MsfSemaTables *rules,
    uint64_t source_fingerprint,
    uint32_t file_base,
    const uint8_t *bytes,
    size_t length
) {
    Source source = { bytes, bytes + length };
    char magic[sizeof INDEX_MAGIC];
    IndexHeader header;

    if (!source_take(&source, magic, sizeof magic) ||
        memcmp(magic, INDEX_MAGIC, sizeof magic) != 0 ||
        !source_take(&source, &header, sizeof header) ||
        header.version != INDEX_VERSION ||
        header.key != compute_index_key(rules) ||
        (source_fingerprint != 0 && header.source != source_fingerprint)) {
        return NULL;
    }

    if (header.name_file != UINT32_MAX &&
        (header.name_file >= header.nfiles || header.name_file > UINT32_MAX - file_base)) {
        return NULL;
    }

    MsfModule *module = msf_module_new();
    if (module == NULL) {
        return NULL;
    }

    uint64_t hash = FNV_OFFSET_BASIS;
    bool ok = read_payload(&source, &header, file_base, module, &hash) &&
              hash == header.fingerprint &&
              source.at == source.end &&
              validate_loaded_module(module);

    module->foreign = header.foreign;
    module->source = header.is_source;
    module->name_file = header.name_file == UINT32_MAX
        ? UINT32_MAX
        : file_base + header.name_file;

    if (!ok || !msf_module_seal(module)) {
        msf_module_free(module);
        return NULL;
    }

    return module;
}
