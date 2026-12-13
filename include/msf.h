/* ============================================================================
 * msf.h — MiniSwift Frontend (MSF) Public C API
 *
 * Single public header for the MiniSwift Frontend library.
 * Distribution builds amalgamate this header with its shared record layouts
 * and generated Swift vocabulary into build/include/msf.h.
 *
 * Quick start:
 *
 *   #include <msf.h>
 *
 *   const MsfResult *result = NULL;
 *   MsfError error;
 *   if (msf_analyze(msf_directory("./Sources"), NULL, &result, &error) != MSF_OK) {
 *       fprintf(stderr, "%s: %s\n", error.path, error.message);
 *       return 1;
 *   }
 *   // Read result->files[i], result->diagnostics[k], msf_node_type(...), ...
 *   msf_result_free(result);
 *
 * ----------------------------------------------------------------------------
 * CONTRACTS
 * ----------------------------------------------------------------------------
 * 1. Ownership and Lifetime:
 *    - MsfInput, MsfOptions, and all pointers inside them are borrowed for the
 *      duration of the call only.
 *    - A successful call transfers ownership of `const MsfResult *` to the
 *      caller. All slices, `MsfString` views, `MsfType` contexts, and
 *      `MsfDeclId` handles remain valid until `msf_result_free(result)`.
 *      The result is strictly read-only.
 *    - `msf_result_free(NULL)` is a safe no-op.
 *
 * 2. Error Handling:
 *    - Passing `out == NULL` returns `MSF_ERROR_INVALID_INPUT`.
 *    - When `out != NULL` and the return status is not `MSF_OK`, `*out` is
 *      always set to `NULL`; there is no result to free on failure.
 *    - When `error != NULL`: on `MSF_OK`, `*error` is zeroed; on failure,
 *      `status`, `path`, and `message` are populated. Overlong strings are
 *      truncated and always NUL-terminated.
 *    - Swift source errors (syntax or type errors) are not API failures: the
 *      call returns `MSF_OK` and reports them in `result->diagnostics`.
 *
 * 3. Options and NULL Semantics:
 *    - `options == NULL` and a zero-initialized `MsfOptions` produce identical
 *      default behavior.
 *    - Each entry point (`msf_lex`, `msf_parse`, `msf_analyze`) honors only
 *      the options relevant to its stage and ignores the rest.
 *
 * 4. Sentinels, Bounds, and Formatting:
 *    - `MSF_NO_INDEX` (`UINT32_MAX`) denotes an absent node, token, or index.
 *    - `msf_decl_none()` denotes an absent declaration (`msf_decl_is_none`).
 *    - Out-of-bounds or `NULL` queries safely return `false`, `0`,
 *      `msf_decl_none()`, `MSF_TYPE_NONE`, or an empty `MsfString`.
 *    - Formatting queries (`msf_type_spell`, `msf_decl_spell`) follow
 *      `snprintf` semantics: they return the full required length excluding
 *      NUL, and always NUL-terminate when `cap > 0`.
 *
 * 5. Semantic Certainty:
 *    - `MSF_FILE_ANALYZED` means semantic analysis completed, not that the
 *      Swift program is valid.
 *    - Uncertainties are preserved explicitly via `MsfDecision.status`,
 *      `on_guess`, `unsure`, `truncated`; `MsfConversion.converts`, `known`;
 *      `MsfWitness.status`; `msf_type_is_guess`; and `MsfUnknown`.
 * ============================================================================ */

#ifndef MSF_H
#define MSF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#  define MSF_API __attribute__((visibility("default")))
#else
#  define MSF_API
#endif

#ifdef __cplusplus
#  define MSF_ZERO_INIT {}
extern "C" {
#else
#  define MSF_ZERO_INIT {0}
#endif

/* ============================================================================
 * 1. Constants, Shared Record Types, and Core Value Types
 * ============================================================================ */

#define MSF_NO_INDEX UINT32_MAX
#define MSF_NO_NODE  UINT32_MAX
#define MSF_NO_TOKEN UINT32_MAX

#define MSF_ERROR_PATH_MAX    512u
#define MSF_ERROR_MESSAGE_MAX 256u

#include "msf/records.h"

typedef enum {
    MSF_FILE_LEXED        = 1, /* lexing finished (msf_lex, or early lexer stop) */
    MSF_FILE_PARSE_FAILED = 2, /* parser rejected the source or hit a resource limit */
    MSF_FILE_PARSED       = 3, /* syntax tree produced (msf_parse) */
    MSF_FILE_ANALYZED     = 4  /* semantic analysis completed (diagnostics may exist) */
} MsfFileStatus;

/* Non-owning, not-necessarily-NUL-terminated string view (valid while its
 * owning MsfResult lives). */
typedef struct {
    const char *data;
    size_t length;
} MsfString;

typedef struct {
    const char *path; /* source file or loaded interface path; NULL if unavailable */
    uint32_t line;    /* 1-based; 0 if unknown */
    uint32_t column;  /* 1-based byte column; 0 if unknown */
} MsfLocation;

typedef struct {
    uint32_t start;        /* start byte offset */
    uint32_t end;          /* exclusive end byte offset */
    uint32_t start_line;   /* 1-based */
    uint32_t start_column; /* 1-based byte column */
    uint32_t end_line;     /* 1-based */
    uint32_t end_column;   /* 1-based byte column */
} MsfSpan;

/* Optional error detail buffer (no heap allocation). `path` and `message` are
 * always NUL-terminated; overlong values are truncated. */
typedef struct {
    MsfStatus status;
    char path[MSF_ERROR_PATH_MAX];
    char message[MSF_ERROR_MESSAGE_MAX];
} MsfError;

MSF_API const char *msf_status_string(MsfStatus status);

/* ============================================================================
 * 2. Swift Vocabulary (Generated from spec/swift)
 * ============================================================================ */

#include "msf/swift_vocab.gen.h"

/* ============================================================================
 * 3. Input Descriptors (Allocation-Free Value Type, Borrowed Lifetime)
 * ============================================================================ */

typedef enum {
    MSF_INPUT_NONE      = 0,
    MSF_INPUT_TEXT      = 1,
    MSF_INPUT_FILE      = 2,
    MSF_INPUT_DIRECTORY = 3,
    MSF_INPUT_LIST      = 4
} MsfInputKind;

typedef struct MsfInput MsfInput;

struct MsfInput {
    MsfInputKind kind;
    /* Non-NULL module name overrides any enclosing msf_module(); NULL inherits. */
    const char *module;

    union {
        struct {
            const char *name; /* optional virtual path for diagnostics */
            const char *data;
            size_t length;
        } text;

        const char *path;     /* FILE or DIRECTORY path */

        struct {
            const MsfInput *items;
            size_t count;
        } list;
    } as;
};

static inline MsfInput msf_text(const char *data, size_t length) {
    MsfInput in = MSF_ZERO_INIT;
    in.kind = MSF_INPUT_TEXT;
    in.as.text.data = data;
    in.as.text.length = length;
    return in;
}

static inline MsfInput msf_named_text(const char *name, const char *data, size_t length) {
    MsfInput in = msf_text(data, length);
    in.as.text.name = name;
    return in;
}

static inline MsfInput msf_file(const char *path) {
    MsfInput in = MSF_ZERO_INIT;
    in.kind = MSF_INPUT_FILE;
    in.as.path = path;
    return in;
}

static inline MsfInput msf_directory(const char *path) {
    MsfInput in = MSF_ZERO_INIT;
    in.kind = MSF_INPUT_DIRECTORY;
    in.as.path = path;
    return in;
}

static inline MsfInput msf_inputs(const MsfInput *items, size_t count) {
    MsfInput in = MSF_ZERO_INIT;
    in.kind = MSF_INPUT_LIST;
    in.as.list.items = items;
    in.as.list.count = count;
    return in;
}

static inline MsfInput msf_module(const char *name, MsfInput input) {
    input.module = name;
    return input;
}

/* ============================================================================
 * 4. Options (NULL or Zero-Initialized = Full Default Swift Analysis)
 * ============================================================================ */

typedef enum {
    MSF_SWIFT_DEFAULT = 0,
    MSF_SWIFT_5       = 5,
    MSF_SWIFT_6       = 6
} MsfLanguageMode;

typedef enum {
    MSF_CONCURRENCY_DEFAULT  = 0, /* language-mode default concurrency checks */
    MSF_CONCURRENCY_COMPLETE = 1  /* -strict-concurrency=complete */
} MsfConcurrencyMode;

typedef enum {
    MSF_CONFIG_UNKNOWN_KEEP  = 0, /* compile branches whose #if condition is unknown */
    MSF_CONFIG_UNKNOWN_FALSE = 1  /* treat unspecified #if conditions as false */
} MsfConfigPolicy;

typedef struct {
    const char *platform; /* e.g. "macOS", "iOS", "Linux" */
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
} MsfTarget;

typedef struct {
    const char *name;  /* e.g. "arch", "swift", "compiler", "canImport" */
    const char *value; /* e.g. "arm64", "6.0", "Darwin" */
} MsfConfigValue;

typedef struct {
    MsfLanguageMode language_mode;
    MsfConcurrencyMode concurrency;
    bool parse_as_library; /* true: -parse-as-library (no top-level script code) */
    bool diagnostics_only; /* false (default): full semantic records are produced */

    const char *sdk;          /* directory of .swiftinterface files; NULL = none */
    const char *module_index; /* directory of .lxmodule files (cache or standalone) */
    const MsfTarget *target;  /* availability target; NULL = SDK default or none */

    const MsfConfigValue *config_values;
    size_t config_value_count;
    const char *const *config_flags; /* e.g. -D DEBUG */
    size_t config_flag_count;
    MsfConfigPolicy config_policy;

    unsigned jobs; /* 0: one worker per core; 1: calling thread only */
} MsfOptions;

/* ============================================================================
 * 5. Result Model (Read-Only, Single Ownership)
 * ============================================================================ */

typedef struct MsfFileContext MsfFileContext;

typedef struct {
    const MsfToken *items;
    size_t count;
} MsfTokens;

typedef struct {
    const MsfNode *nodes;
    size_t node_count;
    const uint32_t *children;
    size_t child_count;
    int32_t root; /* -1 if absent or pruned */
} MsfSyntax;

/* Per-file semantic record counts; individual records are read through the
 * query API below so context and names are resolved cleanly. */
typedef struct MsfSemantic {
    size_t decl_count;
    size_t reference_count;
    size_t decision_count;
    size_t conversion_count;
    size_t conformance_count;
    size_t literal_count;
    size_t access_count;
    size_t capture_count;
    size_t opaque_count;
    size_t wrapper_count;
    size_t pattern_test_count;
    size_t override_count;
    size_t unknown_count;
} MsfSemantic;

typedef struct {
    uint32_t index;
    const char *path;
    const char *module;

    const char *source;
    size_t source_length;

    MsfFileStatus status;
    bool incomplete; /* true if an internal lexer/parser limit stopped early */

    MsfTokens tokens;
    MsfSyntax syntax;

    const MsfBranch *branches;
    size_t branch_count;

    const MsfDiagnostic *diagnostics;
    size_t diagnostic_count;
    size_t suppressed_diagnostic_count;

    /* NULL for msf_lex, msf_parse, parse failures, or diagnostics_only mode. */
    const MsfSemantic *semantic;

    /* Internal per-file context used by semantic queries; do not access. */
    const MsfFileContext *_context;
} MsfFile;

typedef struct {
    MsfStage stage;

    const MsfFile *files;
    size_t file_count;

    const MsfDiagnostic *diagnostics;
    size_t diagnostic_count;
    size_t error_count;
    size_t warning_count;
} MsfResult;

/* ============================================================================
 * 6. Entry Points
 * ============================================================================ */

MSF_API MsfStatus msf_lex(
    MsfInput input,
    const MsfOptions *options,
    const MsfResult **out,
    MsfError *error);

MSF_API MsfStatus msf_parse(
    MsfInput input,
    const MsfOptions *options,
    const MsfResult **out,
    MsfError *error);

MSF_API MsfStatus msf_analyze(
    MsfInput input,
    const MsfOptions *options,
    const MsfResult **out,
    MsfError *error);

MSF_API void msf_result_free(const MsfResult *result);

/* ============================================================================
 * 7. Declaration Identity Operations (MsfDeclId)
 *
 * Equal IDs produce equal hashes. Hash collisions are possible. IDs and hashes
 * are scoped to their MsfResult and are not stable across runs or processes.
 * ============================================================================ */

static inline MsfDeclId msf_decl_none(void) {
    MsfDeclId id = MSF_ZERO_INIT;
    return id;
}

static inline bool msf_decl_is_none(MsfDeclId id) {
    return id.where == 0;
}

static inline bool msf_decl_equal(MsfDeclId a, MsfDeclId b) {
    return a.where == b.where &&
           a.module == b.module &&
           a.file == b.file &&
           a.index == b.index;
}

MSF_API uint64_t msf_decl_hash(MsfDeclId id);

/* ============================================================================
 * 8. Type View (MsfType) and Structural Type Queries
 *
 * MsfType is a lightweight value view carrying its storage context
 * (MsfTypeContext: name table, type argument arena, owning module).
 * Note: MsfTypeContext is a storage context only, not a generic semantic
 * environment; use msf_type_conforms_at_node() when checking generic
 * parameters within a lexical scope.
 * ============================================================================ */

typedef struct MsfTypeContext MsfTypeContext;

typedef struct {
    uint64_t _words[4]; /* opaque 32-byte type payload (transferred via memcpy) */
    const MsfTypeContext *_context;
} MsfType;

typedef enum {
    MSF_TYPE_NONE = 0,
    MSF_TYPE_NOMINAL,
    MSF_TYPE_OPTIONAL,
    MSF_TYPE_METATYPE,
    MSF_TYPE_TUPLE,
    MSF_TYPE_FUNCTION,
    MSF_TYPE_EXISTENTIAL,
    MSF_TYPE_OPAQUE,
    MSF_TYPE_GENERIC_PARAM,
    MSF_TYPE_DYNAMIC_SELF,
    MSF_TYPE_DEPENDENT_MEMBER,
    MSF_TYPE_PACK_EXPANSION
} MsfTypeKind;

typedef enum {
    MSF_METATYPE_TYPE     = 0, /* T.Type, (any P).Type */
    MSF_METATYPE_PROTOCOL = 1  /* P.Protocol */
} MsfMetatypeKind;

typedef enum {
    MSF_CONVENTION_DEFAULT = 0, /* @convention(swift) */
    MSF_CONVENTION_C       = 1, /* @convention(c) */
    MSF_CONVENTION_BLOCK   = 2, /* @convention(block) */
    MSF_CONVENTION_THIN    = 3  /* @convention(thin) */
} MsfCallConvention;

typedef enum {
    MSF_EFFECT_NONE   = 0,
    MSF_EFFECT_ASYNC  = 1u << 0,
    MSF_EFFECT_THROWS = 1u << 1
} MsfEffectFlags;

typedef enum {
    MSF_TYPE_PARAM_FLAG_NONE   = 0,
    MSF_TYPE_PARAM_FLAG_MARKED = 1u << 0, /* prefix modifier (e.g. inout) */
    MSF_TYPE_PARAM_FLAG_TAIL   = 1u << 1  /* suffix modifier (e.g. ...) */
} MsfTypeParamFlags;

typedef struct {
    MsfCallConvention convention;
    uint32_t effects;        /* MsfEffectFlags */
    bool effects_known;
    bool has_thrown_error;   /* typed throws: throws(E) */
    MsfType thrown_error;    /* MSF_TYPE_NONE if !has_thrown_error */
    bool is_sendable;        /* @Sendable */
    bool is_isolated;        /* actor-isolated (e.g. @MainActor) */
    MsfString isolation_attr;/* unresolved isolation attribute spelling, or empty */
    bool is_non_escaping;
    uint32_t param_count;
    MsfType result;
} MsfFunctionTypeInfo;

typedef struct {
    MsfString name;
    MsfString bound;
    uint16_t depth;
    uint16_t index;
    bool is_protocol_self;
    bool is_implicit_some;   /* parameter-position `some P` (SE-0341) */
    bool is_pack;            /* `each T` */
} MsfGenericParamInfo;

typedef struct {
    MsfType base;
    MsfString name;
    MsfString bound;
    MsfString assoc_protocol;
    MsfDeclId assoc_decl;    /* resolved associatedtype declaration, or none */
} MsfDependentMemberInfo;

typedef enum {
    MSF_TYPE_RESOLUTION_UNKNOWN = 0,
    MSF_TYPE_RESOLUTION_DECLARED,
    MSF_TYPE_RESOLUTION_AMBIGUOUS,
    MSF_TYPE_RESOLUTION_BUILTIN, /* Any, AnyObject */
    MSF_TYPE_RESOLUTION_ALIAS
} MsfTypeResolution;

typedef struct {
    MsfTypeResolution status;
    MsfDeclId decl;           /* DECLARED or ALIAS */
    MsfType aliased;          /* ALIAS target type */
    uint32_t candidate_count; /* AMBIGUOUS candidate count */
} MsfTypeTarget;

MSF_API MsfTypeKind     msf_type_kind(MsfType type);
MSF_API bool            msf_type_is_guess(MsfType type);
MSF_API bool            msf_type_is_iuo(MsfType type);
MSF_API bool            msf_type_is_explicit_optional(MsfType type);
MSF_API bool            msf_type_is_pack(MsfType type);
MSF_API MsfMetatypeKind msf_type_metatype_kind(MsfType type);

MSF_API MsfString msf_type_name(MsfType type);
MSF_API MsfString msf_type_written_name(MsfType type); /* written alias/sugar, or empty */

MSF_API uint32_t  msf_type_arg_count(MsfType type);
MSF_API MsfType   msf_type_arg(MsfType type, uint32_t index);
MSF_API uint32_t  msf_type_outer_arg_count(MsfType nominal); /* leading outer generic args */
MSF_API MsfString msf_type_tuple_label(MsfType tuple, uint32_t index);

MSF_API bool      msf_type_function_info(MsfType fn_type, MsfFunctionTypeInfo *out);
MSF_API MsfType   msf_type_function_param(MsfType fn_type, uint32_t index, uint32_t *out_flags);
MSF_API MsfString msf_type_function_param_words(MsfType fn_type, uint32_t index, bool after);

MSF_API bool      msf_type_generic_param_info(MsfType gp_type, MsfGenericParamInfo *out);
MSF_API bool      msf_type_dependent_member_info(MsfType dm_type, MsfDependentMemberInfo *out);
MSF_API MsfDeclId msf_type_opaque_origin(MsfType opaque_type);

MSF_API bool msf_type_resolve(const MsfResult *result, MsfType type, MsfTypeTarget *out);

MSF_API MsfTriState msf_type_conforms(
    const MsfResult *result, MsfType type, MsfDeclId protocol);
MSF_API MsfTriState msf_type_conforms_at_node(
    const MsfFile *file, uint32_t node, MsfType type, MsfDeclId protocol);

MSF_API size_t msf_type_spell(MsfType type, char *buf, size_t cap);

/* ============================================================================
 * 9. Declaration and Nominal Type Queries
 * ============================================================================ */

typedef enum {
    MSF_DECL_KIND_UNKNOWN = 0,
    MSF_DECL_KIND_MODULE,
    MSF_DECL_KIND_STRUCT,
    MSF_DECL_KIND_CLASS,
    MSF_DECL_KIND_ENUM,
    MSF_DECL_KIND_PROTOCOL,
    MSF_DECL_KIND_ACTOR,
    MSF_DECL_KIND_TYPEALIAS,
    MSF_DECL_KIND_ASSOCIATEDTYPE,
    MSF_DECL_KIND_GENERIC_PARAM,
    MSF_DECL_KIND_FUNC,
    MSF_DECL_KIND_INIT,
    MSF_DECL_KIND_DEINIT,
    MSF_DECL_KIND_SUBSCRIPT,
    MSF_DECL_KIND_VAR,
    MSF_DECL_KIND_LET,
    MSF_DECL_KIND_PARAM,
    MSF_DECL_KIND_ENUM_CASE,
    MSF_DECL_KIND_OPERATOR
} MsfDeclKind;

typedef enum {
    MSF_ACCESS_UNKNOWN = 0,
    MSF_ACCESS_PRIVATE,
    MSF_ACCESS_FILEPRIVATE,
    MSF_ACCESS_INTERNAL,
    MSF_ACCESS_PACKAGE,
    MSF_ACCESS_PUBLIC,
    MSF_ACCESS_OPEN
} MsfAccessLevel;

typedef enum {
    MSF_DECL_FLAG_NONE         = 0,
    MSF_DECL_FLAG_STATIC       = 1u << 0,
    MSF_DECL_FLAG_CLASS_MEMBER = 1u << 1,
    MSF_DECL_FLAG_FINAL        = 1u << 2,
    MSF_DECL_FLAG_MUTATING     = 1u << 3,
    MSF_DECL_FLAG_NONMUTATING  = 1u << 4,
    MSF_DECL_FLAG_OVERRIDE     = 1u << 5,
    MSF_DECL_FLAG_OPTIONAL     = 1u << 6,
    MSF_DECL_FLAG_COMPUTED     = 1u << 7,
    MSF_DECL_FLAG_OBSERVED     = 1u << 8,
    MSF_DECL_FLAG_IMPLICIT     = 1u << 9
} MsfDeclFlags;

typedef enum {
    MSF_PARAM_FLAG_NONE         = 0,
    MSF_PARAM_FLAG_DEFAULT      = 1u << 0,
    MSF_PARAM_FLAG_VARIADIC     = 1u << 1,
    MSF_PARAM_FLAG_INOUT        = 1u << 2,
    MSF_PARAM_FLAG_FUNCTION     = 1u << 3,
    MSF_PARAM_FLAG_ESCAPING     = 1u << 4,
    MSF_PARAM_FLAG_SELF_UNKNOWN = 1u << 5,
    MSF_PARAM_FLAG_AUTOCLOSURE  = 1u << 6, /* by-name / @autoclosure */
    MSF_PARAM_FLAG_COLLECTED    = 1u << 7  /* variadic T... (not a parameter pack) */
} MsfParamFlags;

typedef struct {
    MsfString platform; /* empty if no version gate */
    uint32_t parts[3];
    uint8_t part_count;
} MsfAvailability;

typedef struct {
    MsfString label;     /* empty for unlabeled (`_`) */
    uint32_t flags;      /* MsfParamFlags */
    MsfType type;
    MsfString attribute; /* e.g. result builder attribute name, or empty */
} MsfParam;

typedef struct {
    MsfString param_name;
    MsfString bound_name;
} MsfGenericCondition;

typedef struct {
    MsfType left;
    MsfType right;
} MsfGenericEquate;

typedef struct {
    MsfDeclId id;
    MsfDeclKind kind;
    MsfString name;
    const char *module;  /* owning module name, or NULL */
    MsfLocation location;
    MsfDeclId owner;     /* owning nominal type if member, else msf_decl_none() */

    MsfAccessLevel access;
    bool visible_outside_module;
    uint32_t flags;      /* MsfDeclFlags */

    MsfType type;
    MsfAvailability availability;

    uint32_t param_count;
    uint32_t type_param_count;
    uint32_t condition_count;
    uint32_t equate_count;
} MsfDecl;

typedef struct {
    MsfDeclId id;
    MsfString name;
    bool is_protocol;
    bool is_final;
    bool is_nested;
    uint32_t member_count;
    uint32_t inherit_count;
    uint32_t type_param_count;
    uint32_t condition_count;
    uint32_t member_condition_count;
    uint32_t equate_count;
} MsfTypeDecl;

MSF_API MsfDeclId msf_file_decl(const MsfFile *file, size_t index);
MSF_API bool      msf_decl_get(const MsfResult *result, MsfDeclId id, MsfDecl *out);
MSF_API bool      msf_decl_param(const MsfResult *result, MsfDeclId id, uint32_t index, MsfParam *out);
MSF_API bool      msf_decl_type_param(const MsfResult *result, MsfDeclId id, uint32_t index, MsfString *out);
MSF_API bool      msf_decl_condition(const MsfResult *result, MsfDeclId id, uint32_t index, MsfGenericCondition *out);
MSF_API bool      msf_decl_equate(const MsfResult *result, MsfDeclId id, uint32_t index, MsfGenericEquate *out);

MSF_API bool      msf_type_decl_get(const MsfResult *result, MsfDeclId id, MsfTypeDecl *out);
MSF_API MsfDeclId msf_type_decl_member(const MsfResult *result, MsfDeclId id, uint32_t index);
MSF_API MsfString msf_type_decl_inherit(const MsfResult *result, MsfDeclId id, uint32_t index);
MSF_API bool      msf_type_decl_type_param(const MsfResult *result, MsfDeclId id, uint32_t index, MsfString *out);
MSF_API bool      msf_type_decl_condition(const MsfResult *result, MsfDeclId id, uint32_t index, MsfGenericCondition *out);
MSF_API bool      msf_type_decl_member_condition(const MsfResult *result, MsfDeclId id, uint32_t index, MsfGenericCondition *out);
MSF_API bool      msf_type_decl_equate(const MsfResult *result, MsfDeclId id, uint32_t index, MsfGenericEquate *out);

MSF_API size_t    msf_decl_spell(const MsfResult *result, MsfDeclId id, bool with_type, char *buf, size_t cap);

/* ============================================================================
 * 10. Semantic Resolution Records
 * ============================================================================ */

/* --- 10.1 Reference ------------------------------------------------------ */

typedef struct {
    uint32_t token;
    uint32_t leaf_node;          /* MSF_NO_NODE if none */
    MsfString name;              /* empty for positional tuple elements (t.0) */
    size_t candidate_count;      /* count of candidates with known MsfDeclId */
    bool has_unknown_candidates; /* additional unknown candidates may exist outside */
    bool is_tuple_element;
    uint32_t tuple_element_index;
    bool is_builtin;             /* Any, AnyObject */
    bool is_guess;
    bool is_open;
    bool is_recovered;
} MsfReference;

MSF_API bool      msf_reference_get(const MsfFile *file, size_t index, MsfReference *out);
MSF_API MsfDeclId msf_reference_candidate(const MsfFile *file, size_t ref_index, size_t cand_index);

/* --- 10.2 Decision (Calls, Overloads, Substitutions, Witnesses) ---------- */

typedef enum {
    MSF_DECISION_ONE = 0,   /* single best candidate chosen */
    MSF_DECISION_TIE,       /* multiple equally ranked candidates; first chosen as guess */
    MSF_DECISION_RECOVERY,  /* type mismatch; label-matching candidate chosen for recovery */
    MSF_DECISION_AMBIGUOUS, /* ambiguous; none chosen */
    MSF_DECISION_NONE,      /* no matching candidate; none chosen */
    MSF_DECISION_UNDECIDED  /* left unresolved when solving ended */
} MsfDecisionStatus;

typedef enum {
    MSF_WITNESS_FOUND = 0,
    MSF_WITNESS_SEVERAL,
    MSF_WITNESS_SYNTHESIZED,
    MSF_WITNESS_OPERATOR,
    MSF_WITNESS_NONE,
    MSF_WITNESS_OPEN,
    MSF_WITNESS_UNCHECKED
} MsfWitnessStatus;

typedef struct {
    uint32_t node;
    uint32_t token;
    MsfDecisionStatus status;
    bool had_multiple_candidates;
    bool on_guess;
    bool unsure;
    bool is_call;
    bool is_implicit_initializer; /* e.g. synthesized memberwise initializer */
    bool truncated;               /* solver capacity limit reached */
    bool has_external_open_target;

    MsfDeclId chosen;
    MsfDeclId requirement;
    MsfWitnessStatus witness_status;

    MsfType type; /* resolved type at this use site */

    uint32_t substitution_count;
    uint32_t argument_count;
    uint32_t param_count;
} MsfDecision;

typedef struct {
    MsfString param_name;
    bool is_own_param; /* declared on the callable itself rather than its owner type */
    bool known;
    MsfType type;
} MsfSubstitution;

typedef struct {
    uint32_t node;
    MsfString label; /* written argument label, or empty */
    uint32_t param;  /* matched parameter index, or MSF_NO_INDEX */
    bool is_trailing_closure;
} MsfCallArgument;

typedef struct {
    MsfString label;
    uint32_t flags;  /* MsfParamFlags */
    uint32_t arg_count;
    bool known;
    MsfType type;
} MsfCallParam;

MSF_API bool msf_decision_get(const MsfFile *file, size_t index, MsfDecision *out);
MSF_API bool msf_decision_at_node(const MsfFile *file, uint32_t node, MsfDecision *out, size_t *out_index);
MSF_API bool msf_decision_substitution(const MsfFile *file, size_t dec_index, uint32_t sub_index, MsfSubstitution *out);
MSF_API bool msf_decision_argument(const MsfFile *file, size_t dec_index, uint32_t arg_index, MsfCallArgument *out);
MSF_API bool msf_decision_param(const MsfFile *file, size_t dec_index, uint32_t param_index, MsfCallParam *out);

/* --- 10.3 Conversion ----------------------------------------------------- */

typedef enum {
    MSF_CONVERSION_RULE = 0, /* rule-driven conversion (see rule_description) */
    MSF_CONVERSION_IUO,      /* implicitly unwrapped optional T! -> T */
    MSF_CONVERSION_POINTER,  /* &x or array -> pointer conversion */
    MSF_CONVERSION_KEYPATH,  /* KeyPath -> function conversion */
    MSF_CONVERSION_UNWRAP,   /* T -> T? optional injection */
    MSF_CONVERSION_REACHES,  /* inheritance / conformance reachability */
    MSF_CONVERSION_PARTS,    /* function parameter/result conversion */
    MSF_CONVERSION_ELEMENTS, /* tuple or covariant collection elements */
    MSF_CONVERSION_ADOPTS,   /* protocol adoption */
    MSF_CONVERSION_ERASES,   /* existential erasure */
    MSF_CONVERSION_REORDER   /* tuple element reordering */
} MsfConversionKind;

typedef struct {
    uint32_t node;        /* MSF_NO_NODE if this record is a child part of a parent */
    bool is_member_base;  /* member base or implicit self upcast */
    uint32_t first_token; /* MSF_NO_TOKEN if none */
    uint32_t parent;      /* parent conversion index, or MSF_NO_INDEX */
    uint32_t part;        /* part/element index in parent, or MSF_NO_INDEX */

    MsfConversionKind kind;
    MsfTriState converts; /* YES / NO / UNKNOWN */
    bool known;           /* true if have and want are completely resolved */

    MsfType have;
    MsfType want;

    /* For MSF_CONVERSION_REORDER: source index per destination element. */
    const uint32_t *reorder_sources;
    uint32_t reorder_source_count;

    /* For MSF_CONVERSION_RULE: human-readable rule description if available. */
    MsfString rule_description;
} MsfConversion;

MSF_API bool     msf_conversion_get(const MsfFile *file, size_t index, MsfConversion *out);
/* Conversions for a node are stored contiguously; returns count and sets *out_first. */
MSF_API uint32_t msf_conversions_at_node(const MsfFile *file, uint32_t node, size_t *out_first);

/* --- 10.4 Conformance & Witness ------------------------------------------ */

typedef struct {
    MsfString name;
    bool known;
    MsfType type;
} MsfAssocBinding;

typedef struct {
    MsfDeclId type_decl;     /* nominal type (or extended target for extensions) */
    bool via_extension;      /* true if declared on an extension */
    MsfLocation declared_at; /* declaration/extension location if available */

    MsfDeclId protocol_decl;
    MsfString protocol_name;
    bool is_refined;         /* inherited through a refining protocol */
    bool is_open;            /* witness lookup ran in an open scope */

    const MsfWitness *witnesses;
    size_t witness_count;

    size_t assoc_binding_count;
    size_t condition_count;  /* generic conformance/superclass where constraints */
    size_t equate_count;     /* generic same-type (`==`) where constraints */
} MsfConformance;

MSF_API bool msf_conformance_get(const MsfFile *file, size_t index, MsfConformance *out);
MSF_API bool msf_conformance_assoc_binding(const MsfFile *file, size_t conf_index, size_t bind_index, MsfAssocBinding *out);
MSF_API bool msf_conformance_condition(const MsfFile *file, size_t conf_index, size_t cond_index, MsfGenericCondition *out);
MSF_API bool msf_conformance_equate(const MsfFile *file, size_t conf_index, size_t eq_index, MsfGenericEquate *out);

/* --- 10.5 Literals, Access Paths, Captures, Opaques, Wrappers, etc. ------ */

typedef enum {
    MSF_LITERAL_NUMBER = 0,
    MSF_LITERAL_TEXT   = 1,
    MSF_LITERAL_OTHER  = 2
} MsfLiteralKind;

typedef struct {
    uint32_t node;
    MsfLiteralKind kind;
    bool known;
    bool is_integer;
    bool is_negative;
    bool overflow;
    bool is_multiline;
    uint64_t magnitude;
    double value;
    uint32_t part_count;
    MsfDeclId init_decl;           /* ExpressibleBy*Literal init, or none */
    MsfType interpolation_type;    /* StringInterpolation type, or MSF_TYPE_NONE */
    MsfDeclId append_literal_decl; /* appendLiteral member, or none */
} MsfLiteral;

typedef struct {
    bool is_interpolation;
    MsfString text; /* UTF-8 literal segment when !is_interpolation */
    uint32_t node;  /* interpolation node when is_interpolation */
} MsfStringPart;

MSF_API bool msf_literal_get(const MsfFile *file, size_t index, MsfLiteral *out);
MSF_API bool msf_literal_at_node(const MsfFile *file, uint32_t node, MsfLiteral *out, size_t *out_index);
MSF_API bool msf_literal_part(const MsfFile *file, size_t lit_index, uint32_t part_index, MsfStringPart *out);

typedef enum {
    MSF_WRITE_ASSIGNMENT = 0,
    MSF_WRITE_INOUT,
    MSF_WRITE_MUTATING_BASE,
    MSF_WRITE_THROUGH,
    MSF_WRITE_EXPECTED,
    MSF_WRITE_ENCLOSING,
    MSF_WRITE_ARGUMENT,
    MSF_WRITE_OPERAND
} MsfWriteKind;

typedef enum {
    MSF_ACCESS_STEP_ROOT = 0,
    MSF_ACCESS_STEP_SELF,
    MSF_ACCESS_STEP_MEMBER,
    MSF_ACCESS_STEP_SUBSCRIPT,
    MSF_ACCESS_STEP_ELEMENT,
    MSF_ACCESS_STEP_UNKNOWN
} MsfAccessStepKind;

typedef struct {
    MsfWriteKind kind;
    uint32_t node;
    uint32_t token;
    const MsfAccessStep *steps;
    size_t step_count;
} MsfAccess;

MSF_API bool msf_access_get(const MsfFile *file, size_t index, MsfAccess *out);
MSF_API bool msf_access_at_node(const MsfFile *file, uint32_t node, MsfAccess *out);

typedef enum {
    MSF_CAPTURE_STRONG = 0,
    MSF_CAPTURE_WEAK,
    MSF_CAPTURE_UNOWNED,
    MSF_CAPTURE_UNOWNED_SAFE,
    MSF_CAPTURE_UNOWNED_UNSAFE
} MsfCaptureKind;

typedef struct {
    uint32_t closure_node;
    MsfDeclId decl;
    uint32_t item_node; /* capture list item node, or MSF_NO_NODE if implicit */
    MsfCaptureKind kind;
    uint32_t first_use_token;
} MsfCapture;

MSF_API bool     msf_capture_get(const MsfFile *file, size_t index, MsfCapture *out);
/* Captures for a closure are stored contiguously; returns count and sets *out_first. */
MSF_API uint32_t msf_captures_of_node(const MsfFile *file, uint32_t closure_node, size_t *out_first);

typedef struct {
    MsfDeclId decl;
    MsfType underlying;
    bool known;
} MsfOpaque;

MSF_API bool msf_opaque_get(const MsfFile *file, size_t index, MsfOpaque *out);
MSF_API bool msf_opaque_of_decl(const MsfFile *file, MsfDeclId decl, MsfOpaque *out);

typedef struct {
    MsfDeclId decl;
    MsfDeclId storage_decl;         /* _v, or none */
    MsfDeclId projection_decl;      /* $v, or none */
    MsfType wrapper_type;
    MsfType projected_type;
    MsfDeclId wrapped_value_decl;   /* wrappedValue */
    MsfDeclId projected_value_decl; /* projectedValue */
    MsfDeclId init_decl;            /* init(wrappedValue:) */
    bool uses_memberwise_init;
} MsfWrapper;

MSF_API bool msf_wrapper_get(const MsfFile *file, size_t index, MsfWrapper *out);
MSF_API bool msf_wrapper_of_decl(const MsfFile *file, MsfDeclId decl, MsfWrapper *out);

typedef enum {
    MSF_PATTERN_TEST_CAST = 0,
    MSF_PATTERN_TEST_IS   = 1
} MsfPatternTestKind;

typedef struct {
    uint32_t node;
    MsfPatternTestKind kind;
    MsfType subject;
    MsfType target_type;
} MsfPatternTest;

MSF_API bool msf_pattern_test_get(const MsfFile *file, size_t index, MsfPatternTest *out);
MSF_API bool msf_pattern_test_at_node(const MsfFile *file, uint32_t node, MsfPatternTest *out);

typedef struct {
    MsfDeclId decl;
    MsfDeclId overridden;
    bool known;
} MsfOverride;

MSF_API bool msf_override_get(const MsfFile *file, size_t index, MsfOverride *out);
MSF_API bool msf_override_of_decl(const MsfFile *file, MsfDeclId decl, MsfOverride *out);

typedef enum {
    MSF_UNKNOWN_OPEN_IMPORTS = 0,
    MSF_UNKNOWN_UNFOUND,
    MSF_UNKNOWN_OUTSIDE,
    MSF_UNKNOWN_GUESS,
    MSF_UNKNOWN_MEMBER,
    MSF_UNKNOWN_OPERATOR,
    MSF_UNKNOWN_ENGINE_LIMIT
} MsfUnknownReason;

typedef struct {
    MsfUnknownReason reason;
    uint32_t token; /* MSF_NO_TOKEN if none */
    MsfString name;
} MsfUnknown;

MSF_API bool msf_unknown_get(const MsfFile *file, size_t index, MsfUnknown *out);

/* ============================================================================
 * 11. Expression, Search, and Syntax Helpers
 * ============================================================================ */

MSF_API MsfType   msf_node_type(const MsfFile *file, uint32_t node);
MSF_API MsfType   msf_node_thrown_type(const MsfFile *file, uint32_t node);
MSF_API MsfDeclId msf_node_opaque_origin(const MsfFile *file, uint32_t node);

/* Module and member lookup (writes up to `cap` handles; returns total matches). */
MSF_API uint32_t msf_find_decls(
    const MsfResult *result, const char *module, const char *name,
    MsfDeclId *out, uint32_t cap);
MSF_API uint32_t msf_find_members(
    const MsfResult *result, MsfDeclId type_decl, const char *name,
    MsfDeclId *out, uint32_t cap);

/* Syntax text, vocabulary names, and source span helpers. */
MSF_API MsfString   msf_token_text(const MsfFile *file, uint32_t token);
MSF_API const char *msf_token_kind_name(uint16_t kind);
MSF_API const char *msf_token_form_name(uint16_t kind, uint16_t form);
MSF_API const char *msf_node_kind_name(int32_t kind);
MSF_API bool        msf_node_span(const MsfFile *file, uint32_t node, MsfSpan *out);

#undef MSF_ZERO_INIT

#ifdef __cplusplus
}
#endif

#endif /* MSF_H */
