/*
 * typing.h
 *
 * Structural type construction, AST type-node evaluation, generic substitution, and associated
 * type witness projection shared across `types/`, `solve/`, `bind/`, `query/`, and `facts/`.
 *
 * Only the files in src/sema/ include this header.
 *
 * Ownership and encoding invariants:
 *   - Structural types (`MsfSemaTy`) store child slice indices into `MsfSemaResult.tyargs`
 *     (file-local types) or `MsfModule.tyargs` (sealed module types); `set_args` appends to
 *     `bind->out->tyargs`.
 *   - Optional 1-based fields on `MsfSemaTy` (`written`, `hidden_by`, `isolated_attr`,
 *     `param_scope`) use `0` for "none" and `id + 1` when present so zero-initialized values
 *     represent `MSF_SEMA_TY_NONE`.
 *   - `MSF_SEMA_NO_NAME` (`UINT32_MAX`) denotes an absent interned name id; `UINT32_MAX`
 *     denotes an absent syntax-tree node id.
 */

#ifndef MSF_SEMA_TYPING_H
#define MSF_SEMA_TYPING_H

#include "internal.h"


/* ============================================================
 * STRUCTURAL TYPE CONSTRUCTION AND DEPENDENT PATHS (types/)
 * ============================================================ */

enum { DEP_MAX_PARTS = 16 };

bool set_args(Bind *bind, MsfSemaTy *type, const MsfSemaTy *args, uint32_t count);
MsfSemaTy ty_wrap_optional(Bind *bind, MsfSemaTy inner, bool iuo, bool explicit_opt);
MsfSemaTy ty_wrap_optionals(Bind *bind, MsfSemaTy inner, uint32_t count, bool outer_iuo);
MsfSemaTy ty_unwrap_optional_once(const Bind *bind, MsfSemaTy type);
MsfSemaTy ty_wrap_metatype(Bind *bind, MsfSemaTy inner, uint8_t metatype_kind);
MsfSemaTy ty_wrap_opaque(Bind *bind, MsfSemaTy constraint, uint32_t hidden_by);
MsfSemaTy ty_wrap_pack_expansion(Bind *bind, MsfSemaTy pattern);
MsfSemaTy ty_make_existential(
    Bind *bind,
    const MsfSemaTy *members,
    uint32_t nmembers,
    uint32_t builtin_name
);
MsfSemaTy ty_make_dependent(
    Bind *bind,
    MsfSemaTy base,
    uint32_t member,
    uint32_t bound,
    uint32_t assoc_protocol,
    uint32_t assoc_decl
);
MsfSemaTy ty_dependent_chain(
    Bind *bind,
    MsfSemaTy root,
    const uint32_t *members,
    uint32_t nmembers
);
uint32_t ty_dependent_parts(
    const MsfSemaTy *tyargs,
    MsfSemaTy type,
    MsfSemaTy *root_out,
    uint32_t *members,
    uint32_t room
);
bool ty_same_dependent_path(
    const MsfSemaTy *left_args,
    MsfSemaTy left,
    const MsfSemaTy *right_args,
    MsfSemaTy right
);
bool builtin_existential_name(const Bind *bind, uint32_t name);


/* ============================================================
 * TYPE NODES, SHAPES, AND TUPLES (types/nodes.c, shape.c, tuples.c, written.c)
 * ============================================================ */

/* Leading and trailing modifier token ranges around a function-type parameter (`inout`, `...`). */
typedef struct {
    uint32_t before_from;
    uint32_t before_to;
    uint32_t after_from;
    uint32_t after_to;
} ParamWords;

int32_t literal_of(const Bind *bind, uint32_t node_id);
MsfSemaList literal_as(Bind *bind, const MsfSemaLiteral *literal_rule, uint32_t node_id);
MsfSemaTy value_named_id(Bind *bind, uint32_t name);
static inline MsfSemaTy value_named_vocab(Bind *bind, uint16_t vocab_id) {
    return value_named_id(bind, vocab_name(bind, vocab_id));
}
MsfSemaTy alias_function_ty(Bind *bind, const Chains *decl_chains, uint32_t name);
MsfSemaTy written_ty(Bind *bind, uint32_t node_id);
MsfSemaTy decl_thrown_ty(Bind *bind, const Chains *decl_chains, uint32_t decl_index);
uint32_t through_kid(const Bind *bind, uint32_t node_id);
bool through_optional(const Bind *bind, uint32_t node_id);
uint32_t nested_named_once(Bind *bind, uint32_t outer, uint32_t inner);

const MsfSemaTupleOf *tuple_rule(const Bind *bind, int32_t kind);
uint32_t tuple_labels_name(Bind *bind, const uint32_t *labels, uint32_t count);
uint32_t tuple_label_names(Bind *bind, const uint32_t *label_names, uint32_t count);
uint32_t tuple_elements(
    Bind *bind,
    const MsfParserNode *tuple_node,
    const MsfSemaTupleOf *rule,
    U32Buf *values,
    U32Buf *labels
);
uint32_t function_shape(Bind *bind, const ParamWords *params, uint32_t count);
uint32_t plain_function_shape(Bind *bind);
uint32_t signature_shape(Bind *bind, const MsfSemaParam *params, uint32_t count);
MsfSemaTy named_ty(Bind *bind, uint8_t kind, uint32_t name);

uint32_t where_bounds(
    Bind *bind,
    uint32_t scope,
    uint32_t name,
    uint32_t *bounds,
    uint32_t room
);
uint32_t where_bounds_buf(Bind *bind, uint32_t scope, uint32_t name, U32Buf *bounds);
uint32_t where_dependent_bounds(
    Bind *bind,
    uint32_t scope,
    MsfSemaTy subject,
    uint32_t *bounds,
    uint32_t room
);
uint32_t where_bound(Bind *bind, uint32_t scope, uint32_t name);
uint32_t each_type_names(Bind *bind, uint32_t node_id, uint32_t *names, uint32_t room);
uint32_t each_type_names_buf(Bind *bind, uint32_t node_id, U32Buf *names);
bool names_composition(Bind *bind, uint32_t node_id, int depth);
bool names_no_type(Bind *bind, uint32_t node_id);
bool bound_suppresses(Bind *bind, uint32_t node_id, MsfSemaList word);
bool where_suppresses(Bind *bind, uint32_t scope, uint32_t name, MsfSemaList word);
bool equated_member_chain(
    Bind *bind,
    uint32_t protocol,
    const uint32_t *members,
    uint32_t nmembers,
    uint32_t *short_members,
    uint32_t *nshort_out
);
bool equated_self_type(
    Bind *bind,
    uint32_t protocol,
    const uint32_t *members,
    uint32_t nmembers,
    MsfSemaTy *type
);


/* ============================================================
 * DECLARATION TYPES, TARGETS, AND SUBSTITUTIONS (types/decls.c, named.c, expected.c)
 * ============================================================ */

MsfSemaTy enclosing_ty(const Bind *bind, uint32_t scope);
MsfSemaTy self_of_protocol(Bind *bind, MsfSemaTy type);
MsfSemaTy contextual_self_ty(Bind *bind, uint32_t scope);
bool dynamic_self_kind(Bind *bind, uint32_t kind);
bool dynamic_self(Bind *bind, uint32_t type_name);

const MsfSemaTyped *typed_rule(const Bind *bind, const MsfDecl *decl);
uint32_t scope_at(const Bind *bind, uint32_t node_id, uint32_t fallback_scope);
int32_t own_scope(const Bind *bind, const MsfDecl *decl);
bool ref_at(const Bind *bind, uint32_t token, MsfSemaRef *ref);
bool any_ref_at(Bind *bind, uint32_t token, MsfSemaRef *ref);
uint32_t module_named(const Bind *bind, uint32_t leaf);
MsfSemaTy call_ty(Bind *bind, MsfSemaTy type);
bool type_named(Bind *bind, uint32_t name);
bool nominal_named(Bind *bind, uint32_t name);
MsfSemaTy ty_of_target(Bind *bind, const Chains *decl_chains, uint32_t target, int depth);
MsfSemaTy ty_of_decl(Bind *bind, const Chains *decl_chains, uint32_t decl_index, int depth);
MsfSemaTy implicit_from_ty(Bind *bind, const Chains *decl_chains, const MsfDecl *decl, int depth);
Tys tys_of_targets(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t first,
    uint32_t count,
    int depth
);
bool member_target(const Bind *bind, uint32_t target);
uint32_t enclosing_implicit(Bind *bind, const Chains *decl_chains, uint32_t leaf);
uint32_t target_equates(Bind *bind, uint32_t target, EquateBuf *equates);
uint32_t target_conditions(Bind *bind, uint32_t target, CondBuf *conds);
uint32_t target_own_conditions(Bind *bind, uint32_t target, CondBuf *conds);
uint32_t target_own_equates(Bind *bind, uint32_t target, EquateBuf *equates);
void implied_bounds_in_decl(Bind *bind, uint32_t decl_index, uint32_t param_name, U32Buf *bounds);
void populate_param_identity(const Bind *bind, uint32_t param_decl, MsfSemaTy *type);

MsfSemaTy member_type_named(Bind *bind, MsfSemaTy type, uint32_t name);
MsfSemaTy opened_alias(Bind *bind, MsfSemaTy type);
MsfSemaTy nested_function_alias(Bind *bind, uint32_t name);
bool outer_parameter(Bind *bind, uint32_t owner, uint32_t name);
uint32_t self_name(Bind *bind);
bool type_declared_with(Bind *bind, uint32_t name, MsfSemaFactId fact, int depth);
Substitution substitution_of(Bind *bind, const MsfSemaTy *base);
MsfSemaTy put_arguments(Bind *bind, const Substitution *sub, MsfSemaTy type, int depth);

uint32_t type_node_expected(Bind *bind, uint32_t node_id, bool around);
uint32_t expects_owner(const Bind *bind, const MsfSemaExpects *rule, uint32_t node_id);
bool expects_in_matches(const Bind *bind, const MsfSemaExpects *rule, uint32_t node_id);
bool expects_nearest(const Bind *bind, const MsfSemaExpects *rule, uint32_t node_id);


/* ============================================================
 * ASSOCIATED TYPES, ALIASES, AND WITNESS PROJECTION (types/assoc.c, aliases.c, witness.c)
 * ============================================================ */

/* Protocols constraining a type parameter via its declaration bound and enclosing `where` clauses. */
typedef struct {
    uint32_t names[8];
    uint32_t n;
} Protocols;

/* Associated-type witness lookup snapshot for a concrete `(self, name)` pair (types/witness.c). */
typedef struct {
    uint32_t self;
    uint32_t name;
    uint32_t count;
    uint32_t target;
    bool open;
    bool own_parameter;
} WitnessOf;

bool associated_of(Bind *bind, const Chains *decl_chains, uint32_t owner, uint32_t name);
bool type_has_param(Bind *bind, uint32_t type_name, uint32_t param);
bool type_slice_is_protocol(Bind *bind, const uint8_t *text, uint32_t length);
bool type_is_protocol(Bind *bind, uint32_t name);
MsfSemaTy dependent(
    Bind *bind,
    const Chains *decl_chains,
    MsfSemaTy owner_ty,
    const Protocols *protocols,
    MsfSemaTy type,
    int depth
);
bool declared_once(Bind *bind, uint32_t name);
uint32_t assoc_bound_in(Bind *bind, const Chains *decl_chains, uint32_t protocol, uint32_t name);
uint32_t assoc_decl_in(
    Bind *bind,
    const Chains *decl_chains,
    uint32_t protocol,
    uint32_t name,
    uint32_t *bound_out
);

uint32_t aliased_of(Bind *bind, uint32_t target);
MsfSemaTy alias_written_of(Bind *bind, uint32_t target);
MsfSemaTy alias_named_type(Bind *bind, uint32_t target, MsfSemaTy type);
MsfSemaTy written_alias_named(Bind *bind, uint32_t name);
uint32_t plain_alias_named(Bind *bind, uint32_t name);
bool target_has_own_params(const Bind *bind, uint32_t target);
uint32_t alias_written_name(Bind *bind, uint32_t target, uint32_t fallback);
MsfSemaTy alias_member(Bind *bind, const Chains *decl_chains, uint32_t self_name, uint32_t name);

WitnessOf witness_of(Bind *bind, const Chains *decl_chains, uint32_t self_name, uint32_t name);
bool witnessable(Bind *bind, const Chains *decl_chains, uint32_t self_name, uint32_t name);
uint32_t witness_by(Bind *bind, const Chains *decl_chains, const WitnessOf *witness, uint8_t measure);
MsfSemaTy witness_alias(Bind *bind, const Chains *decl_chains, MsfSemaTy self_ty, MsfSemaTy type);
uint32_t format_type_with_params(
    Bind *bind,
    uint32_t name,
    const uint32_t *params,
    uint32_t nparams
);

#endif
