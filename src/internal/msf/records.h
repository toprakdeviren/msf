/* records.h — shared C record layouts used identically by the engines and the
 * public msf.h header (zero-copy, strict-aliasing safe).
 *
 * This file is inlined verbatim into build/include/msf.h; do not include it
 * directly from user code. */
#ifndef MSF_RECORDS_DEFINED
#define MSF_RECORDS_DEFINED

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    MSF_OK = 0,
    MSF_ERROR_MEMORY,        /* out of memory */
    MSF_ERROR_READ,          /* a source, interface, or module index could not be read */
    MSF_ERROR_WRITE,         /* a module index could not be written */
    MSF_ERROR_THREAD,        /* a worker thread could not be started */
    MSF_ERROR_USAGE,         /* invalid API usage */
    MSF_ERROR_INVALID_INPUT, /* invalid argument or malformed MsfInput descriptor */
    MSF_ERROR_INPUT_CYCLE,   /* cyclic or overly nested MsfInput list */
    MSF_ERROR_INTERNAL       /* unexpected internal engine failure */
} MsfStatus;

typedef enum {
    MSF_STAGE_LEX     = 1,
    MSF_STAGE_PARSE   = 2,
    MSF_STAGE_ANALYZE = 3
} MsfStage;

typedef enum {
    MSF_SEVERITY_ERROR   = 0,
    MSF_SEVERITY_WARNING = 1
} MsfSeverity;

typedef enum {
    MSF_UNKNOWN = -1,
    MSF_NO      = 0,
    MSF_YES     = 1
} MsfTriState;

/* Token record (36 bytes; shared directly with the lexer engine). */
typedef struct {
    uint32_t pos, len, line, col; /* col counts bytes, 1-based */
    uint16_t kind, form;
    uint32_t flags;
    int32_t aux;       /* table entry or keyword id; -1 none */
    uint32_t value;    /* kind-specific value (e.g. raw-string '#' count) */
    int16_t aux_table; /* auxiliary table index, or -1 */
    uint8_t nl;        /* non-zero if a line break appeared in leading trivia */
} MsfToken;

/* Syntax tree node (shared directly with the parser engine).
 * A leaf (kind == MSF_NODE_LEAF) spans one token; non-leaves have children in
 * MsfSyntax.children[kids .. kids + nkids). */
#define MSF_NODE_LEAF (-1)

typedef struct {
    int32_t kind;          /* SWIFTN_* node kind, or MSF_NODE_LEAF */
    uint32_t first, end;   /* token range [first, end) */
    uint32_t kids, nkids;  /* child range in MsfSyntax.children */
    union {
        uint32_t length;              /* leaf byte length from token start; 0 = full token */
        uint32_t empty_offset;        /* empty non-leaf: byte offset in next token */
        uint32_t precedence_conflict; /* first operator token on unordered precedence */
    };
    uint16_t field;        /* SWIFTF_* field in parent; 0 = none */
    union {
        uint8_t word;                 /* leaf matched as a keyword/spelling word */
        uint8_t unordered_precedence; /* adjacent operators have unrelated precedence groups */
    };
    uint8_t non_assoc;     /* chained adjacent operators in a non-associative group */
} MsfNode;

/* Conditional compilation (#if) branch decision (shared directly with the driver). */
enum {
    MSF_BRANCH_NONE    = -1, /* no branch compiled */
    MSF_BRANCH_UNKNOWN = -2  /* every branch from unknown_from onward compiled */
};

typedef struct {
    uint32_t node;        /* #if syntax node */
    int32_t taken;        /* 0..k compiled branch, MSF_BRANCH_NONE, or MSF_BRANCH_UNKNOWN */
    int32_t unknown_from; /* first branch with unknown condition when taken == MSF_BRANCH_UNKNOWN */
} MsfBranch;

/* Compiler diagnostic record (shared directly with the driver). */
typedef struct {
    uint32_t file;        /* source file index */
    const char *path;     /* source path */
    uint32_t line, column;
    uint32_t pos, length; /* byte offset and length in source (0 if not a token span) */
    MsfStage stage;       /* producing stage: lex, parse, or analyze */
    MsfSeverity severity;
    bool parse_failure;   /* true if the parser could not accept the file */
    const char *name;     /* stable diagnostic identifier, or NULL */
    const char *message;  /* human-readable diagnostic message */
} MsfDiagnostic;

/* Opaque-by-contract declaration identity (valid for the lifetime of its MsfResult).
 * Do not inspect or construct fields directly; use msf_decl_none(), msf_decl_is_none(),
 * msf_decl_equal(), and msf_decl_hash(). */
struct MsfModule;
typedef struct {
    const struct MsfModule *module;
    uint32_t file;
    uint32_t index;
    uint8_t where;
} MsfDeclId;

/* Protocol conformance witness record (shared directly with sema). */
typedef struct {
    MsfDeclId requirement;        /* protocol requirement declaration */
    uint8_t status;               /* MsfWitnessStatus */
    bool from_protocol_extension; /* true if supplied by a protocol extension default */
    MsfDeclId witness;            /* resolved witness when FOUND or SEVERAL; else none */
} MsfWitness;

/* Single step in a write/inout/mutating access path (shared directly with sema). */
typedef struct {
    uint8_t kind;   /* MsfAccessStepKind */
    uint32_t node;  /* syntax node of this step */
    MsfDeclId decl; /* step declaration when known; else none */
} MsfAccessStep;

#endif /* MSF_RECORDS_DEFINED */
