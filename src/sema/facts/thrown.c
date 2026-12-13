/*
 * thrown.c
 *
 * Typed-throws call propagation checks (`check_typed_throws` for `.scope` `typedthrow` rules):
 * verifies that an unhandled call inside a function with a concrete typed `throws(E)` clause does
 * not throw an incompatible plain or existential error type.
 */

#include "internal.h"


static uint32_t enclosing_typed_throw_function(const Bind *bind, uint32_t node_id) {
    for (uint32_t anc = bind->parent[node_id]; anc != UINT32_MAX; anc = bind->parent[anc]) {
        int32_t anc_kind = node(bind, anc)->kind;
        if (node_has_kind_flag(bind, anc_kind, MSF_SEMA_NK_TYPEDTHROW_EXCEPT)) {
            return UINT32_MAX;
        }
        if (node_has_kind_flag(bind, anc_kind, MSF_SEMA_NK_TYPEDTHROW)) {
            return anc;
        }
    }
    return UINT32_MAX;
}

static uint32_t direct_callee_leaf(const Bind *bind, const MsfParserNode *chain_node) {
    if (chain_node->nkids < 2 || node(bind, kid(bind, chain_node, 0))->kind != MSF_PARSER_LEAF) {
        return UINT32_MAX;
    }
    const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, chain_node, 1))->kind);
    return (step != NULL &&
            (step->how == MSF_SEMA_STEP_CALL || step->how == MSF_SEMA_STEP_TRAILING))
        ? kid(bind, chain_node, 0)
        : UINT32_MAX;
}

bool check_typed_throws(Bind *bind) {
    const MsfSemaTables *rules = bind->rules;
    MsfSemaResult *out = bind->out;
    if (rules->typedthrow.diag < 0 || !bind->closed) {
        return true;
    }

    for (size_t idx = 0; idx < bind->chains.n; idx++) {
        uint32_t chain_id = bind->chains.v[idx];
        const MsfParserNode *chain_node = node(bind, chain_id);
        uint32_t callee_id = direct_callee_leaf(bind, chain_node);
        uint32_t fn_id = enclosing_typed_throw_function(bind, chain_id);
        uint32_t field_id = fn_id == UINT32_MAX ? UINT32_MAX : thrown_kid(bind, node(bind, fn_id));

        MsfSemaTy thrown = callee_id == UINT32_MAX ? ty_none() : thrown_ty(bind, callee_id);
        bool is_plain_thrown =
            (thrown.kind == MSF_SEMA_TY_NOMINAL && thrown.nargs == 0) ||
            (thrown.kind == MSF_SEMA_TY_EXISTENTIAL && thrown.nargs <= 1);
        MsfSemaTy want_ty = field_id == UINT32_MAX
            ? ty_none()
            : type_node_ty(bind, bind->decl_chains, field_id, 0);
        if (!is_plain_thrown || want_ty.kind != MSF_SEMA_TY_NOMINAL || want_ty.nargs != 0) {
            continue;
        }

        uint32_t leaf = UINT32_MAX;
        bool is_qualified = false;
        uint32_t want_name = type_node_name(bind, field_id, &leaf, &is_qualified);
        uint32_t have_name = thrown.name;
        uint32_t at_nodes[MSF_SEMA_MAX_FLAGS];

        if (want_name == MSF_SEMA_NO_NAME ||
            have_name == want_name ||
            spelled_in(bind, rules->typedthrow.but, have_name) ||
            msf_sema_flags_some(flags_at(bind, chain_id, rules->typedthrow.under, at_nodes),
                                rules->typedthrow.under)) {
            continue;
        }

        uint32_t spelled_have = ty_spelled(bind, thrown, true);
        PUSH(
            out,
            out->diags,
            out->ndiags,
            out->diags_cap,
            ((MsfSemaDiag) {
                (uint32_t)rules->typedthrow.diag,
                node(bind, callee_id)->first,
                spelled_have == MSF_SEMA_NO_NAME ? have_name : spelled_have,
                want_name,
                MSF_SEMA_NO_NAME,
            })
        );
    }
    return !out->out_of_memory;
}
