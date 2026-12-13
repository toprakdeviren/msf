/* src/api/api.c — public entry points (msf_lex, msf_parse, msf_analyze, msf_result_free),
 * MsfInput traversal, directory discovery, error reporting, and MsfResultStorage lifecycle. */
#include "internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

enum {
    MSF_INPUT_MAX_DEPTH = 64
};

/* ============================================================================
 * Error & Status Helpers
 * ============================================================================ */

MSF_API const char *msf_status_string(MsfStatus status) {
    switch (status) {
        case MSF_OK:                  return "ok";
        case MSF_ERROR_MEMORY:        return "out of memory";
        case MSF_ERROR_READ:          return "read error";
        case MSF_ERROR_WRITE:         return "write error";
        case MSF_ERROR_THREAD:        return "thread error";
        case MSF_ERROR_USAGE:         return "invalid usage";
        case MSF_ERROR_INVALID_INPUT: return "invalid input";
        case MSF_ERROR_INPUT_CYCLE:   return "cyclic input list";
        case MSF_ERROR_INTERNAL:      return "internal error";
        default:                      return "unknown error";
    }
}

static void copy_cstr_trunc(char *dst, size_t cap, const char *src) {
    if (dst == NULL || cap == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static MsfStatus set_error(MsfError *error, MsfStatus status, const char *path,
                           const char *message) {
    if (error != NULL) {
        memset(error, 0, sizeof *error);
        error->status = status;
        copy_cstr_trunc(error->path, sizeof error->path, path);
        copy_cstr_trunc(error->message, sizeof error->message,
                        message != NULL ? message : msf_status_string(status));
    }
    return status;
}

/* ============================================================================
 * Declaration Identity Hash (equality fields only, no struct padding)
 * ============================================================================ */

static uint64_t splitmix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

MSF_API uint64_t msf_decl_hash(MsfDeclId id) {
    uint64_t h = splitmix64((uint64_t)id.where);
    h = splitmix64(h ^ (uint64_t)(uintptr_t)id.module);
    h = splitmix64(h ^ (((uint64_t)id.file << 32) | (uint64_t)id.index));
    return h;
}

/* ============================================================================
 * Input Pre-Scan (validation, cycle guard, module detection)
 * ============================================================================ */

typedef struct {
    const MsfInput *ancestors[MSF_INPUT_MAX_DEPTH];
    size_t depth;
    bool has_modules;
} InputScan;

static MsfStatus scan_input(const MsfInput *in, const char *inherited_module,
                            InputScan *scan, MsfError *error) {
    if (in == NULL) {
        return set_error(error, MSF_ERROR_INVALID_INPUT, NULL, "null input");
    }

    const char *mod = (in->module != NULL && in->module[0] != '\0') ? in->module : inherited_module;
    if (mod != NULL && mod[0] != '\0') {
        scan->has_modules = true;
    }

    switch (in->kind) {
        case MSF_INPUT_TEXT:
            if (in->as.text.data == NULL && in->as.text.length > 0) {
                return set_error(error, MSF_ERROR_INVALID_INPUT, in->as.text.name,
                                 "text input has NULL data with non-zero length");
            }
            return MSF_OK;

        case MSF_INPUT_FILE:
            if (in->as.path == NULL || in->as.path[0] == '\0') {
                return set_error(error, MSF_ERROR_INVALID_INPUT, NULL,
                                 "file input has empty path");
            }
            return MSF_OK;

        case MSF_INPUT_DIRECTORY:
            if (in->as.path == NULL || in->as.path[0] == '\0') {
                return set_error(error, MSF_ERROR_INVALID_INPUT, NULL,
                                 "directory input has empty path");
            }
            return MSF_OK;

        case MSF_INPUT_LIST:
            if (in->as.list.count > 0 && in->as.list.items == NULL) {
                return set_error(error, MSF_ERROR_INVALID_INPUT, NULL,
                                 "input list has NULL items with non-zero count");
            }
            if (scan->depth >= MSF_INPUT_MAX_DEPTH) {
                return set_error(error, MSF_ERROR_INPUT_CYCLE, NULL,
                                 "input list nesting exceeds maximum depth");
            }
            for (size_t i = 0; i < scan->depth; i++) {
                if (scan->ancestors[i] == in->as.list.items) {
                    return set_error(error, MSF_ERROR_INPUT_CYCLE, NULL,
                                     "cyclic MsfInput list detected");
                }
            }
            if (in->as.list.count > 0) {
                scan->ancestors[scan->depth++] = in->as.list.items;
                for (size_t i = 0; i < in->as.list.count; i++) {
                    MsfStatus st = scan_input(&in->as.list.items[i], mod, scan, error);
                    if (st != MSF_OK) {
                        scan->depth--;
                        return st;
                    }
                }
                scan->depth--;
            }
            return MSF_OK;

        case MSF_INPUT_NONE:
        default:
            return set_error(error, MSF_ERROR_INVALID_INPUT, NULL, "unknown MsfInputKind");
    }
}

/* ============================================================================
 * Deterministic Recursive Directory Discovery (.swift)
 * ============================================================================ */

typedef struct {
    char **items;
    size_t count;
    size_t cap;
} PathList;

static void path_list_free(PathList *list) {
    for (size_t i = 0; i < list->count; i++) {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}

static bool path_list_push(PathList *list, char *path) {
    if (list->count == list->cap) {
        size_t next = list->cap ? list->cap * 2 : 32;
        char **grown = realloc(list->items, next * sizeof *grown);
        if (grown == NULL) {
            free(path);
            return false;
        }
        list->items = grown;
        list->cap = next;
    }
    list->items[list->count++] = path;
    return true;
}

static bool has_swift_suffix(const char *name) {
    size_t len = strlen(name);
    return len > 6 && strcmp(name + len - 6, ".swift") == 0;
}

static int cmp_path_ptr(const void *a, const void *b) {
    const char *pa = *(const char *const *)a;
    const char *pb = *(const char *const *)b;
    return strcmp(pa, pb);
}

static char *join_path(const char *dir, const char *name) {
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    bool slash = dlen > 0 && dir[dlen - 1] == '/';
    size_t total = dlen + (slash ? 0 : 1) + nlen + 1;
    char *out = malloc(total);
    if (out == NULL) {
        return NULL;
    }
    memcpy(out, dir, dlen);
    size_t pos = dlen;
    if (!slash) {
        out[pos++] = '/';
    }
    memcpy(out + pos, name, nlen + 1);
    return out;
}

static MsfStatus collect_directory(const char *dir_path, PathList *files,
                                   size_t depth, MsfError *error) {
    if (depth >= MSF_INPUT_MAX_DEPTH) {
        return set_error(error, MSF_ERROR_READ, dir_path,
                         "directory nesting exceeds maximum depth");
    }

    DIR *dir = opendir(dir_path);
    if (dir == NULL) {
        return set_error(error, MSF_ERROR_READ, dir_path, strerror(errno));
    }

    PathList subdirs = {0};
    struct dirent *ent;
    MsfStatus st = MSF_OK;

    while ((ent = readdir(dir)) != NULL) {
        const char *name = ent->d_name;
        if (name[0] == '.') {
            continue; /* skip ".", "..", and hidden entries like ".git" / ".build" */
        }

        char *full = join_path(dir_path, name);
        if (full == NULL) {
            st = set_error(error, MSF_ERROR_MEMORY, dir_path, "out of memory");
            break;
        }

        struct stat sb;
        if (stat(full, &sb) != 0) {
            free(full);
            continue;
        }

        if (S_ISDIR(sb.st_mode)) {
            if (!path_list_push(&subdirs, full)) {
                st = set_error(error, MSF_ERROR_MEMORY, dir_path, "out of memory");
                break;
            }
        } else if (S_ISREG(sb.st_mode) && has_swift_suffix(name)) {
            if (!path_list_push(files, full)) {
                st = set_error(error, MSF_ERROR_MEMORY, dir_path, "out of memory");
                break;
            }
        } else {
            free(full);
        }
    }

    closedir(dir);

    if (st == MSF_OK && subdirs.count > 1) {
        qsort(subdirs.items, subdirs.count, sizeof subdirs.items[0], cmp_path_ptr);
    }
    for (size_t i = 0; st == MSF_OK && i < subdirs.count; i++) {
        st = collect_directory(subdirs.items[i], files, depth + 1, error);
    }

    path_list_free(&subdirs);
    return st;
}

/* ============================================================================
 * Adding Inputs to MsfSession
 * ============================================================================ */

static MsfStatus add_input_to_session(MsfSession *session, const MsfInput *in,
                                      const char *inherited_module, bool parse_as_library,
                                      MsfError *error) {
    const char *mod = (in->module != NULL && in->module[0] != '\0') ? in->module : inherited_module;
    MsfSourceOptions src_opts = {
        .module = mod,
        .library = parse_as_library,
    };

    switch (in->kind) {
        case MSF_INPUT_TEXT: {
            const char *name = (in->as.text.name != NULL && in->as.text.name[0] != '\0')
                                   ? in->as.text.name
                                   : "<memory>";
            const char *data = in->as.text.data != NULL ? in->as.text.data : "";
            int32_t idx = msf_session_add_source(session, name, data, in->as.text.length, &src_opts);
            if (idx < 0) {
                return set_error(error, MSF_ERROR_MEMORY, name,
                                 "could not register memory source");
            }
            return MSF_OK;
        }

        case MSF_INPUT_FILE: {
            int32_t idx = msf_session_add_file(session, in->as.path, &src_opts);
            if (idx < 0) {
                return set_error(error, MSF_ERROR_MEMORY, in->as.path,
                                 "could not register file source");
            }
            return MSF_OK;
        }

        case MSF_INPUT_DIRECTORY: {
            PathList files = {0};
            MsfStatus st = collect_directory(in->as.path, &files, 0, error);
            if (st != MSF_OK) {
                path_list_free(&files);
                return st;
            }
            if (files.count > 1) {
                qsort(files.items, files.count, sizeof files.items[0], cmp_path_ptr);
            }
            for (size_t i = 0; i < files.count; i++) {
                int32_t idx = msf_session_add_file(session, files.items[i], &src_opts);
                if (idx < 0) {
                    st = set_error(error, MSF_ERROR_MEMORY, files.items[i],
                                   "could not register directory file");
                    break;
                }
            }
            path_list_free(&files);
            return st;
        }

        case MSF_INPUT_LIST:
            for (size_t i = 0; i < in->as.list.count; i++) {
                MsfStatus st = add_input_to_session(session, &in->as.list.items[i],
                                                    mod, parse_as_library, error);
                if (st != MSF_OK) {
                    return st;
                }
            }
            return MSF_OK;

        case MSF_INPUT_NONE:
        default:
            return set_error(error, MSF_ERROR_INVALID_INPUT, NULL, "unknown MsfInputKind");
    }
}

/* ============================================================================
 * Storage Helpers
 * ============================================================================ */

const MsfTypeContext *msf_storage_module_context(const MsfResultStorage *storage,
                                                 const MsfModule *module) {
    if (storage == NULL || module == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < storage->module_context_count; i++) {
        if (storage->module_contexts[i].module == module) {
            return &storage->module_contexts[i];
        }
    }
    return NULL;
}

static bool add_module_context(MsfResultStorage *storage, const MsfModule *mod,
                               size_t *cap) {
    if (mod == NULL) {
        return true;
    }
    if (msf_storage_module_context(storage, mod) != NULL) {
        return true;
    }
    if (storage->module_context_count == *cap) {
        size_t next = *cap ? *cap * 2 : 16;
        MsfTypeContext *grown = realloc(storage->module_contexts, next * sizeof *grown);
        if (grown == NULL) {
            return false;
        }
        storage->module_contexts = grown;
        *cap = next;
    }
    storage->module_contexts[storage->module_context_count++] = (MsfTypeContext){
        .storage = storage,
        .names = msf_module_names(mod),
        .tyargs = NULL,
        .module = mod,
        .sema = NULL,
    };
    return true;
}

static void init_cached_facts(MsfResultStorage *storage) {
    const MsfSemaTables *rules = &msf_sema_tables_swift;
    storage->fact_static          = msf_sema_fact_named(rules, "static_member");
    storage->fact_class_member    = msf_sema_fact_named(rules, "class_member");
    storage->fact_final           = msf_sema_fact_named(rules, "final");
    storage->fact_mutating        = msf_sema_fact_named(rules, "mutating");
    storage->fact_nonmutating     = msf_sema_fact_named(rules, "nonmutating");
    storage->fact_override        = msf_sema_fact_named(rules, "override");
    storage->fact_optional        = msf_sema_fact_named(rules, "optional_member");
    storage->fact_computed        = msf_sema_fact_named(rules, "computed");
    storage->fact_observed        = msf_sema_fact_named(rules, "observed");
    storage->fact_protocol        = msf_sema_fact_named(rules, "a_protocol");
    storage->fact_instance_func   = msf_sema_fact_named(rules, "instance_func");
    storage->fact_binding         = msf_sema_fact_named(rules, "a_binding");
    storage->fact_weak_capture    = msf_sema_fact_named(rules, "weak_capture");
    storage->fact_unowned_capture = msf_sema_fact_named(rules, "unowned_capture");
    storage->fact_unowned_safe    = msf_sema_fact_named(rules, "unowned_safe_capture");
    storage->fact_unowned_unsafe  = msf_sema_fact_named(rules, "unowned_unsafe_capture");

    storage->effect_async = -1;
    storage->effect_throws = -1;
    for (uint8_t i = 0; i < rules->neffects; i++) {
        const MsfSemaEffect *e = &rules->effects[i];
        if (e->nword == 5 && memcmp(rules->text + e->word, "async", 5) == 0) {
            storage->effect_async = (int32_t)i;
        } else if (e->nword == 6 && memcmp(rules->text + e->word, "throws", 6) == 0) {
            storage->effect_throws = (int32_t)i;
        }
    }
}

/* ============================================================================
 * Shared Pipeline Execution
 * ============================================================================ */

static MsfStatus run_pipeline(MsfStage stage, MsfInput input, const MsfOptions *options,
                              const MsfResult **out, MsfError *error) {
    if (out == NULL) {
        return set_error(error, MSF_ERROR_INVALID_INPUT, NULL, "out parameter is NULL");
    }
    *out = NULL;

    MsfOptions defaults = {0};
    const MsfOptions *opts = options != NULL ? options : &defaults;

    InputScan scan = {0};
    MsfStatus st = scan_input(&input, NULL, &scan, error);
    if (st != MSF_OK) {
        return st;
    }

    MsfSemaTarget target_buf = {0};
    const MsfSemaTarget *target_ptr = NULL;
    if (opts->target != NULL && opts->target->platform != NULL) {
        target_buf.platform = opts->target->platform;
        target_buf.version[0] = opts->target->major;
        target_buf.version[1] = opts->target->minor;
        target_buf.version[2] = opts->target->patch;
        target_ptr = &target_buf;
    }

    MsfSemaConfigValue *cfg_vals = NULL;
    if (opts->config_value_count > 0) {
        if (opts->config_values == NULL) {
            return set_error(error, MSF_ERROR_INVALID_INPUT, NULL,
                             "config_values is NULL with non-zero config_value_count");
        }
        cfg_vals = malloc(opts->config_value_count * sizeof *cfg_vals);
        if (cfg_vals == NULL) {
            return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
        }
        for (size_t i = 0; i < opts->config_value_count; i++) {
            cfg_vals[i].name = opts->config_values[i].name;
            cfg_vals[i].value = opts->config_values[i].value;
        }
    }
    if (opts->config_flag_count > 0 && opts->config_flags == NULL) {
        free(cfg_vals);
        return set_error(error, MSF_ERROR_INVALID_INPUT, NULL,
                         "config_flags is NULL with non-zero config_flag_count");
    }

    unsigned session_flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS;
    if (scan.has_modules) {
        session_flags |= MSF_SESSION_MODULES;
    }
    if (opts->language_mode == MSF_SWIFT_6) {
        session_flags |= MSF_SESSION_SWIFT_6;
    }
    if (opts->concurrency == MSF_CONCURRENCY_COMPLETE) {
        session_flags |= MSF_SESSION_STRICT_CONCURRENCY;
    }
    if (opts->config_policy == MSF_CONFIG_UNKNOWN_FALSE) {
        session_flags |= MSF_SESSION_CONFIG_COMPLETE;
    }

    unsigned sema_flags = 0;
    if (stage == MSF_STAGE_ANALYZE && !opts->diagnostics_only) {
        sema_flags |= MSF_SEMA_EXPR_TYPES | MSF_SEMA_DECISIONS;
    }

    MsfSessionOptions sopts = {
        .stage = stage,
        .sdk = opts->sdk,
        .index = opts->module_index,
        .target = target_ptr,
        .sema_flags = sema_flags,
        .flags = session_flags,
        .jobs = opts->jobs,
        .config_values = cfg_vals,
        .nconfig_values = opts->config_value_count,
        .config_flags = opts->config_flags,
        .nconfig_flags = opts->config_flag_count,
    };

    MsfSession *session = msf_session_new(&sopts);
    if (session == NULL) {
        free(cfg_vals);
        return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
    }

    st = add_input_to_session(session, &input, NULL, opts->parse_as_library, error);
    if (st != MSF_OK) {
        msf_session_free(session);
        free(cfg_vals);
        return st;
    }

    st = msf_session_analyze(session);
    free(cfg_vals);
    if (st != MSF_OK) {
        const char *msg = msf_session_error(session);
        set_error(error, st, NULL, (msg != NULL && msg[0] != '\0') ? msg : msf_status_string(st));
        msf_session_free(session);
        return st;
    }

    MsfResultStorage *storage = calloc(1, sizeof *storage);
    if (storage == NULL) {
        msf_session_free(session);
        return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
    }
    storage->session = session;
    init_cached_facts(storage);

    size_t nfiles = msf_session_count(session);
    if (nfiles > 0) {
        storage->files = calloc(nfiles, sizeof *storage->files);
        storage->semantics = calloc(nfiles, sizeof *storage->semantics);
        storage->file_contexts = calloc(nfiles, sizeof *storage->file_contexts);
        if (storage->files == NULL || storage->semantics == NULL || storage->file_contexts == NULL) {
            msf_result_free(&storage->pub);
            return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
        }
    }

    /* Register MsfTypeContext for every session module and loaded SDK interface. */
    size_t mod_cap = 0;
    size_t n_ifaces = msf_session_interface_count(session);
    for (size_t i = 0; i < n_ifaces; i++) {
        const MsfInterface *iface = msf_session_interface_at(session, i);
        if (iface != NULL && !add_module_context(storage, iface->module, &mod_cap)) {
            msf_result_free(&storage->pub);
            return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
        }
    }
    for (size_t i = 0; i < nfiles; i++) {
        const char *mname = session->sources.v[i].module;
        if (mname != NULL && mname[0] != '\0') {
            const MsfModule *m = msf_session_module(session, mname);
            if (!add_module_context(storage, m, &mod_cap)) {
                msf_result_free(&storage->pub);
                return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
            }
        }
    }

    /* Populate per-file read-only views (zero-copy over FileJob arrays). */
    for (size_t i = 0; i < nfiles; i++) {
        const FileJob *job = session->kept != NULL ? session->kept[i] : NULL;
        MsfFile *f = &storage->files[i];
        MsfFileContext *fc = &storage->file_contexts[i];

        fc->storage = storage;
        fc->job = job;
        fc->file_index = (uint32_t)i;

        f->index = (uint32_t)i;
        f->path = session->sources.v[i].path;
        f->module = (session->sources.v[i].module != NULL && session->sources.v[i].module[0] != '\0')
                        ? session->sources.v[i].module
                        : NULL;
        f->_context = fc;

        if (job == NULL) {
            f->status = MSF_FILE_LEXED;
            f->incomplete = true;
            continue;
        }

        f->source = job->text;
        f->source_length = job->length;
        f->tokens.items = job->lexed.toks;
        f->tokens.count = job->lexed.ntoks;

        bool lex_stopped = job->lexed.internal_error != MSF_LEXER_NOT_STOPPED ||
                           job->lexed.out_of_memory;
        bool parse_limited = job->parse_made && (job->parsed.out_of_memory ||
                                                 job->parsed.too_deep ||
                                                 job->parsed.expression_too_deep ||
                                                 job->parsed.out_of_steps ||
                                                 job->parsed.relex_limit ||
                                                 job->parsed.lexer_error ||
                                                 job->parsed.too_large ||
                                                 job->parsed.invalid_grammar);
        f->incomplete = lex_stopped || parse_limited;

        if (job->parse_made) {
            f->syntax.nodes = job->parsed.nodes;
            f->syntax.node_count = job->parsed.nnodes;
            f->syntax.children = job->parsed.kids;
            f->syntax.child_count = job->parsed.nkids;
            f->syntax.root = job->parsed.root;
        } else {
            f->syntax.root = -1;
        }

        f->branches = job->compiled.branches;
        f->branch_count = job->compiled.nbranches;
        f->diagnostics = job->diagnostics;
        f->diagnostic_count = job->diagnostic_count;
        f->suppressed_diagnostic_count = job->file.suppressed_diagnostics;

        if (stage == MSF_STAGE_LEX) {
            f->status = MSF_FILE_LEXED;
        } else if (!job->parse_made || !job->parsed_ok) {
            f->status = MSF_FILE_PARSE_FAILED;
        } else if (stage == MSF_STAGE_PARSE) {
            f->status = MSF_FILE_PARSED;
        } else {
            f->status = MSF_FILE_ANALYZED;
        }

        if (job->bind_made) {
            if (job->bound.module != NULL &&
                !add_module_context(storage, job->bound.module, &mod_cap)) {
                msf_result_free(&storage->pub);
                return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
            }
            for (size_t m = 0; m < job->bound.nimported; m++) {
                if (!add_module_context(storage, job->bound.imported[m], &mod_cap)) {
                    msf_result_free(&storage->pub);
                    return set_error(error, MSF_ERROR_MEMORY, NULL, "out of memory");
                }
            }

            fc->type_ctx = (MsfTypeContext){
                .storage = storage,
                .names = &job->names,
                .tyargs = job->bound.tyargs,
                .module = job->bound.module,
                .sema = &job->bound,
            };

            if (!opts->diagnostics_only) {
                MsfSemantic *sem = &storage->semantics[i];
                sem->decl_count         = job->bound.ndecls;
                sem->reference_count    = job->bound.nrefs;
                sem->decision_count     = job->bound.ndecisions;
                sem->conversion_count   = job->bound.nconversions;
                sem->conformance_count  = job->bound.nconformances;
                sem->literal_count      = job->bound.nliterals;
                sem->access_count       = job->bound.naccesses;
                sem->capture_count      = job->bound.ncaptures;
                sem->opaque_count       = job->bound.nopaques;
                sem->wrapper_count      = job->bound.nwrappers;
                sem->pattern_test_count = job->bound.ntests;
                sem->override_count     = job->bound.noverrides;
                sem->unknown_count      = job->bound.nunknowns;
                f->semantic = sem;
            }
        }
    }

    /* Result-level diagnostics (zero-copy over session->diagnostics.v). */
    size_t ndiags = msf_session_diagnostic_count(session);
    size_t nerr = 0, nwarn = 0;
    const MsfDiagnostic *all_diags = ndiags > 0 ? msf_session_diagnostic(session, 0) : NULL;
    for (size_t i = 0; i < ndiags; i++) {
        if (all_diags[i].severity == MSF_SEVERITY_WARNING) {
            nwarn++;
        } else {
            nerr++;
        }
    }

    storage->pub = (MsfResult){
        .stage = stage,
        .files = storage->files,
        .file_count = nfiles,
        .diagnostics = all_diags,
        .diagnostic_count = ndiags,
        .error_count = nerr,
        .warning_count = nwarn,
    };

    if (error != NULL) {
        memset(error, 0, sizeof *error);
    }
    *out = &storage->pub;
    return MSF_OK;
}

MSF_API MsfStatus msf_lex(MsfInput input, const MsfOptions *options,
                          const MsfResult **out, MsfError *error) {
    return run_pipeline(MSF_STAGE_LEX, input, options, out, error);
}

MSF_API MsfStatus msf_parse(MsfInput input, const MsfOptions *options,
                            const MsfResult **out, MsfError *error) {
    return run_pipeline(MSF_STAGE_PARSE, input, options, out, error);
}

MSF_API MsfStatus msf_analyze(MsfInput input, const MsfOptions *options,
                              const MsfResult **out, MsfError *error) {
    return run_pipeline(MSF_STAGE_ANALYZE, input, options, out, error);
}

MSF_API void msf_result_free(const MsfResult *result) {
    if (result == NULL) {
        return;
    }
    MsfResultStorage *storage = (MsfResultStorage *)(uintptr_t)result;
    msf_session_free(storage->session);
    free(storage->files);
    free(storage->semantics);
    free(storage->file_contexts);
    free(storage->module_contexts);
    free(storage);
}
