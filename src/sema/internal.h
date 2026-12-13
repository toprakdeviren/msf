/*
 * internal.h
 *
 * The semantic engine's shared state (`Bind`, `MsfModule`), inline helpers, and cross-subsystem
 * function interfaces.
 *
 * Only the files in src/sema/ include this header. Code that uses the engine includes
 * msf/sema.h instead.
 *
 * The semantic engine runs a scope, type, and check table set over a parsed syntax tree in two
 * passes (orchestrated by sema.c). Its subsystems and root files are:
 *
 *   sema.c        msf_sema_declare, msf_sema_bind, msf_sema_bind_branched, msf_sema_free
 *   bind/         Pass-1 tree walk (walk.c), types/twins/signatures (signatures.c), module
 *                 universe & chains (universe.c), inheritance/protocol graph walk (type_walk.c),
 *                 lexical/member lookup (lookup.c), and module-qualified type identities
 *                 (identity.c)
 *   module/       cross-file module accumulation (module.c) and sealed binary cache (index.c)
 *   types/        structural type summaries, AST type-node reading, generic requirement
 *                 environments, substitutions, witness projection, and type rendering
 *   solve/        bidirectional expression type solver, overload ranking, implicit conversions,
 *                 key paths, result builders, and solver diagnostics
 *   facts/        syntactic/inherited/solver fact marking, `.scope` check-clause evaluation,
 *                 conformance/initializer/override/closure/effect checks, captures, and accesses
 *   query/        post-bind public handles (handles.c), conformance queries (conforms_query.c,
 *                 conforms_clauses.c), and read-only `msf_sema_*` inspection APIs (query.c)
 *   calls.c       call-argument extraction, parameter matching (SE-0286), and call diagnostics
 *   names.c       spec-agnostic interned string table (`MsfNames`)
 *   memo.c        open-addressed 64-bit `(first, second) -> uint32_t` memoization table
 *   messages.c    diagnostic template rendering (`msf_sema_diag_message`)
 *   conditions.c  pre-parse `#if` / `#elseif` / `#else` conditional branch evaluation
 *
 * Subsystem-specific helpers live in typing.h (structural types), facts.h (`Subject` model),
 * bind/internal.h, query/internal.h, types/internal.h, facts/internal.h, and solve/internal.h.
 * Nothing here encodes language policy: every rule comes from MsfSemaTables
 * (generated from spec/swift/sema/).
 */

#ifndef MSF_SEMA_INTERNAL_H
#define MSF_SEMA_INTERNAL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h" /* PUSH, new_array, new_zeroed_array, same_bytes */
#include "msf/sema.h"


/* ============================================================
 * DYNAMIC ARRAYS AND INLINE BUFFERS
 * ============================================================ */

#define VEC_(T)     \
    struct {        \
        T *v;       \
        size_t n;   \
        size_t cap; \
    }

/* Appends an element via PUSH (common.h) and returns false when allocation fails. */
#define APPEND(owner, array, count, cap, ...)        \
    do {                                             \
        PUSH(owner, array, count, cap, __VA_ARGS__); \
        if ((owner)->out_of_memory) {                \
            return false;                            \
        }                                            \
    } while (0)

#define VEC_APPEND(owner, vec, ...) APPEND(owner, (vec).v, (vec).n, (vec).cap, __VA_ARGS__)

#if defined(__GNUC__) || defined(__clang__)
#define MSF_BUF_UNUSED __attribute__((unused))
#else
#define MSF_BUF_UNUSED
#endif

/*
 * Generic dynamic buffer with inline fast-path storage.
 * Zero-initialized instances are valid without an explicit init call; contains no self-pointers
 * so structs holding inline buffers can be copied safely while on the inline fast path.
 */
#define DEFINE_INLINE_BUF(TypeName, prefix, ElemType, CapName, CapVal)                             \
    enum { CapName = (CapVal) };                                                                   \
    typedef struct {                                                                               \
        ElemType inline_items[CapName];                                                            \
        ElemType *heap_items;                                                                      \
        uint32_t count;                                                                            \
        uint32_t cap;                                                                              \
    } TypeName;                                                                                    \
    static inline MSF_BUF_UNUSED ElemType *prefix##_data(TypeName *buf) {                          \
        return buf->heap_items != NULL ? buf->heap_items : buf->inline_items;                      \
    }                                                                                              \
    static inline MSF_BUF_UNUSED const ElemType *prefix##_cdata(const TypeName *buf) {             \
        return buf->heap_items != NULL ? buf->heap_items : buf->inline_items;                      \
    }                                                                                              \
    static inline MSF_BUF_UNUSED bool prefix##_reserve(                                            \
        TypeName *buf,                                                                             \
        uint32_t needed,                                                                           \
        bool *oom                                                                                  \
    ) {                                                                                            \
        if (buf->heap_items == NULL && needed <= CapName) {                                        \
            return true;                                                                           \
        }                                                                                          \
        if (needed <= buf->cap) {                                                                  \
            return true;                                                                           \
        }                                                                                          \
        size_t next_cap = buf->cap != 0 ? (size_t)buf->cap * 2 : (size_t)CapName * 2;              \
        while (next_cap < needed) {                                                                \
            next_cap *= 2;                                                                         \
        }                                                                                          \
        if (next_cap > UINT32_MAX) {                                                               \
            if (oom != NULL) {                                                                     \
                *oom = true;                                                                       \
            }                                                                                      \
            return false;                                                                          \
        }                                                                                          \
        ElemType *grown = buf->heap_items != NULL                                                  \
            ? realloc(buf->heap_items, next_cap * sizeof *grown)                                   \
            : malloc(next_cap * sizeof *grown);                                                    \
        if (grown == NULL) {                                                                       \
            if (oom != NULL) {                                                                     \
                *oom = true;                                                                       \
            }                                                                                      \
            return false;                                                                          \
        }                                                                                          \
        if (buf->heap_items == NULL && buf->count != 0) {                                          \
            memcpy(grown, buf->inline_items, buf->count * sizeof *grown);                          \
        }                                                                                          \
        buf->heap_items = grown;                                                                   \
        buf->cap = (uint32_t)next_cap;                                                             \
        return true;                                                                               \
    }                                                                                              \
    static inline MSF_BUF_UNUSED bool prefix##_push(TypeName *buf, ElemType value, bool *oom) {    \
        if (!prefix##_reserve(buf, buf->count + 1, oom)) {                                         \
            return false;                                                                          \
        }                                                                                          \
        prefix##_data(buf)[buf->count++] = value;                                                  \
        return true;                                                                               \
    }                                                                                              \
    static inline MSF_BUF_UNUSED void prefix##_clear(TypeName *buf) {                              \
        buf->count = 0;                                                                            \
    }                                                                                              \
    static inline MSF_BUF_UNUSED void prefix##_free(TypeName *buf) {                               \
        free(buf->heap_items);                                                                     \
        buf->heap_items = NULL;                                                                    \
        buf->count = 0;                                                                            \
        buf->cap = 0;                                                                              \
    }

DEFINE_INLINE_BUF(U32Buf, u32_buf, uint32_t, U32_BUF_INLINE, 32)
DEFINE_INLINE_BUF(TyBuf, ty_buf, MsfSemaTy, TY_BUF_INLINE, 16)
DEFINE_INLINE_BUF(ParamBuf, param_buf, MsfSemaParam, PARAM_BUF_INLINE, 32)
DEFINE_INLINE_BUF(CondBuf, cond_buf, MsfSemaCondition, COND_BUF_INLINE, 16)
DEFINE_INLINE_BUF(EquateBuf, equate_buf, MsfSemaEquate, EQUATE_BUF_INLINE, 16)
DEFINE_INLINE_BUF(BoolBuf, bool_buf, bool, BOOL_BUF_INLINE, 32)

static inline bool param_buf_copy(ParamBuf *dst, const ParamBuf *src, bool *oom) {
    dst->count = 0;
    if (!param_buf_reserve(dst, src->count, oom)) {
        return false;
    }
    if (src->count != 0) {
        memcpy(param_buf_data(dst), param_buf_cdata(src), src->count * sizeof(MsfSemaParam));
    }
    dst->count = src->count;
    return true;
}


/* ============================================================
 * WALK, LOOKUP, AND TYPING RECORDS
 * ============================================================ */

/* Per-node bitmarks set during Pass-1 tree walk and solver (Bind.marks). */
enum {
    DECLARED = 1,
    SKIPPED = 2,
    PATTERN_DONE = 4,
    DECLARES_NAME = 8,
    DROPPED = 16,
    BUILT_BODY = 32,
    VALUE_USED = 64
};

/* Special MsfDecl.typed markers for implicit declarations (`self`, `super`, `newValue`, `error`). */
#define TYPED_ENCLOSING_IMPLICIT  (-2) /* `implicit ... typed enclosing` */
#define TYPED_SUPERCLASS_IMPLICIT (-3) /* `implicit ... typed superclass` */
#define TYPED_DECLARED_IMPLICIT   (-4) /* `implicit ... typed declared` */
#define TYPED_FROM_IMPLICIT       (-5) /* `implicit ... typed from KINDS FIELD [else "T"]` */

/* Bind.names_in sentinel for a file name not yet queried in a universe module (UINT32_MAX = absent). */
#define NOT_LOOKED_UP (UINT32_MAX - 1)

/* Visibility window and binding modifiers of a walked declaration (bind/walk.c). */
typedef struct {
    uint32_t from; /* UINT32_MAX: visible from its own token */
    uint32_t hidden_first;
    uint32_t hidden_end;
    bool overloads;
    bool hides;
    bool refers;     /* the declared name also acts as a reference in the enclosing scope */
    int16_t through; /* bound only after passing a node of this kind; -1: any */
    bool passed;
} Seen;

/* Pass-1 metadata kept per lexical/member scope (parallel to out->scopes). */
typedef struct {
    int16_t numbered_rule;   /* `implicit numbered` rule active on this scope; -1: none */
    bool numbered_allowed;   /* whether numbered implicit parameters (`$0`) may be synthesized */
    uint32_t numbered_token; /* token assigned to synthesized numbered implicit declarations */
    int32_t type_of;         /* index in out->types whose member scope this is; -1: none */
    int32_t type_around;     /* index in out->types whose header scope (`around`) this is; -1: none */
} ScopeKept;

/* Pass-1 metadata kept per declared or extended type (parallel to out->types). */
typedef struct {
    uint32_t node;
    uint32_t members;    /* member-block node id; UINT32_MAX: none */
    uint32_t name_token; /* token where `inherits` diagnostics anchor */
    bool around;         /* `members ... around`: header scope also sees member declarations */
    uint32_t local;      /* enclosing local scope for body-declared types; UINT32_MAX: none */
    uint32_t written;    /* raw written name before local identity mangling */
} TypeKept;

/* Pass-1 span of declarations added under a `same` pattern-consistency rule (`case .a(let x), .b(let x)`). */
typedef struct {
    uint32_t node;
    uint32_t rule;
    uint32_t first;
    uint32_t end;
} SameKept;

/* Origin category of an external place entry in out->places. */
enum {
    FROM_TOP,
    FROM_MEMBER,
    FROM_MODULE
};

/* Universe-module origin of each entry in out->places. */
typedef struct {
    uint32_t module;
    uint32_t from;
    uint32_t index;
} PlaceFrom;

/* Evaluation state of a declaration or chain type memo slot (`TyMemo.state`). */
enum {
    NOT_TYPED,
    TYPING,
    TYPED
};

typedef struct {
    MsfSemaTy ty;
    uint8_t state;
    uint8_t cut_below; /* when NOT_TYPED: 1 + depth at which evaluation was cut (0 = never cut) */
} TyMemo;

/* Recursion depth caps for structural type reading, expression typing, and alias chains. */
enum {
    TYPE_DEPTH = 32,
    EXPR_DEPTH = 64,
    ALIAS_DEPTH = 32
};

/* Generic parameter-to-argument substitution mapping (`T -> Int`, `Wrapped -> Element`). */
typedef struct {
    U32Buf names;
    TyBuf args;
} Substitution;

static inline uint32_t substitution_count(const Substitution *sub) {
    return sub->names.count;
}

static inline const uint32_t *substitution_names(const Substitution *sub) {
    return u32_buf_cdata(&sub->names);
}

static inline MsfSemaTy *substitution_args(Substitution *sub) {
    return ty_buf_data(&sub->args);
}

static inline const MsfSemaTy *substitution_cargs(const Substitution *sub) {
    return ty_buf_cdata(&sub->args);
}

static inline bool substitution_push(Substitution *sub, uint32_t name, MsfSemaTy arg, bool *oom) {
    if (!u32_buf_push(&sub->names, name, oom)) {
        return false;
    }
    if (!ty_buf_push(&sub->args, arg, oom)) {
        sub->names.count--;
        return false;
    }
    return true;
}

static inline void substitution_clear(Substitution *sub) {
    u32_buf_clear(&sub->names);
    ty_buf_clear(&sub->args);
}

static inline void substitution_free(Substitution *sub) {
    u32_buf_free(&sub->names);
    ty_buf_free(&sub->args);
}

/* Pre-summarized type of an unnamed parameter (`_: T`) or implicit `some P` parameter. */
typedef struct {
    uint32_t node;
    MsfSemaTy type;
} UnnamedParam;

/* A type entry queued during inheritance/extension lookup: `(universe_module, type_index)`. */
typedef struct {
    uint32_t module;
    uint32_t type;
} QueuedType;

/* Cached universe type lookup slice for a type spelling in `Bind.type_names`. */
typedef struct {
    uint32_t first;
    uint32_t count;
    bool found;
    uint32_t aliased; /* cached `aliased_type_name` answer + 1 (0 = unqueried) */
} TypesOfName;

/* Open-addressed `(first, second) -> uint32_t` hash memo table (memo.c). */
typedef struct {
    uint64_t *keys; /* packed key + 1; 0 = empty */
    uint32_t *values;
    size_t mask;
    size_t n;
} PairMemo;

bool pair_memo_get(const PairMemo *memo, uint32_t first, uint32_t second, uint32_t *value);
void pair_memo_put(PairMemo *memo, uint32_t first, uint32_t second, uint32_t value);
void pair_memo_free(PairMemo *memo);

/* Cached inherited protocol list for a protocol name in `Bind.declared_names`. */
typedef struct {
    uint32_t type_name;
    uint32_t first;
    uint32_t count;
} DeclaredOf;

/* Cached `own_members` lookup outcome for a `(type_name, member_name)` pair. */
typedef struct {
    uint32_t count;
    uint32_t last;
    bool open;
} OwnMembers;

/* Open-addressed 64-bit key-to-linked-list hash index (`bind/lookup.c`, `module/index.c`). */
typedef struct Chains {
    uint64_t *keys; /* key + 1; 0 = empty */
    int32_t *heads;
    int32_t *next;  /* per item: next item with the same key; -1 = end */
    size_t mask;
} Chains;

/* Lazy chains over the current file's `out->types` by full name and by trailing nested name. */
typedef struct {
    Chains by_name;
    Chains by_last;
    size_t ntypes;
    bool nested;
} FileTypes;

/* Lazy chain over the current file's `out->decls` keyed by scope id. */
typedef struct {
    Chains by_scope;
    size_t ndecls;
} FileDecls;

/* Lazy chain over the current file's `out->equates` keyed by scope id. */
typedef struct {
    Chains by_scope;
    size_t nequates;
} FileEquates;

/* Per-scope canonical generic requirement environment cache (`types/generic_env.c`). */
typedef struct GenericEnv GenericEnv;

typedef struct {
    GenericEnv **by_scope;
    size_t cap;
    uint64_t hits;
    uint64_t empty_hits;
    uint64_t misses;
    uint64_t built;
    uint64_t build_ns;
} GenericEnvCache;

typedef enum {
    GENERIC_ENV_OK = 0,
    GENERIC_ENV_CONFLICT, /* incompatible concrete types in one equivalence class */
    GENERIC_ENV_LIMIT     /* node or fixed-point iteration budget exceeded */
} GenericEnvStatus;

typedef enum {
    GENERIC_RES_NONE = 0,  /* path has no equivalence or concrete binding in this scope */
    GENERIC_RES_CONCRETE,  /* resolved to a concrete structural type */
    GENERIC_RES_CANONICAL, /* resolved to a canonical parametric path representative */
    GENERIC_RES_CONFLICT,  /* equivalence class has conflicting concrete types */
    GENERIC_RES_LIMIT      /* environment hit resource budget */
} GenericEnvResult;

enum { GENERIC_PATH_MAX_PARTS = 16 }; /* matches DEP_MAX_PARTS in typing.h */

typedef struct {
    uint32_t root_name;
    int32_t root_decl; /* >= 0: file-local MsfDecl index; -1: protocol Self or external */
    MsfDeclId root_id; /* canonical declaration identity */
    uint32_t members[GENERIC_PATH_MAX_PARTS];
    uint32_t nmembers;
} GenericPath;

/* Committed call-argument parameter types recorded by the solver for post-solve checks. */
typedef struct SolvedCallArg {
    uint32_t arg_node;
    MsfSemaTy param_declared;
    uint8_t param_flags;
} SolvedCallArg;

typedef struct SolvedCall {
    uint32_t callee_node;
    uint32_t target;
    uint32_t args_first;
    uint32_t nargs;
    bool nonmutating_witness;
} SolvedCall;

/* Closure placement effects and concurrency context recorded by the solver (`facts/closures.c`). */
enum {
    CONCURRENT_NOT,
    CONCURRENT_UNGIVEN,
    CONCURRENT_UNKNOWN,
    CONCURRENT_BY
};

typedef struct ClosurePlace {
    uint32_t by; /* CONCURRENT_* (CONCURRENT_NOT when unplaced) */
    bool concurrent;
    bool effects_known;
    uint8_t effects;
} ClosurePlace;

/* Token-sorted reference lookup index used by post-solver check passes (`facts/facts.c`). */
typedef struct RefIndex {
    uint32_t *by_token;
    size_t n;
} RefIndex;


/* ============================================================
 * ENGINE STATE (Bind)
 * ============================================================ */

typedef struct {
    /* Input tables, source tokens, syntax tree, and output result (sema.c). */
    const MsfSemaTables *rules;
    const MsfParserTables *syntax;
    const uint8_t *src;
    const MsfLexerToken *tokens;
    const MsfParserResult *tree;
    MsfNames *names;
    MsfSemaResult *out;

    /* Module context, known-world flags, target, and conditional branches (sema.c). */
    const MsfModule *module;
    uint32_t file;
    const MsfModule *const *outside;
    size_t noutside;
    const uint8_t *outside_flags;
    const char *const *spelled_modules;
    size_t nspelled_modules;
    bool closed;
    bool members_closed;
    bool one_source;
    bool expr_types;
    bool decisions;
    bool modules_known;
    bool script;
    bool strict;
    bool enforced;
    bool testable;
    const MsfSemaTarget *target;
    const MsfSemaBranch *branches;
    size_t nbranches;
    MsfSemaCompiled owned_compiled;
    bool has_owned_compiled;

    /* Per-node tree links, Pass-1 walk state, and fact bitsets (sema.c, bind/walk.c, facts/mark.c). */
    uint32_t *parent;
    uint8_t *marks;
    int32_t *opened;
    uint32_t *node_fact_slots; /* 1-based slot index per node (0 = unallocated). */
    size_t nnode_fact_slots;
    size_t node_facts_cap;
    MsfSemaFacts *node_facts;
    MsfSemaFacts *node_known;
    uint8_t *holds;
    VEC_(ScopeKept) scope_kept;
    VEC_(TypeKept) type_kept;
    VEC_(UnnamedParam) unnamed_params;
    VEC_(UnnamedParam) opaque_params;
    VEC_(bool) inherit_qualified;
    VEC_(uint32_t) inherit_node;
    VEC_(SameKept) same_kept;
    VEC_(uint32_t) local_type_ids;
    uint32_t local_types;
    size_t assoc_defaults_cap;
    const struct Chains *summary_params;

    /* Sealed module universe and cross-file lookup caches (bind/lookup.c, bind/identity.c). */
    const MsfModule **universe;
    size_t nuniverse;
    MsfModule *alone;
    uint32_t own_types;
    uint32_t nown_types;
    uint32_t own_members;
    uint32_t nown_members;
    int32_t *own_type_of;
    bool *body_type;
    uint32_t *own_decl;
    FileTypes file_types;
    FileDecls file_decls;
    FileEquates file_equates;
    uint32_t *last_ref_at;
    size_t nlast_ref_at;
    size_t nrefs_indexed;
    uint32_t **names_in;
    size_t nnames;
    uint8_t *nested_cand;
    uint8_t *own_hides;
    size_t nown_hides;
    uint32_t *type_base;
    uint32_t *seen;
    uint32_t *alias_base;
    uint32_t generation;
    QueuedType *queue;
    MsfNames type_names;
    VEC_(TypesOfName) types_of_name;
    VEC_(QueuedType) type_hits;
    VEC_(DeclaredOf) declared_of;
    VEC_(uint32_t) declared_names;
    uint32_t *alias_collected;
    uint32_t collect_generation;
    PairMemo associated_memo;
    PairMemo reaches_memo;
    PairMemo reaches_list_memo;
    PairMemo own_members_memo;
    VEC_(OwnMembers) own_members_found;
    PairMemo places_kept;
    PairMemo attr_facts_memo;
    VEC_(PlaceFrom) place_from;

    /* Expression typing, solver memos, cycle detection, and requirement index (types/, solve/). */
    VEC_(uint32_t) chains;
    VEC_(uint32_t) operators;
    size_t nbase_refs;
    TyMemo *decl_memo;
    uint64_t tyargs_pin;
    uint32_t cuts;
    VEC_(uint32_t) typing;
    uint8_t *circular;
    bool discarding;
    bool expecting;
    uint8_t inferring;
    uint8_t attr_depth;
    uint32_t *reqs;
    uint32_t nreqs;
    Chains reqs_by_scope;
    bool reqs_found;
    GenericEnvCache generic_envs;

    /* Active check indices, solver-committed call/closure records, and decisions (solve/, facts/). */
    const RefIndex *ix;
    const Chains *decl_chains;
    ClosurePlace *closure_places;
    SolvedCall *solved_calls;
    uint32_t nsolved_calls;
    SolvedCallArg *solved_call_args;
    uint32_t nsolved_call_args;
    Chains calls_by_node;
    VEC_(MsfSemaConformance) conformances;
    VEC_(MsfSemaWitness) witnesses;
    VEC_(MsfSemaAssocBinding) bindings;
    VEC_(MsfSemaCapture) captures;

    /* Per-file interned spelling vocabulary cache (allocated to rules->nvocab in init_tree_nodes). */
    uint32_t *vocab_names;
    uint32_t *vocab_missing_at;
    uint32_t *leaf_at_token;
    uint32_t leaf_at_token_count;
    void *writes_cache;
    size_t nwrites_cache;
    const void *writes_cache_ix;
    bool writes_cached;
    uint8_t *claims_cache;
    size_t claims_cache_nrefs;
} Bind;


/* ============================================================
 * SEALED MODULE REPRESENTATION (module/)
 * ============================================================ */

typedef struct {
    uint32_t name;
    uint32_t place;
    uint32_t sig;
    uint32_t nsig;
    uint32_t owner; /* owning ModuleType index; UINT32_MAX = top-level */
    uint32_t said;  /* MsfDecl.said in module's name table (+ 1; 0 = none) */
    uint32_t aliased;
    uint32_t written_ty; /* 1-based index into MsfModule.tyargs; 0 = none */
    uint32_t equates;
    uint32_t nequates;
    uint32_t version; /* MsfDecl.version in module's name table (+ 1; 0 = none) */
    uint32_t avail_version; /* 1-based index into MsfModule.versions; 0 = none */
    uint32_t attrs;
    uint32_t nattrs;
    uint32_t params;
    uint32_t nparams;
    uint32_t conditions;
    uint32_t nconditions;
    uint32_t rule; /* 1-based `twins` rule index; 0 = none */
    uint32_t attributes_ty; /* 1-based index into MsfModule.tyargs; 0 = none */
    uint32_t wrapped_ty; /* 1-based index into MsfModule.tyargs; 0 = none */
    int16_t node_kind;
    int8_t level;
    int8_t level_last;
    bool overloads : 1;
    bool twin : 1;
    bool outside : 1;
    bool level_known : 1;
    bool parameter : 1;
    bool generic : 1;
    MsfSemaTy type;
    MsfSemaFacts facts;
} ModuleDecl;
_Static_assert(sizeof(ModuleDecl) <= 160, "ModuleDecl stays compact");

typedef VEC_(ModuleDecl) ModuleDecls;

typedef struct {
    uint32_t name;
    uint32_t file;
    bool extends;
    uint32_t members;
    uint32_t nmembers;
    uint32_t ngenerics;
    uint32_t inherits;
    uint32_t ninherits;
    uint16_t required_first;
    uint16_t nrequired;
    uint32_t params;
    uint32_t nparams;
    uint32_t conditions;
    uint32_t nconditions;
    uint32_t member_conditions;
    uint32_t nmember_conditions;
    uint32_t kind;
    uint32_t equates;
    uint32_t nequates;
    bool final;
    bool is_protocol;
    bool nested;
    bool overloads;
    MsfSemaFacts facts;
    uint32_t implied;
    uint32_t attrs;
    uint32_t nattrs;
    int16_t node_kind;
    uint8_t decl_where;
    uint32_t decl;
} ModuleType;

struct MsfModule {
    char *name;
    bool foreign;
    bool source;
    uint32_t name_file;
    VEC_(const MsfModule *) exports;
    MsfNames names;
    VEC_(MsfSemaPlace) places;
    ModuleDecls top;
    ModuleDecls members;
    VEC_(ModuleType) types;
    VEC_(uint32_t) inherits;
    VEC_(MsfSemaCondition) conditions;
    VEC_(MsfSemaTypeAlias) aliases;
    VEC_(uint32_t) params;
    VEC_(MsfSemaTy) tyargs;
    VEC_(MsfSemaParam) sigs;
    VEC_(MsfSemaEquate) equates;
    VEC_(MsfModuleImport) imports;
    VEC_(MsfSemaVersion) versions;
    bool out_of_memory;

    /* Built once by msf_module_seal (module/index.c). */
    bool sealed;
    Chains top_by_name;
    Chains types_by_name;
    Chains members_by_type;
    Chains aliases_by_name;
    Chains members_by_name;
    Chains nested_by_last;
    Chains aliases_by_type;
};

static inline MsfSemaTy module_decl_ty_slot(const MsfModule *module, uint32_t slot) {
    if (slot == 0) {
        return (MsfSemaTy) {
            .kind = MSF_SEMA_TY_NONE,
            .name = MSF_SEMA_NO_NAME,
            .bound = MSF_SEMA_NO_NAME
        };
    }
    return module->tyargs.v[slot - 1];
}

static inline MsfSemaTy module_decl_written(const MsfModule *module, const ModuleDecl *decl) {
    return module_decl_ty_slot(module, decl->written_ty);
}

static inline MsfSemaTy module_decl_attributes(const MsfModule *module, const ModuleDecl *decl) {
    return module_decl_ty_slot(module, decl->attributes_ty);
}

static inline MsfSemaTy module_decl_wrapped(const MsfModule *module, const ModuleDecl *decl) {
    return module_decl_ty_slot(module, decl->wrapped_ty);
}

static inline MsfSemaVersion module_decl_avail_version(
    const MsfModule *module,
    const ModuleDecl *decl
) {
    if (decl->avail_version == 0) {
        return (MsfSemaVersion) { .platform = MSF_SEMA_NO_NAME };
    }
    return module->versions.v[decl->avail_version - 1];
}


/* ============================================================
 * CALL ARGUMENTS AND SMALL TYPE SETS (calls.c, types/)
 * ============================================================ */

#define TYS 4
typedef struct {
    MsfSemaTy v[TYS];
    uint32_t n;
    bool more; /* true when candidate count exceeded TYS */
} Tys;

typedef struct {
    uint32_t label;
    uint32_t at;
    uint32_t value_at;
    bool trailing;
    uint32_t node;
} CallArg;

DEFINE_INLINE_BUF(CallArgBuf, call_arg_buf, CallArg, CALL_ARGS_INLINE, 32)

typedef struct {
    CallArgBuf items;
    bool unsure;   /* recovered syntax child or out-of-memory */
    bool trailing; /* call includes trailing closures */
    bool forward;  /* trailing closures match via SE-0286 forward scan */
    uint32_t open;
    uint32_t close;
    const MsfSemaCall *rule; /* NULL when trailing closures appear without parentheses */
} CallArgs;

static inline uint32_t call_args_count(const CallArgs *args) {
    return args->items.count;
}

static inline CallArg *call_args_data(CallArgs *args) {
    return call_arg_buf_data(&args->items);
}

static inline const CallArg *call_args_cdata(const CallArgs *args) {
    return call_arg_buf_cdata(&args->items);
}

static inline void call_args_free(CallArgs *args) {
    call_arg_buf_free(&args->items);
}

enum {
    TAKES,
    LABELS_DIFFER,
    MISSING_ONE,
    EXTRA_ONE,
    OUT_OF_ORDER,
    TAKES_NOTHING,
    RELABELED
};

typedef struct {
    int why;
    uint32_t at;
    uint32_t other;
} Takes;


/* ============================================================
 * SHARED INLINE HELPERS (TREE, SPELLINGS, AND STRUCTURAL TYPES)
 * ============================================================ */

static inline const MsfParserNode *node(const Bind *bind, uint32_t node_id) {
    return &bind->tree->nodes[node_id];
}

static inline uint32_t kid(const Bind *bind, const MsfParserNode *parent_node, uint32_t index) {
    return bind->tree->kids[parent_node->kids + index];
}

static inline uint32_t kid_in(const Bind *bind, const MsfParserNode *parent_node, uint16_t field) {
    return (uint32_t)msf_parser_field(bind->tree, (uint32_t)(parent_node - bind->tree->nodes), field);
}

static inline bool has_kid_of_kind(const Bind *bind, const MsfParserNode *parent_node, int32_t kind) {
    for (uint32_t i = 0; i < parent_node->nkids; i++) {
        if (node(bind, kid(bind, parent_node, i))->kind == kind) {
            return true;
        }
    }
    return false;
}

static inline bool word_leaf(const Bind *bind, uint32_t node_id) {
    const MsfParserNode *leaf = node(bind, node_id);
    return leaf->kind == MSF_PARSER_LEAF && leaf->word;
}

/* Records an unresolved/unknown site in MsfSemaResult.unknowns. */
static inline void note_unknown(MsfSemaResult *out, uint8_t why, uint32_t token, uint32_t name) {
    MsfSemaUnknown item = { why, token, name };
    PUSH(out, out->unknowns, out->nunknowns, out->unknowns_cap, item);
}

/* Maps an AST node id to its first source token index, or MSF_SEMA_NO_TOKEN if none. */
static inline uint32_t node_first_token(const Bind *bind, uint32_t node_id) {
    if (!bind || !bind->tree || node_id >= bind->tree->nnodes) {
        return MSF_SEMA_NO_TOKEN;
    }
    uint32_t tok = bind->tree->nodes[node_id].first;
    return tok < bind->tree->ntokens ? tok : MSF_SEMA_NO_TOKEN;
}

/* True when `id` belongs to a compiled-out conditional branch (`#if false`, etc.). */
static inline bool node_is_dropped(const Bind *bind, uint32_t id) {
    return id < bind->tree->nnodes && (bind->marks[id] & DROPPED) != 0;
}

/* Records an engine depth/budget limit hit at `token` at most once per token. */
static inline void note_limit(Bind *bind, uint32_t token) {
    for (size_t i = 0; i < bind->out->nunknowns; i++) {
        if (bind->out->unknowns[i].why == MSF_SEMA_UNKNOWN_LIMIT &&
            bind->out->unknowns[i].token == token) {
            return;
        }
    }
    note_unknown(bind->out, MSF_SEMA_UNKNOWN_LIMIT, token, MSF_SEMA_NO_NAME);
}

/* Records an engine depth/budget limit hit at AST `node_id` (converted to its first token). */
static inline void note_limit_at_node(Bind *bind, uint32_t node_id) {
    note_limit(bind, node_first_token(bind, node_id));
}

/* Depth-bounded iterative AST traversal frame (stack size tracks tree depth, not fan-out). */
typedef struct {
    uint32_t node;
    uint32_t next_child;
    bool flag;
} SemaWalkFrame;

typedef struct {
    const uint8_t *text;
    uint32_t len;
} TextSlice;

/*
 * Table-anchored name reference: either `(names, id)` or static `(NULL, raw, len)`.
 * Immune to `bind->names` text-buffer reallocation while interning new names.
 */
typedef struct {
    const MsfNames *names;
    union {
        uint32_t id;
        const uint8_t *raw;
    } u;
    uint32_t len;
} SemaNameRef;

static inline SemaNameRef name_ref_id(const MsfNames *names, uint32_t id) {
    SemaNameRef ref = { .names = names, .len = 0 };
    ref.u.id = id;
    return ref;
}

static inline SemaNameRef name_ref_raw(const uint8_t *text, uint32_t len) {
    SemaNameRef ref = { .names = NULL, .len = len };
    ref.u.raw = text;
    return ref;
}

static inline SemaNameRef name_ref_spelling(
    const MsfSemaTables *rules,
    MsfSemaList list,
    uint32_t index
) {
    const uint32_t *spelling = &rules->spellings[2 * (list.at + index)];
    return name_ref_raw((const uint8_t *)rules->text + spelling[0], spelling[1]);
}

static inline bool same_slice(TextSlice left, TextSlice right) {
    return left.text != NULL &&
           right.text != NULL &&
           same_bytes(left.text, left.len, right.text, right.len);
}

static inline bool spelled_bytes(
    const MsfSemaTables *rules,
    const uint8_t *text,
    uint32_t len,
    MsfSemaList list
) {
    for (uint32_t i = 0; i < list.n; i++) {
        const uint32_t *spelling = &rules->spellings[2 * (list.at + i)];
        if (same_bytes(text, len, rules->text + spelling[0], spelling[1])) {
            return true;
        }
    }
    return false;
}

static inline bool slice_in_list(const MsfSemaTables *rules, MsfSemaList list, TextSlice slice) {
    return slice.text != NULL && spelled_bytes(rules, slice.text, slice.len, list);
}

/* Matches `(text, len)` against `list`, treating a trailing `*` (`"_*"`) as a prefix pattern. */
static inline bool text_spelled_in(
    const Bind *bind,
    MsfSemaList list,
    const uint8_t *text,
    uint32_t len
) {
    for (uint32_t i = 0; i < list.n; i++) {
        const uint32_t *spelling = &bind->rules->spellings[2 * (list.at + i)];
        const char *spelled = bind->rules->text + spelling[0];
        bool matches = spelling[1] != 0 && spelled[spelling[1] - 1] == '*'
            ? len >= spelling[1] - 1 && memcmp(spelled, text, spelling[1] - 1) == 0
            : same_bytes(spelled, spelling[1], text, len);
        if (matches) {
            return true;
        }
    }
    return false;
}

static inline bool vocab_equals_name(const Bind *bind, uint16_t vocab_id, uint32_t name) {
    if (vocab_id == MSF_SEMA_VOCAB_NONE ||
        name == MSF_SEMA_NO_NAME ||
        bind->vocab_names == NULL ||
        vocab_id >= bind->rules->nvocab) {
        return false;
    }
    uint32_t cached = bind->vocab_names[vocab_id];
    if (cached != 0) {
        return cached - 1 == name;
    }
    if (name < bind->vocab_missing_at[vocab_id]) {
        return false;
    }

    const uint32_t *entry = &bind->rules->vocab_text[2 * (uint32_t)vocab_id];
    uint32_t found = msf_names_find(
        bind->names,
        (const uint8_t *)bind->rules->text + entry[0],
        entry[1]
    );
    Bind *mutable_bind = (Bind *)bind;
    if (found != UINT32_MAX) {
        mutable_bind->vocab_names[vocab_id] = found + 1;
        return found == name;
    }
    mutable_bind->vocab_missing_at[vocab_id] = (uint32_t)bind->names->count;
    return false;
}

static inline bool vocab_slot_equals_name(const Bind *bind, uint32_t slot, uint32_t name) {
    if (name == MSF_SEMA_NO_NAME) {
        return false;
    }
    if (slot < bind->rules->nspelling_vocab) {
        return vocab_equals_name(bind, bind->rules->spelling_vocab[slot], name);
    }
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    const uint32_t *spelling = &bind->rules->spellings[2 * slot];
    return text != NULL && same_bytes(text, len, bind->rules->text + spelling[0], spelling[1]);
}

/* Matches an interned name in `bind->names` against `list` (with trailing `*` prefix support). */
static inline bool spelled_in(const Bind *bind, MsfSemaList list, uint32_t name) {
    if (list.n == 0 || name == MSF_SEMA_NO_NAME) {
        return false;
    }

    if (list.at + list.n <= bind->rules->nspelling_vocab &&
        list.at + list.n <= bind->rules->nspelling_prefix) {
        const uint8_t *text = NULL;
        uint32_t len = 0;

        for (uint32_t i = 0; i < list.n; i++) {
            uint32_t slot = list.at + i;
            if (!bind->rules->spelling_prefix[slot]) {
                if (vocab_slot_equals_name(bind, slot, name)) {
                    return true;
                }
            } else {
                if (text == NULL) {
                    text = msf_names_text(bind->names, name, &len);
                    if (text == NULL) {
                        return false;
                    }
                }
                const uint32_t *spelling = &bind->rules->spellings[2 * slot];
                if (len >= spelling[1] - 1 &&
                    memcmp(bind->rules->text + spelling[0], text, spelling[1] - 1) == 0) {
                    return true;
                }
            }
        }
        return false;
    }

    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    return text != NULL && text_spelled_in(bind, list, text, len);
}

static inline bool spelled_as(const Bind *bind, const MsfLexerToken *token, MsfSemaList list) {
    return spelled_bytes(bind->rules, bind->src + token->pos, token->len, list);
}

static inline bool spelled_name(const Bind *bind, uint32_t name, MsfSemaList list) {
    if (list.n == 0 || name == MSF_SEMA_NO_NAME) {
        return false;
    }
    if (list.at + list.n <= bind->rules->nspelling_vocab) {
        for (uint32_t i = 0; i < list.n; i++) {
            if (vocab_slot_equals_name(bind, list.at + i, name)) {
                return true;
            }
        }
        return false;
    }

    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    return spelled_bytes(bind->rules, text, len, list);
}

static inline bool token_is_protocol_metatype(const Bind *bind, const MsfLexerToken *token) {
    if (bind->rules->metatype_words.n < 2) {
        return false;
    }
    const uint32_t *spelling = &bind->rules->spellings[2 * (bind->rules->metatype_words.at + 1)];
    return same_bytes(
        bind->src + token->pos,
        token->len,
        bind->rules->text + spelling[0],
        spelling[1]
    );
}

/* Finds the already-interned prefix before the last `.` in `name` (UINT32_MAX if absent). */
static inline uint32_t find_dotted_outer(const Bind *bind, uint32_t name) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    uint32_t dot = len;
    while (text != NULL && dot > 0 && text[dot - 1] != '.') {
        dot--;
    }
    return text != NULL && dot > 1 ? msf_names_find(bind->names, text, dot - 1) : UINT32_MAX;
}

/* Splits `Outer.Inner` at its last `.` and interns both halves into `bind->names`. */
static inline bool split_dotted_name(
    Bind *bind,
    uint32_t name,
    uint32_t *outer_out,
    uint32_t *inner_out
) {
    uint32_t len = 0;
    const uint8_t *text = msf_names_text(bind->names, name, &len);
    uint32_t dot = len;
    while (text != NULL && dot > 0 && text[dot - 1] != '.') {
        dot--;
    }

    uint8_t copy[512];
    if (text == NULL || dot <= 1 || dot >= len || len > sizeof copy) {
        return false;
    }
    memcpy(copy, text, len);

    uint32_t outer = msf_names_add(bind->names, copy, dot - 1);
    uint32_t inner = msf_names_add(bind->names, copy + dot, len - dot);
    if (outer == UINT32_MAX || inner == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return false;
    }

    *outer_out = outer;
    *inner_out = inner;
    return true;
}

/* Returns the token of a non-word leaf when its lexer token kind equals `kind` (-1 = none). */
static inline const MsfLexerToken *leaf_token_of_kind(
    const Bind *bind,
    uint32_t node_id,
    int32_t kind
) {
    const MsfParserNode *leaf = node(bind, node_id);
    if (leaf->kind != MSF_PARSER_LEAF || leaf->word || kind < 0) {
        return NULL;
    }
    const MsfLexerToken *token = &bind->tokens[leaf->first];
    return token->kind == (uint16_t)kind ? token : NULL;
}

static inline bool is_name(const Bind *bind, uint32_t node_id) {
    const MsfLexerToken *token = leaf_token_of_kind(bind, node_id, bind->rules->names_kind);
    return token != NULL && !spelled_as(bind, token, bind->rules->names_except);
}

/* Parses a numbered implicit parameter spelling (`$0`, `$1`, ...) into `*index`. */
static inline bool numbered_index(
    const Bind *bind,
    const MsfSemaImplicit *rule,
    const uint8_t *text,
    uint32_t len,
    uint32_t *index
) {
    if (rule == NULL ||
        len <= rule->ntext ||
        memcmp(text, bind->rules->text + rule->text, rule->ntext) != 0) {
        return false;
    }

    uint32_t value = 0;
    for (uint32_t pos = rule->ntext; pos < len; pos++) {
        if (text[pos] < '0' || text[pos] > '9') {
            return false;
        }
        value = value <= (UINT32_MAX - 9) / 10
            ? value * 10 + (uint32_t)(text[pos] - '0')
            : UINT32_MAX;
    }

    *index = value;
    return true;
}

static inline bool is_operator(const Bind *bind, uint32_t node_id) {
    return leaf_token_of_kind(bind, node_id, bind->rules->operators_kind) != NULL;
}

static inline uint32_t operator_kid(const Bind *bind, const MsfParserNode *parent_node) {
    for (uint32_t i = 0; i < parent_node->nkids; i++) {
        uint32_t child_id = kid(bind, parent_node, i);
        if (is_operator(bind, child_id)) {
            return child_id;
        }
    }
    return UINT32_MAX;
}

static inline uint32_t thrown_kid(const Bind *bind, const MsfParserNode *parent_node) {
    if (bind->rules->typedthrow.diag < 0) {
        return UINT32_MAX;
    }
    return kid_in(bind, parent_node, bind->rules->typedthrow.field);
}

static inline bool selects(const Bind *bind, MsfSemaList list, int32_t id) {
    if (list.n == 0 || id < 0) {
        return false;
    }

    const MsfSemaTables *rules = bind->rules;
    if (list.at < rules->nselector_bit_row) {
        uint16_t row = rules->selector_bit_row[list.at];
        if (row != UINT16_MAX) {
            size_t base = (size_t)MSF_SEMA_SEL_WORDS * row;
            if (base + MSF_SEMA_SEL_WORDS <= rules->nselector_bits) {
                uint32_t bit = (uint32_t)id;
                return bit < MSF_SEMA_SEL_WORDS * 64 &&
                       ((rules->selector_bits[base + bit / 64] >> (bit % 64)) & 1) != 0;
            }
        }
    }

    for (uint32_t i = 0; i < list.n; i++) {
        if ((int32_t)rules->selectors[list.at + i].id == id) {
            return true;
        }
    }
    return false;
}

static inline void said_why(const Bind *bind, uint32_t where, uint32_t nwhere) {
    if (nwhere != 0 && getenv("MSF_WHY") != NULL) {
        fprintf(stderr, "why: %.*s\n", (int)nwhere, bind->rules->text + where);
    }
}

static inline void when_fired(const Bind *bind, const MsfSemaWhen *when_rule) {
    said_why(bind, when_rule->where, when_rule->nwhere);
}

static inline bool node_has_kind_flag(const Bind *bind, int32_t kind, uint32_t mask) {
    return msf_sema_node_has(
        bind->rules->node_kind_flags,
        bind->rules->nnode_kind_flags,
        kind,
        mask
    );
}

static inline const MsfSemaStep *step_rule(const Bind *bind, int32_t kind) {
    int32_t rule = msf_sema_chain_first(&bind->rules->by_step, kind);
    return rule < 0 ? NULL : &bind->rules->steps[rule];
}

static inline const MsfSemaSignature *signature_rule_of(const Bind *bind, int32_t kind) {
    int32_t rule = msf_sema_chain_first(&bind->rules->by_signature, kind);
    return rule < 0 ? NULL : &bind->rules->signatures[rule];
}

static inline bool is_chain_or_apply(const Bind *bind, int32_t kind) {
    return node_has_kind_flag(
        bind,
        kind,
        MSF_SEMA_NK_CHAIN | MSF_SEMA_NK_APPLY | MSF_SEMA_NK_CONTEXTUAL
    );
}

static inline bool is_closure_kind(const Bind *bind, int32_t kind) {
    return node_has_kind_flag(bind, kind, MSF_SEMA_NK_CLOSURE);
}

static inline uint64_t chain_key(uint32_t owner, uint32_t name) {
    return ((uint64_t)owner << 32) | name;
}

static inline const ModuleDecl *module_decl_at(
    const MsfModule *module,
    uint32_t from,
    uint32_t index
) {
    return from == FROM_MEMBER ? &module->members.v[index] : &module->top.v[index];
}

/* Compares the non-recursive head fields of two structural `MsfSemaTy` values. */
static inline bool ty_same_head(MsfSemaTy one, MsfSemaTy other) {
    return one.kind == other.kind &&
           one.nargs == other.nargs &&
           one.name == other.name &&
           one.effects == other.effects &&
           (one.kind != MSF_SEMA_TY_METATYPE || one.metatype_kind == other.metatype_kind) &&
           (one.kind != MSF_SEMA_TY_OPTIONAL || one.iuo == other.iuo) &&
           (one.kind != MSF_SEMA_TY_FUNCTION ||
            (one.thrown == other.thrown &&
             one.convention == other.convention &&
             one.non_escaping == other.non_escaping));
}

static inline MsfSemaTy ty_plain(uint8_t kind, uint32_t name) {
    MsfSemaTy type = {
        .kind = kind,
        .name = name,
        .bound = MSF_SEMA_NO_NAME
    };
    if (kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
        type.assoc_protocol = MSF_SEMA_NO_NAME;
    }
    return type;
}

static inline MsfSemaTy ty_none(void) {
    return ty_plain(MSF_SEMA_TY_NONE, MSF_SEMA_NO_NAME);
}

static inline MsfSemaTy ty_nominal(uint32_t name) {
    return ty_plain(MSF_SEMA_TY_NOMINAL, name);
}

static inline MsfSemaTy ty_generic_param(uint32_t name, uint32_t bound) {
    MsfSemaTy type = ty_plain(MSF_SEMA_TY_GENERIC_PARAM, name);
    type.bound = bound;
    return type;
}

static inline MsfSemaTy ty_protocol_self(uint32_t self_id, uint32_t proto_bound) {
    MsfSemaTy type = ty_generic_param(self_id, proto_bound);
    type.protocol_self = true;
    return type;
}

static inline MsfSemaTy ty_dynamic_self(uint32_t self_id, uint32_t class_bound) {
    MsfSemaTy type = ty_plain(MSF_SEMA_TY_DYNAMIC_SELF, self_id);
    type.bound = class_bound;
    return type;
}

static inline bool ty_is_resolved(MsfSemaTy type) {
    return type.kind != MSF_SEMA_TY_NONE &&
           type.kind != MSF_SEMA_TY_UNRESOLVED_REF &&
           type.kind != MSF_SEMA_TY_UNRESOLVED_CALL;
}

static inline bool ty_is_parameter_like(MsfSemaTy type) {
    return type.kind == MSF_SEMA_TY_GENERIC_PARAM ||
           type.kind == MSF_SEMA_TY_DEPENDENT_MEMBER ||
           type.kind == MSF_SEMA_TY_DYNAMIC_SELF;
}

/*
 * Rewind mark for transient structural types appended to `out->tyargs` during speculative
 * trials and ranking. Any code storing an `MsfSemaTy` with `nargs > 0` into a structure that
 * outlives the current scope calls `tyargs_pin(bind)` so enclosing marks do not reclaim it.
 */
typedef struct {
    size_t ntyargs;
    uint64_t pin;
} TyargsMark;

static inline void tyargs_pin(Bind *bind) {
    bind->tyargs_pin++;
}

static inline TyargsMark tyargs_mark(const Bind *bind) {
    return (TyargsMark){ bind->out->ntyargs, bind->tyargs_pin };
}

static inline void tyargs_rewind(Bind *bind, TyargsMark mark) {
    if (bind->tyargs_pin == mark.pin) {
        bind->out->ntyargs = mark.ntyargs;
    }
}


#pragma GCC visibility push(hidden)

/* ============================================================
 * PASS-1 TREE WALK AND SIGNATURES (bind/walk.c)
 * ============================================================ */

bool walk_tree(Bind *bind);
bool read_signatures(Bind *bind);
bool add_twins(Bind *bind);
bool check_same_rules(Bind *bind);

bool name_of(Bind *bind, uint32_t node_id, uint32_t *name);
uint32_t rules_name(Bind *bind, uint32_t offset, uint32_t length);
uint32_t optional_type_name(Bind *bind);
bool name_leaf(Bind *bind, uint32_t node_id, uint32_t *name);
uint32_t name_leaves(const Bind *bind, uint32_t node_id, uint32_t *leaves, uint32_t room);
uint32_t qualified_name(Bind *bind, uint32_t node_id);
uint32_t written_type_of(
    Bind *bind,
    const MsfSemaSignature *rule,
    const MsfParserNode *param
);
bool add_decl(Bind *bind, MsfDecl decl);
bool add_ref(MsfSemaResult *out, MsfSemaRef ref);
int by_token(const void *left, const void *right);

static inline uint32_t vocab_name(Bind *bind, uint16_t vocab_id) {
    if (vocab_id == MSF_SEMA_VOCAB_NONE ||
        bind->vocab_names == NULL ||
        vocab_id >= bind->rules->nvocab) {
        return MSF_SEMA_NO_NAME;
    }
    if (bind->vocab_names[vocab_id] != 0) {
        return bind->vocab_names[vocab_id] - 1;
    }
    const uint32_t *entry = &bind->rules->vocab_text[2 * (uint32_t)vocab_id];
    uint32_t interned = rules_name(bind, entry[0], entry[1]);
    if (interned != UINT32_MAX) {
        bind->vocab_names[vocab_id] = interned + 1;
    }
    return interned;
}

static inline uint32_t spelling_name(Bind *bind, MsfSemaList list, uint32_t index) {
    uint32_t slot = list.at + index;
    if (slot < bind->rules->nspelling_vocab) {
        return vocab_name(bind, bind->rules->spelling_vocab[slot]);
    }

    const uint32_t *spelling = &bind->rules->spellings[2 * slot];
    return rules_name(bind, spelling[0], spelling[1]);
}

static inline bool name_is_protocol_kind(const Bind *bind, uint32_t kind_name) {
    return vocab_equals_name(bind, bind->rules->vocab_protocol_kind, kind_name);
}

static inline bool names_is_protocol_kind(
    const MsfSemaTables *rules,
    const MsfNames *names,
    uint32_t kind_name
) {
    if (kind_name == MSF_SEMA_NO_NAME || rules->requirements.nkind == 0) {
        return false;
    }
    uint32_t length = 0;
    const uint8_t *text = msf_names_text(names, kind_name, &length);
    return text != NULL &&
           same_bytes(text, length, rules->text + rules->requirements.kind, rules->requirements.nkind);
}

static inline uint32_t literal_type_name(Bind *bind, const MsfSemaLiteral *rule) {
    return vocab_name(bind, bind->rules->literal_text_vocab[rule - bind->rules->literals]);
}

static inline uint32_t implicit_rule_name(Bind *bind, const MsfSemaImplicit *rule) {
    return vocab_name(bind, bind->rules->implicit_text_vocab[rule - bind->rules->implicits]);
}

static inline uint32_t converts_as_name(Bind *bind, const MsfSemaConverts *rule) {
    return vocab_name(bind, bind->rules->converts_as_vocab[rule - bind->rules->converts]);
}

static inline uint32_t converts_but_name(Bind *bind, const MsfSemaConverts *rule) {
    return vocab_name(bind, bind->rules->converts_but_vocab[rule - bind->rules->converts]);
}

static inline uint32_t converts_coerce_name(Bind *bind, const MsfSemaConverts *rule) {
    return vocab_name(bind, bind->rules->converts_coerce_vocab[rule - bind->rules->converts]);
}

static inline uint32_t converts_keys_name(Bind *bind, const MsfSemaConverts *rule) {
    return vocab_name(bind, bind->rules->converts_keys_vocab[rule - bind->rules->converts]);
}

static inline uint32_t expects_match_name(Bind *bind, const MsfSemaExpects *rule) {
    return vocab_name(bind, bind->rules->expects_match_vocab[rule - bind->rules->expects]);
}

static inline uint32_t expects_fallback_name(Bind *bind, const MsfSemaExpects *rule) {
    return vocab_name(bind, bind->rules->expects_fallback_vocab[rule - bind->rules->expects]);
}

static inline uint32_t typed_element_name(Bind *bind, const MsfSemaTyped *rule) {
    return vocab_name(bind, bind->rules->typed_element_vocab[rule - bind->rules->typeds]);
}


/* ============================================================
 * MODULE UNIVERSE AND NAME LOOKUP (bind/lookup.c)
 * ============================================================ */

int32_t chain(const Chains *chains, uint64_t key);
bool chains_init(Chains *chains, size_t nkeys, size_t nitems);
void chains_free(Chains *chains);
void chains_push(Chains *chains, uint64_t key, int32_t item);

bool chain_decls(MsfSemaResult *out, Chains *chains);
bool universe_init(Bind *bind);
void universe_free(Bind *bind);

const FileTypes *file_types(Bind *bind);
const FileDecls *file_decls(Bind *bind);
const FileEquates *file_equates(Bind *bind);

bool add_outside(MsfSemaResult *out, MsfSemaRef *ref);
int32_t ref_search(
    const MsfSemaRef *refs,
    size_t count,
    const uint32_t *by_token_order,
    uint32_t token
);
bool look_in(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t scope,
    MsfSemaRef *ref,
    bool *overloads
);
uint32_t in_module(Bind *bind, size_t module_index, uint32_t name);
bool nested_candidate(Bind *bind, uint32_t name);
int32_t chain_in_module(
    Bind *bind,
    size_t module_index,
    const Chains *by_name,
    uint32_t name
);
bool add_place(
    Bind *bind,
    size_t module_index,
    uint32_t from,
    uint32_t index,
    MsfSemaRef *ref
);
bool look_in_tops(Bind *bind, size_t module_index, MsfSemaRef *ref, bool *overloads);
bool look_in_module_tops(Bind *bind, size_t module_index, MsfSemaRef *ref);
bool look_in_types(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t type_name,
    MsfSemaRef *ref,
    bool *open,
    bool *known
);
bool same_target(const MsfSemaResult *out, uint32_t target, uint32_t other);
void drop_repeats(MsfSemaResult *out, MsfSemaRef *ref, uint32_t before);
bool look_up_ref(Bind *bind, const Chains *decl_chains, MsfSemaRef *ref);

typedef struct {
    uint32_t module;
    uint32_t index; /* universe[module]->members.v[index] */
} Witness;

uint32_t witnesses_of(
    Bind *bind,
    uint32_t type_name,
    uint32_t name,
    Witness *found,
    uint32_t room,
    bool *open
);
bool named_kind_is(
    Bind *bind,
    const uint8_t *text,
    uint32_t length,
    const char *kind,
    uint32_t kind_length
);
bool requirement_self(const Bind *bind, const uint8_t *text, uint32_t length);
bool type_reaches(Bind *bind, uint32_t name, MsfSemaList names, bool *open);
bool type_reaches_name(Bind *bind, uint32_t name, uint32_t target_name, bool *open);
bool has_under(const Bind *bind, uint32_t node_id, int32_t has_kind, int32_t kid_kind);
bool type_conforms_name(Bind *bind, uint32_t name, uint32_t protocol);
MsfSemaWitness requirement_witness(
    Bind *bind,
    uint32_t type_name,
    uint32_t module_index,
    uint32_t index
);
MsfDeclId member_handle(const Bind *bind, uint32_t module_index, uint32_t index);
uint32_t aliased_type_name(Bind *bind, uint32_t name);
uint32_t types_seen(
    Bind *bind,
    const uint8_t *text,
    uint32_t length,
    QueuedType *hits,
    uint32_t room
);
TypesOfName types_named(
    Bind *bind,
    const uint8_t *text,
    uint32_t length
);
bool owner_kind(Bind *bind, uint32_t target, uint32_t *kind);
bool kind_of_type(Bind *bind, uint32_t name, uint32_t *kind, bool *is_final);
bool nested_last(Bind *bind, uint32_t name);
uint32_t nested_one(Bind *bind, uint32_t name);
uint32_t sc_aliased(const MsfSemaResult *bound, uint32_t decl);
MsfSemaTy sc_alias_written(const MsfSemaResult *bound, uint32_t decl);

static inline const MsfSemaTypeAlias *file_decl_alias(
    const MsfSemaResult *result,
    uint32_t decl_index,
    bool require_single
) {
    const MsfDecl *decl = &result->decls[decl_index];
    const MsfSemaTypeAlias *found = NULL;

    for (size_t i = 0; i < result->naliases; i++) {
        const MsfSemaTypeAlias *alias = &result->aliases[i];
        if (alias->token != decl->token || alias->name != decl->name) {
            continue;
        }
        if (!require_single) {
            return alias;
        }
        if (found != NULL) {
            return NULL;
        }
        found = alias;
    }
    return found;
}

static inline int32_t alias_decl_index(
    const MsfSemaResult *result,
    uint32_t token,
    uint32_t name
) {
    for (size_t i = 0; i < result->ndecls; i++) {
        if (result->decls[i].token == token && result->decls[i].name == name) {
            return (int32_t)i;
        }
    }
    return -1;
}

static inline bool universe_has_type_or_alias(Bind *bind, uint32_t name) {
    for (size_t mod_idx = 0; mod_idx < bind->nuniverse; mod_idx++) {
        uint32_t mid = in_module(bind, mod_idx, name);
        if (mid != UINT32_MAX &&
            (chain(&bind->universe[mod_idx]->types_by_name, mid) >= 0 ||
             chain(&bind->universe[mod_idx]->aliases_by_name, mid) >= 0)) {
            return true;
        }
    }
    return false;
}


/* ============================================================
 * MODULE-QUALIFIED TYPE IDENTITIES (bind/identity.c)
 * ============================================================ */

uint32_t local_identity(Bind *bind, uint32_t name, uint32_t token);
bool identity_parts(
    const uint8_t *text,
    uint32_t length,
    const uint8_t **type,
    uint32_t *type_length,
    const uint8_t **module,
    uint32_t *module_length
);
uint32_t identity_name(
    Bind *bind,
    const MsfModule *module,
    const uint8_t *text,
    uint32_t length
);
uint32_t identity_named(
    Bind *bind,
    const uint8_t *module,
    uint32_t module_length,
    const uint8_t *text,
    uint32_t length
);
int32_t universe_named(const Bind *bind, const uint8_t *name, uint32_t length);
void qualify_alike(
    Bind *bind,
    MsfSemaTy one,
    MsfSemaTy other,
    uint32_t *one_spelled,
    uint32_t *other_spelled
);
bool type_text_is(
    const uint8_t *own,
    uint32_t own_length,
    const uint8_t *name,
    uint32_t length
);


/* ============================================================
 * STRUCTURAL TYPES, SUMMARIES, AND RENDERING (types/)
 * ============================================================ */

typedef MsfSemaTy (*TyMapFn)(Bind *bind, MsfSemaTy child, int depth, void *ctx);

enum {
    TY_MAP_DEFAULT         = 0,
    TY_MAP_FAIL_ON_NONE    = 1u << 0,
    TY_MAP_REWRAP_OPT      = 1u << 1,
    TY_MAP_REWRAP_ALWAYS   = 1u << 2,
    TY_MAP_RETURN_ORIG_OOM = 1u << 3
};

MsfSemaTy ty_map_args(
    Bind *bind,
    MsfSemaTy type,
    int depth,
    unsigned opts,
    TyMapFn fn,
    void *ctx
);
bool import_module_conditions(
    Bind *bind,
    const MsfModule *module,
    uint32_t first,
    uint32_t count,
    CondBuf *dst
);
void import_module_equates(
    Bind *bind,
    const MsfModule *module,
    uint32_t owner_idx,
    uint32_t first,
    uint32_t count,
    EquateBuf *dst
);

void summarize(Bind *bind);
bool type_parameters(Bind *bind);
bool type_conditions(Bind *bind);
bool decl_conditions(Bind *bind);
void collect_primary_equates(Bind *bind);
void refresh_extension_params(Bind *bind, const Chains *decl_chains);

MsfSemaTy type_node_ty(Bind *bind, const Chains *decl_chains, uint32_t node_id, int depth);
uint32_t type_start(Bind *bind, uint32_t node_id);
bool has_parameter(const Bind *bind, MsfSemaTy type, int depth);
MsfSemaTy twin_attributes(Bind *bind, uint32_t declaring, int32_t when_kind, uint32_t name);
bool generic_around(const Bind *bind, uint32_t scope);
uint32_t type_node_name(Bind *bind, uint32_t node_id, uint32_t *leaf, bool *qualified);
const MsfSemaTypeOf *type_rule(const Bind *bind, uint32_t node_id);
bool import_ty(Bind *bind, const MsfModule *module, MsfSemaTy *type, int depth);

uint32_t params_of(Bind *bind, uint32_t name, U32Buf *params);
uint32_t primary_params_of(Bind *bind, uint32_t name, U32Buf *params);
uint32_t context_params_of(Bind *bind, uint32_t name, uint32_t nargs, U32Buf *params);
uint32_t outer_args_of(Bind *bind, uint32_t name, uint32_t nargs);
uint32_t outer_and_own_params(Bind *bind, uint32_t name, U32Buf *params, uint32_t *outer);
uint32_t enclosing_outer_generic_params(
    Bind *bind,
    uint32_t type_name,
    uint32_t own_arg_count,
    uint32_t site_node,
    U32Buf *out_params,
    uint32_t *out_outer_count
);
uint32_t function_type_node(Bind *bind, uint32_t type_node);
uint32_t expected_type_node(Bind *bind, uint32_t node_id);
MsfSemaTy nested_in_scope(Bind *bind, uint32_t scope, MsfSemaTy type);
MsfSemaTy qualify_owner_nested(
    Bind *bind,
    const MsfModule *module,
    uint32_t owner_idx,
    MsfSemaTy type,
    int depth
);
MsfSemaTy upgrade_protocol_value(Bind *bind, MsfSemaTy type);
MsfSemaTy optional_as_mark(Bind *bind, MsfSemaTy type);
MsfSemaTy decl_ty(Bind *bind, uint32_t decl_index);
MsfSemaTy function_value_ty(Bind *bind, uint32_t decl_index);
bool find_requirements(Bind *bind);

/* Growing or fixed-capacity string builder used for diagnostic type/signature formatting (types/write.c). */
typedef struct {
    char *text;
    size_t length;
    size_t room;
    bool out_of_memory;
    bool fixed;
} Writer;

void write_bytes(Writer *writer, const void *bytes, size_t length);
void write_mark(const MsfSemaTables *rules, Writer *writer, int mark);
void write_label(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfNames *names,
    uint32_t label
);
uint32_t written_name(Bind *bind, Writer *writer);
void labels_written(
    const MsfSemaTables *rules,
    Writer *writer,
    const MsfNames *names,
    const uint32_t *labels,
    uint32_t count
);
uint32_t compound_name(
    Bind *bind,
    const MsfNames *names,
    uint32_t base,
    const uint32_t *labels,
    uint32_t count
);
uint32_t ty_spelled(Bind *bind, MsfSemaTy type, bool value);
uint32_t ty_spelled_canonical(Bind *bind, MsfSemaTy type, bool value);
uint32_t ty_shown(Bind *bind, MsfSemaTy type, bool value, uint32_t *aka);
void note_aka(Bind *bind, uint32_t name, uint32_t aka);

typedef enum {
    SAME_NO,
    SAME_YES,
    SAME_UNKNOWN
} SameTy;

SameTy same_ty(Bind *bind, MsfSemaTy one, MsfSemaTy other);
size_t type_path(Bind *bind, size_t type_index, char *buf, size_t room);
uint32_t name_with_labels(Bind *bind, const MsfDecl *decl);
uint32_t module_labels_name(Bind *bind, const MsfModule *module, const ModuleDecl *decl);
uint32_t target_labels_name(Bind *bind, uint32_t target);
uint32_t target_owner_name(Bind *bind, uint32_t target);
bool target_in_extension(Bind *bind, uint32_t target);


/* ============================================================
 * GENERIC REQUIREMENT ENVIRONMENTS (types/generic_env.c, generic_query.c)
 * ============================================================ */

int32_t generic_param_decl_in_scope(Bind *bind, int32_t scope, uint32_t name);
MsfDeclId generic_param_decl_id_in_scope(Bind *bind, int32_t scope, uint32_t name);
const GenericEnv *generic_env_for_scope(Bind *bind, const Chains *decl_chains, int32_t scope);
const GenericEnv *generic_env_for_target(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t target,
    bool *owned_out
);
void generic_env_release(const GenericEnv *env, bool owned);
GenericEnvStatus generic_env_status(const GenericEnv *env);
void generic_env_cache_free(GenericEnvCache *cache);
GenericEnvResult generic_env_resolve_chain(
    const GenericEnv *env,
    Bind *bind,
    uint32_t root_name,
    int32_t root_decl,
    const uint32_t *members,
    uint32_t nmembers,
    MsfSemaTy *concrete_out,
    GenericPath *canon_out
);
uint32_t generic_env_bounds_for_chain(
    const GenericEnv *env,
    uint32_t root_name,
    int32_t root_decl,
    const uint32_t *members,
    uint32_t nmembers,
    uint32_t *bounds_out,
    uint32_t room,
    bool *open_out
);
uint32_t generic_env_bounds_for_ty(
    Bind *bind,
    const Chains *decl_chains,
    int32_t scope,
    MsfSemaTy ty,
    uint32_t *bounds_out,
    uint32_t room,
    bool *open_out
);
bool generic_env_same_class(
    const GenericEnv *env,
    uint32_t r1,
    int32_t d1,
    const uint32_t *m1,
    uint32_t n1,
    uint32_t r2,
    int32_t d2,
    const uint32_t *m2,
    uint32_t n2
);
bool generic_env_ty_meets_bound(
    const GenericEnv *env,
    Bind *bind,
    const Chains *decl_chains,
    MsfSemaTy ty,
    uint32_t req_bound,
    bool *hit_limit
);
bool generic_env_ty_equals(
    const GenericEnv *env,
    Bind *bind,
    const Chains *decl_chains,
    MsfSemaTy one,
    MsfSemaTy other,
    bool *hit_limit
);
bool generic_env_conflict_types(
    const GenericEnv *env,
    MsfSemaTy *first_out,
    MsfSemaTy *second_out
);
void generic_env_set_alloc_fail(int countdown);
bool protocol_requirements_collect(
    Bind *bind,
    uint32_t protocol,
    CondBuf *member_conds,
    EquateBuf *equates
);


/* ============================================================
 * CALL ARGUMENTS AND SIGNATURES (calls.c)
 * ============================================================ */

const MsfSemaCall *call_rule_of(const Bind *bind, int32_t kind);
const MsfSemaTrailing *trailing_rule_of(const Bind *bind, int32_t kind);
bool target_signature(Bind *bind, uint32_t target, ParamBuf *params);
bool module_signature(
    Bind *bind,
    const MsfModule *module,
    const ModuleDecl *decl,
    ParamBuf *params
);
uint32_t label_in(Bind *bind, const MsfParserNode *parent_node, uint16_t field);
uint32_t call_first_step(const Bind *bind, const MsfParserNode *chain_node, uint32_t step_index);
uint32_t call_last_step(const Bind *bind, const MsfParserNode *chain_node, uint32_t first_step);
bool call_args(Bind *bind, const MsfParserNode *chain_node, uint32_t step_index, CallArgs *args);
bool call_args_to_params(
    Bind *bind,
    const MsfSemaTy *parameter_tyargs,
    const MsfSemaParam *params,
    uint32_t param_count,
    const CallArgs *args,
    U32Buf *param_of
);
Takes takes(Bind *bind, const MsfSemaParam *params, uint32_t param_count, const CallArgs *args);
bool call_mismatch_diag(
    Bind *bind,
    const CallArgs *args,
    const MsfSemaParam *params,
    uint32_t param_count,
    Takes mismatch,
    bool is_member,
    MsfSemaDiag *diag,
    bool *cheapest
);
void report_call(
    Bind *bind,
    const CallArgs *args,
    const MsfSemaParam *params,
    uint32_t param_count,
    Takes mismatch,
    bool is_member
);
bool args_to_params(
    const MsfSemaTy *tyargs,
    const MsfSemaParam *params,
    uint32_t param_count,
    const uint32_t *labels,
    const bool *trailing,
    uint32_t arg_count,
    bool forward,
    uint32_t *param_of
);
void report_several(
    Bind *bind,
    const CallArgs *args,
    uint32_t name,
    const uint32_t *targets,
    uint32_t target_count,
    uint32_t callee
);


/* ============================================================
 * EXPRESSION TYPE SOLVER (solve/)
 * ============================================================ */

bool solve_types(Bind *bind, const Chains *decl_chains);
MsfSemaTy solved_ty(const Bind *bind, uint32_t node_id);
MsfSemaTy thrown_ty(const Bind *bind, uint32_t node_id);
uint32_t dotted_name(Bind *bind, uint32_t owner, uint32_t member);


/* ============================================================
 * PUBLIC HANDLES AND CONFORMANCE QUERIES (query/)
 * ============================================================ */

bool keep_handles(Bind *bind);
bool keep_type_decls(Bind *bind);
bool keep_scopes(Bind *bind);

typedef struct {
    SemaNameRef name[128];
    int8_t res[128];
    int8_t depth[128];
    uint32_t n;
    uint32_t cycle_hits;
} ConformsSeenRef;

typedef struct {
    Bind *bind;
    const MsfSemaType *owner;
    const SemaNameRef *wanted;
    uint32_t nwanted;
    uint16_t unknown_fact;
    uint16_t skip_fact;
    bool force_structural;
    ConformsSeenRef *seen;
} ConformsQueryOpts;

int conforms_query_name(
    const ConformsQueryOpts *opts,
    SemaNameRef name,
    bool check_builtin_top,
    int depth
);
int conforms_query_ty(const ConformsQueryOpts *opts, MsfSemaTy ty, int depth);
uint32_t protocols_meant_refs(
    Bind *bind,
    TextSlice name_slice,
    SemaNameRef *out_parts,
    uint32_t room
);
int bind_implied_conformance(
    Bind *bind,
    const SemaNameRef *wanted,
    uint32_t nwanted,
    TextSlice kind,
    int32_t decl,
    uint16_t unknown_fact,
    uint16_t skip_fact,
    ConformsSeenRef *seen,
    int depth
);
int bind_owner_param_conforms(
    Bind *bind,
    const MsfSemaType *owner,
    uint32_t param_name,
    const SemaNameRef *wanted,
    uint32_t nwanted,
    uint16_t unknown_fact,
    uint16_t skip_fact
);
int conditional_conformance_ref(
    Bind *bind,
    uint32_t type_name,
    SemaNameRef proto_ref,
    CondBuf *conds
);
int conditional_conformance(Bind *bind, uint32_t type_name, uint32_t protocol, CondBuf *conds);
bool type_conforms_list(
    Bind *bind,
    MsfSemaTy ty,
    MsfSemaList names,
    MsfSemaFactId unless,
    bool structural
);
int compare_protocol_defaults(
    Bind *bind,
    uint32_t proto1,
    uint32_t reqs1,
    uint32_t proto2,
    uint32_t reqs2
);


/* ============================================================
 * FACTS, SEMANTIC CHECKS, AND KEPT DECISIONS (facts/)
 * ============================================================ */

bool mark_facts(Bind *bind);
void refresh_inherited_facts(Bind *bind);
void forget_solver_facts(Bind *bind);

MsfSemaFacts facts_of_node(Bind *bind, uint32_t node_id, MsfSemaFacts wanted);
MsfSemaFacts node_facts_of(Bind *bind, uint32_t node_id);
uint32_t attribute_target_name(Bind *bind, uint32_t attr_node);
bool named_target_has_facts(Bind *bind, uint32_t attr_name, MsfSemaFacts wanted);
MsfSemaFacts module_decl_facts(Bind *bind, size_t module_index, const ModuleDecl *decl);
MsfSemaFacts module_type_facts(Bind *bind, size_t module_index, const ModuleType *type);
bool facts_of_target(Bind *bind, uint32_t target, MsfSemaFacts *facts);
MsfSemaFlags flags_at(Bind *bind, uint32_t node_id, MsfSemaFlags needed, uint32_t *at_token);

bool generic_target(const Bind *bind, uint32_t target);
uint32_t local_decl(Bind *bind, uint32_t target);
bool target_owned_by(Bind *bind, uint32_t target, uint32_t name);
bool decl_conforms(Bind *bind, uint32_t decl_index, const MsfSemaFact *rule, uint32_t *type_name);

bool ref_index(Bind *bind, RefIndex *index);
const MsfSemaRef *ref_for(const Bind *bind, const RefIndex *index, uint32_t token);
uint32_t callee_leaf(const Bind *bind, uint32_t chain_node, uint32_t step_index);

enum {
    KEPT_NO,
    KEPT_YES,
    KEPT_UNKNOWN
};

int closure_kept(Bind *bind, const RefIndex *index, uint32_t closure_node);

bool check_unfound(Bind *bind);
bool check_redeclares(Bind *bind);
bool check_inherits(Bind *bind);
bool check_again(Bind *bind);
bool check_conformances(Bind *bind);
bool check_suppressions(Bind *bind);

bool check_initializers(Bind *bind);
bool check_init_calls(Bind *bind);
uint32_t superclass_of_kinds(Bind *bind, MsfSemaList kinds, uint32_t name, bool *local);
int implicit_init(Bind *bind, uint32_t name, ParamBuf *params);
bool implicit_init_alongside(
    Bind *bind,
    uint32_t name,
    int32_t only,
    const MsfSemaParam *params,
    uint32_t param_count
);
int implicit_init_of(Bind *bind, uint32_t name, int32_t only, ParamBuf *params);
uint32_t superclass_named(Bind *bind, uint32_t name);
uint32_t superclass_written(Bind *bind, uint32_t name);
bool inherits_initializers(Bind *bind, uint32_t name);
bool inherits_convenience_initializers(Bind *bind, uint32_t name);
bool target_is_convenience(Bind *bind, uint32_t target);

bool check_member_overrides(Bind *bind);
bool record_overrides(Bind *bind);
bool check_closures_and_effects(Bind *bind);
bool check_calls(Bind *bind, const RefIndex *index);
bool check_circular(Bind *bind);
bool check_effects(Bind *bind);
bool node_does_effect(Bind *bind, uint8_t eff_idx, uint32_t node_id, uint32_t head);
bool drop_body_warnings(Bind *bind);

bool keep_captures(Bind *bind);
bool keep_accesses(Bind *bind);

#pragma GCC visibility pop

#endif
