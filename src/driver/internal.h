/*
 * internal.h
 *
 * The driver's state, and the functions its files share.
 *
 * Only the files in src/driver/ include this header. Code that uses a session includes
 * msf/frontend.h instead.
 *
 * The driver runs the engines (lexer, parser, sema) over a session's sources, file by file on
 * every core, in passes:
 *
 *   1. the operators' pass: what operators and precedence groups each module declares, so that
 *      every file is parsed with the operators it sees,
 *   2. the module pass: each file declared into its module's table, and what each file sees
 *      outside its module (the SDK's interfaces, an index of them, the session's modules),
 *   3. the last pass: each file lexed, parsed, bound; its diagnostics; handed to the caller in
 *      the sources' order.
 *
 * Its files are:
 *
 *   session.c      msf_session_*: a session made, its sources added, the passes in order, its
 *                  results read. It only orchestrates
 *   jobs.c         msf_jobs_run: one job per file on every core, the results in order
 *   operators.c    the operators' pass, and the parse options each file is given
 *   imports.c      what a file imports, read from its tokens (msf_scan_imports)
 *   interfaces.c   the modules outside the session: an SDK interface read and declared, or
 *                  loaded from an index; what each imports and re-exports
 *   modules.c      the module pass, and what each file sees outside its module
 *   file.c         one file's work in a pass: its text, its parse, its `#if`s, its declaration,
 *                  its binding
 *   diagnostics.c  a file's diagnostics, each with its message; the session's list of them
 *   failure.c      how the session fails, and what msf_session_error says
 *   text.c         text the driver owns: copies, a file read whole
 *
 * The driver knows Swift's module system: `import` and `@_exported`, `operator` and
 * `precedencegroup`, the implicit Swift, the SDK's layout. The full list is in
 * it does not grow.
 *
 * Memory: a step that cannot grow what it builds sets out_of_memory on what owns it (a job, a
 * pass, the session: an Owner); the session then stops with MSF_ERROR_MEMORY. Nothing here
 * exits.
 */

#ifndef MSF_DRIVER_INTERNAL_H
#define MSF_DRIVER_INTERNAL_H

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h" /* PUSH, MAKE_ROOM */
#include "msf/frontend.h"

#pragma GCC visibility push(hidden)


/* ============================================================
 * SHARED PIECES
 * ============================================================ */

/*
 * A growable array: VEC(int) numbers = { 0 }; VPUSH(owner, numbers, 3). When the array cannot
 * grow, owner->out_of_memory is set and the array is unchanged.
 */
#define VEC(T)        \
    struct {          \
        T *v;         \
        size_t n;     \
        size_t cap;   \
    }

#define VPUSH(owner, vec, ...) PUSH(owner, (vec).v, (vec).n, (vec).cap, __VA_ARGS__)

typedef VEC(char *) Strings;
typedef VEC(bool) Flags;


/* What a step builds into: set when memory ran out there. */
typedef struct {
    bool out_of_memory;
} Owner;


/* The room for a path the driver makes (an SDK's file, an index's). */
enum { PATH_ROOM = 4096 };

/* The longest source read or given: a token's position is 32 bits. */
#define LARGEST_SOURCE 0xFFFFFFFEul


/* ============================================================
 * TEXT (text.c)
 * ============================================================ */

/* text[0 .. length) as a C string; NULL (owner->out_of_memory) when memory ran out. */
char *copy_text(Owner *owner, const char *text, size_t length);

void strings_take(Owner *owner, Strings *strings, char *owned_text);
void strings_push_copy(Owner *owner, Strings *strings, const char *text, size_t length);
void strings_free(Strings *strings);

/* 64-bit FNV-1a over bytes or a file's contents. */
#define FNV1A_OFFSET 14695981039346656037ULL
#define FNV1A_PRIME 1099511628211ULL
uint64_t hash_bytes(uint64_t hash, const void *bytes, size_t length);
uint64_t hash_file_contents(uint64_t hash, const char *path);

/* Does the text end with `end` (and have more before it)? */
bool text_ends_with(const char *text, const char *end);

/*
 * A file read whole (a source, an index, an interface), with a '\0' after it. NULL when it
 * cannot be; *status (when not NULL) says why: MSF_ERROR_READ, or MSF_ERROR_MEMORY.
 */
char *read_whole_file(const char *path, size_t *length, MsfStatus *status);


/* Like msf_jobs_run, distinguishing MSF_ERROR_MEMORY from MSF_ERROR_THREAD. */
MsfStatus jobs_run_status(unsigned jobs, size_t count, const size_t *first, size_t first_count,
                          MsfJobWork work, MsfJobTake take, void *context);

/* ============================================================
 * FAILURE (failure.c)
 * ============================================================ */

/*
 * The session fails: the first failure is kept, its status and "WORDS (path)", WORDS what the
 * status says (status_words). From then on the passes' workers start no more work.
 */
void session_fail(struct MsfSession *session, MsfStatus status, const char *path);

/* The same, with words of its own instead of the status's. */
void session_fail_saying(struct MsfSession *session, MsfStatus status, const char *what,
                         const char *path);

/* Did memory run out in the owner? Then the session fails with MSF_ERROR_MEMORY. */
bool session_check_memory(struct MsfSession *session, const Owner *owner, const char *path);

/* What a status says: "cannot read", "out of memory", … ("" for MSF_OK). */
const char *status_words(MsfStatus status);


/* ============================================================
 * OPERATORS (operators.c)
 * ============================================================ */

/* A precedence group a source declares: what it is higher and lower than. */
typedef struct {
    char *name;
    Strings higher;
    Strings lower;
    int associativity;   /* MSF_PARSER_LEFT, MSF_PARSER_RIGHT, MSF_PARSER_NONE */
} CustomGroup;


/* An infix operator a source declares, and its group's name (NULL: none written). */
typedef struct {
    char *spelling;
    char *group;
} CustomOperator;


/* The operators of a set of files, and the parse options made of them. */
typedef struct {
    Owner owner;
    const MsfParserTables *syntax;

    /* The node kinds the declarations are read from (-1: the syntax has none). */
    int operator_declaration;
    int precedence_group;

    /* The fields the declarations' parts are tagged with (0: the syntax has none). */
    uint16_t name_field;
    uint16_t infix_field;
    uint16_t group_field;
    uint16_t attribute_field;
    uint16_t higher_field;
    uint16_t lower_field;
    uint16_t assoc_left_field;
    uint16_t assoc_right_field;
    uint16_t assoc_none_field;

    VEC(CustomGroup) groups;
    VEC(CustomOperator) operators;
    VEC(MsfParserExtraOperator) extra;
    uint64_t *precedence;           /* reachability rows, tighter to looser */
    size_t precedence_words;       /* words per row */
    MsfParserOptions options;
} Operators;

/* No operators yet, for the syntax. */
Operators operators_init(const MsfParserTables *syntax);

/* The operator and precedencegroup declarations of a parsed source, added. */
void scan_operators(Operators *operators, const uint8_t *text, const MsfLexerToken *tokens,
                    const MsfParserResult *tree);

/* The options to parse with: the operators, levelled (max_depth the session's). NULL: memory
   ran out. */
const MsfParserOptions *operators_options(Operators *operators, int max_depth);

void operators_free(Operators *operators);


/* A module of the session: what its files declare, and what it re-exports. */
typedef struct {
    const char *name;
    Operators operators;
    Strings exports;
} OperatorModule;


/*
 * The operators' pass: what each module declares and re-exports. Then each file's options,
 * made once per set of modules a file sees, and shared by the files that see the same set.
 */
typedef struct {
    Owner owner;
    struct MsfSession *session;

    /* Two modules or more: what a file imports decides what it sees. */
    bool by_imports;

    VEC(OperatorModule) modules;
    VEC(int) module_of_file;
    int *modules_by_name;   /* the modules' indices, sorted by name */

    /* Without imports: every file sees every operator, with these options. */
    Operators *every_operator;
    const MsfParserOptions *every_file_options;

    /*
     * The sets of modules met so far, each with its options. The parse's workers make them,
     * under the lock. A set is a string of '0' and '1', one per module.
     */
    pthread_mutex_t lock;
    Strings set_keys;
    VEC(uint64_t) set_hashes;
    VEC(Operators *) set_operators;

    /* Pre-filter spellings derived from the compiled syntax and sema tables (NULL: no filter). */
    const char *operator_word;
    size_t operator_word_len;
    const char *group_word;
    size_t group_word_len;
    const char *infix_word;
    size_t infix_word_len;
    char *cond_word;
    size_t cond_word_len;
} OperatorPass;

/* The pass run over the session's sources. NULL (the session's status set) when it failed. */
OperatorPass *operator_pass_run(struct MsfSession *session);

/*
 * A file's options: its module's operators, those of the modules it imports, and of what they
 * re-export. Called by the passes' workers. NULL: memory ran out.
 */
const MsfParserOptions *options_for_file(OperatorPass *pass, size_t file, const Strings *imports);

void operator_pass_free(OperatorPass *pass);


/* ============================================================
 * IMPORTS (imports.c)
 * ============================================================ */

/* A file's imports: the modules' names (copied), each re-exported or not. */
typedef struct {
    Owner owner;
    Strings names;
    Flags exported;      /* per name */

    /* The tokens whose imports do not count: [first, end) pairs (branches of `#if`s not
       compiled). */
    const uint32_t *skipped;
    size_t skipped_count;
} FileImports;

void scan_file_imports(const MsfLexerTables *tables, const uint8_t *text,
                       const MsfLexerResult *lexed, FileImports *found);

/* Fast pre-filter: could the source contain a re-exported import? */
bool text_may_reexport(const char *text, size_t length);

void file_imports_free(FileImports *found);


/* ============================================================
 * INTERFACES (interfaces.c)
 * ============================================================ */

/* A module outside the session, looked for once by its name. */
typedef struct {
    MsfInterface shown;  /* what msf_session_interface gives; its arrays are the ones below */
    char *name;
    char *path;          /* the interface's; the index's when there is no interface */
    MsfModule *module;   /* NULL: no interface or index of that name */
    Strings exported;    /* what it re-exports */
    Strings imports;     /* what its interface imports, in Swift (re-exported or not) */
    uint32_t file;       /* its number in the places (after the sources') */
} OutsideModule;

/*
 * The module of the name outside the session, looked for once (session->outside_looked_up). NULL
 * only when memory ran out (the session's status set); without a module when there is none of
 * the name.
 */
OutsideModule *outside_module_named(struct MsfSession *session, const char *name);

/* Are there modules outside the session's own: an SDK's interfaces, or an index of them? */
bool has_outside_modules(const struct MsfSession *session);

/*
 * canImport (MsfSemaConditions.can_import; the context is the session): 1 a module of the
 * session, the SDK or the index; 0 none, all being known; -1 not known.
 */
int can_import(void *context, const uint8_t *name, uint32_t length);

/* The SDK's clang_modules.txt read now (msf_session_new), before any worker asks. */
void read_clang_modules(struct MsfSession *session);

void interfaces_free(struct MsfSession *session);


/* ============================================================
 * THE SESSION'S MODULES (modules.c)
 * ============================================================ */

/* What each file is bound with: its module, the modules outside it that it sees, and what of
   them is known. Arrays per file. */
typedef struct {
    MsfModule **of_file;            /* NULL: a file bound alone */
    Strings *imports;
    const MsfModule ***outside;     /* what it sees */
    size_t *outside_count;
    uint8_t **outside_flags;        /* per module it sees: MSF_SEMA_OUTSIDE_* */
    bool *closed;                   /* every module it imports is among what it sees */
    bool *members_closed;           /* and so for every module its module's files import */

    /* The session's modules by name, each one's table (the names are the sources'). */
    Strings names;
    VEC(MsfModule *) tables;

    VEC(MsfModule *) owned;         /* every table made, freed with the session */
    VEC(const MsfModule *) partial; /* modules with more than their files (MsfSourceOptions) */
    bool ready;
} Modules;

/*
 * Transitive closure walk over module names with cycle detection, shared by the operators' pass
 * (session module @_exported edges) and the module pass (SDK @_exported and import closures).
 */
typedef struct {
    Owner owner;
    VEC(const char *) pending;
    VEC(const char *) visited;
} ModuleClosure;

void module_closure_push(ModuleClosure *closure, const char *name);
void module_closure_skip(ModuleClosure *closure, const char *name);
bool module_closure_has(const ModuleClosure *closure, const char *name);
const char *module_closure_next(ModuleClosure *closure);
void module_closure_free(ModuleClosure *closure);

/* The module pass, and what each file sees. False (the session's status set) when it failed. */
bool prepare_modules(struct MsfSession *session);

/* What of a file's outside is known: msf_sema_bind's MSF_SEMA_KNOWN_*, MSF_SEMA_ONE_SOURCE. */
unsigned known_flags(const struct MsfSession *session, size_t file);

void modules_free(struct MsfSession *session);


/* ============================================================
 * A FILE'S WORK (file.c)
 * ============================================================ */

/* A file a pass works on, and what it holds while it does. */
typedef struct {
    Owner owner;
    MsfStatus status;               /* MSF_ERROR_READ: the source could not be read */

    char *text;
    size_t length;
    bool owns_text;                 /* read from its file (else the source's own) */

    MsfLexerResult lexed;
    MsfParserResult parsed;
    bool parsed_ok;
    bool operator_options_unstable;
    const MsfParserOptions *options;
    MsfSemaCompiled compiled;       /* its `#if`s */
    VEC(uint32_t) dropped_tokens;   /* the branches not compiled: [first, end) pairs */
    FileImports imports;

    MsfNames names;
    MsfSemaResult bound;
    bool bound_ok;

    /* Which results were made (and are freed). */
    bool parse_made;
    bool names_made;
    bool bind_made;

    MsfDiagnostic *diagnostics;
    size_t diagnostic_count;
    char *messages;                 /* the diagnostics' text, one after another */
    size_t messages_length;         /* bytes used in `messages` */

    MsfSessionFile file;            /* what the caller sees */
    double parse_seconds;
    double bind_seconds;
} FileJob;

/* Reports diagnostics for invalid operator and precedencegroup declarations in a parsed file.
   False when memory ran out while formatting a diagnostic message. */
typedef void (*OperatorDiagFn)(void *context, uint32_t token, const char *message);
bool check_file_operators(const struct MsfSession *session, const FileJob *job,
                          OperatorDiagFn report, void *context);

/* Evaluates the file's `#if` conditions and prunes uncompiled branches. False on OOM. */
bool compile_conditions(struct MsfSession *session, FileJob *job);

/* A source's text: its own, or its file's. False (job->status) when it cannot be read. */
bool read_source_text(struct MsfSession *session, size_t index, FileJob *job);

/* The flags a parse of the file starts with: bare_regex (Swift 6); interface for a
   .swiftinterface. */
uint32_t parse_start_flags(const struct MsfSession *session, const char *path);

/*
 * A source of the session parsed with the operators it sees (extra: more flags); with modules,
 * those of its imports, read from the tokens the parse lexes first. Its `#if`s decided. False:
 * it does not parse, or memory ran out (job->owner).
 */
bool parse_source(struct MsfSession *session, size_t index, uint32_t extra, FileJob *job);

/* The job's text parsed with the tables' operators alone (extra: more flags). */
bool parse_without_operators(struct MsfSession *session, const char *path, uint32_t extra,
                             FileJob *job);

/*
 * A source declared only (msf_sema_declare: what a module's table needs, the bodies skipped),
 * for the module pass. False: no declarations (it could not be read or parsed, or memory ran
 * out).
 */
bool declare_source(struct MsfSession *session, size_t index, FileJob *job);

/* An interface of the SDK read and declared so. */
bool declare_interface(struct MsfSession *session, const char *path, FileJob *job);

/* The last pass's work on a source: lexed only, or parsed and (by the stage) bound. */
void run_file(struct MsfSession *session, size_t index, FileJob *job);

void file_job_free(FileJob *job);


/* ============================================================
 * DIAGNOSTICS (diagnostics.c)
 * ============================================================ */

/* The job's diagnostics, each with its message (job->diagnostics). */
void make_file_diagnostics(const struct MsfSession *session, size_t index, FileJob *job);

/* The job's diagnostics added to the session's list; transfers job->messages when !keep_job. */
void keep_session_diagnostics(struct MsfSession *session, FileJob *job, bool keep_job);


/* ============================================================
 * THE SESSION (session.c)
 * ============================================================ */

/* A source added to the session. */
typedef struct {
    char *path;
    char *text;                     /* NULL: read from path when a pass needs it */
    size_t length;
    char *module;                   /* "" none */
    char *with;                     /* "" none */
    bool partial;
    bool joined;
    bool library;
    bool interface;                 /* a .swiftinterface */
    bool has_fingerprint;           /* for add_file: verified across passes */
    uint64_t fingerprint;
    size_t fingerprint_length;
} Source;


struct MsfSession {
    Owner owner;
    MsfSessionOptions options;
    MsfSemaTarget target;
    char *platform;                 /* owned copy; NULL when none */
    bool has_target;

    /* The syntax's flags (0: none). */
    uint32_t signatures_flag;
    uint32_t interface_flag;
    uint32_t bare_regex_flag;

    /* Modules imported by every source without an explicit import (from sema->implicit_modules). */
    Strings implicit_modules;

    VEC(Source) sources;
    VEC(size_t) long_files;         /* the long jobs, started first in every pass */

    OperatorPass *operators;
    Modules modules;

    /*
     * Every module looked for outside the session, each its own allocation: what
     * msf_session_interface gives stays where it is. Of them, those found, in the order loaded;
     * and their paths, by place file number past the sources'.
     */
    VEC(OutsideModule *) outside_looked_up;
    VEC(OutsideModule *) outside_loaded;
    Strings outside_paths;

    /* The SDK's lists: its Clang modules (clang_modules.txt), and what a module gives without
       saying so (exports.txt: `M X`). */
    MsfNames clang_modules;
    bool clang_modules_read;
    char *exports_text;
    Strings export_from;
    Strings export_to;
    bool exports_read;

    VEC(MsfDiagnostic) diagnostics;
    Strings diagnostic_texts;
    FileJob **kept;                 /* MSF_SESSION_KEEP: each file's */

    bool analyzed;
    bool stopping;                  /* a pass failed (failure.c) */
    MsfStatus status;
    char error[1024];

    /*
     * Why the last msf_session_interface found no module ("" it found one, or analyze has
     * begun). No failure of the session: msf_session_error says it while there is none.
     */
    char missed[512];
};


/* Has a pass failed? The workers read it, the calling thread sets it: atomic. */
static inline bool stopping(const struct MsfSession *session) {
    return __atomic_load_n(&session->stopping, __ATOMIC_RELAXED);
}


#pragma GCC visibility pop

#endif
