/* frontend.h — MSF as one pipeline: Swift sources in; their modules found, each file lexed,
 * parsed with the operators it sees, bound with its module and what it imports; the results
 * and the diagnostics out.
 *
 *   MsfSession *session = msf_session_new(NULL);       // Swift's tables, no SDK
 *   msf_session_add_source(session, "main.swift", text, strlen(text), NULL);
 *   if (msf_session_analyze(session) == MSF_OK)
 *     for (size_t i = 0; i < msf_session_diagnostic_count(session); i++) {
 *       const MsfDiagnostic *d = msf_session_diagnostic(session, i);
 *       printf("%s:%u:%u: %s\n", d->path, d->line, d->column, d->message);
 *     }
 *   msf_session_free(session);
 *
 * The engines (lexer.h, parser.h, sema.h) stay usable alone; a session is what runs them
 * together. What it does that they do not:
 *
 *   modules    a source's module (MsfSourceOptions.module); a module's files are declared
 *              first and bound together (two passes); a file of none is bound alone, or, with
 *              an SDK, is a module of its own, named by the file
 *   operators  the operators and precedence groups each file sees: its module's, and those
 *              of the modules it imports and they re-export, on and on
 *   imports    what a file imports, read from its tokens (msf_scan_imports), resolved against
 *              the session's modules first, then the SDK's interfaces
 *   the SDK    a directory of NAME.swiftinterface files (with optional clang_modules.txt
 *              and exports.txt metadata); an interface is read and declared once, as a module
 *              of its own, or loaded from an index (MsfSessionOptions.index) made of it
 *   jobs       every pass runs a file per job on every core (msf_jobs_run); what a caller
 *              sees, and in which order, is that of one file after another
 *
 * The driver is where MSF is a Swift frontend: the module system, `import`, `@_exported`,
 * `operator` and `precedencegroup` declarations, .swiftinterface files and an SDK's layout
 * are Swift's, known here. The engines still know no language.
 *
 * Threads: a session is used by one thread at a time; its passes run their own workers. The
 * parser recurses: a worker's stack is 8 MB; with jobs = 1 the caller's stack is used. */
#ifndef MSF_FRONTEND_H
#define MSF_FRONTEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lexer.h"
#include "names.h"
#include "parser.h"
#include "sema.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Jobs ─────────────────────────────────────────────────────────────── */

/* One job per index, on `jobs` worker threads; the results handed back in index order.
 *
 *   work(context, index)          on a worker thread: the job's result (any pointer)
 *   take(context, index, result)  on the calling thread, index 0, 1, 2, …: uses the result
 *
 * Workers stay at most a window of jobs ahead of take, so the results held at once stay few.
 * first[0 .. nfirst): jobs started before the others (the long ones: none of them is the last
 * job running while the other workers wait); indices >= count or duplicates are ignored.
 * jobs 0: one per core (capped at count); 1, or count < 2: every job on the calling thread,
 * one after another. False: memory ran out or a worker thread could not be started (nothing
 * was run). */
typedef void *(*MsfJobWork)(void *context, size_t index);
typedef void (*MsfJobTake)(void *context, size_t index, void *result);
MSF_API bool msf_jobs_run(unsigned jobs, size_t count, const size_t *first, size_t nfirst,
                          MsfJobWork work, MsfJobTake take, void *context);
/* How many workers msf_jobs_run uses for `jobs` (0: the machine's cores). */
MSF_API unsigned msf_jobs_workers(unsigned jobs);

/* ── A session ────────────────────────────────────────────────────────── */

typedef struct MsfSession MsfSession;

/* How far a session takes each file (MsfStage, MsfStatus defined in records.h). */
#define MSF_STAGE_BIND MSF_STAGE_ANALYZE

enum { /* MsfSessionOptions.flags */
  /* a module's files declared first and bound together, without an SDK too (with one, they
     always are) */
  MSF_SESSION_MODULES = 1u << 0,
  /* each file's results kept after analyze (msf_session_file); else a file's are freed once
     its visit has had them */
  MSF_SESSION_KEEP = 1u << 1,
  /* each file's diagnostics as messages (MsfFile.diagnostics); msf_session_analyze always
     makes them, msf_session_analyze_each only with this. The session's list of them
     (msf_session_diagnostic) is kept by msf_session_analyze, and by msf_session_analyze_each
     with MSF_SESSION_KEEP too (else each file's are freed with its results) */
  MSF_SESSION_DIAGNOSTICS = 1u << 2,
  /* concurrency checked completely (swiftc's -strict-concurrency=complete): the rules' `strict`
     diagnostics too (MSF_SEMA_STRICT) */
  MSF_SESSION_STRICT_CONCURRENCY = 1u << 3,
  /* the `#if` values given (config_values) are all there are: a name none is given for is false
     (`targetEnvironment(simulator)` where only `os` is given), not unknown */
  MSF_SESSION_CONFIG_COMPLETE = 1u << 4,
  /* Swift 6 language mode (swiftc's -swift-version 6): strict concurrency checks enforced as
     errors (MSF_SEMA_STRICT | MSF_SEMA_ENFORCED) */
  MSF_SESSION_SWIFT_6 = 1u << 5,
};

typedef struct {
  /* Custom tables (NULL: Swift's). Only pointers are stored: custom tables must outlive the
     session. */
  const MsfLexerTables *lexer;   /* NULL: Swift's (msf_lexer_tables_swift) */
  const MsfParserTables *parser; /* NULL: Swift's */
  const MsfSemaTables *sema;     /* NULL: Swift's */
  MsfStage stage;                /* 0: MSF_STAGE_BIND */
  /* a directory of NAME.swiftinterface files: what the files import that the session's
     modules are not; NULL: none (an import not among them is not known). Read there too, when
     present: clang_modules.txt (which modules are Clang's), exports.txt (`M X`: what a module
     gives that its interface does not say), sdk_version (the deployment target) */
  const char *sdk;
  /* a directory of module indexes (NAME.lxmodule, msf_module_save): an interface's tables
     loaded from there when one is of this build, these rules and that interface; made there
     when not. With no SDK (or none of the module's interface in it), a module is its index
     alone, of this build and these rules, whatever interface it was made of. NULL: every
     interface read and declared */
  const char *index;
  /* what the files are compiled for (availability); NULL: the SDK's (its directory's name,
     build/sdk/macos is macOS, and its sdk_version), or none */
  const MsfSemaTarget *target;
  unsigned sema_flags; /* msf_sema_bind's: MSF_SEMA_EXPR_TYPES, MSF_SEMA_DECISIONS */
  unsigned flags;      /* MSF_SESSION_* */
  unsigned jobs;       /* worker threads: 0 one per core, 1 the calling thread alone */
  int max_depth;       /* the parser's nesting limit; 0: MSF_PARSER_DEFAULT_DEPTH */
  /* `#if` in the sources (msf_sema_conditions; not in interfaces): the values its conditions ask,
     by the names the rules' `conditional` gives (Swift: {"arch", "arm64"}, {"swift", "6.0"},
     {"compiler", "6.4"}, {"canImport", "Darwin"}), and the flags that are true (`-D DEBUG`:
     "DEBUG"). The target's platform answers `os` when no value is given; a module of the
     session, the SDK or the index answers `canImport` (with an SDK, or MSF_SEMA_KNOWN_MODULES
     in sema_flags, one not found is false). Anything else not given is not known (with
     MSF_SESSION_CONFIG_COMPLETE: false): every branch from such a condition on is compiled. A
     flag not given is false. Both live as long as the session. */
  const MsfSemaConfigValue *config_values;
  size_t nconfig_values;
  const char *const *config_flags;
  size_t nconfig_flags;
} MsfSessionOptions;

/* What a source is, besides its text. */
typedef struct {
  const char *module; /* its module's name; NULL or "": none */
  /* the modules (of this session) compiled with this file, `A+B`: their internal
     declarations are seen by this file (and when `joined`, their files' imports too); NULL or
     "": none */
  const char *with;
  bool partial; /* its module has more files than the session has */
  bool joined;  /* its module's files are compiled as one: each sees what any imports */
  bool library; /* compiled as a library: no top-level code (a script is not assumed) */
} MsfSourceOptions;

/* NULL options: Swift's tables, no SDK, every core. NULL: memory ran out. */
MSF_API MsfSession *msf_session_new(const MsfSessionOptions *options);
MSF_API void msf_session_free(MsfSession *session);

/* A source: `path` names it (in diagnostics; a .swiftinterface is read as one; a file of no
   module is named by it), the text is copied. Its index (0, 1, …, in the order added); -1:
   memory ran out, length exceeds MSF_LEXER_MAX_SOURCE (0xFFFFFFFE), more than INT32_MAX
   sources were added, the session was analyzed, or an interface was loaded already
   (msf_session_interface: its places are numbered after the sources). */
MSF_API int32_t msf_session_add_source(MsfSession *session, const char *path, const char *text,
                                       size_t length, const MsfSourceOptions *options);
/* A source read from its file when a pass needs it (each pass reads it again: a session of
   many files holds few at once). The file must not change during analysis: a content change
   between passes fails the session with MSF_ERROR_READ. */
MSF_API int32_t msf_session_add_file(MsfSession *session, const char *path,
                                     const MsfSourceOptions *options);
MSF_API size_t msf_session_count(const MsfSession *session);

/* MsfSeverity and MsfDiagnostic are defined in records.h. */
#define MSF_ERROR   MSF_SEVERITY_ERROR
#define MSF_WARNING MSF_SEVERITY_WARNING

/* A file's results, as a pass made them. Every pointer lives as long as the file's results:
   during a visit (msf_session_analyze_each), or until msf_session_free (MSF_SESSION_KEEP). */
typedef struct MsfSessionFile {
  uint32_t index;
  const char *path;
  const uint8_t *text;
  uint32_t length;
  const MsfLexerResult *lexed;    /* MSF_STAGE_LEX: every token, trivia too; else as the parse
                                     had them read (significant ones, the last relex's) */
  const MsfParserResult *parsed;  /* NULL below MSF_STAGE_PARSE */
  bool parsed_ok;                 /* it parses (MsfParserResult.ok) */
  const MsfParserOptions *parse_options; /* the operators it was parsed with */
  /* each `#if` of the tree and the branch compiled (msf_sema_conditions): the others are not in
     the tree (msf_parser_prune), their tokens are */
  const MsfSemaBranch *branches;
  size_t nbranches;
  const MsfNames *names;          /* NULL below MSF_STAGE_BIND */
  const MsfSemaResult *bound;     /* NULL below MSF_STAGE_BIND, or when it does not parse */
  bool bound_ok;                  /* msf_sema_bind's result */
  const MsfDiagnostic *diagnostics; /* the lexer's, the parser's, sema's (an interface: none of
                                       sema's: what a compiler made of a module is good) */
  size_t ndiagnostics;
  size_t suppressed_diagnostics;  /* sema diagnostics suppressed for an interface source */
  double parse_seconds, bind_seconds; /* this file's own (the lexer's in the parse's) */
} MsfSessionFile;
#ifndef MSF_H
typedef MsfSessionFile MsfFile;
#endif

/* Every source taken as far as the stage, its diagnostics kept (msf_session_diagnostic).
   Once per session. */
MSF_API MsfStatus msf_session_analyze(MsfSession *session);

/* msf_session_analyze, each file's results handed over as they are made: visit on a worker
   thread (its result: any pointer), take on the calling thread, in the sources' order, with
   what visit returned. Either may be NULL. When `take` is non-NULL, it is called once for
   every file on which `visit` ran, even if another file later failed the session, so the
   caller can always release `result`. */
typedef void *(*MsfFileVisit)(void *context, const MsfSessionFile *file);
typedef void (*MsfFileTake)(void *context, uint32_t index, void *result);
MSF_API MsfStatus msf_session_analyze_each(MsfSession *session, MsfFileVisit visit,
                                           MsfFileTake take, void *context);

/* What went wrong (msf_session_analyze's status), with the path it is of; while nothing has, and
   before analyze, why the last msf_session_interface found no module (the session goes on); ""
   when neither. */
MSF_API const char *msf_session_error(const MsfSession *session);

/* The diagnostics kept (MSF_SESSION_DIAGNOSTICS), the files' in order (each file's: the
   lexer's, the parser's, then sema's). */
MSF_API size_t msf_session_diagnostic_count(const MsfSession *session);
MSF_API const MsfDiagnostic *msf_session_diagnostic(const MsfSession *session, size_t i);

/* A file's results after analyze (MSF_SESSION_KEEP); NULL without, or out of range. */
MSF_API const MsfSessionFile *msf_session_file(const MsfSession *session, uint32_t index);

/* The path of a place's file (MsfSemaPlace.file): a source's, or, from the number of sources
   on, an interface's that was loaded; NULL none. */
MSF_API const char *msf_session_place_path(const MsfSession *session, uint32_t file);

/* ── Modules ──────────────────────────────────────────────────────────── */

/* A module the session found outside its sources: an SDK interface, read and declared (or
   loaded from an index). */
typedef struct {
  const char *name;
  const char *path;          /* its .swiftinterface; its NAME.lxmodule when it has none */
  const MsfModule *module;   /* its tables (sealed) */
  uint32_t file;             /* its places' file number (msf_session_place_path) */
  bool from_index;           /* loaded from MsfSessionOptions.index */
  bool clang;                /* a Clang module's interface (C's, Objective-C's declarations) */
  size_t nimports;           /* what its interface imports, in Swift */
  const char *const *imports;
  size_t nexported;          /* what it re-exports (`@_exported import`, a Clang module's
                                `export *`, exports.txt) */
  const char *const *exported;
} MsfInterface;

/* The module of the name from the SDK or the index, found, read and declared (or loaded) once,
   then kept; NULL: the session has neither, neither has the module (one of this build), or memory
   ran out (msf_session_error says which: the first two leave the session going on). May be called after every source is added, before analyze
   (what it loads, analyze reuses) or after it; not while it runs. */
MSF_API const MsfInterface *msf_session_interface(MsfSession *session, const char *name);
/* The interfaces loaded so far, in the order loaded. */
MSF_API size_t msf_session_interface_count(const MsfSession *session);
MSF_API const MsfInterface *msf_session_interface_at(const MsfSession *session, size_t i);

/* A module the session made of its sources (MsfSourceOptions.module); NULL: none of the name,
   or not made yet (before analyze, or modules not bound together). */
MSF_API const MsfModule *msf_session_module(const MsfSession *session, const char *name);

/* ── Imports ──────────────────────────────────────────────────────────── */

/* An `import` a source's tokens spell: the module's name (the first of a dotted path:
   `import struct A.B` is A), re-exported or not (`@_exported import`). */
typedef struct {
  const uint8_t *name; /* into the source */
  uint32_t length;
  bool exported;
  uint32_t token;      /* the `import` token's index */
} MsfImport;

/* The imports of a source lexed with `tables` (msf_lexer_significant's tokens, or the parse's:
   MsfFile.lexed), in order: each handed to `found`, which returns false to stop. Its kinds
   are found by name in the tables (`identifier`, `keyword`): tables without them have none. */
typedef bool (*MsfImportFound)(void *context, const MsfImport *import);
MSF_API void msf_scan_imports(const MsfLexerTables *tables, const uint8_t *src,
                              const MsfLexerResult *lexed, MsfImportFound found, void *context);

#ifdef __cplusplus
}
#endif

#endif
