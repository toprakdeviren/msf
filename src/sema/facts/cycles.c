/*
 * cycles.c
 *
 * Recursive value-type containment checks (`relation` and `check cycles`): builds a dynamic
 * containment graph across all matching value types and stored/case payload edges in the file and
 * finds cycles and cycle-reaching vertices in O(V + E) time and space via iterative Tarjan SCC.
 */

#include "internal.h"


enum {
    MAX_HELD_TYPES = 16
};

typedef struct {
    U32Buf types;
    U32Buf from;
    U32Buf to;
    U32Buf at;
    bool *infinite;
} ContainmentGraph;

static void containment_graph_free(ContainmentGraph *graph) {
    u32_buf_free(&graph->types);
    u32_buf_free(&graph->from);
    u32_buf_free(&graph->to);
    u32_buf_free(&graph->at);
    free(graph->infinite);
}

static int32_t primary_type_of_decl(const Bind *bind, uint32_t decl_idx) {
    uint32_t decl_parent = bind->parent[bind->out->decls[decl_idx].node];
    for (size_t type_idx = 0;
         type_idx < bind->out->ntypes && type_idx < bind->type_kept.n;
         type_idx++) {
        if (bind->type_kept.v[type_idx].node == decl_parent &&
            !bind->out->types[type_idx].extends) {
            return (int32_t)type_idx;
        }
    }
    return -1;
}

static uint32_t generic_display_name(Bind *bind, uint32_t decl_idx) {
    int32_t type_idx = primary_type_of_decl(bind, decl_idx);
    return type_idx < 0
        ? bind->out->decls[decl_idx].name
        : type_with_params_name(bind, (size_t)type_idx);
}

static uint32_t count_names_under(const Bind *bind, uint32_t node_id) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (cur_node->kind == MSF_PARSER_LEAF) {
        return is_name(bind, node_id) ? 1 : 0;
    }
    uint32_t count = 0;
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        count += count_names_under(bind, kid(bind, cur_node, idx));
    }
    return count;
}

static bool collect_relation_types(
    Bind *bind,
    const MsfSemaRelation *relation,
    ContainmentGraph *graph
) {
    const MsfSemaResult *out = bind->out;
    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        const MsfDecl *decl = &out->decls[decl_idx];
        if (decl->implicit ||
            !msf_sema_facts_all(decl->facts, relation->facts) ||
            msf_sema_facts_some(decl->facts, relation->but)) {
            continue;
        }

        bool declared_once_here = true;
        for (size_t other_idx = 0; other_idx < out->ntypes && declared_once_here; other_idx++) {
            declared_once_here = out->types[other_idx].name != decl->name ||
                                 out->types[other_idx].extends ||
                                 bind->type_kept.v[other_idx].node == bind->parent[decl->node];
        }
        if (declared_once_here &&
            !u32_buf_push(&graph->types, (uint32_t)decl_idx, &bind->out->out_of_memory)) {
            return false;
        }
    }
    return true;
}

static uint32_t extract_held_type_nodes(
    Bind *bind,
    const MsfSemaRelation *relation,
    uint32_t member_id,
    uint32_t held_out[MAX_HELD_TYPES]
) {
    uint32_t by_id = kid_in(bind, node(bind, member_id), relation->by);
    if (by_id == UINT32_MAX) {
        return 0;
    }

    uint32_t count = 0;
    const MsfParserNode *by_node = node(bind, by_id);
    for (uint32_t idx = 0;
         by_node->kind != MSF_PARSER_LEAF && idx < by_node->nkids && count < MAX_HELD_TYPES;
         idx++) {
        uint32_t child_id = kid(bind, by_node, idx);
        if (!word_leaf(bind, child_id)) {
            held_out[count++] = child_id;
        }
    }
    if (count < 2) {
        held_out[0] = by_id;
        count = 1;
    }

    for (uint32_t slot = 0; slot < count; slot++) {
        MsfSemaTy ty = type_node_ty(bind, NULL, held_out[slot], 0);
        for (int depth = 0;
             depth < 4 &&
             (!ty_is_resolved(ty) || ty.kind == MSF_SEMA_TY_TUPLE) &&
             node(bind, held_out[slot])->kind != MSF_PARSER_LEAF;
             depth++) {
            uint32_t only_child = UINT32_MAX;
            uint32_t child_count = 0;
            const MsfParserNode *slot_node = node(bind, held_out[slot]);
            for (uint32_t idx = 0; idx < slot_node->nkids; idx++) {
                uint32_t child_id = kid(bind, slot_node, idx);
                if (!word_leaf(bind, child_id)) {
                    only_child = child_id;
                    child_count++;
                }
            }
            if (child_count != 1) {
                break;
            }
            held_out[slot] = only_child;
            ty = type_node_ty(bind, NULL, held_out[slot], 0);
        }
    }
    return count;
}

static uint32_t leading_name_leaf(const Bind *bind, uint32_t node_id) {
    while (node(bind, node_id)->kind != MSF_PARSER_LEAF || !is_name(bind, node_id)) {
        const MsfParserNode *cur_node = node(bind, node_id);
        uint32_t next_id = UINT32_MAX;
        for (uint32_t idx = 0;
             cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids && next_id == UINT32_MAX;
             idx++) {
            uint32_t child_id = kid(bind, cur_node, idx);
            if (!word_leaf(bind, child_id) || is_name(bind, child_id)) {
                next_id = child_id;
            }
        }
        if (next_id == UINT32_MAX) {
            break;
        }
        node_id = next_id;
    }
    return node_id;
}

static int32_t resolve_containment_edge(
    Bind *bind,
    const ContainmentGraph *graph,
    uint32_t source_vertex,
    uint32_t type_node_id,
    bool *infinite_out
) {
    const MsfSemaResult *out = bind->out;
    const uint32_t *type_decls = u32_buf_cdata(&graph->types);

    MsfSemaTy held_ty = type_node_ty(bind, NULL, type_node_id, 0);
    if (held_ty.calls) {
        return -1;
    }
    held_ty = msf_sema_ty_peel_optionals(out->tyargs, held_ty, NULL, NULL);
    if (held_ty.kind != MSF_SEMA_TY_NOMINAL) {
        return -1;
    }

    uint32_t self_decl = type_decls[source_vertex];
    int32_t type_idx = primary_type_of_decl(bind, self_decl);
    for (uint32_t idx = 0;
         type_idx >= 0 && held_ty.nargs == 0 && idx < out->types[type_idx].nparams;
         idx++) {
        if (out->params[out->types[type_idx].params + idx] == held_ty.name) {
            return -1;
        }
    }

    if (held_ty.nargs != 0) {
        const MsfLexerToken *lead_tok =
            &bind->tokens[node(bind, leading_name_leaf(bind, type_node_id))->first];
        uint32_t length = 0;
        const uint8_t *text = msf_names_text(bind->names, out->decls[self_decl].name, &length);
        if (held_ty.name != out->decls[self_decl].name ||
            !same_bytes(bind->src + lead_tok->pos, lead_tok->len, text, length)) {
            return -1;
        }

        bool same_params = type_idx >= 0 && out->types[type_idx].nparams == held_ty.nargs;
        for (uint32_t idx = 0; same_params && idx < held_ty.nargs; idx++) {
            MsfSemaTy arg_ty = out->tyargs[held_ty.args + idx];
            same_params = arg_ty.kind == MSF_SEMA_TY_NOMINAL &&
                          arg_ty.nargs == 0 &&
                          arg_ty.name == out->params[out->types[type_idx].params + idx];
        }
        if (!same_params) {
            *infinite_out = true;
            return -1;
        }
    } else if (count_names_under(bind, type_node_id) != 1) {
        return -1;
    }

    for (uint32_t dst_vertex = 0; dst_vertex < graph->types.count; dst_vertex++) {
        if (out->decls[type_decls[dst_vertex]].name == held_ty.name) {
            return (int32_t)dst_vertex;
        }
    }
    return -1;
}

static bool collect_relation_edges(
    Bind *bind,
    const MsfSemaRelation *relation,
    ContainmentGraph *graph
) {
    U32Buf holders = { 0 };
    const uint32_t *type_decls = u32_buf_cdata(&graph->types);

    for (uint32_t src_idx = 0; src_idx < graph->types.count; src_idx++) {
        uint32_t decl_parent = bind->parent[bind->out->decls[type_decls[src_idx]].node];
        uint32_t holder_count = member_holders(
            bind,
            decl_parent,
            relation->in,
            relation->through,
            relation->through_but,
            &holders
        );
        if (bind->out->out_of_memory) {
            u32_buf_free(&holders);
            return false;
        }

        const uint32_t *holder_items = u32_buf_cdata(&holders);
        for (uint32_t h_idx = 0; h_idx < holder_count; h_idx++) {
            uint32_t held_nodes[MAX_HELD_TYPES];
            uint32_t held_count = extract_held_type_nodes(
                bind,
                relation,
                holder_items[h_idx],
                held_nodes
            );
            for (uint32_t slot = 0; slot < held_count; slot++) {
                int32_t dst_idx = resolve_containment_edge(
                    bind,
                    graph,
                    src_idx,
                    held_nodes[slot],
                    &graph->infinite[src_idx]
                );
                if (dst_idx < 0) {
                    continue;
                }
                uint32_t at_tok = node(bind, holder_items[h_idx])->first;
                if (!u32_buf_push(&graph->from, src_idx, &bind->out->out_of_memory) ||
                    !u32_buf_push(&graph->to, (uint32_t)dst_idx, &bind->out->out_of_memory) ||
                    !u32_buf_push(&graph->at, at_tok, &bind->out->out_of_memory)) {
                    u32_buf_free(&holders);
                    return false;
                }
            }
        }
    }

    u32_buf_free(&holders);
    return true;
}

enum {
    CYCLE_EDGE,
    CYCLE_TYPE,
    CYCLE_REACHING
};

static bool clause_matches_cycle_kind(const MsfSemaClause *clause, int cycle_kind) {
    if (cycle_kind == CYCLE_REACHING) {
        return clause->reaching;
    }
    return clause->on && clause->whole == (cycle_kind == CYCLE_TYPE);
}

static bool check_has_cycle_clause(const Bind *bind, const MsfSemaCheck *check, int cycle_kind) {
    for (uint32_t idx = 0; idx < check->nclauses; idx++) {
        if (clause_matches_cycle_kind(&bind->rules->clauses[check->clauses + idx], cycle_kind)) {
            return true;
        }
    }
    return false;
}

static void emit_cycle_clause_diag(
    Bind *bind,
    const MsfSemaCheck *check,
    int cycle_kind,
    uint32_t token,
    uint32_t name
) {
    for (uint32_t idx = 0; idx < check->nclauses; idx++) {
        const MsfSemaClause *clause = &bind->rules->clauses[check->clauses + idx];
        if (!clause_matches_cycle_kind(clause, cycle_kind)) {
            continue;
        }
        said_why(bind, clause->where, clause->nwhere);
        if (clause->diag >= 0) {
            PUSH(
                bind->out,
                bind->out->diags,
                bind->out->ndiags,
                bind->out->diags_cap,
                ((MsfSemaDiag) {
                    (uint32_t)clause->diag,
                    token,
                    name,
                    MSF_SEMA_NO_NAME,
                    MSF_SEMA_NO_NAME,
                })
            );
        }
        return;
    }
}

typedef struct {
    uint32_t *offset;
    uint32_t *adj;
    uint32_t *scc_id;
    uint32_t *scc_size;
    uint8_t *has_self_loop;
    uint8_t *scc_reaches_cycle;
} CycleScc;

static void cycle_scc_free(CycleScc *scc) {
    free(scc->offset);
    free(scc->adj);
    free(scc->scc_id);
    free(scc->scc_size);
    free(scc->has_self_loop);
    free(scc->scc_reaches_cycle);
}

/* Computes SCC membership, cycle flags, and cycle reachability in O(V + E). */
static bool compute_cycle_scc(
    size_t vertex_count,
    const uint32_t *from_items,
    const uint32_t *to_items,
    uint32_t edge_count,
    CycleScc *out
) {
    memset(out, 0, sizeof *out);
    out->offset = new_zeroed_array(vertex_count + 1, sizeof *out->offset);
    out->adj = new_array(edge_count, sizeof *out->adj);
    out->scc_id = new_array(vertex_count, sizeof *out->scc_id);
    out->scc_size = new_zeroed_array(vertex_count, sizeof *out->scc_size);
    out->has_self_loop = new_zeroed_array(vertex_count, sizeof *out->has_self_loop);
    out->scc_reaches_cycle = new_zeroed_array(vertex_count, sizeof *out->scc_reaches_cycle);

    uint32_t *cursor = new_array(vertex_count, sizeof *cursor);
    uint32_t *disc = new_zeroed_array(vertex_count, sizeof *disc);
    uint32_t *low = new_array(vertex_count, sizeof *low);
    uint32_t *scc_order = new_array(vertex_count, sizeof *scc_order);
    uint32_t *tarjan_stack = new_array(vertex_count, sizeof *tarjan_stack);
    uint32_t *dfs_node = new_array(vertex_count, sizeof *dfs_node);
    uint32_t *dfs_edge = new_array(vertex_count, sizeof *dfs_edge);
    uint8_t *on_stack = new_zeroed_array(vertex_count, sizeof *on_stack);

    bool ok = out->offset != NULL && out->adj != NULL && out->scc_id != NULL &&
              out->scc_size != NULL && out->has_self_loop != NULL &&
              out->scc_reaches_cycle != NULL && cursor != NULL && disc != NULL &&
              low != NULL && scc_order != NULL && tarjan_stack != NULL &&
              dfs_node != NULL && dfs_edge != NULL && on_stack != NULL;
    if (!ok) {
        goto done;
    }

    for (uint32_t idx = 0; idx < edge_count; idx++) {
        uint32_t u = from_items[idx];
        uint32_t v = to_items[idx];
        out->offset[u + 1]++;
        if (u == v) {
            out->has_self_loop[u] = 1;
        }
    }
    for (size_t idx = 0; idx < vertex_count; idx++) {
        out->offset[idx + 1] += out->offset[idx];
        cursor[idx] = out->offset[idx];
    }
    for (uint32_t idx = 0; idx < edge_count; idx++) {
        uint32_t u = from_items[idx];
        out->adj[cursor[u]++] = to_items[idx];
    }

    uint32_t next_disc = 1;
    uint32_t tarjan_top = 0;
    uint32_t nscc = 0;
    uint32_t order_len = 0;

    for (size_t start = 0; start < vertex_count; start++) {
        if (disc[start] != 0) {
            continue;
        }
        disc[start] = low[start] = next_disc++;
        tarjan_stack[tarjan_top++] = (uint32_t)start;
        on_stack[start] = 1;
        dfs_node[0] = (uint32_t)start;
        dfs_edge[0] = out->offset[start];
        size_t dfs_top = 1;

        while (dfs_top > 0) {
            uint32_t u = dfs_node[dfs_top - 1];
            uint32_t ei = dfs_edge[dfs_top - 1];
            if (ei < out->offset[u + 1]) {
                dfs_edge[dfs_top - 1] = ei + 1;
                uint32_t v = out->adj[ei];
                if (disc[v] == 0) {
                    disc[v] = low[v] = next_disc++;
                    tarjan_stack[tarjan_top++] = v;
                    on_stack[v] = 1;
                    dfs_node[dfs_top] = v;
                    dfs_edge[dfs_top] = out->offset[v];
                    dfs_top++;
                } else if (on_stack[v] != 0 && disc[v] < low[u]) {
                    low[u] = disc[v];
                }
            } else {
                dfs_top--;
                if (dfs_top > 0) {
                    uint32_t parent = dfs_node[dfs_top - 1];
                    if (low[u] < low[parent]) {
                        low[parent] = low[u];
                    }
                }
                if (low[u] == disc[u]) {
                    uint32_t cid = nscc++;
                    uint32_t csize = 0;
                    for (;;) {
                        uint32_t w = tarjan_stack[--tarjan_top];
                        on_stack[w] = 0;
                        out->scc_id[w] = cid;
                        scc_order[order_len++] = w;
                        csize++;
                        if (w == u) {
                            break;
                        }
                    }
                    out->scc_size[cid] = csize;
                }
            }
        }
    }

    /* Tarjan emits SCCs in reverse topological order: targets are finalized before sources. */
    for (uint32_t idx = 0; idx < order_len; idx++) {
        uint32_t u = scc_order[idx];
        uint32_t cid = out->scc_id[u];
        if (out->scc_size[cid] > 1 || out->has_self_loop[u] != 0) {
            out->scc_reaches_cycle[cid] = 1;
            continue;
        }
        for (uint32_t ei = out->offset[u]; ei < out->offset[u + 1]; ei++) {
            if (out->scc_reaches_cycle[out->scc_id[out->adj[ei]]] != 0) {
                out->scc_reaches_cycle[cid] = 1;
                break;
            }
        }
    }

done:
    free(cursor);
    free(disc);
    free(low);
    free(scc_order);
    free(tarjan_stack);
    free(dfs_node);
    free(dfs_edge);
    free(on_stack);
    if (!ok) {
        cycle_scc_free(out);
    }
    return ok;
}

static bool evaluate_cycle_check(Bind *bind, const MsfSemaCheck *check) {
    ContainmentGraph graph = { 0 };
    const MsfSemaRelation *relation = &bind->rules->relations[check->relation];
    if (!collect_relation_types(bind, relation, &graph)) {
        containment_graph_free(&graph);
        return false;
    }

    size_t vertex_count = graph.types.count;
    if (vertex_count == 0) {
        containment_graph_free(&graph);
        return true;
    }

    graph.infinite = new_zeroed_array(vertex_count, sizeof *graph.infinite);
    if (graph.infinite == NULL || !collect_relation_edges(bind, relation, &graph)) {
        bind->out->out_of_memory = true;
        containment_graph_free(&graph);
        return false;
    }

    const uint32_t *type_decls = u32_buf_cdata(&graph.types);
    const uint32_t *from_items = u32_buf_cdata(&graph.from);
    const uint32_t *to_items = u32_buf_cdata(&graph.to);
    const uint32_t *at_items = u32_buf_cdata(&graph.at);
    uint32_t edge_count = graph.from.count;

    CycleScc scc;
    if (!compute_cycle_scc(vertex_count, from_items, to_items, edge_count, &scc)) {
        bind->out->out_of_memory = true;
        containment_graph_free(&graph);
        return false;
    }

    if (check_has_cycle_clause(bind, check, CYCLE_EDGE)) {
        for (uint32_t idx = 0; idx < edge_count; idx++) {
            if (scc.scc_id[from_items[idx]] == scc.scc_id[to_items[idx]]) {
                emit_cycle_clause_diag(
                    bind,
                    check,
                    CYCLE_EDGE,
                    at_items[idx],
                    generic_display_name(bind, type_decls[from_items[idx]])
                );
            }
        }
    }

    if (check_has_cycle_clause(bind, check, CYCLE_TYPE)) {
        for (size_t idx = 0; idx < vertex_count; idx++) {
            if (scc.scc_size[scc.scc_id[idx]] > 1 || scc.has_self_loop[idx] != 0) {
                emit_cycle_clause_diag(
                    bind,
                    check,
                    CYCLE_TYPE,
                    bind->out->decls[type_decls[idx]].token,
                    generic_display_name(bind, type_decls[idx])
                );
            }
        }
    }

    for (size_t idx = 0; idx < vertex_count; idx++) {
        uint32_t cid = scc.scc_id[idx];
        bool in_cycle = scc.scc_size[cid] > 1 || scc.has_self_loop[idx] != 0;
        if (!in_cycle && (scc.scc_reaches_cycle[cid] != 0 || graph.infinite[idx])) {
            emit_cycle_clause_diag(
                bind,
                check,
                CYCLE_REACHING,
                bind->out->decls[type_decls[idx]].token,
                generic_display_name(bind, type_decls[idx])
            );
        }
    }

    cycle_scc_free(&scc);
    containment_graph_free(&graph);
    return !bind->out->out_of_memory;
}

bool check_cycle_subjects(Bind *bind) {
    for (int32_t check_idx =
             msf_sema_chain_first(&bind->rules->by_check_subject, MSF_SEMA_CHECK_CYCLES);
         check_idx >= 0;
         check_idx = bind->rules->by_check_subject.next[check_idx]) {
        if (!evaluate_cycle_check(bind, &bind->rules->checks[check_idx])) {
            return false;
        }
    }
    return true;
}
