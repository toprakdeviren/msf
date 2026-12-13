/*
 * interfaces.c
 *
 * The modules outside the session: the SDK's, or an index made of them.
 *
 * An import the session's own modules do not answer is looked for once by its name:
 *
 *   - SDK/NAME.swiftinterface, read and declared as a module of its own (its bodies skipped),
 *     or loaded from an index made of it (MsfSessionOptions.index: NAME.lxmodule, of this
 *     build, these rules, and that interface's size and time). The index is made there when it
 *     is not.
 *   - With no interface (no SDK, or none of the name in it), the index alone is the module, of
 *     this build and these rules, whatever interface it was made of: a compiler that runs with
 *     no SDK (WASM).
 *
 * What a module imports and re-exports is kept with it (msf_module_import; an index has it
 * too):
 *
 *   - `@_exported import`,
 *   - a Clang module's imports of Clang modules (its module map's `export *`; not its Swift
 *     overlay's: Foundation's `import Combine`),
 *   - what the SDK's exports.txt says a module gives (`M X`: UIKit's UIUtilities).
 *
 * Which modules are Clang's is recorded in the SDK directory's clang_modules.txt
 * (alongside optional exports.txt for re-export edges).
 *
 * This file owns session->outside_looked_up, outside_loaded, outside_paths, clang_modules and
 * the exports' lists.
 */

#include <sys/stat.h>

#include "internal.h"


/* ============================================================
 * THE SDK'S LISTS
 * ============================================================ */

/* The SDK's file of the name: its text, or NULL when it has none. Memory running out is the
   session's: owner.out_of_memory. */
static char *read_sdk_file(struct MsfSession *session, const char *name, size_t *length) {
    char path[PATH_ROOM];
    int written = snprintf(path, sizeof path, "%s/%s", session->options.sdk, name);

    if (written < 0 || (size_t)written >= sizeof path) {
        session_fail_saying(session, MSF_ERROR_USAGE, "path too long", name);
        return NULL;
    }

    MsfStatus status;
    char *text = read_whole_file(path, length, &status);

    if (status == MSF_ERROR_MEMORY) {
        session->owner.out_of_memory = true;
    }

    return text;
}


/* clang_modules.txt: one module's name a line. */
static void read_clang_module_list(struct MsfSession *session) {
    size_t length;
    char *text = read_sdk_file(session, "clang_modules.txt", &length);

    for (char *line = text, *end; line != NULL && *line != '\0'; line = end + (*end != '\0')) {
        end = line + strcspn(line, "\n");

        if (end == line) {
            continue;
        }

        uint32_t added = msf_names_add(&session->clang_modules, (const uint8_t *)line,
                                       (uint32_t)(end - line));

        if (added == UINT32_MAX) {
            session->owner.out_of_memory = true;
        }
    }

    free(text);
}


/* Is the module one of the SDK's Clang modules? None is when there is no list. */
static bool is_clang_module(struct MsfSession *session, const char *name) {
    if (!session->clang_modules_read) {
        session->clang_modules_read = true;
        read_clang_module_list(session);
    }

    uint32_t found = msf_names_find(&session->clang_modules, (const uint8_t *)name,
                                    (uint32_t)strlen(name));

    return found != UINT32_MAX;
}


/* exports.txt: `M X` a line, M giving X. Its text is kept: the names point into it. */
static void read_export_list(struct MsfSession *session) {
    size_t length;
    session->exports_text = read_sdk_file(session, "exports.txt", &length);

    for (char *line = session->exports_text, *end; line != NULL && *line != '\0'; line = end) {
        end = line + strcspn(line, "\n");
        if (*end == '\n') {
            *end = '\0';
            end++;
        }

        char *space = strchr(line, ' ');

        if (space == NULL) {
            continue;
        }

        *space = '\0';
        VPUSH(&session->owner, session->export_from, line);
        VPUSH(&session->owner, session->export_to, space + 1);
    }

    /* The two lists are read together: one longer than the other is no list. */
    if (session->export_from.n != session->export_to.n) {
        session->export_from.n = 0;
        session->export_to.n = 0;
    }
}


/* The modules the module gives that its interface does not say (exports.txt), pushed on `to`.
   The names are the session's: not to be freed. */
static void listed_exports(struct MsfSession *session, Owner *owner, const char *name,
                           Strings *to) {
    if (!session->exports_read) {
        session->exports_read = true;
        read_export_list(session);
    }

    for (size_t index = 0; index < session->export_from.n; index++) {
        if (strcmp(session->export_from.v[index], name) == 0) {
            VPUSH(owner, *to, session->export_to.v[index]);
        }
    }
}


void read_clang_modules(struct MsfSession *session) {
    if (session->options.sdk != NULL) {
        is_clang_module(session, "");
    }
}


/* ============================================================
 * AN INTERFACE READ AND DECLARED
 * ============================================================ */

/* The interface's module made of its declarations; a Clang module's marked foreign. False:
   memory ran out. */
static bool make_interface_module(struct MsfSession *session, OutsideModule *outside,
                                  FileJob *job, bool declared) {
    outside->module = msf_module_new();

    if (outside->module == NULL) {
        return false;
    }

    if (declared && !msf_module_add(outside->module, outside->file, &job->bound, &job->names,
                                    job->lexed.toks)) {
        return false;
    }

    if (!msf_module_named(outside->module, outside->name, outside->file)) {
        return false;
    }

    outside->shown.clang = is_clang_module(session, outside->name);

    if (outside->shown.clang) { /* its declarations are C's, Objective-C's */
        msf_module_foreign(outside->module);
    }

    return true;
}


/* What the interface imports, kept with its module: re-exported when `@_exported`, or when a
   Clang module imports a Clang module. */
static void keep_interface_imports(struct MsfSession *session, OutsideModule *outside,
                                   FileImports *found, Owner *owner) {
    bool clang = outside->shown.clang;

    for (size_t index = 0; !owner->out_of_memory && index < found->names.n; index++) {
        const char *name = found->names.v[index];
        bool exported = found->exported.v[index] || (clang && is_clang_module(session, name));

        if (exported) {
            strings_push_copy(owner, &outside->exported, name, strlen(name));
        }

        unsigned how = exported ? MSF_SEMA_IMPORT_EXPORTED : MSF_SEMA_IMPORT_PLAIN;

        if (!msf_module_import(outside->module, name, how)) {
            owner->out_of_memory = true;
        }
    }

    /* All the names kept: what a compile loads in Swift is read from them again. */
    outside->imports = found->names;
    found->names = (Strings) { 0 };
}


/* What exports.txt says the module gives, kept with it. */
static void keep_listed_exports(struct MsfSession *session, OutsideModule *outside,
                                Owner *owner) {
    Strings listed = { 0 };

    if (!owner->out_of_memory) {
        listed_exports(session, owner, outside->name, &listed);
    }

    for (size_t index = 0; !owner->out_of_memory && index < listed.n; index++) {
        strings_push_copy(owner, &outside->exported, listed.v[index], strlen(listed.v[index]));

        if (!msf_module_import(outside->module, listed.v[index], MSF_SEMA_IMPORT_GIVEN)) {
            owner->out_of_memory = true;
        }
    }

    free(listed.v);
}


/* An interface read and declared: its module, what it imports and re-exports. False (the
   session's status set) when it could not be. */
static bool read_interface(struct MsfSession *session, OutsideModule *outside) {
    FileJob job = { 0 };
    Owner owner = { 0 };

    bool declared = declare_interface(session, outside->path, &job);

    if (job.status != MSF_OK) {
        session_fail(session, job.status, outside->path);
        file_job_free(&job);
        return false;
    }

    if (!make_interface_module(session, outside, &job, declared)) {
        owner.out_of_memory = true;
    }

    keep_interface_imports(session, outside, &job.imports, &owner);
    keep_listed_exports(session, outside, &owner);

    if (!owner.out_of_memory && !msf_module_seal(outside->module)) {
        owner.out_of_memory = true;
    }

    /* (The session's own: the SDK's lists, clang_modules.txt and exports.txt.) */
    if (job.owner.out_of_memory || job.bound.out_of_memory || job.imports.owner.out_of_memory ||
        session->owner.out_of_memory) {
        owner.out_of_memory = true;
    }

    file_job_free(&job);
    return session_check_memory(session, &owner, outside->path);
}


/* ============================================================
 * THE INDEX
 * ============================================================ */

/*
 * Content fingerprint of everything that shapes an indexed interface: the interface file itself,
 * the SDK's `clang_modules.txt` and `exports.txt`, and the session's target. Never 0 (0 means
 * "accept any interface" in msf_module_load).
 */
static uint64_t interface_stamp(const struct MsfSession *session, const char *interface_path) {
    uint64_t hash = hash_file_contents(FNV1A_OFFSET, interface_path);

    if (session->options.sdk != NULL) {
        char list_path[PATH_ROOM];
        int written = snprintf(list_path, sizeof list_path, "%s/clang_modules.txt",
                               session->options.sdk);
        hash = hash_file_contents(hash, written >= 0 && (size_t)written < sizeof list_path
                                            ? list_path : NULL);

        written = snprintf(list_path, sizeof list_path, "%s/exports.txt", session->options.sdk);
        hash = hash_file_contents(hash, written >= 0 && (size_t)written < sizeof list_path
                                            ? list_path : NULL);
    }

    if (session->has_target) {
        hash = hash_bytes(hash, session->platform, strlen(session->platform) + 1);
        hash = hash_bytes(hash, session->target.version, sizeof session->target.version);
    }

    return hash != 0 ? hash : 1;
}


/* What a module loaded from an index imports and re-exports, as read_interface keeps them. */
static bool imports_from_index(OutsideModule *outside) {
    Owner owner = { 0 };
    const MsfNames *names = msf_module_names(outside->module);
    uint32_t count = msf_module_nimports(outside->module);

    for (uint32_t index = 0; index < count && !owner.out_of_memory; index++) {
        MsfModuleImport import = msf_module_import_at(outside->module, index);
        uint32_t length;
        const char *name = (const char *)msf_names_text(names, import.name, &length);

        if (import.how != MSF_SEMA_IMPORT_GIVEN) {
            strings_push_copy(&owner, &outside->imports, name, length);
        }

        if (import.how != MSF_SEMA_IMPORT_PLAIN) {
            strings_push_copy(&owner, &outside->exported, name, length);
        }
    }

    return !owner.out_of_memory;
}


/* The module's tables from the index, when one is there of this build and this interface; NULL
   when not (or there is no index). */
static MsfModule *load_from_index(const struct MsfSession *session, const OutsideModule *outside,
                                  uint64_t stamp, const char *index_path) {
    struct stat info;

    if (session->options.index == NULL || stat(index_path, &info) != 0) {
        return NULL;
    }

    size_t length = 0;
    char *saved = read_whole_file(index_path, &length, NULL); /* (unread: the interface is read) */
    MsfModule *module = NULL;

    if (saved != NULL) {
        module = msf_module_load(session->options.sema, stamp, outside->file,
                                 (const uint8_t *)saved, length);
    }

    free(saved);
    return module;
}


/* The module saved into the index. False (the session's status set) when it could not be. */
static bool save_to_index(struct MsfSession *session, const OutsideModule *outside,
                          uint64_t stamp, const char *index_path) {
    uint8_t *bytes = NULL;
    size_t length = msf_module_save(outside->module, session->options.sema, stamp, &bytes);

    FILE *file = length != 0 ? fopen(index_path, "wb") : NULL;
    bool saved = file != NULL && fwrite(bytes, 1, length, file) == length;

    if (file != NULL && fclose(file) != 0) {
        saved = false;
    }

    free(bytes);

    if (!saved) {
        session_fail(session, length != 0 ? MSF_ERROR_WRITE : MSF_ERROR_MEMORY, index_path);
    }

    return saved;
}


/* ============================================================
 * A MODULE LOOKED FOR
 * ============================================================ */

/* What msf_session_interface shows of it. */
static void show_interface(OutsideModule *outside, bool from_index) {
    outside->shown = (MsfInterface) {
        .name = outside->name,
        .path = outside->path,
        .module = outside->module,
        .file = outside->file,
        .from_index = from_index,
        .clang = msf_module_is_foreign(outside->module),
        .nimports = outside->imports.n,
        .imports = (const char *const *)outside->imports.v,
        .nexported = outside->exported.n,
        .exported = (const char *const *)outside->exported.v,
    };
}


/* Its path kept (the interface's, or the index's when it has none), and its places' file
   numbered. False when memory ran out. */
static bool number_its_file(struct MsfSession *session, OutsideModule *outside,
                            const char *path) {
    Owner owner = { 0 };
    outside->path = copy_text(&owner, path, strlen(path));

    if (outside->path == NULL || !session_check_memory(session, &owner, path)) {
        return false;
    }

    outside->file = (uint32_t)(session->sources.n + session->outside_paths.n);

    strings_push_copy(&owner, &session->outside_paths, path, strlen(path));

    return session_check_memory(session, &owner, path);
}


static bool index_path_of(const struct MsfSession *session, const char *name, char *path,
                          size_t room) {
    const char *index = session->options.index != NULL ? session->options.index : "";
    int written = snprintf(path, room, "%s/%s.lxmodule", index, name);
    return written >= 0 && (size_t)written < room;
}


/* The module from the SDK's interface, or from the index made of it. False when it could not be. */
static bool load_interface(struct MsfSession *session, OutsideModule *outside) {
    char path[PATH_ROOM];
    int written = snprintf(path, sizeof path, "%s/%s.swiftinterface", session->options.sdk,
                           outside->name);

    if (written < 0 || (size_t)written >= sizeof path) {
        session_fail_saying(session, MSF_ERROR_USAGE, "path too long", outside->name);
        return false;
    }

    if (!number_its_file(session, outside, path)) {
        return false;
    }

    uint64_t stamp = interface_stamp(session, path);
    char index_path[PATH_ROOM];
    bool has_index_path = index_path_of(session, outside->name, index_path, sizeof index_path);

    if (session->options.index != NULL && !has_index_path) {
        session_fail_saying(session, MSF_ERROR_USAGE, "path too long", outside->name);
        return false;
    }

    outside->module = has_index_path ? load_from_index(session, outside, stamp, index_path) : NULL;

    bool from_index = outside->module != NULL;
    bool loaded;

    if (from_index) {
        loaded = imports_from_index(outside);

        if (!loaded) {
            session_fail(session, MSF_ERROR_MEMORY, path);
        }
    } else {
        loaded = read_interface(session, outside) &&
                 (session->options.index == NULL ||
                  save_to_index(session, outside, stamp, index_path));
    }

    show_interface(outside, from_index);
    return loaded;
}


/* The module from its index alone (no interface). False when there is none of this build and
   these rules, or it could not be loaded. */
static bool load_index_alone(struct MsfSession *session, OutsideModule *outside) {
    char index_path[PATH_ROOM];

    if (!index_path_of(session, outside->name, index_path, sizeof index_path)) {
        session_fail_saying(session, MSF_ERROR_USAGE, "path too long", outside->name);
        return false;
    }

    struct stat info;

    if (stat(index_path, &info) != 0 || !number_its_file(session, outside, index_path)) {
        return false;
    }

    outside->module = load_from_index(session, outside, 0, index_path);

    if (outside->module == NULL) {
        return false;
    }

    if (!imports_from_index(outside)) {
        session_fail(session, MSF_ERROR_MEMORY, index_path);
        return false;
    }

    show_interface(outside, true);
    return true;
}


/* The module looked for before; NULL none. */
static OutsideModule *looked_up_before(const struct MsfSession *session, const char *name) {
    for (size_t index = 0; index < session->outside_looked_up.n; index++) {
        if (strcmp(session->outside_looked_up.v[index]->name, name) == 0) {
            return session->outside_looked_up.v[index];
        }
    }

    return NULL;
}


/* A module of the name added to those looked up, with nothing yet. NULL (the session's status
   set) when memory ran out. */
static OutsideModule *add_looked_up(struct MsfSession *session, const char *name) {
    Owner owner = { 0 };
    OutsideModule *outside = calloc(1, sizeof *outside);

    if (outside != NULL) {
        outside->name = copy_text(&owner, name, strlen(name));
    }

    size_t count_before = session->outside_looked_up.n;

    if (outside != NULL && outside->name != NULL) {
        VPUSH(&owner, session->outside_looked_up, outside);
    }

    if (session->outside_looked_up.n == count_before) {
        if (outside != NULL) {
            free(outside->name);
        }

        free(outside);
        session_fail(session, MSF_ERROR_MEMORY, name);
        return NULL;
    }

    return outside;
}


OutsideModule *outside_module_named(struct MsfSession *session, const char *name) {
    OutsideModule *outside = looked_up_before(session, name);

    if (outside != NULL) {
        return outside;
    }

    outside = add_looked_up(session, name);

    if (outside == NULL) {
        return NULL;
    }

    struct stat info;
    bool has_interface = false;

    if (session->options.sdk != NULL) {
        char path[PATH_ROOM];
        int written = snprintf(path, sizeof path, "%s/%s.swiftinterface",
                               session->options.sdk, name);
        has_interface = written >= 0 && (size_t)written < sizeof path && stat(path, &info) == 0;
    }

    bool loaded = has_interface ? load_interface(session, outside)
                                : session->options.index != NULL &&
                                      load_index_alone(session, outside);

    if (loaded) {
        Owner owner = { 0 };
        VPUSH(&owner, session->outside_loaded, outside);
        session_check_memory(session, &owner, name);
    }

    return outside;
}


bool has_outside_modules(const struct MsfSession *session) {
    return session->options.sdk != NULL || session->options.index != NULL;
}


/* ============================================================
 * CAN A FILE IMPORT A MODULE
 * ============================================================ */

/* Is there a file `DIRECTORY/NAME.EXTENSION`? */
static bool file_exists(const char *directory, const uint8_t *name, uint32_t length,
                        const char *extension) {
    char path[PATH_ROOM];
    int written = snprintf(path, sizeof path, "%s/%.*s.%s", directory, (int)length,
                           (const char *)name, extension);
    struct stat info;

    return written > 0 && (size_t)written < sizeof path && stat(path, &info) == 0;
}


int can_import(void *context, const uint8_t *name, uint32_t length) {
    struct MsfSession *session = context;

    for (size_t index = 0; index < session->sources.n; index++) {
        const char *module = session->sources.v[index].module;

        if (same_bytes(module, strlen(module), name, length)) {
            return 1;
        }
    }

    const char *sdk = session->options.sdk;
    const char *index = session->options.index;

    if (sdk != NULL && file_exists(sdk, name, length, "swiftinterface")) {
        return 1;
    }

    if (index != NULL && file_exists(index, name, length, "lxmodule")) {
        return 1;
    }

    /* A Clang module with no Swift overlay (the list was read when the session was made: no
       worker reads it first). */
    if (sdk != NULL && msf_names_find(&session->clang_modules, name, length) != UINT32_MAX) {
        return 1;
    }

    /* The modules there are all known with an SDK, or when the caller says so: an import of none
       of them is "no such module". */
    bool all_known = sdk != NULL || (session->options.sema_flags & MSF_SEMA_KNOWN_MODULES);

    return all_known ? 0 : -1;
}


/* ============================================================
 * THE API, AND FREEING
 * ============================================================ */

/* Why a lookup found no module: kept for msf_session_error. The session goes on. */
static void lookup_missed(struct MsfSession *session, const char *why, const char *name) {
    snprintf(session->missed, sizeof session->missed, "%s (%s)", why, name);
}


const MsfInterface *msf_session_interface(MsfSession *session, const char *name) {
    session->missed[0] = '\0';

    if (!has_outside_modules(session)) {
        lookup_missed(session, "the session has neither an SDK nor an index", name);
        return NULL;
    }

    OutsideModule *outside = outside_module_named(session, name);

    if (outside != NULL && outside->module == NULL && session->status == MSF_OK) {
        lookup_missed(session, "the module is in neither the SDK nor the index (one of this build)",
                      name);
    }

    return outside != NULL && outside->module != NULL ? &outside->shown : NULL;
}


size_t msf_session_interface_count(const MsfSession *session) {
    return session->outside_loaded.n;
}


const MsfInterface *msf_session_interface_at(const MsfSession *session, size_t index) {
    return index < session->outside_loaded.n ? &session->outside_loaded.v[index]->shown : NULL;
}


static void outside_module_free(OutsideModule *outside) {
    free(outside->name);
    free(outside->path);

    if (outside->module != NULL) {
        msf_module_free(outside->module);
    }

    strings_free(&outside->imports);
    strings_free(&outside->exported);
    free(outside);
}


void interfaces_free(struct MsfSession *session) {
    for (size_t index = 0; index < session->outside_looked_up.n; index++) {
        outside_module_free(session->outside_looked_up.v[index]);
    }

    free(session->outside_looked_up.v);
    free(session->outside_loaded.v);
    strings_free(&session->outside_paths);
    msf_names_free(&session->clang_modules);
    free(session->exports_text);
    free(session->export_from.v);
    free(session->export_to.v);
}
