/*
 * internal.h — Private shared state and interfaces of `src/sema/types/`.
 *
 * `types/` owns declaration-level structural typing: reading written type
 * trees, summarizing declarations in Pass 1 without cross-file lookups,
 * importing types across `MsfModule` boundaries, closing generic `where`
 * environments, resolving associated-type witnesses, expanding `typealias`es,
 * and formatting `MsfSemaTy` trees as diagnostic text. Expression-level
 * constraint solving lives in `solve/`; what both share lives in `../typing.h`.
 *
 * File map:
 *   written.c        `MsfSemaTy` arena constructors, literal defaults, leaf & qualified types
 *   nodes.c          Syntax-tree type nodes (`type` / `tuple` rules) -> `MsfSemaTy`
 *   tuples.c         Tuple decomposition, pattern projection, and `where` bound scanning
 *   shape.c          Canonical shape names encoding tuple labels and parameter modifiers
 *   summary.c        Pass-1 declaration & opaque-parameter summarization (`summarize`)
 *   extensions.c     Pass-2 extension generic parameter and `Self` rewriting
 *   where_clauses.c  Nominal/declaration `where` conditions, primary & explicit equates
 *   named.c          Named type lookup, cross-module `import_ty`, target clauses, cycle check
 *   aliases.c        `typealias` inspection, generic alias opening, member-type projection
 *   decls.c          Lazy cycle-safe `ty_of_decl`, parameter arity queries, `put_arguments`
 *   kinds.c          Nominal type kind/finality queries and compound labeled names
 *   assoc.c          Associated-type lookup, dependent-member upgrade, protocol value upgrade
 *   witness.c        Associated-type witness deduction (explicit, default, value-inferred)
 *   generic_env.c    Scope & target `GenericEnv` equivalence closure construction and cache
 *   generic_query.c  Read-only equivalence, bound, and concrete-type queries on `GenericEnv`
 *   write.c          Structural `MsfSemaTy` / `MsfDeclId` formatting and `same_ty`
 *   expected.c       Pre-solver syntax-directed expected type annotation lookup
 */

#ifndef TYPES_INTERNAL_H
#define TYPES_INTERNAL_H

#include "../internal.h"
#include "../typing.h"

#include <ctype.h>

/* ============================================================================
 * WRITTEN TYPE SUFFIXES & CHILD LAYOUT (written.c, nodes.c)
 * ============================================================================ */

uint32_t bound_subject_name(Bind *bind, uint32_t node_id);

enum {
    TYPE_SUFFIX_OPT = 0,
    TYPE_SUFFIX_IUO = 1,
    TYPE_SUFFIX_META_TYPE = 2,
    TYPE_SUFFIX_META_PROTOCOL = 3,
    TYPE_SUFFIX_CAP = 32
};

/*
 * Child decomposition of a type AST node according to its `.scope` `type` rule:
 * ordered postfix suffixes (`?`, `!`, `.Type`, `.Protocol`), generic argument
 * list node (`arguments`), and structural child bounds (`first`, `last`).
 */
typedef struct {
    uint32_t count;
    uint32_t first;
    uint32_t last;
    uint32_t arguments;
    uint8_t suffixes[TYPE_SUFFIX_CAP];
    uint32_t nsuffixes;
    bool suffix_overflow;
} TypeKids;

static inline bool type_kids_has_suffix(const TypeKids *kids) {
    return kids->nsuffixes > 0;
}

static inline bool type_kids_has_meta(const TypeKids *kids) {
    for (uint32_t index = 0; index < kids->nsuffixes; index++) {
        uint8_t suffix = kids->suffixes[index];
        if (suffix == TYPE_SUFFIX_META_TYPE || suffix == TYPE_SUFFIX_META_PROTOCOL) {
            return true;
        }
    }
    return false;
}

MsfSemaTy as_typed(Bind *bind, const MsfSemaTyped *rule, MsfSemaTy type);
MsfSemaTy type_leaf_ty(Bind *bind, const Chains *chains, uint32_t node_id, int depth);
TypeKids type_kids(const Bind *bind, const MsfParserNode *type_node, const MsfSemaTypeOf *rule);
MsfSemaTy apply_type_suffixes(Bind *bind, MsfSemaTy type, const TypeKids *kids);
uint32_t summary_nested(Bind *bind, uint32_t node_id, uint32_t last_name, bool *is_top_out);
bool written_parameter_head(Bind *bind, uint32_t node_id, uint32_t head_leaf);
MsfSemaTy qualified_ty(
    Bind *bind,
    const Chains *chains,
    const MsfParserNode *type_node,
    const MsfSemaTypeOf *rule,
    MsfSemaTy tail_type,
    int depth
);

/* ============================================================================
 * TUPLES, SUMMARIES & EXTENSION REWRITING (tuples.c, summary.c, extensions.c, where_clauses.c)
 * ============================================================================ */

MsfSemaTy pattern_element(Bind *bind, const MsfDecl *decl, MsfSemaTy value_type);
MsfSemaTy tuple_ty(
    Bind *bind,
    const Chains *chains,
    uint32_t node_id,
    const MsfSemaTupleOf *rule,
    bool elements_are_types,
    int depth
);

MsfSemaTy through_parameters(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    MsfSemaTy type,
    int depth
);
bool variadic_param(const Bind *bind, const MsfDecl *decl);
bool collected_param(const Bind *bind, const MsfDecl *decl);
MsfSemaTy nested_in_scope(Bind *bind, uint32_t scope_id, MsfSemaTy type);

bool types_parameters_by_scope(const Bind *bind, Chains *params, size_t *param_count_out);
bool types_parameter_in_scope(
    Bind *bind,
    const Chains *params,
    int32_t scope_id,
    uint32_t name,
    int32_t *decl_out
);
MsfSemaTy types_resolve_scope_param_or_self(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t name,
    MsfSemaTy *nominal_self_out
);
MsfSemaTy types_dependent_written_node(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t node_id
);
MsfSemaTy types_equated_side(
    Bind *bind,
    const Chains *params,
    uint32_t scope_id,
    uint32_t node_id
);
void types_collect_equates(Bind *bind, const Chains *params);
void types_sync_declared_implicits(Bind *bind);
bool types_file_declares_type(const Bind *bind, uint32_t name);
bool types_split_dotted_head(
    Bind *bind,
    uint32_t name,
    uint8_t copy_buf[512],
    uint32_t *length_out,
    uint32_t *dot_offset_out,
    uint32_t *head_name_out
);
int types_intern_dotted_tail(
    Bind *bind,
    const uint8_t *copy_buf,
    uint32_t length,
    uint32_t start_offset,
    bool reject_overflow,
    uint32_t members[DEP_MAX_PARTS],
    uint32_t *member_count_out
);

/* ============================================================================
 * NAMED TYPES, ALIASES, ASSOCIATED TYPES & WITNESSES (named.c, aliases.c, assoc.c, witness.c)
 * ============================================================================ */

bool types_nested_alias_named(Bind *bind, uint32_t name);
void note_cycle(Bind *bind, uint32_t decl_id);
bool existential(Bind *bind, MsfSemaTy type);
MsfSemaTy witness_default(Bind *bind, const Chains *chains, MsfSemaTy self_type, uint32_t assoc_name);
MsfSemaTy witness_inferred_default(
    Bind *bind,
    const Chains *chains,
    MsfSemaTy self_type,
    uint32_t assoc_name
);
MsfSemaTy inferred_assoc_ty(Bind *bind, const Chains *chains, uint32_t self_name, uint32_t assoc_name);

/* ============================================================================
 * GENERIC ENVIRONMENT CLOSURE REPRESENTATION (generic_env.c, generic_query.c)
 * ============================================================================ */

enum {
    GENERIC_ENV_MAX_NODES = 256,
    GENERIC_ENV_MAX_ITERS = 32,
    GENERIC_ENV_MAX_UNIFY_DEPTH = 12,
    GENERIC_ENV_BOUNDS_ROOM = 16
};

typedef struct {
    uint32_t depth;
    uint32_t order;
    uint32_t parts;
} GenericRank;

typedef struct {
    GenericPath path;
    uint32_t parent;            /* union-find parent index */
    uint32_t canon_node;        /* representative node index (valid on class roots) */
    GenericRank rank;
    bool has_concrete;          /* class has a concrete (non-path) structural type */
    bool conflicting;           /* class saw incompatible concrete types */
    MsfSemaTy concrete;         /* concrete type (valid on class roots when !conflicting) */
    MsfSemaTy conflict_a;       /* first conflicting concrete type */
    MsfSemaTy conflict_b;       /* second conflicting concrete type */
    uint32_t bounds_first;      /* slice start inside env->bounds */
    uint32_t nbounds;
    bool open;                  /* class encountered an unresolved/open bound */
    bool synthetic;             /* synthesized by protocol propagation (do not re-expand) */
    uint32_t extra_bounds[8];   /* bounds propagated from protocol `where` requirements */
    uint32_t nextra_bounds;
} GenericNode;

struct GenericEnv {
    int32_t scope;
    MsfDeclId enclosing_id;     /* canonical enclosing type/protocol declaration identity */
    GenericEnvStatus status;
    GenericNode *nodes;
    uint32_t nnodes;
    uint32_t nodes_cap;
    uint32_t *bounds;
    uint32_t nbounds;
    uint32_t bounds_cap;
};

uint32_t types_generic_uf_find_const(const GenericEnv *env, uint32_t node_index);
bool types_generic_same_path(const GenericPath *left, const GenericPath *right);
int32_t types_generic_find_path(const GenericEnv *env, const GenericPath *path);
bool types_generic_extract_path(
    Bind *bind,
    const Chains *chains,
    int32_t scope_id,
    MsfSemaTy type,
    GenericPath *out_path,
    bool *hit_limit_out
);
void types_generic_add_unique_bound(U32Buf *dst, uint32_t bound, bool *open_out, bool *oom_out);
void types_generic_collect_scope_bounds(
    Bind *bind,
    int32_t scope_id,
    const GenericPath *path,
    U32Buf *dst,
    bool *open_out,
    bool *oom_out
);

#endif /* TYPES_INTERNAL_H */
