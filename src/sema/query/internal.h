/*
 * internal.h
 *
 * Shared read-only conformance query context (`QueryCtx`, `ReachMemo`, `InheritSource`) between
 * `query/conforms_clauses.c` and `query/conforms_query.c`.
 *
 * Only the files in src/sema/query/ include this header.
 */

#ifndef MSF_SEMA_QUERY_INTERNAL_H
#define MSF_SEMA_QUERY_INTERNAL_H

#include "../internal.h"
#include "../typing.h"


enum {
    POST_BIND_MAX_DEPTH = 10,
    BIND_MAX_DEPTH = 8,
    MAX_PROTO_SET = 8,
    MAX_QUERY_NAME = 256,
    REACH_MEMO_SIZE = 256
};

typedef struct {
    TextSlice name;
    TextSlice proto;
    int depth;
    int answer;
} ReachMemo;

typedef struct {
    const MsfSemaTables *rules;
    const MsfSemaResult *result;
    Bind *bind;
    const MsfSemaType *owner;
    const SemaNameRef *wanted;
    uint32_t nwanted;
    uint16_t unknown_fact;
    uint16_t skip_fact;
    bool force_structural;
    int max_depth;
    ReachMemo *reach;
    ConformsSeenRef *seen;
    int32_t query_scope;
} QueryCtx;

typedef struct {
    const MsfNames *names;
    const MsfSemaTy *tyargs;
    const uint32_t *inherits;
    uint32_t ninherits;
    bool extends;
    const MsfSemaCondition *conditions;
    uint32_t nconditions;
    bool has_member_conditions;
    const MsfSemaEquate *equates;
    size_t nequates;
    const MsfSemaType *file_ty;
} InheritSource;

DEFINE_INLINE_BUF(SliceBuf, slice_buf, TextSlice, SLICE_BUF_INLINE, 16)


/* ============================================================
 * CLAUSE, REACHABILITY, AND BIND-WALK HELPERS (conforms_clauses.c)
 * ============================================================ */

TextSlice query_slice_for_ctx(const QueryCtx *ctx, const MsfNames *names, uint32_t id);
TextSlice query_resolve_ref(const QueryCtx *ctx, SemaNameRef ref);
bool query_same_ref(const QueryCtx *ctx, SemaNameRef left, SemaNameRef right);
size_t query_module_count(const QueryCtx *ctx);
const MsfModule *query_module_at(const QueryCtx *ctx, size_t mod_idx);
bool query_module_bare(const QueryCtx *ctx, size_t mod_idx);

int query_resolve_protocol(const QueryCtx *ctx, MsfDeclId decl_id, TextSlice *out_name);
bool query_slice_is_protocol(const QueryCtx *ctx, TextSlice name);
uint32_t query_type_generic_params(const QueryCtx *ctx, TextSlice name, SliceBuf *out);
bool query_file_type_has_equates(const MsfSemaResult *result, const MsfSemaType *type);
InheritSource query_file_inherit_source(const MsfSemaResult *result, const MsfSemaType *type);
InheritSource query_module_inherit_source(const MsfModule *module, const ModuleType *mod_type);

int query_name_reaches(const QueryCtx *ctx, TextSlice name, TextSlice proto, int depth);
bool query_module_implied_conforms(
    const QueryCtx *ctx,
    uint32_t implied_mask,
    bool transitive,
    TextSlice proto,
    int depth
);
int query_check_inherits_conforms(
    const QueryCtx *ctx,
    const InheritSource *source,
    const TextSlice *params,
    uint32_t nparams,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    SemaNameRef proto_ref,
    bool *out_any_clause,
    int depth
);
int query_conforms_name_walk(
    const QueryCtx *ctx,
    SemaNameRef name_ref,
    bool check_builtin_top,
    int depth
);
int query_bind_arguments_meet_all(
    const QueryCtx *ctx,
    SemaNameRef outer_ref,
    const MsfSemaTy *args,
    uint32_t nargs,
    const MsfNames *arg_names,
    const MsfSemaTy *arg_tyargs,
    int depth
);


/* ============================================================
 * TYPE CONFORMANCE DISPATCHER (conforms_query.c)
 * ============================================================ */

int query_ty_conforms(
    const QueryCtx *ctx,
    MsfSemaTy ty,
    const MsfSemaTy *tyargs,
    const MsfNames *names,
    int depth
);

#endif
