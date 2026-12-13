/*
 * captures.c
 *
 * Records closure and local-function captures (`MsfSemaResult.captures` under
 * `MSF_SEMA_DECISIONS`) once references have been resolved: outer body declarations referenced
 * inside the closure, implicit `self` captures via bare instance-member references, and explicit
 * capture-list items.
 */

#include "internal.h"


static bool is_body_local_decl(const Bind *bind, uint32_t decl_idx) {
    const MsfDecl *decl = &bind->out->decls[decl_idx];
    uint32_t scope = decl->scope;
    if (scope == 0 || scope >= bind->out->nscopes || decl->parameter) {
        return false;
    }
    const ScopeKept *kept = &bind->scope_kept.v[scope];
    return kept->type_of < 0 && kept->type_around < 0;
}

static uint32_t find_capture_item_at(const Bind *bind, int32_t scope, uint32_t token) {
    const FileDecls *decls_index = file_decls((Bind *)bind);
    if (decls_index == NULL || scope < 0) {
        return UINT32_MAX;
    }
    for (int32_t decl_idx = chain(&decls_index->by_scope, (uint32_t)scope);
         decl_idx >= 0;
         decl_idx = decls_index->by_scope.next[decl_idx]) {
        if (bind->out->decls[decl_idx].token == token) {
            return (uint32_t)decl_idx;
        }
    }
    return UINT32_MAX;
}

static bool uses_implicit_instance(Bind *bind, const MsfSemaRef *ref, uint32_t target) {
    if (ref->leaf == UINT32_MAX || !member_target(bind, target)) {
        return false;
    }
    uint32_t parent_id = bind->parent[ref->leaf];
    const MsfSemaStep *step = parent_id == UINT32_MAX
        ? NULL
        : step_rule(bind, node(bind, parent_id)->kind);
    if (step != NULL && step->how == MSF_SEMA_STEP_MEMBER) {
        return false;
    }

    MsfSemaFacts facts;
    if (!facts_of_target(bind, target, &facts)) {
        return false;
    }
    return msf_sema_facts_some(facts, bind->rules->capture_facts) &&
           !msf_sema_facts_some(facts, bind->rules->capture_but);
}

static void collect_captures_in_span(
    Bind *bind,
    uint32_t closure_node,
    int32_t scope,
    uint32_t first_tok,
    uint32_t end_tok
) {
    MsfSemaResult *out = bind->out;
    size_t start_capture_idx = bind->captures.n;

    size_t lo = 0;
    size_t hi = out->nrefs;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (out->refs[mid].token < first_tok) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }

    for (size_t ref_idx = lo; ref_idx < out->nrefs; ref_idx++) {
        const MsfSemaRef *ref = &out->refs[ref_idx];
        if (ref->token < first_tok) {
            continue;
        }
        if (ref->token >= end_tok) {
            break;
        }
        if (ref->count != 1) {
            continue;
        }

        uint32_t target = out->targets[ref->first];
        uint32_t captured_decl = UINT32_MAX;

        if (target != MSF_SEMA_OUTSIDE &&
            !msf_sema_is_place(target) &&
            is_body_local_decl(bind, target) &&
            (out->decls[target].token < first_tok || out->decls[target].token >= end_tok)) {
            captured_decl = target;
        } else if (bind->decl_chains != NULL && uses_implicit_instance(bind, ref, target)) {
            uint32_t self_decl = enclosing_implicit(bind, bind->decl_chains, ref->leaf);
            if (self_decl != UINT32_MAX &&
                (out->decls[self_decl].token < first_tok ||
                 out->decls[self_decl].token >= end_tok ||
                 out->decls[self_decl].scope != (uint32_t)scope)) {
                captured_decl = self_decl;
            }
        }
        if (captured_decl == UINT32_MAX) {
            continue;
        }

        uint32_t item_decl = find_capture_item_at(bind, scope, ref->token);
        bool already_recorded = false;
        for (size_t cap_idx = start_capture_idx;
             cap_idx < bind->captures.n && !already_recorded;
             cap_idx++) {
            if (bind->captures.v[cap_idx].decl.index == captured_decl) {
                already_recorded = true;
                if (item_decl != UINT32_MAX && bind->captures.v[cap_idx].item == UINT32_MAX) {
                    uint32_t item_node = out->decls[item_decl].node;
                    bind->captures.v[cap_idx].item = item_node;
                    bind->captures.v[cap_idx].facts = msf_sema_facts_or(
                        out->decls[item_decl].facts,
                        node_facts_of(bind, bind->parent[item_node])
                    );
                }
            }
        }
        if (already_recorded) {
            continue;
        }

        MsfSemaCapture capture = {
            .closure = closure_node,
            .decl = msf_sema_file_decl(out, captured_decl),
            .item = UINT32_MAX,
            .first_use = ref->token,
        };
        if (item_decl != UINT32_MAX) {
            uint32_t item_node = out->decls[item_decl].node;
            capture.item = item_node;
            capture.facts = msf_sema_facts_or(
                out->decls[item_decl].facts,
                node_facts_of(bind, bind->parent[item_node])
            );
        }
        PUSH(out, bind->captures.v, bind->captures.n, bind->captures.cap, capture);
    }
}

static int compare_capture_by_closure(const void *lhs, const void *rhs) {
    const MsfSemaCapture *a = lhs;
    const MsfSemaCapture *b = rhs;
    if (a->closure != b->closure) {
        return (a->closure > b->closure) - (a->closure < b->closure);
    }
    if (a->first_use != b->first_use) {
        return (a->first_use > b->first_use) - (a->first_use < b->first_use);
    }
    return (a->decl.index > b->decl.index) - (a->decl.index < b->decl.index);
}

bool keep_captures(Bind *bind) {
    MsfSemaResult *out = bind->out;
    if (!bind->decisions) {
        return true;
    }

    for (uint32_t node_id = 0; node_id < bind->tree->nnodes; node_id++) {
        const MsfParserNode *cur_node = node(bind, node_id);
        if (!node_is_dropped(bind, node_id) && cur_node->kind != MSF_PARSER_LEAF &&
            node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CLOSURE)) {
            collect_captures_in_span(
                bind,
                node_id,
                bind->opened[node_id],
                cur_node->first,
                cur_node->end
            );
        }
    }

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        const MsfDecl *decl = &out->decls[decl_idx];
        if (decl->sig == MSF_SEMA_NO_NAME ||
            decl->implicit ||
            decl->own < 0 ||
            !is_body_local_decl(bind, (uint32_t)decl_idx)) {
            continue;
        }
        uint32_t scope_node_id = out->scopes[decl->own].node;
        const MsfParserNode *scope_node = node(bind, scope_node_id);
        collect_captures_in_span(
            bind,
            scope_node_id,
            decl->own,
            scope_node->first,
            scope_node->end
        );
    }

    if (bind->captures.n > 1) {
        qsort(
            bind->captures.v,
            bind->captures.n,
            sizeof *bind->captures.v,
            compare_capture_by_closure
        );
    }
    out->captures = bind->captures.v;
    out->ncaptures = bind->captures.n;
    memset(&bind->captures, 0, sizeof bind->captures);
    return !out->out_of_memory;
}
