/*
 * modules.c
 *
 * The session's modules, and what each file is bound with.
 *
 *   1. A table per module of the sources (MsfSourceOptions.module), in their order. With an SDK,
 *      a file of no module is a module of its own, named by the file (as swiftc does).
 *   2. The module pass: each file declared (msf_sema_declare, the bodies skipped) and added to
 *      its module's table, on every core; then the tables sealed.
 *   3. With modules outside the session, each file's outside: what it imports and the implicit
 *      Swift, what those re-export, on and on. An interface is looked for first, then a module
 *      of the session (a module named as one of the SDK's stands for it: swiftc builds each
 *      against the SDK's).
 *   4. What of it is known (known_flags): its imports all found (closed), and the members of
 *      what its modules reach (members_closed: Swift finds a member of an extension in any
 *      module loaded, and a module loads what its files import, on and on).
 *
 * This file owns session->modules.
 */

#include "internal.h"


typedef VEC(const char *) NameList;
typedef VEC(const MsfModule *) ModuleList;


/* ============================================================
 * THE SESSION'S MODULES BY NAME
 * ============================================================ */

static bool same_name(const char *name, const char *other, size_t other_length) {
    return strlen(name) == other_length && strncmp(name, other, other_length) == 0;
}


static bool is_implicit_module(const struct MsfSession *session, const char *name) {
    for (size_t index = 0; index < session->implicit_modules.n; index++) {
        if (strcmp(session->implicit_modules.v[index], name) == 0) {
            return true;
        }
    }

    return false;
}


/* ============================================================
 * MODULE VISIBILITY CLOSURE
 * ============================================================ */

void module_closure_push(ModuleClosure *closure, const char *name) {
    if (!closure->owner.out_of_memory && name != NULL) {
        VPUSH(&closure->owner, closure->pending, name);
    }
}


void module_closure_skip(ModuleClosure *closure, const char *name) {
    if (!closure->owner.out_of_memory && name != NULL && !module_closure_has(closure, name)) {
        VPUSH(&closure->owner, closure->visited, name);
    }
}


bool module_closure_has(const ModuleClosure *closure, const char *name) {
    for (size_t index = 0; index < closure->visited.n; index++) {
        if (strcmp(closure->visited.v[index], name) == 0) {
            return true;
        }
    }

    return false;
}


const char *module_closure_next(ModuleClosure *closure) {
    while (closure->pending.n != 0 && !closure->owner.out_of_memory) {
        closure->pending.n--;
        const char *name = closure->pending.v[closure->pending.n];

        if (module_closure_has(closure, name)) {
            continue;
        }

        VPUSH(&closure->owner, closure->visited, name);
        return closure->owner.out_of_memory ? NULL : name;
    }

    return NULL;
}


void module_closure_free(ModuleClosure *closure) {
    free(closure->pending.v);
    free(closure->visited.v);
    *closure = (ModuleClosure) { 0 };
}


/* The session's module of the name; NULL none. */
static MsfModule *session_module_named(const struct MsfSession *session, const char *name,
                                       size_t length) {
    const Modules *modules = &session->modules;

    for (size_t index = 0; index < modules->names.n; index++) {
        if (same_name(modules->names.v[index], name, length)) {
            return modules->tables.v[index];
        }
    }

    return NULL;
}


const MsfModule *msf_session_module(const MsfSession *session, const char *name) {
    return session->modules.ready ? session_module_named(session, name, strlen(name)) : NULL;
}


/* Is the session's module one with more than its files (MsfSourceOptions.partial)? */
static bool is_partial_module(const struct MsfSession *session, const MsfModule *module) {
    for (size_t index = 0; module != NULL && index < session->modules.partial.n; index++) {
        if (session->modules.partial.v[index] == module) {
            return true;
        }
    }

    return false;
}


/*
 * A `with:` list ("A+B": the modules a source is compiled with) read a name at a time: the
 * length of the name at *at, and *at moved past it and its '+'. Called while **at is not the
 * end.
 */
static size_t take_with_name(const char **at) {
    size_t length = strcspn(*at, "+");
    bool plus_after = (*at)[length] == '+';

    *at += length + (plus_after ? 1 : 0);
    return length;
}


unsigned known_flags(const struct MsfSession *session, size_t file) {
    const Modules *modules = &session->modules;
    const Source *source = &session->sources.v[file];
    unsigned one_source = source->joined ? MSF_SEMA_ONE_SOURCE : 0;

    if (modules->closed == NULL) {
        return one_source;
    }

    /* A file of no module, compiled alone: what it may import is the SDK's. A session's modules
       may import others it has not (Bazel's Objective-C ones). */
    bool alone = *source->module == '\0';

    /* The modules there are are all known with an SDK only: an index has those it was made of,
       not every module of the system (`import Darwin` with an index of Swift's). */
    unsigned modules_known = session->options.sdk != NULL ? MSF_SEMA_KNOWN_MODULES : 0;
    unsigned script = has_outside_modules(session) && alone ? modules_known | MSF_SEMA_SCRIPT : 0;
    unsigned imports = modules->closed[file] ? MSF_SEMA_KNOWN_IMPORTS : 0;
    unsigned members = modules->members_closed[file] ? MSF_SEMA_KNOWN_MEMBERS : 0;

    return one_source | script | imports | members;
}


/* ============================================================
 * 1, 2: THE TABLES, THE MODULE PASS
 * ============================================================ */

/* A file of no module: a module of its own, named by the file. */
static bool name_by_file(MsfModule *module, const char *path, uint32_t file) {
    const char *slash = strrchr(path, '/');
    const char *stem = slash != NULL ? slash + 1 : path;
    const char *dot = strrchr(stem, '.');
    size_t length = dot != NULL ? (size_t)(dot - stem) : strlen(stem);

    char *own = malloc(length + 1);

    if (own == NULL) {
        return false;
    }

    memcpy(own, stem, length);
    own[length] = '\0';

    bool named = msf_module_named(module, own, file);
    free(own);
    return named;
}


/* The table of the nearest file before `file` of the same module; NULL none. */
static MsfModule *table_before(const struct MsfSession *session, size_t file) {
    const char *name = session->sources.v[file].module;

    for (size_t before = file; *name != '\0' && before-- > 0;) {
        if (strcmp(session->sources.v[before].module, name) == 0) {
            return session->modules.of_file[before];
        }
    }

    return NULL;
}


/* A new table for the file's module, its name given (the module's, or the file's). False when
   memory ran out. */
static bool new_table(struct MsfSession *session, size_t file) {
    Modules *modules = &session->modules;
    Owner *owner = &session->owner;
    const Source *source = &session->sources.v[file];
    const char *name = source->module;

    MsfModule *made = msf_module_new();
    size_t count_before = modules->owned.n;

    if (made != NULL) {
        VPUSH(owner, modules->owned, made);
    }

    if (modules->owned.n == count_before) {
        if (made != NULL) {
            msf_module_free(made);
        }

        owner->out_of_memory = true;
        return false;
    }

    modules->of_file[file] = made;

    /* Source modules keep internal declarations private; `with:` grants per-file access. */
    msf_module_source(made);

    if (*name == '\0') {
        if (!name_by_file(made, source->path, (uint32_t)file)) {
            owner->out_of_memory = true;
        }

        return true;
    }

    /* By its name, for the files that import it: its first file stands for it. */
    VPUSH(owner, modules->names, (char *)name);
    VPUSH(owner, modules->tables, made);

    if (!msf_module_named(made, name, (uint32_t)file)) {
        owner->out_of_memory = true;
    }

    return true;
}


/* A table per module, in the sources' order. */
static bool make_tables(struct MsfSession *session) {
    Modules *modules = &session->modules;
    Owner *owner = &session->owner;

    for (size_t file = 0; file < session->sources.n && !owner->out_of_memory; file++) {
        const Source *source = &session->sources.v[file];
        bool of_no_module = *source->module == '\0';

        if (of_no_module && !has_outside_modules(session)) {
            continue; /* bound alone */
        }

        modules->of_file[file] = table_before(session, file);

        if (modules->of_file[file] == NULL && !new_table(session, file)) {
            break;
        }

        if (source->partial) {
            VPUSH(owner, modules->partial, modules->of_file[file]);
        }
    }

    return session_check_memory(session, owner, "the session's modules");
}


/* The module pass's work on a file: declared. NULL: a file of no table, or the pass stopping
   (or memory ran out). */
static void *module_pass_work(void *context, size_t index) {
    struct MsfSession *session = context;

    if (session->modules.of_file[index] == NULL || stopping(session)) {
        return NULL;
    }

    FileJob *job = calloc(1, sizeof *job);

    if (job == NULL) {
        return NULL;
    }

    job->bound_ok = declare_source(session, index, job);
    return job;
}


/* The module pass's take of a file: its declarations added to its module's table, what it
   imports kept for its outside. */
static void module_pass_take(void *context, size_t index, void *result) {
    struct MsfSession *session = context;
    FileJob *job = result;
    const char *path = session->sources.v[index].path;

    if (job == NULL) {
        if (session->modules.of_file[index] != NULL && !stopping(session)) {
            session_fail(session, MSF_ERROR_MEMORY, path);
        }

        return;
    }

    bool out_of_memory = job->owner.out_of_memory || job->bound.out_of_memory ||
                         job->imports.owner.out_of_memory;

    if (job->status != MSF_OK) {
        session_fail(session, job->status, path);
    } else if (out_of_memory) {
        /* A module without this file would bind the others wrongly. */
        session_fail(session, MSF_ERROR_MEMORY, path);
    } else if (job->bound_ok && !msf_module_add(session->modules.of_file[index], (uint32_t)index,
                                                &job->bound, &job->names, job->lexed.toks)) {
        session_fail(session, MSF_ERROR_MEMORY, "a module's names");
    }

    if (has_outside_modules(session)) {
        session->modules.imports[index] = job->imports.names;
        job->imports.names = (Strings) { 0 };
    }

    file_job_free(job);
    free(job);
}


/* ============================================================
 * 3: WHAT EACH FILE SEES
 * ============================================================ */

/*
 * The modules a compile loads in Swift: the roots (what its files import, and the implicit
 * one), and each one's interface's imports, re-exported or not, on and on.
 *
 * A Clang module another re-exports in C (its module map's `export *`) is seen, not loaded:
 * its Swift overlay's extensions (`CoreGraphics`: CGPoint's Equatable) are only there once
 * Swift imports it.
 */
static bool loaded_in_swift(struct MsfSession *session, const NameList *roots,
                            ModuleClosure *loaded) {
    for (size_t index = 0; index < roots->n; index++) {
        module_closure_push(loaded, roots->v[index]);
    }

    const char *name;
    while ((name = module_closure_next(loaded)) != NULL) {
        const OutsideModule *outside = outside_module_named(session, name);

        if (outside == NULL) {
            loaded->owner.out_of_memory = true;
            break;
        }

        for (size_t index = 0; index < outside->imports.n; index++) {
            module_closure_push(loaded, outside->imports.v[index]);
        }
    }

    return session_check_memory(session, &loaded->owner, "the modules a compile loads");
}


/*
 * A file's outside modules loaded without their Swift overlay (Modules.bare): when every module
 * it sees is an interface of the SDK and all it loads is known, those not loaded in Swift by
 * the file's module (its files' imports, the implicit ones).
 */
static bool mark_bare(struct MsfSession *session, size_t file, const char *with,
                      const char *const *seen_names, size_t seen_count) {
    Modules *modules = &session->modules;

    if (!modules->closed[file] || *with != '\0') {
        return true;
    }

    for (size_t index = 0; index < seen_count; index++) {
        if (seen_names[index] == NULL) {
            return true; /* a module of the session */
        }
    }

    Owner owner = { 0 };
    NameList roots = { 0 };
    ModuleClosure loaded = { 0 };

    for (size_t index = 0; index < session->implicit_modules.n; index++) {
        VPUSH(&owner, roots, session->implicit_modules.v[index]);
    }

    for (size_t other = 0; other < session->sources.n; other++) {
        if (modules->of_file[other] != modules->of_file[file]) {
            continue;
        }

        for (size_t index = 0; index < modules->imports[other].n; index++) {
            VPUSH(&owner, roots, modules->imports[other].v[index]);
        }
    }

    bool listed = session_check_memory(session, &owner, session->sources.v[file].path)
               && loaded_in_swift(session, &roots, &loaded);

    if (listed && modules->outside_flags[file] != NULL) {
        for (size_t index = 0; index < seen_count; index++) {
            if (!module_closure_has(&loaded, seen_names[index])) {
                modules->outside_flags[file][index] |= MSF_SEMA_OUTSIDE_BARE;
            }
        }
    }

    free(roots.v);
    module_closure_free(&loaded);
    return listed;
}


/*
 * The walk over what a file sees: the closure over module names, and those seen (with,
 * per module seen, its name — NULL for one of the session's — and its MSF_SEMA_OUTSIDE_* flags).
 */
typedef struct {
    Owner owner;
    ModuleClosure closure;
    ModuleList seen;
    NameList seen_names;
    VEC(uint8_t) seen_flags;
} Walk;


/* A module of the session seen by the file. */
static void see_session_module(Walk *walk, const MsfModule *module, uint8_t flags) {
    VPUSH(&walk->owner, walk->seen, module);
    VPUSH(&walk->owner, walk->seen_names, NULL);
    VPUSH(&walk->owner, walk->seen_flags, flags);
}


/* The modules of the session a file's `with:` names, seen with internal access. One not among
   them, or marked partial: what it has is not all known. */
static void see_with(struct MsfSession *session, size_t file, Walk *walk) {
    for (const char *at = session->sources.v[file].with; *at != '\0';) {
        const char *name = at;
        const MsfModule *module = session_module_named(session, name, take_with_name(&at));

        if (module == NULL) {
            session->modules.closed[file] = false;
        } else {
            see_session_module(walk, module, MSF_SEMA_OUTSIDE_INTERNAL);

            if (is_partial_module(session, module)) {
                session->modules.closed[file] = false;
            }
        }
    }
}


/*
 * Where the walk starts: the implicit modules and what the file imports. A joined module's files
 * are compiled as one: each sees what any of them imports, and also the imports of any `with:`
 * module's files. Without `joined`, `with:` adds the modules themselves (with internal access),
 * not their files' imports.
 */
static void start_walk(struct MsfSession *session, size_t file, Walk *walk) {
    Modules *modules = &session->modules;
    const Source *source = &session->sources.v[file];

    modules->closed[file] = !is_partial_module(session, modules->of_file[file]);

    for (size_t index = 0; index < session->implicit_modules.n; index++) {
        module_closure_push(&walk->closure, session->implicit_modules.v[index]);
    }

    for (size_t index = 0; index < modules->imports[file].n; index++) {
        module_closure_push(&walk->closure, modules->imports[file].v[index]);
    }

    see_with(session, file, walk);

    for (size_t other = 0; source->joined && other < session->sources.n; other++) {
        bool together = other != file && modules->of_file[other] == modules->of_file[file];

        for (size_t index = 0; index < walk->seen.n && !together; index++) {
            together = modules->of_file[other] == walk->seen.v[index];
        }

        for (size_t index = 0; together && index < modules->imports[other].n; index++) {
            module_closure_push(&walk->closure, modules->imports[other].v[index]);
        }
    }

    /* A file's own module imported (`import Foundation` in Foundation's files): swiftc ignores
       it. */
    if (*source->module != '\0') {
        module_closure_skip(&walk->closure, source->module);
    }
}


/*
 * A module of no interface seen: the session's of the name, unless it is the file's own. False:
 * the walk stops, an implicit module being nowhere.
 */
static bool see_by_name(struct MsfSession *session, size_t file, Walk *walk, const char *name) {
    Modules *modules = &session->modules;
    const MsfModule *module = session_module_named(session, name, strlen(name));

    if (module == NULL && is_implicit_module(session, name)) {
        /* What every file imports: without it no name of it is known, and a file would bind with
           no error at all. Not a diagnostic of the file but the session's: an SDK or an index
           not of this build. */
        char what[256];
        snprintf(what, sizeof what,
                 "the implicit module %s is in neither the SDK nor the index (one of this build)",
                 name);
        session_fail_saying(session, MSF_ERROR_READ, what, session->sources.v[file].path);
        return false;
    }

    if (module != NULL && module != modules->of_file[file]) {
        see_session_module(walk, module, 0);
    }

    if (is_partial_module(session, module)) {
        modules->closed[file] = false; /* what it has is not all among the sources */
    } else if (module == NULL) {
        modules->closed[file] = false; /* an import not known: what it has is not either */
    }

    return true;
}


/* What the module re-exports, to visit next; each re-export kept with its module. */
static void visit_reexports(struct MsfSession *session, Walk *walk, const OutsideModule *outside) {
    for (size_t index = 0; index < outside->exported.n && !walk->owner.out_of_memory &&
                           !walk->closure.owner.out_of_memory; index++) {
        const char *name = outside->exported.v[index];
        module_closure_push(&walk->closure, name);

        const OutsideModule *other = outside_module_named(session, name);

        if (other == NULL) {
            walk->owner.out_of_memory = true;
        } else if (outside->module != NULL && other->module != NULL &&
                   !msf_module_export(outside->module, other->module)) {
            walk->owner.out_of_memory = true;
        }
    }
}


/* One module the walk visits. False: the walk stops (memory ran out, or an implicit module
   is nowhere). */
static bool visit_module(struct MsfSession *session, size_t file, Walk *walk, const char *name) {
    OutsideModule *outside = outside_module_named(session, name);

    if (outside == NULL) {
        walk->owner.out_of_memory = true;
        return false;
    }

    if (outside->module != NULL) {
        VPUSH(&walk->owner, walk->seen, outside->module);
        VPUSH(&walk->owner, walk->seen_names, name);
        VPUSH(&walk->owner, walk->seen_flags, 0);
    } else if (!see_by_name(session, file, walk, name)) {
        return false;
    }

    visit_reexports(session, walk, outside);
    return true;
}


/* What a file sees outside its module (Modules.outside, bare, closed). False (the session's
   status set) when memory ran out. */
static bool find_outside(struct MsfSession *session, size_t file) {
    Modules *modules = &session->modules;
    Walk walk = { 0 };

    start_walk(session, file, &walk);

    const char *name;
    while (!walk.owner.out_of_memory && (name = module_closure_next(&walk.closure)) != NULL) {
        if (!visit_module(session, file, &walk, name)) {
            break;
        }
    }

    if (walk.closure.owner.out_of_memory) {
        walk.owner.out_of_memory = true;
    }

    const Source *source = &session->sources.v[file];
    bool found = session_check_memory(session, &walk.owner, source->path);

    modules->outside[file] = walk.seen.v;
    modules->outside_count[file] = walk.seen.n;
    modules->outside_flags[file] = walk.seen_flags.v;

    found = found && mark_bare(session, file, source->with, walk.seen_names.v,
                               walk.seen_names.n);

    free(walk.seen_names.v);
    module_closure_free(&walk.closure);
    return found;
}


/* ============================================================
 * 4: WHAT THE FILES' MODULES REACH
 * ============================================================ */

/*
 * What a module of the session loads: the modules its files see, and what those load, on and
 * on. Closed: all of its files, and theirs, see all they import.
 */
typedef struct {
    const MsfModule **v;
    size_t n;
    size_t cap;
    bool closed;
} Reach;


static bool reach_add(Owner *owner, Reach *reach, const MsfModule *module) {
    for (size_t index = 0; index < reach->n; index++) {
        if (reach->v[index] == module) {
            return false;
        }
    }

    size_t before = reach->n;
    VPUSH(owner, *reach, module);
    return reach->n > before;
}


static size_t owned_module_index(const Modules *modules, const MsfModule *module) {
    if (module == NULL) {
        return modules->owned.n;
    }

    for (size_t table = 0; table < modules->owned.n; table++) {
        if (modules->owned.v[table] == module) {
            return table;
        }
    }

    return modules->owned.n;
}


/*
 * Computes the transitive reach and `closed` flag for every owned module via fixed-point
 * iteration so cycles (e.g. mutual `with:`) converge to the exact same reach for every member
 * of a strongly connected component.
 */
static void build_reaches(const struct MsfSession *session, Owner *owner, Reach *reaches) {
    const Modules *modules = &session->modules;

    for (size_t table = 0; table < modules->owned.n; table++) {
        reaches[table].closed = true;
    }

    for (size_t file = 0; file < session->sources.n && !owner->out_of_memory; file++) {
        size_t table = owned_module_index(modules, modules->of_file[file]);

        if (table == modules->owned.n) {
            continue;
        }

        reaches[table].closed &= modules->closed[file];

        for (size_t index = 0; index < modules->outside_count[file]; index++) {
            reach_add(owner, &reaches[table], modules->outside[file][index]);
        }
    }

    bool changed = true;

    while (changed && !owner->out_of_memory) {
        changed = false;

        for (size_t table = 0; table < modules->owned.n; table++) {
            Reach *reach = &reaches[table];

            for (size_t index = 0; index < reach->n; index++) {
                size_t other = owned_module_index(modules, reach->v[index]);

                if (other == modules->owned.n || other == table) {
                    continue;
                }

                const Reach *more = &reaches[other];

                if (reach->closed && !more->closed) {
                    reach->closed = false;
                    changed = true;
                }

                for (size_t item = 0; item < more->n; item++) {
                    if (reach_add(owner, reach, more->v[item])) {
                        changed = true;
                    }
                }
            }
        }
    }
}


/* Does the file see every module of the reach (its own module aside)? */
static bool file_sees_reach(const Modules *modules, const Reach *reach, size_t file,
                            const MsfModule *own) {
    for (size_t index = 0; index < reach->n; index++) {
        bool seen = reach->v[index] == own;

        for (size_t other = 0; other < modules->outside_count[file] && !seen; other++) {
            seen = modules->outside[file][other] == reach->v[index];
        }

        if (!seen) {
            return false;
        }
    }

    return true;
}


/* Modules.members_closed of each file: closed, and every module it and its own reach closed and
   seen by it. */
static bool find_members_closed(struct MsfSession *session) {
    Modules *modules = &session->modules;
    Owner owner = { 0 };
    Reach *reaches = calloc(modules->owned.n != 0 ? modules->owned.n : 1, sizeof *reaches);

    if (reaches == NULL) {
        return session_check_memory(session, &(Owner) { .out_of_memory = true },
                                    "the modules' reach");
    }

    build_reaches(session, &owner, reaches);

    for (size_t file = 0; !owner.out_of_memory && file < session->sources.n; file++) {
        bool all = modules->closed[file];
        const MsfModule *own = modules->of_file[file];

        /* Each module it sees, then its own. */
        for (size_t index = 0; all && index <= modules->outside_count[file]; index++) {
            bool is_own = index == modules->outside_count[file];
            const MsfModule *module = is_own ? own : modules->outside[file][index];
            size_t table = owned_module_index(modules, module);
            const Reach *reach = table < modules->owned.n ? &reaches[table] : NULL;

            all = reach == NULL || (reach->closed && file_sees_reach(modules, reach, file, own));
        }

        modules->members_closed[file] = all;
    }

    for (size_t table = 0; table < modules->owned.n; table++) {
        free(reaches[table].v);
    }

    free(reaches);
    return session_check_memory(session, &owner, "the modules' reach");
}


/* ============================================================
 * THE WHOLE
 * ============================================================ */

/* The arrays per file. False when memory ran out. */
static bool allocate_per_file(Modules *modules, size_t file_count) {
    size_t count = file_count != 0 ? file_count : 1;

    modules->of_file = calloc(count, sizeof *modules->of_file);
    modules->imports = calloc(count, sizeof *modules->imports);
    modules->outside = calloc(count, sizeof *modules->outside);
    modules->outside_count = calloc(count, sizeof *modules->outside_count);
    modules->outside_flags = calloc(count, sizeof *modules->outside_flags);
    modules->closed = calloc(count, sizeof *modules->closed);
    modules->members_closed = calloc(count, sizeof *modules->members_closed);

    return modules->of_file != NULL && modules->imports != NULL && modules->outside != NULL &&
           modules->outside_count != NULL && modules->outside_flags != NULL &&
           modules->closed != NULL && modules->members_closed != NULL;
}


/* The module pass over the sources, then the tables sealed. */
static bool run_module_pass(struct MsfSession *session) {
    Modules *modules = &session->modules;

    MsfStatus job_status = jobs_run_status(session->options.jobs, session->sources.n,
                                           session->long_files.v, session->long_files.n,
                                           module_pass_work, module_pass_take, session);

    if (job_status != MSF_OK) {
        session_fail(session, job_status, "");
        return false;
    }

    if (session->status != MSF_OK) {
        return false;
    }

    for (size_t table = 0; table < modules->owned.n; table++) {
        if (!msf_module_seal(modules->owned.v[table])) {
            session_fail(session, MSF_ERROR_MEMORY, "a module's tables");
            return false;
        }
    }

    return true;
}


bool prepare_modules(struct MsfSession *session) {
    Modules *modules = &session->modules;

    if (!allocate_per_file(modules, session->sources.n)) {
        session_fail(session, MSF_ERROR_MEMORY, "the session's modules");
        return false;
    }

    if (!make_tables(session)) {
        return false;
    }

    if (modules->owned.n != 0 && !run_module_pass(session)) {
        return false;
    }

    if (has_outside_modules(session)) {
        for (size_t file = 0; file < session->sources.n; file++) {
            if (!find_outside(session, file)) {
                return false;
            }
        }

        if (!find_members_closed(session)) {
            return false;
        }
    }

    modules->ready = true;
    return true;
}


void modules_free(struct MsfSession *session) {
    Modules *modules = &session->modules;

    for (size_t file = 0; file < session->sources.n; file++) {
        if (modules->imports != NULL) {
            strings_free(&modules->imports[file]);
        }

        if (modules->outside != NULL) {
            free(modules->outside[file]);
        }

        if (modules->outside_flags != NULL) {
            free(modules->outside_flags[file]);
        }
    }

    for (size_t table = 0; table < modules->owned.n; table++) {
        msf_module_free(modules->owned.v[table]);
    }

    free(modules->owned.v);
    free(modules->of_file);
    free(modules->imports);
    free(modules->outside);
    free(modules->outside_count);
    free(modules->outside_flags);
    free(modules->closed);
    free(modules->members_closed);
    free(modules->names.v);
    free(modules->tables.v);
    free(modules->partial.v);
    *modules = (Modules) { 0 };
}
