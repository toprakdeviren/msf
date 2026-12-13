/*
 * session.c
 *
 * msf_session_*: a session made, its sources added, the passes run in order, its results read.
 *
 * This file only orchestrates. Each pass belongs to another file (see internal.h).
 *
 * msf_session_analyze_each runs, in order:
 *
 *   1. the long files found: started first in every pass, so that none is the last job running
 *      while the other workers wait (an SDK interface of 7 MB takes ~0.15 s),
 *   2. from MSF_STAGE_PARSE on, the operators' pass (operators.c),
 *   3. at MSF_STAGE_BIND with modules (MSF_SESSION_MODULES, an SDK or an index), the module
 *      pass and what each file sees (modules.c),
 *   4. the last pass: each file lexed, parsed with its operators, bound with its module and its
 *      outside (file.c); its diagnostics (diagnostics.c); handed to the caller in the sources'
 *      order.
 *
 * A pass that fails stops the session (failure.c): the passes after it do not run.
 */

#include <sys/stat.h>

#include "internal.h"


extern MSF_API const MsfLexerTables msf_lexer_tables_swift;
extern MSF_API const MsfParserTables msf_parser_tables_swift;
extern MSF_API const MsfSemaTables msf_sema_tables_swift;


/* ============================================================
 * THE TARGET
 * ============================================================ */

/* The SDK directories' names, and the platform each is of (build/sdk/macos is macOS). */
static const char *const SDK_PLATFORMS[][2] = {
    { "macos", "macOS" },
    { "ios", "iOS" },
    { "tvos", "tvOS" },
    { "watchos", "watchOS" },
    { "visionos", "visionOS" },
};


/* The platform of the SDK, by its directory's name: into session->platform (unchanged when
   the name is none of them). */
static void platform_of_sdk(struct MsfSession *session, const char *sdk) {
    size_t end = strlen(sdk);

    while (end > 0 && sdk[end - 1] == '/') {
        end--;
    }

    size_t start = end;

    while (start > 0 && sdk[start - 1] != '/') {
        start--;
    }

    size_t length = end - start;
    size_t count = sizeof SDK_PLATFORMS / sizeof *SDK_PLATFORMS;

    for (size_t index = 0; index < count; index++) {
        const char *directory = SDK_PLATFORMS[index][0];

        if (strlen(directory) == length && strncmp(sdk + start, directory, length) == 0) {
            free(session->platform);
            session->platform = copy_text(&session->owner, SDK_PLATFORMS[index][1],
                                          strlen(SDK_PLATFORMS[index][1]));
        }
    }
}


/* The SDK's deployment target (its sdk_version file: swiftc's default is the SDK's). False:
   none. */
static bool sdk_version(const char *sdk, unsigned version[3]) {
    char path[PATH_ROOM];
    char text[32] = "";

    int written = snprintf(path, sizeof path, "%s/sdk_version", sdk);

    if (written < 0 || (size_t)written >= sizeof path) {
        return false;
    }

    FILE *file = fopen(path, "r");

    if (file != NULL) {
        if (fgets(text, sizeof text, file) == NULL) {
            text[0] = '\0';
        }

        fclose(file);
    }

    return text[0] != '\0' && sscanf(text, "%u.%u.%u", &version[0], &version[1], &version[2]) >= 1;
}


/* The target the options give; else the SDK's platform and deployment target. */
static void find_target(struct MsfSession *session) {
    const MsfSemaTarget *given = session->options.target;

    if (given != NULL && given->platform != NULL) {
        session->platform = copy_text(&session->owner, given->platform, strlen(given->platform));

        if (session->platform == NULL) {
            return;
        }

        session->target = (MsfSemaTarget) {
            session->platform,
            { given->version[0], given->version[1], given->version[2] },
        };
        session->has_target = true;
        return;
    }

    const char *sdk = session->options.sdk;

    if (sdk == NULL) {
        return;
    }

    platform_of_sdk(session, sdk);

    unsigned version[3] = { 0, 0, 0 };

    if (session->platform == NULL || session->platform[0] == '\0' || !sdk_version(sdk, version)) {
        return;
    }

    session->target = (MsfSemaTarget) { session->platform, { version[0], version[1], version[2] } };
    session->has_target = true;
}


/* ============================================================
 * MAKING A SESSION, ADDING ITS SOURCES
 * ============================================================ */

/* The syntax's flag of the name, as a bit; 0 when it has none. */
static uint32_t flag_named(const MsfParserTables *syntax, const char *name) {
    for (uint32_t flag = 0; flag < syntax->nflags; flag++) {
        if (strcmp(syntax->flags[flag], name) == 0) {
            return 1u << flag;
        }
    }

    return 0;
}


/* A copy of an option's text; NULL stays NULL. */
static char *copy_option(Owner *owner, const char *text) {
    return text != NULL ? copy_text(owner, text, strlen(text)) : NULL;
}


MsfSession *msf_session_new(const MsfSessionOptions *options) {
    MsfSession *session = calloc(1, sizeof *session);

    if (session == NULL) {
        return NULL;
    }

    session->options = options != NULL ? *options : (MsfSessionOptions) { 0 };

    MsfSessionOptions *own = &session->options;

    if (own->lexer == NULL) {
        own->lexer = &msf_lexer_tables_swift;
    }

    if (own->parser == NULL) {
        own->parser = &msf_parser_tables_swift;
    }

    if (own->sema == NULL) {
        own->sema = &msf_sema_tables_swift;
    }

    if (own->stage == 0) {
        own->stage = MSF_STAGE_BIND;
    }

    own->sdk = copy_option(&session->owner, own->sdk);
    own->index = copy_option(&session->owner, own->index);

    find_target(session);
    own->target = NULL; /* (the session's own copy: session->target) */

    session->signatures_flag = flag_named(own->parser, "signatures");
    session->interface_flag = flag_named(own->parser, "interface");
    session->bare_regex_flag = flag_named(own->parser, "bare_regex");

    if (own->sema != NULL) {
        MsfSemaList implicit = own->sema->implicit_modules;
        for (uint32_t index = 0; index < implicit.n; index++) {
            uint32_t offset = own->sema->spellings[2 * (implicit.at + index)];
            uint32_t length = own->sema->spellings[2 * (implicit.at + index) + 1];
            strings_push_copy(&session->owner, &session->implicit_modules,
                              own->sema->text + offset, length);
        }
    }

    msf_names_init(&session->clang_modules);
    read_clang_modules(session);

    if (session->owner.out_of_memory) {
        msf_session_free(session);
        return NULL;
    }

    return session;
}


static void source_free(Source *source) {
    free(source->path);
    free(source->text);
    free(source->module);
    free(source->with);
}


/* A source added (text NULL: read from its file when a pass needs it): its index; -1 when it
   cannot be added. */
static int32_t add_source(MsfSession *session, const char *path, const char *text, size_t length,
                          const MsfSourceOptions *options) {
    /* An interface loaded has its place numbers after the sources': none may come after it. */
    bool too_late = session->analyzed || session->outside_looked_up.n != 0;
    bool too_many = session->sources.n >= INT32_MAX;
    bool too_long = text != NULL && length > LARGEST_SOURCE;

    if (too_late || too_many || too_long) {
        return -1;
    }

    Owner owner = { 0 };
    const MsfSourceOptions none = { 0 };
    const MsfSourceOptions *given = options != NULL ? options : &none;

    Source source = {
        .path = copy_option(&owner, path != NULL ? path : ""),
        .text = text != NULL ? copy_text(&owner, text, length) : NULL,
        .length = length,
        .module = copy_option(&owner, given->module != NULL ? given->module : ""),
        .with = copy_option(&owner, given->with != NULL ? given->with : ""),
        .partial = given->partial,
        .joined = given->joined,
        .library = given->library,
        .interface = path != NULL && text_ends_with(path, ".swiftinterface"),
    };

    size_t count_before = session->sources.n;

    if (!owner.out_of_memory) {
        VPUSH(&owner, session->sources, source);
    }

    if (session->sources.n == count_before) {
        source_free(&source);
        return -1;
    }

    return (int32_t)count_before;
}


int32_t msf_session_add_source(MsfSession *session, const char *path, const char *text,
                               size_t length, const MsfSourceOptions *options) {
    return add_source(session, path, text != NULL ? text : "", text != NULL ? length : 0, options);
}


int32_t msf_session_add_file(MsfSession *session, const char *path,
                             const MsfSourceOptions *options) {
    return path != NULL ? add_source(session, path, NULL, 0, options) : -1;
}


size_t msf_session_count(const MsfSession *session) {
    return session->sources.n;
}


/* ============================================================
 * THE LONG FILES
 * ============================================================ */

/* A long file: this many of them would make one worker's share of the bytes. */
static const size_t LONG_FILE_PART_OF_SHARE = 4;


/* A source's size in bytes: its text's, or its file's (0: none). */
static size_t source_size(const Source *source) {
    if (source->text != NULL) {
        return source->length;
    }

    struct stat info;

    return stat(source->path, &info) == 0 ? (size_t)info.st_size : 0;
}


/* The long jobs (session->long_files): the files of a quarter of a worker's share of the bytes
   or more, largest first. False when memory ran out. */
static bool find_long_files(struct MsfSession *session) {
    size_t count = session->sources.n;
    size_t total = 0;
    size_t *sizes = calloc(count != 0 ? count : 1, sizeof *sizes);

    if (sizes == NULL) {
        return false;
    }

    for (size_t file = 0; file < count; file++) {
        sizes[file] = source_size(&session->sources.v[file]);
        total += sizes[file];
    }

    size_t workers = msf_jobs_workers(session->options.jobs);
    size_t long_size = total / (LONG_FILE_PART_OF_SHARE * workers);

    for (size_t file = 0; file < count && !session->owner.out_of_memory; file++) {
        if (sizes[file] < long_size || sizes[file] == 0) {
            continue;
        }

        size_t count_before = session->long_files.n;
        VPUSH(&session->owner, session->long_files, file);

        if (session->long_files.n == count_before) {
            continue;
        }

        /* Largest first: moved before the smaller ones. */
        size_t *long_files = session->long_files.v;
        size_t at = count_before;

        while (at > 0 && sizes[long_files[at - 1]] < sizes[file]) {
            long_files[at] = long_files[at - 1];
            at--;
        }

        long_files[at] = file;
    }

    free(sizes);
    return !session->owner.out_of_memory;
}


/* ============================================================
 * THE LAST PASS
 * ============================================================ */

typedef struct {
    struct MsfSession *session;
    MsfFileVisit visit;
    MsfFileTake take;
    void *context;
    bool diagnostics;          /* each file's made (MsfFile.diagnostics) */
    bool keep_diagnostics;     /* and the session's list of them (msf_session_diagnostic) */
} LastPass;


/* What the last pass's work gives its take: the job, and what the caller's visit made of it. */
typedef struct {
    FileJob *job;
    void *result;
    bool visited;
} FileDone;


/* What the caller sees of the job. */
static void show_file(const struct MsfSession *session, size_t index, FileJob *job) {
    bool is_interface = session->sources.v[index].interface;
    size_t suppressed = (is_interface && job->bind_made && job->bound_ok) ? job->bound.ndiags : 0;

    job->file = (MsfFile) {
        .index = (uint32_t)index,
        .path = session->sources.v[index].path,
        .text = (const uint8_t *)job->text,
        .length = (uint32_t)job->length,
        .lexed = &job->lexed,
        .parsed = job->parse_made ? &job->parsed : NULL,
        .parsed_ok = job->parsed_ok,
        .parse_options = job->options,
        .branches = job->compiled.branches,
        .nbranches = job->compiled.nbranches,
        .names = job->bind_made ? &job->names : NULL,
        .bound = job->bind_made ? &job->bound : NULL,
        .bound_ok = job->bound_ok,
        .diagnostics = job->diagnostics,
        .ndiagnostics = job->diagnostic_count,
        .suppressed_diagnostics = suppressed,
        .parse_seconds = job->parse_seconds,
        .bind_seconds = job->bind_seconds,
    };
}


/* The last pass's work on a file, on a worker: the file run, its diagnostics made, the caller's
   visit. */
static void *last_work(void *context, size_t index) {
    LastPass *pass = context;
    struct MsfSession *session = pass->session;
    FileDone *done = calloc(1, sizeof *done);

    if (done == NULL || stopping(session)) {
        return done;
    }

    FileJob *job = calloc(1, sizeof *job);
    done->job = job;

    if (job == NULL || !read_source_text(session, index, job)) {
        return done;
    }

    run_file(session, index, job);

    if (!job->owner.out_of_memory && pass->diagnostics) {
        make_file_diagnostics(session, index, job);
    }

    if (job->owner.out_of_memory) {
        return done;
    }

    show_file(session, index, job);

    if (pass->visit != NULL) {
        done->result = pass->visit(pass->context, &job->file);
        done->visited = true;
    }

    return done;
}


/* The last pass's take of a file, in the sources' order: the caller's take, the session's
   diagnostics, the job kept or freed. */
static void last_take(void *context, size_t index, void *result) {
    LastPass *pass = context;
    struct MsfSession *session = pass->session;
    FileDone *done = result;
    const char *path = session->sources.v[index].path;
    FileJob *job = done != NULL ? done->job : NULL;

    if (done == NULL || (job == NULL && !stopping(session))) {
        session_fail(session, MSF_ERROR_MEMORY, path);
    } else if (job != NULL && job->status != MSF_OK) {
        session_fail(session, job->status, path);
    } else if (job != NULL && job->owner.out_of_memory) {
        session_fail(session, MSF_ERROR_MEMORY, path);
    } else if (job != NULL && !stopping(session)) {
        if (pass->take != NULL && (pass->visit == NULL || done->visited)) {
            pass->take(pass->context, (uint32_t)index, done->result);
            done->visited = false;
        }

        if (pass->keep_diagnostics) {
            keep_session_diagnostics(session, job, session->kept != NULL);
        }

        if (session->kept != NULL) {
            session->kept[index] = job;
            job = NULL;
        }
    }

    /* Always hand back a result that `visit` produced so the caller can release it. */
    if (done != NULL && done->visited && pass->take != NULL) {
        pass->take(pass->context, (uint32_t)index, done->result);
    }

    if (job != NULL) {
        file_job_free(job);
        free(job);
    }

    free(done);
}


static void run_last_pass(struct MsfSession *session, LastPass *pass) {
    MsfStatus job_status = jobs_run_status(session->options.jobs, session->sources.n,
                                           session->long_files.v, session->long_files.n,
                                           last_work, last_take, pass);

    if (job_status != MSF_OK) {
        session_fail(session, job_status, "");
    }
}


/* ============================================================
 * ANALYZING
 * ============================================================ */

MsfStatus msf_session_analyze_each(MsfSession *session, MsfFileVisit visit, MsfFileTake take,
                                   void *context) {
    if (session->analyzed) {
        if (session->status == MSF_OK) {
            session_fail_saying(session, MSF_ERROR_USAGE, "analyzed already", "");
        }

        return MSF_ERROR_USAGE;
    }

    session->analyzed = true;
    session->missed[0] = '\0'; /* (msf_session_error: what analyze says from here) */

    unsigned flags = session->options.flags;

    if (flags & MSF_SESSION_KEEP) {
        size_t count = session->sources.n != 0 ? session->sources.n : 1;
        session->kept = calloc(count, sizeof *session->kept);

        if (session->kept == NULL) {
            session_fail(session, MSF_ERROR_MEMORY, "the kept results");
        }
    }

    if (session->status == MSF_OK && !find_long_files(session)) {
        session_fail(session, MSF_ERROR_MEMORY, "the sources' sizes");
    }

    if (session->status == MSF_OK && session->options.stage >= MSF_STAGE_PARSE) {
        session->operators = operator_pass_run(session);
    }

    bool with_modules = has_outside_modules(session) || (flags & MSF_SESSION_MODULES);

    if (session->status == MSF_OK && session->options.stage >= MSF_STAGE_BIND && with_modules) {
        if (!prepare_modules(session) && session->status == MSF_OK) {
            session_fail(session, MSF_ERROR_MEMORY, "modules");
        }
    }

    bool diagnostics = (flags & MSF_SESSION_DIAGNOSTICS) != 0;
    bool caller_takes = visit != NULL || take != NULL;

    LastPass pass = {
        .session = session,
        .visit = visit,
        .take = take,
        .context = context,
        .diagnostics = diagnostics,
        .keep_diagnostics = diagnostics && (!caller_takes || (flags & MSF_SESSION_KEEP)),
    };

    if (session->status == MSF_OK) {
        run_last_pass(session, &pass);
    }

    return session->status;
}


MsfStatus msf_session_analyze(MsfSession *session) {
    session->options.flags |= MSF_SESSION_DIAGNOSTICS;
    return msf_session_analyze_each(session, NULL, NULL, NULL);
}


/* ============================================================
 * READING THE RESULTS
 * ============================================================ */

size_t msf_session_diagnostic_count(const MsfSession *session) {
    return session->diagnostics.n;
}


const MsfDiagnostic *msf_session_diagnostic(const MsfSession *session, size_t index) {
    return index < session->diagnostics.n ? &session->diagnostics.v[index] : NULL;
}


const MsfFile *msf_session_file(const MsfSession *session, uint32_t index) {
    bool kept = session->kept != NULL && index < session->sources.n && session->kept[index] != NULL;

    return kept ? &session->kept[index]->file : NULL;
}


const char *msf_session_place_path(const MsfSession *session, uint32_t file) {
    if (file < session->sources.n) {
        return session->sources.v[file].path;
    }

    size_t outside = file - session->sources.n;

    return outside < session->outside_paths.n ? session->outside_paths.v[outside] : NULL;
}


void msf_session_free(MsfSession *session) {
    if (session == NULL) {
        return;
    }

    for (size_t index = 0; session->kept != NULL && index < session->sources.n; index++) {
        if (session->kept[index] != NULL) {
            file_job_free(session->kept[index]);
            free(session->kept[index]);
        }
    }

    free(session->kept);

    modules_free(session);
    interfaces_free(session);
    operator_pass_free(session->operators);

    for (size_t index = 0; index < session->sources.n; index++) {
        source_free(&session->sources.v[index]);
    }

    free(session->sources.v);
    free(session->long_files.v);
    free(session->diagnostics.v);
    strings_free(&session->diagnostic_texts);
    strings_free(&session->implicit_modules);
    free(session->platform);
    free((char *)session->options.sdk);
    free((char *)session->options.index);
    free(session);
}
