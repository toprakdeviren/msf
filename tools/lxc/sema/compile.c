/*
 * sema/compile.c
 *
 * Static AOT rule compilation (CD-1): turns flat .scope rule tables into pre-indexed lookup
 * chains, AST node-kind membership bitsets, context/reset tables, transitive flag/fact dependency
 * closures, and validated role indices inside MsfSemaTables.
 *
 * Every capacity and key bound is verified here at generation time so the runtime engine performs
 * O(1) lookups without per-file ByKind allocations, linear scans over immutable tables, or silent
 * integer truncation.
 */

#include <limits.h>

#include "internal.h"


/* ============================================================
 * CHAIN INDICES
 * ============================================================ */

typedef int32_t (*RuleKeyFn)(const MsfSemaTables *tables, uint32_t index);

static MsfSemaChainIndex build_chain_index(const Reader *reader, const MsfSemaTables *tables,
                                           const char *what, uint32_t nkeys, uint32_t nrules,
                                           RuleKeyFn key_of) {
    if ((size_t)nrules > (size_t)INT32_MAX) {
        die("%s: %s has %u rules (exceeds int32_t index limit)", reader->file, what, nrules);
    }

    int32_t *first = nkeys ? xcalloc(nkeys, sizeof *first) : NULL;
    int32_t *next = nrules ? xcalloc(nrules, sizeof *next) : NULL;

    for (uint32_t key = 0; key < nkeys; key++) {
        first[key] = -1;
    }

    for (uint32_t index = nrules; index-- > 0;) {
        int32_t key = key_of(tables, index);

        if (key < 0) {
            next[index] = -1;
            continue;
        }

        if ((uint32_t)key >= nkeys) {
            die("%s: %s[%u] key %d is out of range 0..%u", reader->file, what, index, key, nkeys);
        }

        next[index] = first[key];
        first[key] = (int32_t)index;
    }

    return (MsfSemaChainIndex){
        .first = first,
        .nfirst = nkeys,
        .next = next,
        .nnext = nrules,
    };
}


#define DEFINE_KEY_FN(fn_name, array_field, member_field)                       \
    static int32_t fn_name(const MsfSemaTables *tables, uint32_t index) {       \
        return (int32_t)tables->array_field[index].member_field;                \
    }

DEFINE_KEY_FN(key_scope_node, scopes, node)
DEFINE_KEY_FN(key_declare_node, declares, node)
DEFINE_KEY_FN(key_pattern_node, patterns, node)
DEFINE_KEY_FN(key_skip_node, skips, node)
DEFINE_KEY_FN(key_implicit_node, implicits, node)
DEFINE_KEY_FN(key_members_node, members, node)
DEFINE_KEY_FN(key_alias_node, aliases, node)
DEFINE_KEY_FN(key_same_node, sames, node)
DEFINE_KEY_FN(key_typed_node, typeds, node)
DEFINE_KEY_FN(key_type_of_node, type_ofs, node)
DEFINE_KEY_FN(key_step_node, steps, node)
DEFINE_KEY_FN(key_tuple_node, tuples, node)
DEFINE_KEY_FN(key_call_node, calls, node)
DEFINE_KEY_FN(key_call_arg, calls, arg)
DEFINE_KEY_FN(key_trailing_node, trailings, node)
DEFINE_KEY_FN(key_signature_node, signatures, node)
DEFINE_KEY_FN(key_signature_param, signatures, param)
DEFINE_KEY_FN(key_expects_node, expects, node)
DEFINE_KEY_FN(key_converts_node, converts, node)
DEFINE_KEY_FN(key_needs_node, needs, node)
DEFINE_KEY_FN(key_fixity_node, fixities, node)
DEFINE_KEY_FN(key_kind_rule_node, kinds, node)
DEFINE_KEY_FN(key_conforms_rule_node, conforms, node)
DEFINE_KEY_FN(key_twins_node, twins, node)
DEFINE_KEY_FN(key_redeclare_node, redeclares, node)
DEFINE_KEY_FN(key_unused_node, unuseds, node)
DEFINE_KEY_FN(key_writes_node, writes, node)
DEFINE_KEY_FN(key_literal_node, literals, node)
DEFINE_KEY_FN(key_succeeds_node, succeeds, node)
DEFINE_KEY_FN(key_literal_token, literals, token_kind)
DEFINE_KEY_FN(key_writes_how, writes, how)
DEFINE_KEY_FN(key_check_subject, checks, subject)
DEFINE_KEY_FN(key_when_topic, whens, topic)
DEFINE_KEY_FN(key_trailing_labeled, trailings, labeled)

#undef DEFINE_KEY_FN

static int32_t key_place_converts(const MsfSemaTables *tables, uint32_t index) {
    const MsfSemaConverts *rule = &tables->converts[index];

    if (rule->operands || rule->forced || rule->ambiguous || rule->mixed || rule->with >= 0 ||
        rule->nas) {
        return -1;
    }

    return (int32_t)rule->node;
}

static int32_t key_as_converts(const MsfSemaTables *tables, uint32_t index) {
    return tables->converts[index].nas ? (int32_t)tables->converts[index].node : -1;
}

static int32_t key_joined_converts(const MsfSemaTables *tables, uint32_t index) {
    return tables->converts[index].joined ? (int32_t)tables->converts[index].node : -1;
}

static int32_t key_mixed_converts(const MsfSemaTables *tables, uint32_t index) {
    return tables->converts[index].mixed ? (int32_t)tables->converts[index].node : -1;
}


static void compile_chain_indices(const Reader *reader, MsfSemaTables *tables) {
    uint32_t nnodes = reader->syntax->nnodes;
    uint32_t nkinds = reader->lexer->nkinds;

    tables->by_scope = build_chain_index(reader, tables, "scopes", nnodes, tables->nscopes,
                                         key_scope_node);
    tables->by_declare = build_chain_index(reader, tables, "declares", nnodes, tables->ndeclares,
                                           key_declare_node);
    tables->by_pattern = build_chain_index(reader, tables, "patterns", nnodes, tables->npatterns,
                                           key_pattern_node);
    tables->by_skip = build_chain_index(reader, tables, "skips", nnodes, tables->nskips,
                                        key_skip_node);
    tables->by_implicit = build_chain_index(reader, tables, "implicits", nnodes, tables->nimplicits,
                                            key_implicit_node);
    tables->by_members = build_chain_index(reader, tables, "members", nnodes, tables->nmembers,
                                           key_members_node);
    tables->by_alias = build_chain_index(reader, tables, "aliases", nnodes, tables->naliases,
                                         key_alias_node);
    tables->by_same = build_chain_index(reader, tables, "sames", nnodes, tables->nsames,
                                        key_same_node);
    tables->by_typed = build_chain_index(reader, tables, "typeds", nnodes, tables->ntypeds,
                                         key_typed_node);
    tables->by_type_of = build_chain_index(reader, tables, "type_ofs", nnodes, tables->ntype_ofs,
                                           key_type_of_node);
    tables->by_step = build_chain_index(reader, tables, "steps", nnodes, tables->nsteps,
                                        key_step_node);
    tables->by_tuple = build_chain_index(reader, tables, "tuples", nnodes, tables->ntuples,
                                         key_tuple_node);
    tables->by_call = build_chain_index(reader, tables, "calls", nnodes, tables->ncalls,
                                        key_call_node);
    tables->by_call_arg = build_chain_index(reader, tables, "calls.arg", nnodes, tables->ncalls,
                                            key_call_arg);
    tables->by_trailing = build_chain_index(reader, tables, "trailings", nnodes, tables->ntrailings,
                                            key_trailing_node);
    tables->by_signature = build_chain_index(reader, tables, "signatures", nnodes,
                                             tables->nsignatures, key_signature_node);
    tables->by_signature_param = build_chain_index(reader, tables, "signatures.param", nnodes,
                                                   tables->nsignatures, key_signature_param);
    tables->by_expects = build_chain_index(reader, tables, "expects", nnodes, tables->nexpects,
                                           key_expects_node);
    tables->by_converts = build_chain_index(reader, tables, "converts", nnodes, tables->nconverts,
                                            key_converts_node);
    tables->by_needs = build_chain_index(reader, tables, "needs", nnodes, tables->nneeds,
                                         key_needs_node);
    tables->by_fixity = build_chain_index(reader, tables, "fixities", nnodes, tables->nfixities,
                                          key_fixity_node);
    tables->by_kind_rule = build_chain_index(reader, tables, "kinds", nnodes, tables->nkinds,
                                             key_kind_rule_node);
    tables->by_conforms_rule = build_chain_index(reader, tables, "conforms", nnodes,
                                                 tables->nconforms, key_conforms_rule_node);
    tables->by_twins = build_chain_index(reader, tables, "twins", nnodes, tables->ntwins,
                                         key_twins_node);
    tables->by_redeclare = build_chain_index(reader, tables, "redeclares", nnodes,
                                             tables->nredeclares, key_redeclare_node);
    tables->by_unused = build_chain_index(reader, tables, "unuseds", nnodes, tables->nunuseds,
                                          key_unused_node);
    tables->by_writes_node = build_chain_index(reader, tables, "writes.node", nnodes,
                                               tables->nwrites, key_writes_node);
    tables->by_literal_node = build_chain_index(reader, tables, "literals.node", nnodes,
                                                tables->nliterals, key_literal_node);
    tables->by_succeeds = build_chain_index(reader, tables, "succeeds", nnodes, tables->nsucceeds,
                                            key_succeeds_node);

    tables->by_literal_token = build_chain_index(reader, tables, "literals.token_kind", nkinds,
                                                 tables->nliterals, key_literal_token);
    tables->by_writes_how = build_chain_index(reader, tables, "writes.how", MSF_SEMA_NWRITES_HOW,
                                              tables->nwrites, key_writes_how);
    tables->by_check_subject = build_chain_index(reader, tables, "checks.subject",
                                                 MSF_SEMA_NCHECK_SUBJECTS, tables->nchecks,
                                                 key_check_subject);
    tables->by_when_topic = build_chain_index(reader, tables, "whens.topic", MSF_SEMA_NWHEN_TOPICS,
                                              tables->nwhens, key_when_topic);
    tables->by_trailing_labeled = build_chain_index(reader, tables, "trailings.labeled", nnodes,
                                                    tables->ntrailings, key_trailing_labeled);
    tables->by_place_converts = build_chain_index(reader, tables, "converts.place", nnodes,
                                                  tables->nconverts, key_place_converts);
    tables->by_as_converts = build_chain_index(reader, tables, "converts.as", nnodes,
                                               tables->nconverts, key_as_converts);
    tables->by_joined_converts = build_chain_index(reader, tables, "converts.joined", nnodes,
                                                   tables->nconverts, key_joined_converts);
    tables->by_mixed_converts = build_chain_index(reader, tables, "converts.mixed", nnodes,
                                                  tables->nconverts, key_mixed_converts);
}


/* ============================================================
 * NODE-KIND BITSETS AND WILDCARD TABLES
 * ============================================================ */

static bool selector_list_has_kind(const MsfSemaTables *tables, MsfSemaList list, uint32_t kind) {
    for (uint32_t index = 0; index < list.n; index++) {
        const MsfSemaSelector *sel = &tables->selectors[list.at + index];

        if (sel->what == MSF_SEMA_KIND && sel->id == kind) {
            return true;
        }
    }

    return false;
}


static void mark_kind_list(const Reader *reader, const MsfSemaTables *tables, uint32_t *flags,
                           uint32_t nnodes, MsfSemaList list, uint32_t bit, const char *what) {
    for (uint32_t index = 0; index < list.n; index++) {
        const MsfSemaSelector *sel = &tables->selectors[list.at + index];

        if (sel->what != MSF_SEMA_KIND || sel->id >= nnodes) {
            die("%s: %s selector[%u] (%u, %u) is no node kind in 0..%u", reader->file, what, index,
                (unsigned)sel->what, (unsigned)sel->id, nnodes);
        }

        flags[sel->id] |= bit;
    }
}


static void compile_node_kind_flags(const Reader *reader, MsfSemaTables *tables) {
    uint32_t nnodes = reader->syntax->nnodes;
    uint32_t *flags = nnodes ? xcalloc(nnodes, sizeof *flags) : NULL;

    mark_kind_list(reader, tables, flags, nnodes, tables->chains, MSF_SEMA_NK_CHAIN, "chains");
    mark_kind_list(reader, tables, flags, nnodes, reader->applies, MSF_SEMA_NK_APPLY, "applies");
    mark_kind_list(reader, tables, flags, nnodes, reader->apply_literals,
                   MSF_SEMA_NK_APPLY_LITERAL, "apply_literals");
    mark_kind_list(reader, tables, flags, nnodes, reader->contextuals, MSF_SEMA_NK_CONTEXTUAL,
                   "contextuals");
    mark_kind_list(reader, tables, flags, nnodes, reader->optional_kinds, MSF_SEMA_NK_OPTIONAL,
                   "optional_kinds");
    mark_kind_list(reader, tables, flags, nnodes, reader->implicit_kinds, MSF_SEMA_NK_IMPLICIT_OPT,
                   "implicit_kinds");
    mark_kind_list(reader, tables, flags, nnodes, reader->metatype_kinds, MSF_SEMA_NK_METATYPE,
                   "metatype_kinds");
    mark_kind_list(reader, tables, flags, nnodes, tables->arguments, MSF_SEMA_NK_ARGUMENTS,
                   "arguments");
    mark_kind_list(reader, tables, flags, nnodes, reader->throughs, MSF_SEMA_NK_THROUGH,
                   "throughs");
    mark_kind_list(reader, tables, flags, nnodes, reader->through_exprs, MSF_SEMA_NK_THROUGH_EXPR,
                   "through_exprs");
    mark_kind_list(reader, tables, flags, nnodes, reader->through_optional_kinds,
                   MSF_SEMA_NK_THROUGH_OPT, "through_optional_kinds");
    mark_kind_list(reader, tables, flags, nnodes, tables->closures, MSF_SEMA_NK_CLOSURE,
                   "closures");
    mark_kind_list(reader, tables, flags, nnodes, tables->bounds, MSF_SEMA_NK_BOUND, "bounds");
    mark_kind_list(reader, tables, flags, nnodes, tables->equates, MSF_SEMA_NK_EQUATE, "equates");
    mark_kind_list(reader, tables, flags, nnodes, tables->typedthrow.kinds, MSF_SEMA_NK_TYPEDTHROW,
                   "typedthrow.kinds");
    mark_kind_list(reader, tables, flags, nnodes, reader->through_pack_elements,
                   MSF_SEMA_NK_THROUGH_PACK_ELEM, "through_pack_elements");
    mark_kind_list(reader, tables, flags, nnodes, reader->through_pack_expansions,
                   MSF_SEMA_NK_THROUGH_PACK_EXP, "through_pack_expansions");
    mark_kind_list(reader, tables, flags, nnodes, tables->typedthrow.except,
                   MSF_SEMA_NK_TYPEDTHROW_EXCEPT, "typedthrow.except");
    for (uint32_t k = 0; k < nnodes; k++) {
        if (msf_sema_chain_first(&tables->by_tuple, (int32_t)k) >= 0) {
            flags[k] |= MSF_SEMA_NK_TUPLE;
        }
        if (msf_sema_chain_first(&tables->by_literal_node, (int32_t)k) >= 0) {
            flags[k] |= MSF_SEMA_NK_LITERAL;
        }
        bool has_joined = msf_sema_chain_first(&tables->by_joined_converts, (int32_t)k) >= 0;
        for (int32_t r = msf_sema_chain_first(&tables->by_expects, (int32_t)k); r >= 0;
             r = tables->by_expects.next[r]) {
            const MsfSemaExpects *expects = &tables->expects[r];
            if (expects->outer && expects->with < 0) {
                if (expects->kids && !expects->alone) {
                    flags[k] |= MSF_SEMA_NK_OUTER;
                }
                if (expects->alone) {
                    flags[k] |= MSF_SEMA_NK_OUTER_ALONE;
                }
                if (has_joined && !expects->kids && !expects->alone) {
                    flags[k] |= MSF_SEMA_NK_OUTER_BRANCH;
                }
            }
            if (tables->typedthrow.diag >= 0 && expects->from == tables->typedthrow.field &&
                expects->nmatch == 0) {
                flags[k] |= MSF_SEMA_NK_THROWS_VALUE;
            }
        }
        for (int32_t r = msf_sema_chain_first(&tables->by_typed, (int32_t)k); r >= 0;
             r = tables->by_typed.next[r]) {
            if (tables->typeds[r].how == MSF_SEMA_TYPED_MATCHED) {
                flags[k] |= MSF_SEMA_NK_BINDING_MATCHED;
                break;
            }
        }
        for (int32_t r = msf_sema_chain_first(&tables->by_skip, (int32_t)k); r >= 0;
             r = tables->by_skip.next[r]) {
            if (tables->skips[r].deep) {
                flags[k] |= MSF_SEMA_NK_SKIP_DEEP;
            } else if (!tables->skips[r].fields.n) {
                flags[k] |= MSF_SEMA_NK_SKIP_WHOLE;
            }
        }
        for (int32_t r = msf_sema_chain_first(&tables->by_writes_node, (int32_t)k); r >= 0;
             r = tables->by_writes_node.next[r]) {
            if (tables->writes[r].how == MSF_SEMA_WRITES_ARGUMENT) {
                flags[k] |= MSF_SEMA_NK_WRITES_ARGUMENT;
                break;
            }
        }
    }
    if (tables->keypath.node >= 0 && (uint32_t)tables->keypath.node < nnodes) {
        flags[tables->keypath.node] |= MSF_SEMA_NK_KEYPATH;
    }
    for (uint32_t f = 0; f < tables->nfacts; f++) {
        const MsfSemaFact *fact = &tables->facts[f];
        if (fact->attributed_kind >= 0 && msf_sema_facts_any(fact->attributed_facts)) {
            if ((uint32_t)fact->attributed_kind >= nnodes) {
                die("%s: facts[%u] attributed_kind %d out of range 0..%u", reader->file, f,
                    (int)fact->attributed_kind, nnodes);
            }
            flags[fact->attributed_kind] |= MSF_SEMA_NK_ATTRIBUTED;
        }
    }

    tables->node_kind_flags = flags;
    tables->nnode_kind_flags = nnodes;
}


static void compile_unfounds(const Reader *reader, MsfSemaTables *tables) {
    uint32_t nnodes = reader->syntax->nnodes;

    if ((size_t)tables->nunfounds > (size_t)INT32_MAX) {
        die("%s: unfounds has %u rules (exceeds int32_t index limit)", reader->file,
            tables->nunfounds);
    }

    for (uint32_t r = 0; r < tables->nunfounds; r++) {
        if (tables->unfounds[r].node >= 0 && (uint32_t)tables->unfounds[r].node >= nnodes) {
            die("%s: unfounds[%u] node kind %d out of range 0..%u", reader->file, r,
                (int)tables->unfounds[r].node, nnodes);
        }
    }

    uint32_t *offs = nnodes ? xcalloc(nnodes + 1, sizeof *offs) : NULL;
    VEC(int32_t) rules = { 0 };

    for (uint32_t kind = 0; kind < nnodes; kind++) {
        offs[kind] = (uint32_t)rules.n;

        for (uint32_t r = 0; r < tables->nunfounds; r++) {
            if (tables->unfounds[r].node == (int16_t)kind || tables->unfounds[r].node < 0) {
                if (rules.n == UINT32_MAX) {
                    die("%s: unfound_rules exceeds uint32_t limit", reader->file);
                }
                VPUSH(rules, (int32_t)r);
            }
        }
    }

    if (nnodes) {
        offs[nnodes] = (uint32_t)rules.n;
    }

    tables->unfound_offs = offs;
    tables->nunfound_offs = nnodes ? nnodes + 1 : 0;
    tables->unfound_rules = rules.v;
    tables->nunfound_rules = (uint32_t)rules.n;
}


/* ============================================================
 * CONTEXTS, RESETS, AND CHECK FLAG CLOSURES
 * ============================================================ */

static void compile_contexts_and_resets(const Reader *reader, MsfSemaTables *tables) {
    uint32_t nnodes = reader->syntax->nnodes;

    if ((size_t)tables->ncontexts > (size_t)INT32_MAX) {
        die("%s: contexts has %u rules (exceeds int32_t index limit)", reader->file,
            tables->ncontexts);
    }

    uint32_t *offs = nnodes ? xcalloc(nnodes + 1, sizeof *offs) : NULL;
    MsfSemaFlags *ctx_masks = nnodes ? xcalloc(nnodes, sizeof *ctx_masks) : NULL;
    VEC(int32_t) rules = { 0 };

    for (uint32_t kind = 0; kind < nnodes; kind++) {
        offs[kind] = (uint32_t)rules.n;

        for (uint32_t c = 0; c < tables->ncontexts; c++) {
            const MsfSemaContext *ctx = &tables->contexts[c];

            if (ctx->flag >= MSF_SEMA_MAX_FLAGS) {
                die("%s: contexts[%u] flag %u out of range", reader->file, c, (unsigned)ctx->flag);
            }

            if (ctx->kinds.n == 0 || selector_list_has_kind(tables, ctx->kinds, kind)) {
                if (rules.n == UINT32_MAX) {
                    die("%s: context_rules exceeds uint32_t limit", reader->file);
                }

                VPUSH(rules, (int32_t)c);
                ctx_masks[kind] = msf_sema_flags_or(ctx_masks[kind], msf_sema_flag(ctx->flag));
            }
        }
    }

    if (nnodes) {
        offs[nnodes] = (uint32_t)rules.n;
    }

    tables->context_offs = offs;
    tables->ncontext_offs = nnodes ? nnodes + 1 : 0;
    tables->context_rules = rules.v;
    tables->ncontext_rules = (uint32_t)rules.n;
    tables->context_flag_mask_by_kind = ctx_masks;
    tables->ncontext_flag_mask_by_kind = nnodes;

    MsfSemaFlags *reset_by_kind = nnodes ? xcalloc(nnodes, sizeof *reset_by_kind) : NULL;

    for (size_t r = 0; r < reader->resets.n; r++) {
        const MsfSemaReset *reset = &reader->resets.v[r];

        for (uint32_t index = 0; index < reset->kinds.n; index++) {
            const MsfSemaSelector *sel = &tables->selectors[reset->kinds.at + index];

            if (sel->what != MSF_SEMA_KIND || sel->id >= nnodes) {
                die("%s: resets[%zu] selector[%u] is no node kind in 0..%u", reader->file, r, index,
                    nnodes);
            }

            reset_by_kind[sel->id] = msf_sema_flags_or(reset_by_kind[sel->id], reset->flags);
        }

        tables->reset_once_mask = msf_sema_flags_or(tables->reset_once_mask, reset->once);
        for (unsigned flag = 0; flag < MSF_SEMA_MAX_FLAGS; flag++) {
            if (msf_sema_flags_has(reset->once, (int)flag)) {
                tables->reset_once_hold[flag] =
                    msf_sema_flags_or(tables->reset_once_hold[flag], reset->once);
                tables->reset_close_by_flag[flag] =
                    msf_sema_flags_or(tables->reset_close_by_flag[flag], reset->flags);
            }
        }
    }

    tables->reset_flags_by_kind = reset_by_kind;
    tables->nreset_flags_by_kind = nnodes;

    MsfSemaFlags *needed = tables->nchecks ? xcalloc(tables->nchecks, sizeof *needed) : NULL;

    for (uint32_t c = 0; c < tables->nchecks; c++) {
        const MsfSemaCheck *check = &tables->checks[c];
        MsfSemaFlags need = msf_sema_flags_empty();

        for (uint32_t k = 0; k < check->nclauses; k++) {
            const MsfSemaClause *clause = &tables->clauses[check->clauses + k];

            need = msf_sema_flags_or(need, clause->flags);
            need = msf_sema_flags_or(need, clause->inside);
            need = msf_sema_flags_or(need, clause->outside);
            need = msf_sema_flags_or(need, clause->first);
            if (clause->at >= 0) {
                need = msf_sema_flags_or(need, msf_sema_flag((unsigned)clause->at));
            }
            if (clause->other >= 0) {
                need = msf_sema_flags_or(need, msf_sema_flag((unsigned)clause->other));
            }
            if (clause->third_path >= 0) {
                need = msf_sema_flags_or(need, msf_sema_flag((unsigned)clause->third_path));
            }
        }

        for (MsfSemaFlags more = need, before = msf_sema_flags_empty();
             !msf_sema_flags_eq(more, before);) {
            before = more;

            for (uint32_t ctx = 0; ctx < tables->ncontexts; ctx++) {
                if (msf_sema_flags_has(more, (int)tables->contexts[ctx].flag) &&
                    tables->contexts[ctx].after >= 0) {
                    more = msf_sema_flags_or(more, msf_sema_flag((unsigned)tables->contexts[ctx].after));
                }
            }

            for (size_t r = 0; r < reader->resets.n; r++) {
                MsfSemaFlags touched =
                    msf_sema_flags_or(reader->resets.v[r].once, reader->resets.v[r].flags);
                if (msf_sema_flags_some(more, touched)) {
                    more = msf_sema_flags_or(more, reader->resets.v[r].once);
                }
            }

            need = more;
        }

        needed[c] = need;
    }

    tables->check_needed_flags = needed;
    tables->ncheck_needed_flags = tables->nchecks;
}


/* ============================================================
 * FACT MASKS AND SINGLETON ROLES
 * ============================================================ */

static bool same_spelling_list(const MsfSemaTables *tables, MsfSemaList a, MsfSemaList b) {
    if (a.n != b.n) {
        return false;
    }

    for (uint32_t i = 0; i < a.n; i++) {
        uint32_t a_off = tables->spellings[2 * (a.at + i)];
        uint32_t a_len = tables->spellings[2 * (a.at + i) + 1];
        uint32_t b_off = tables->spellings[2 * (b.at + i)];
        uint32_t b_len = tables->spellings[2 * (b.at + i) + 1];

        if (a_len != b_len || memcmp(tables->text + a_off, tables->text + b_off, a_len) != 0) {
            return false;
        }
    }

    return true;
}


static MsfSemaFacts close_fact_deps(const MsfSemaTables *tables, MsfSemaFacts seed,
                                    bool include_inherits_and_attr) {
    for (bool more = msf_sema_facts_any(seed); more;) {
        more = false;
        for (uint32_t f = 0; f < tables->nfacts; f++) {
            const MsfSemaFact *fact = &tables->facts[f];
            MsfSemaFacts asks = msf_sema_facts_or(
                msf_sema_facts_or(fact->but, fact->has_all),
                msf_sema_facts_or(fact->has_none, fact->last_all)
            );
            asks = msf_sema_facts_or(asks, fact->around);
            if (include_inherits_and_attr) {
                asks = msf_sema_facts_or(
                    asks, msf_sema_facts_or(fact->inherits, fact->attributed_facts)
                );
            }
            if (!msf_sema_facts_has(seed, (int)f) && msf_sema_facts_some(asks, seed)) {
                seed = msf_sema_facts_or(seed, msf_sema_fact(f));
                more = true;
            }
        }
    }
    return seed;
}

static uint8_t subject_fact_modes(const MsfSemaTables *tables, uint8_t subj, MsfSemaFacts closure) {
    uint8_t modes = 0;
    if (!msf_sema_facts_any(closure)) {
        return 0;
    }
    for (uint8_t mode = 0; mode < 8; mode++) {
        bool strict = (mode & 1) != 0;
        bool enforced = (mode & 2) != 0;
        bool script = (mode & 4) != 0;
        bool active = false;
        for (int32_t c = msf_sema_chain_first(&tables->by_check_subject, subj);
             c >= 0 && !active; c = tables->by_check_subject.next[c]) {
            const MsfSemaCheck *chk = &tables->checks[c];
            bool asked = msf_sema_facts_some(chk->facts, closure) ||
                         msf_sema_facts_some(chk->but, closure);
            bool may_fire = false;
            for (uint32_t k = 0; k < chk->nclauses; k++) {
                const MsfSemaClause *cl = &tables->clauses[chk->clauses + k];
                asked |= msf_sema_facts_some(cl->facts, closure) ||
                         msf_sema_facts_some(cl->but, closure);
                may_fire |= cl->diag >= 0 && (!cl->strict || strict) &&
                            (!cl->enforced || enforced) && (!cl->script || script);
            }
            if (asked && may_fire) {
                active = true;
            }
        }
        if (active) {
            modes |= (uint8_t)(1u << mode);
        }
    }
    return modes;
}

static void compile_fact_masks_and_roles(const Reader *reader, MsfSemaTables *tables) {
    if (tables->nfacts > MSF_SEMA_MAX_FACTS) {
        die("%s: %u facts exceed MSF_SEMA_MAX_FACTS (%u)", reader->file, tables->nfacts,
            (unsigned)MSF_SEMA_MAX_FACTS);
    }

    MsfSemaFacts all = { { 0 } };
    MsfSemaFacts late = { { 0 } };
    MsfSemaFacts inherited = { { 0 } };
    MsfSemaFacts lacks = { { 0 } };
    MsfSemaFacts conforms = { { 0 } };
    MsfSemaFacts op_names = { { 0 } };
    MsfSemaFacts attributed = { { 0 } };

    for (uint32_t f = 0; f < tables->nfacts; f++) {
        const MsfSemaFact *fact = &tables->facts[f];
        MsfSemaFacts bit = msf_sema_fact(f);

        all = msf_sema_facts_or(all, bit);

        if (fact->concurrent || fact->placed) {
            late = msf_sema_facts_or(late, bit);
        }

        if (msf_sema_facts_any(fact->inherits)) {
            inherited = msf_sema_facts_or(inherited, bit);
        }

        if (fact->lacks.n) {
            lacks = msf_sema_facts_or(lacks, bit);
        }

        if (fact->conforms.n) {
            conforms = msf_sema_facts_or(conforms, bit);
        }

        if (fact->operator_name) {
            op_names = msf_sema_facts_or(op_names, bit);
        }

        if (fact->attributed_kind >= 0 && msf_sema_facts_any(fact->attributed_facts)) {
            attributed = msf_sema_facts_or(attributed, bit);
            inherited = msf_sema_facts_or(inherited, bit);
        }
    }

    inherited = close_fact_deps(tables, inherited, true);
    late = close_fact_deps(tables, late, true);
    MsfSemaFacts lacks_closure = close_fact_deps(tables, lacks, true);
    MsfSemaFacts conforms_closure = close_fact_deps(tables, conforms, true);

    MsfSemaFacts check_nodes = { { 0 } };
    for (int32_t c = msf_sema_chain_first(&tables->by_check_subject, MSF_SEMA_CHECK_NODES); c >= 0;
         c = tables->by_check_subject.next[c]) {
        check_nodes = msf_sema_facts_or(check_nodes,
                                        msf_sema_facts_or(tables->checks[c].facts,
                                                          tables->checks[c].but));
    }

    MsfSemaFacts check_writes = { { 0 } };
    for (int32_t c = msf_sema_chain_first(&tables->by_check_subject, MSF_SEMA_CHECK_WRITES); c >= 0;
         c = tables->by_check_subject.next[c]) {
        const MsfSemaCheck *chk = &tables->checks[c];
        check_writes = msf_sema_facts_or(check_writes, msf_sema_facts_or(chk->facts, chk->but));
        for (uint32_t k = 0; k < chk->nclauses; k++) {
            const MsfSemaClause *cl = &tables->clauses[chk->clauses + k];
            check_writes = msf_sema_facts_or(check_writes, msf_sema_facts_or(cl->facts, cl->but));
        }
    }

    tables->all_facts = all;
    tables->solver_late_facts = late;
    tables->inherited_facts = inherited;
    tables->operator_name_facts = op_names;
    tables->check_nodes_facts = check_nodes;
    tables->check_writes_facts = check_writes;
    tables->attributed_facts_mask = attributed;

    MsfSemaFlags holds_mask = msf_sema_flags_empty();
    for (uint8_t h = 0; h < tables->nholds; h++) {
        holds_mask = msf_sema_flags_or(holds_mask, msf_sema_flag(tables->holds[h].flag));
    }
    tables->all_holds_flags_mask = holds_mask;

    uint32_t rank_mask = 0;
    for (uint8_t i = 0; i < tables->nrank_by; i++) {
        rank_mask |= (uint32_t)1u << tables->rank_by[i];
    }
    tables->rank_by_mask = rank_mask;

    uint32_t exist_len = 0;
    if (tables->marks[MSF_SEMA_MARK_EXISTENTIAL].n > 0) {
        const uint32_t *sp = &tables->spellings[2 * tables->marks[MSF_SEMA_MARK_EXISTENTIAL].at];
        exist_len = sp[1];
        while (exist_len > 0 && tables->text[sp[0] + exist_len - 1] == ' ') {
            exist_len--;
        }
    }
    tables->existential_mark_trimmed_len = exist_len;

    if (tables->tops.n > 32) {
        die("%s: %u top types exceed 32-bit tops_existential_mask limit", reader->file,
            tables->tops.n);
    }
    uint32_t tops_ex_mask = 0;
    for (uint32_t t = 0; t < tables->tops.n; t++) {
        const uint32_t *top_sp = &tables->spellings[2 * (tables->tops.at + t)];
        bool erased = false;
        for (uint32_t e = 0; e + 1 < tables->erases.n; e += 2) {
            const uint32_t *er_sp = &tables->spellings[2 * (tables->erases.at + e)];
            if (top_sp[1] == er_sp[1] &&
                memcmp(tables->text + top_sp[0], tables->text + er_sp[0], top_sp[1]) == 0) {
                erased = true;
                break;
            }
        }
        if (!erased) {
            tops_ex_mask |= (uint32_t)1u << t;
        }
    }
    tables->tops_existential_mask = tops_ex_mask;

    bool levels_inferred = false;
    for (int32_t c = msf_sema_chain_first(&tables->by_check_subject, MSF_SEMA_CHECK_LEVELS);
         c >= 0 && !levels_inferred; c = tables->by_check_subject.next[c]) {
        const MsfSemaCheck *chk = &tables->checks[c];
        for (uint32_t k = 0; k < chk->nclauses; k++) {
            if (tables->clauses[chk->clauses + k].inferred) {
                levels_inferred = true;
                break;
            }
        }
    }
    tables->levels_asks_inferred = levels_inferred;

    if (tables->neffects > 8) {
        die("%s: %u effects exceed 8-bit effect mask limit", reader->file,
            (unsigned)tables->neffects);
    }

    MsfSemaFacts levels_mask = tables->levels.but;
    for (uint8_t idx = 0; idx < tables->levels.n && idx < MSF_SEMA_MAX_LEVELS; idx++) {
        if (tables->levels.fact[idx] >= 0) {
            levels_mask = msf_sema_facts_or(levels_mask,
                                            msf_sema_fact((unsigned)tables->levels.fact[idx]));
        }
    }
    tables->levels_facts_mask = levels_mask;

    VEC(uint16_t) lacks_ids = { 0 };
    VEC(uint16_t) conforms_ids = { 0 };
    for (uint32_t f = 0; f < tables->nfacts; f++) {
        if (tables->facts[f].lacks.n) {
            VPUSH(lacks_ids, (uint16_t)f);
        }
        if (tables->facts[f].conforms.n) {
            VPUSH(conforms_ids, (uint16_t)f);
        }
    }
    tables->lacks_fact_ids = lacks_ids.v;
    tables->nlacks_fact_ids = (uint32_t)lacks_ids.n;
    tables->conforms_fact_ids = conforms_ids.v;
    tables->nconforms_fact_ids = (uint32_t)conforms_ids.n;

    uint8_t throwing_mask = 0;
    for (uint32_t e = 0; e < tables->neffects; e++) {
        const MsfSemaEffect *eff = &tables->effects[e];
        const MsfSemaList infers = tables->typedthrow.infers;
        bool matches = false;
        for (uint32_t w = 0; w < eff->words.n && !matches; w++) {
            const uint32_t *own = &tables->spellings[2 * (eff->words.at + w)];
            for (uint32_t i = 0; i < infers.n; i++) {
                const uint32_t *inf = &tables->spellings[2 * (infers.at + i)];
                if (own[1] == inf[1] &&
                    memcmp(tables->text + own[0], tables->text + inf[0], own[1]) == 0) {
                    matches = true;
                    break;
                }
            }
        }
        if (matches) {
            throwing_mask |= (uint8_t)(1u << e);
        }
    }
    tables->throwing_effects_mask = throwing_mask;

    uint8_t *without_eff = tables->nfacts ? xcalloc(tables->nfacts, sizeof *without_eff) : NULL;
    for (uint32_t f = 0; f < tables->nfacts; f++) {
        const MsfSemaFact *fact = &tables->facts[f];
        uint8_t mask = 0;
        for (uint32_t e = 0; e < tables->neffects; e++) {
            const MsfSemaEffect *eff = &tables->effects[e];
            for (uint32_t w = 0; w < fact->without.n; w++) {
                const uint32_t *sp = &tables->spellings[2 * (fact->without.at + w)];
                if (sp[1] == eff->nword &&
                    memcmp(tables->text + sp[0], tables->text + eff->word, sp[1]) == 0) {
                    mask |= (uint8_t)(1u << e);
                    break;
                }
            }
        }
        without_eff[f] = mask;
    }
    tables->fact_without_effects = without_eff;
    tables->nfact_without_effects = tables->nfacts;

    for (uint8_t subj = 0; subj < MSF_SEMA_NCHECK_SUBJECTS; subj++) {
        tables->subject_lacks_modes[subj] = subject_fact_modes(tables, subj, lacks_closure);
        tables->subject_conforms_modes[subj] = subject_fact_modes(tables, subj, conforms_closure);
    }

    uint8_t ref_modes = 0;
    for (uint8_t mode = 0; mode < 8; mode++) {
        bool strict = (mode & 1) != 0;
        bool enforced = (mode & 2) != 0;
        bool script = (mode & 4) != 0;
        bool active = false;
        for (int32_t c = msf_sema_chain_first(&tables->by_check_subject, MSF_SEMA_CHECK_REFS);
             c >= 0 && !active; c = tables->by_check_subject.next[c]) {
            const MsfSemaCheck *chk = &tables->checks[c];
            for (uint32_t k = 0; k < chk->nclauses; k++) {
                const MsfSemaClause *cl = &tables->clauses[chk->clauses + k];
                if ((cl->changed || cl->unchanged) && (!cl->strict || strict) &&
                    (!cl->enforced || enforced) && (!cl->script || script)) {
                    active = true;
                    break;
                }
            }
        }
        if (active) {
            ref_modes |= (uint8_t)(1u << mode);
        }
    }
    tables->ref_changes_modes = ref_modes;

    uint32_t nnodes = reader->syntax->nnodes;
    MsfSemaFacts *fact_mask = nnodes ? xcalloc(nnodes, sizeof *fact_mask) : NULL;
    for (uint32_t f = 0; f < tables->nfacts; f++) {
        const MsfSemaFact *fact = &tables->facts[f];
        if (fact->conforms.n || fact->lacks.n) {
            continue;
        }
        MsfSemaFacts bit = msf_sema_fact(f);
        if (!fact->kinds.n) {
            for (uint32_t k = 0; k < nnodes; k++) {
                fact_mask[k] = msf_sema_facts_or(fact_mask[k], bit);
            }
        } else {
            for (uint32_t s = 0; s < fact->kinds.n; s++) {
                const MsfSemaSelector *sel = &tables->selectors[fact->kinds.at + s];
                if (sel->what == MSF_SEMA_KIND && sel->id < nnodes) {
                    fact_mask[sel->id] = msf_sema_facts_or(fact_mask[sel->id], bit);
                }
            }
        }
    }
    tables->fact_mask_by_kind = fact_mask;
    tables->nfact_mask_by_kind = nnodes;

    tables->numbered_implicit = -1;
    for (uint32_t r = 0; r < tables->nimplicits; r++) {
        if (tables->implicits[r].numbered) {
            if (tables->numbered_implicit >= 0) {
                die("%s: more than one `implicit numbered` rule", reader->file);
            }

            tables->numbered_implicit = (int32_t)r;
        }
    }

    tables->closure_head_type_of = -1;
    tables->param_words_type_of = -1;
    tables->isolated_type_fact = -1;
    for (uint32_t r = 0; r < tables->ntype_ofs; r++) {
        const MsfSemaTypeOf *rule = &tables->type_ofs[r];

        if (rule->how == MSF_SEMA_TYPE_FUNCTION && rule->params >= 0) {
            if (tables->closure_head_type_of >= 0) {
                die("%s: more than one `type ... function <params>` closure head rule",
                    reader->file);
            }
            tables->closure_head_type_of = (int32_t)r;
        }

        if (rule->how == MSF_SEMA_TYPE_FUNCTION && (rule->marks.n || rule->words.n)) {
            if (tables->param_words_type_of >= 0) {
                const MsfSemaTypeOf *prev = &tables->type_ofs[tables->param_words_type_of];
                if (!same_spelling_list(tables, prev->marks, rule->marks) ||
                    !same_spelling_list(tables, prev->words, rule->words)) {
                    die("%s: conflicting `type ... function` marks/words rules", reader->file);
                }
            } else {
                tables->param_words_type_of = (int32_t)r;
            }
        }

        if (rule->isolated_fact >= 0) {
            if (tables->isolated_type_fact >= 0 &&
                tables->isolated_type_fact != rule->isolated_fact) {
                die("%s: conflicting `type ... isolated` facts", reader->file);
            }
            tables->isolated_type_fact = rule->isolated_fact;
        }
    }

    if (tables->nsynthesizes > 32) {
        die("%s: more than 32 synthesizes rules (uint32_t mask limit)", reader->file);
    }
    tables->mutating_base_fact = -1;
    for (int32_t r = msf_sema_chain_first(&tables->by_writes_how, MSF_SEMA_WRITES_BASE);
         r >= 0; r = tables->by_writes_how.next[r]) {
        if (tables->writes[r].fact >= 0) {
            if (tables->mutating_base_fact >= 0 &&
                tables->mutating_base_fact != tables->writes[r].fact) {
                die("%s: conflicting `writes ... base` mutating facts", reader->file);
            }
            tables->mutating_base_fact = tables->writes[r].fact;
        }
    }

    tables->member_step_rule = -1;
    tables->curried_step_rule = -1;
    tables->onvalue_step_rule = -1;
    tables->values_converts_rule = -1;
    for (uint32_t c = 0; c < tables->nconverts; c++) {
        if (tables->converts[c].values.n > 0) {
            if (tables->values_converts_rule >= 0) {
                if (!same_spelling_list(tables, tables->converts[tables->values_converts_rule].values,
                                        tables->converts[c].values)) {
                    die("%s: conflicting `converts ... values` lists", reader->file);
                }
            } else {
                tables->values_converts_rule = (int32_t)c;
            }
        }
    }
    for (uint32_t r = 0; r < tables->nsteps; r++) {
        if (tables->steps[r].how != MSF_SEMA_STEP_MEMBER) {
            continue;
        }
        if (tables->member_step_rule >= 0) {
            die("%s: more than one `step ... member` rule", reader->file);
        }
        tables->member_step_rule = (int32_t)r;
        if (tables->steps[r].curried >= 0) {
            tables->curried_step_rule = (int32_t)r;
        }
        if (tables->steps[r].onvalue >= 0) {
            tables->onvalue_step_rule = (int32_t)r;
        }
    }

    tables->clauses_ask_uses = false;
    uint32_t *cl_bits = tables->nclauses ? xcalloc(tables->nclauses, sizeof *cl_bits) : NULL;
    for (uint32_t c = 0; c < tables->nclauses; c++) {
        const MsfSemaClause *cl = &tables->clauses[c];
        tables->clauses_ask_uses |= cl->use != 0;
        uint32_t bits = 0;
        if (cl->alone)       bits |= MSF_SEMA_CLREQ_ALONE;
        if (cl->closed)      bits |= MSF_SEMA_CLREQ_CLOSED;
        if (cl->script)      bits |= MSF_SEMA_CLREQ_SCRIPT;
        if (cl->strict)      bits |= MSF_SEMA_CLREQ_STRICT;
        if (cl->enforced)    bits |= MSF_SEMA_CLREQ_ENFORCED;
        if (cl->changed)     bits |= MSF_SEMA_CLREQ_CHANGED;
        if (cl->unchanged)   bits |= MSF_SEMA_CLREQ_UNCHANGED;
        if (cl->final)       bits |= MSF_SEMA_CLREQ_FINAL;
        if (cl->elsewhere)   bits |= MSF_SEMA_CLREQ_ELSEWHERE;
        if (cl->member)      bits |= MSF_SEMA_CLREQ_MEMBER;
        if (cl->top)         bits |= MSF_SEMA_CLREQ_TOP;
        if (cl->other_base)  bits |= MSF_SEMA_CLREQ_OTHER_BASE;
        if (cl->through)     bits |= MSF_SEMA_CLREQ_THROUGH;
        if (cl->subscripted) bits |= MSF_SEMA_CLREQ_SUBSCRIPTED;
        if (cl->implicit)    bits |= MSF_SEMA_CLREQ_IMPLICIT;
        if (cl->written)     bits |= MSF_SEMA_CLREQ_WRITTEN;
        if (cl->inferred)    bits |= MSF_SEMA_CLREQ_INFERRED;
        if (cl->unit)        bits |= MSF_SEMA_CLREQ_UNIT;
        if (cl->nonunit)     bits |= MSF_SEMA_CLREQ_NONUNIT;
        if (cl->unconsumed)  bits |= MSF_SEMA_CLREQ_UNCONSUMED;
        cl_bits[c] = bits;
    }
    tables->clause_req_bits = cl_bits;
    tables->nclause_req_bits = tables->nclauses;
}


/* ============================================================
 * AOT 2D `when convert` DISPATCH TABLE
 * ============================================================ */

static bool convert_words_possible_for_classes(uint32_t words, uint32_t have_cls,
                                               uint32_t want_cls) {
    bool have_opt = have_cls == MSF_SEMA_CVCLS_OPTIONAL ||
                    have_cls == MSF_SEMA_CVCLS_OPTIONAL_NONE;
    bool want_opt = want_cls == MSF_SEMA_CVCLS_OPTIONAL ||
                    want_cls == MSF_SEMA_CVCLS_OPTIONAL_NONE;

    if ((words & MSF_SEMA_CV_HAVE_OPTIONAL) && !have_opt) return false;
    if ((words & MSF_SEMA_CV_WANT_OPTIONAL) && !want_opt) return false;
    if ((words & MSF_SEMA_CV_HAVE_NONE) && have_cls != MSF_SEMA_CVCLS_OPTIONAL_NONE) return false;
    if ((words & MSF_SEMA_CV_HAVE_FUNCTION) && have_cls != MSF_SEMA_CVCLS_FUNCTION) return false;
    if ((words & MSF_SEMA_CV_WANT_FUNCTION) && want_cls != MSF_SEMA_CVCLS_FUNCTION) return false;
    if ((words & MSF_SEMA_CV_HAVE_TUPLE) && have_cls != MSF_SEMA_CVCLS_TUPLE) return false;
    if ((words & MSF_SEMA_CV_WANT_TUPLE) && want_cls != MSF_SEMA_CVCLS_TUPLE) return false;
    if ((words & (MSF_SEMA_CV_HAVE_PARAMETER | MSF_SEMA_CV_BOUND)) &&
        have_cls != MSF_SEMA_CVCLS_ABSTRACT) return false;
    if ((words & MSF_SEMA_CV_WANT_PARAMETER) && want_cls != MSF_SEMA_CVCLS_ABSTRACT) return false;
    if ((words & MSF_SEMA_CV_HAVE_NOMINAL) &&
        have_cls != MSF_SEMA_CVCLS_NOMINAL && have_cls != MSF_SEMA_CVCLS_EXISTENTIAL) return false;
    if (words & MSF_SEMA_CV_WANT_NOMINAL) {
        if (words & MSF_SEMA_CV_HAVE_NONE) {
            if (want_cls != MSF_SEMA_CVCLS_NOMINAL) return false;
        } else if (want_cls != MSF_SEMA_CVCLS_NOMINAL && want_cls != MSF_SEMA_CVCLS_EXISTENTIAL) {
            return false;
        }
    }
    if ((words & MSF_SEMA_CV_HAVE_BOTTOM) && have_cls != MSF_SEMA_CVCLS_NOMINAL) return false;
    if ((words & (MSF_SEMA_CV_COVARIANT | MSF_SEMA_CV_WANT_ERASING)) &&
        want_cls != MSF_SEMA_CVCLS_NOMINAL) return false;
    if ((words & MSF_SEMA_CV_SAME) && have_cls != want_cls && !(have_opt && want_opt)) {
        return false;
    }
    return true;
}

static void compile_when_convert_dispatch(MsfSemaTables *tables) {
    uint32_t ncells = MSF_SEMA_NCVCLS * MSF_SEMA_NCVCLS;
    uint32_t *offs = xcalloc(ncells + 1, sizeof *offs);
    VEC(int32_t) rules = { 0 };

    for (uint32_t have_cls = 0; have_cls < MSF_SEMA_NCVCLS; have_cls++) {
        for (uint32_t want_cls = 0; want_cls < MSF_SEMA_NCVCLS; want_cls++) {
            uint32_t cell = have_cls * MSF_SEMA_NCVCLS + want_cls;
            offs[cell] = (uint32_t)rules.n;

            for (int32_t r = msf_sema_chain_first(&tables->by_when_topic, MSF_SEMA_WHEN_CONVERT);
                 r >= 0; r = tables->by_when_topic.next[r]) {
                if (convert_words_possible_for_classes(tables->whens[r].words, have_cls,
                                                       want_cls)) {
                    VPUSH(rules, r);
                }
            }
        }
    }

    offs[ncells] = (uint32_t)rules.n;
    tables->convert_offs = offs;
    tables->nconvert_offs = ncells + 1;
    tables->convert_rules = rules.v;
    tables->nconvert_rules = (uint32_t)rules.n;

    tables->optional_place_unwraps = false;
    for (int32_t r = msf_sema_chain_first(&tables->by_when_topic, MSF_SEMA_WHEN_CONVERT);
         r >= 0; r = tables->by_when_topic.next[r]) {
        const MsfSemaWhen *line = &tables->whens[r];
        if ((line->words & ~MSF_SEMA_CV_WANT_OPTIONAL) == 0) {
            tables->optional_place_unwraps = line->result == MSF_SEMA_SAYS_UNWRAP;
            break;
        }
    }
}


/* ============================================================
 * PREFILTERED RULE SUBSETS, SELECTOR BITSETS, FACT OPS, VOCAB
 * ============================================================ */

static void compile_rule_subsets(const Reader *reader, MsfSemaTables *tables) {
    uint32_t nnodes = reader->syntax->nnodes;
    int32_t *alone_by_kind = nnodes ? xcalloc(nnodes, sizeof *alone_by_kind) : NULL;

    for (uint32_t kind = 0; kind < nnodes; kind++) {
        int32_t match = -1;

        for (int32_t r = msf_sema_chain_first(&tables->by_converts, (int32_t)kind); r >= 0;
             r = tables->by_converts.next[r]) {
            if (tables->converts[r].alone && !tables->converts[r].in.n &&
                tables->converts[r].with < 0) {
                match = r;
                break;
            }
        }

        alone_by_kind[kind] = match;
    }
    tables->alone_converts_by_kind = alone_by_kind;
    tables->nalone_converts_by_kind = nnodes;

    VEC(int32_t) as_rules = { 0 };
    VEC(int32_t) as_but = { 0 };
    for (uint32_t r = 0; r < tables->nconverts; r++) {
        const MsfSemaConverts *rule = &tables->converts[r];

        if (rule->nas) {
            VPUSH(as_rules, (int32_t)r);
            if (rule->nbut && rule->but_diag >= 0) {
                VPUSH(as_but, (int32_t)r);
            }
        }
    }
    tables->as_converts_rules = as_rules.v;
    tables->nas_converts_rules = (uint32_t)as_rules.n;
    tables->as_but_converts = as_but.v;
    tables->nas_but_converts = (uint32_t)as_but.n;

    VEC(int32_t) named_types = { 0 };
    tables->convention_type_of = -1;
    for (uint32_t r = 0; r < tables->ntype_ofs; r++) {
        const MsfSemaTypeOf *rule = &tables->type_ofs[r];

        if (rule->how == MSF_SEMA_TYPE_NAMED && rule->names.n > 0) {
            VPUSH(named_types, (int32_t)r);
        }
        if (rule->convention_words.n >= 2) {
            if (tables->convention_type_of >= 0) {
                if (!same_spelling_list(tables,
                                        tables->type_ofs[tables->convention_type_of].convention_words,
                                        rule->convention_words)) {
                    die("%s: conflicting `type ... convention` word lists", reader->file);
                }
            } else {
                tables->convention_type_of = (int32_t)r;
            }
        }
    }
    tables->named_type_ofs = named_types.v;
    tables->nnamed_type_ofs = (uint32_t)named_types.n;

    VEC(int32_t) val_twins = { 0 };
    for (uint32_t r = 0; r < tables->ntwins; r++) {
        if (tables->twins[r].value.n > 0) {
            VPUSH(val_twins, (int32_t)r);
        }
    }
    tables->value_twins = val_twins.v;
    tables->nvalue_twins = (uint32_t)val_twins.n;

    VEC(int32_t) implied_synth = { 0 };
    VEC(int32_t) plain_implied_synth = { 0 };
    for (uint32_t r = 0; r < tables->nsynthesizes; r++) {
        const MsfSemaSynthesizes *rule = &tables->synthesizes[r];

        if (rule->implied) {
            VPUSH(implied_synth, (int32_t)r);
            if (!rule->members && rule->with < 0) {
                if (r >= 32) {
                    die("%s: plain implied synthesizes rule %u exceeds 32-bit runtime bitmask",
                        reader->file, r);
                }
                VPUSH(plain_implied_synth, (int32_t)r);
            }
        }
    }
    tables->implied_synthesizes = implied_synth.v;
    tables->nimplied_synthesizes = (uint32_t)implied_synth.n;
    tables->plain_implied_synthesizes = plain_implied_synth.v;
    tables->nplain_implied_synthesizes = (uint32_t)plain_implied_synth.n;

    tables->itself_implicit = -1;
    tables->has_itself_parameter = false;
    for (uint32_t r = 0; r < tables->nimplicits; r++) {
        if (tables->implicits[r].itself) {
            if (tables->itself_implicit >= 0) {
                const MsfSemaImplicit *prev = &tables->implicits[tables->itself_implicit];
                const MsfSemaImplicit *cur = &tables->implicits[r];
                if (prev->ntext != cur->ntext ||
                    (prev->ntext &&
                     memcmp(tables->text + prev->text, tables->text + cur->text, prev->ntext) != 0)) {
                    die("%s: conflicting `implicit ... itself` names", reader->file);
                }
            } else {
                tables->itself_implicit = (int32_t)r;
            }
        }
        if (tables->implicits[r].itself_parameter) {
            tables->has_itself_parameter = true;
        }
    }
}

typedef struct {
    uint64_t *v;
    size_t n, cap;
} SelectorBitRows;

static void mark_selector_list(const Reader *reader, const MsfSemaTables *tables,
                               SelectorBitRows *rows, uint16_t *row_of, uint32_t *seen_len,
                               MsfSemaList list, const char *what) {
    if (!list.n) {
        return;
    }
    if (list.at >= tables->nselectors || list.n > tables->nselectors - list.at) {
        die("%s: %s selector list (%u, %u) out of bounds %u", reader->file, what, list.at, list.n,
            tables->nselectors);
    }
    if (seen_len[list.at]) {
        if (seen_len[list.at] != list.n) {
            die("%s: %s selector list at %u aliases another list of length %u vs %u", reader->file,
                what, list.at, seen_len[list.at], list.n);
        }
        return;
    }
    seen_len[list.at] = list.n;

    uint8_t list_what = 0;
    uint64_t words[MSF_SEMA_SEL_WORDS] = { 0 };
    for (uint32_t index = 0; index < list.n; index++) {
        const MsfSemaSelector *sel = &tables->selectors[list.at + index];

        if (sel->what != MSF_SEMA_KIND && sel->what != MSF_SEMA_FIELD) {
            /* Non-ID selectors (HAVING/LEAVES/KIDS): keep UINT16_MAX so runtime uses full scan. */
            return;
        }
        if (list_what == 0) {
            list_what = sel->what;
        } else if (sel->what != list_what) {
            /* Heterogeneous KIND + FIELD list: keep UINT16_MAX so ID namespaces never collide. */
            return;
        }
        if (sel->id >= MSF_SEMA_SEL_WORDS * 64) {
            die("%s: %s selector id %u exceeds MSF_SEMA_SEL_WORDS capacity (%u)", reader->file,
                what, (unsigned)sel->id, (unsigned)(MSF_SEMA_SEL_WORDS * 64));
        }
        words[sel->id / 64] |= (uint64_t)1 << (sel->id % 64);
    }

    uint32_t nrows = (uint32_t)(rows->n / MSF_SEMA_SEL_WORDS);
    for (uint32_t r = 0; r < nrows; r++) {
        if (memcmp(&rows->v[(size_t)r * MSF_SEMA_SEL_WORDS], words, sizeof words) == 0) {
            row_of[list.at] = (uint16_t)r;
            return;
        }
    }

    if (nrows >= UINT16_MAX) {
        die("%s: unique selector bitset rows exceed uint16_t limit", reader->file);
    }
    row_of[list.at] = (uint16_t)nrows;
    for (uint32_t w = 0; w < MSF_SEMA_SEL_WORDS; w++) {
        VPUSH(*rows, words[w]);
    }
}

static void compile_selector_bits(const Reader *reader, MsfSemaTables *tables) {
    SelectorBitRows rows = { 0 };
    uint16_t *row_of = tables->nselectors ? xcalloc(tables->nselectors, sizeof *row_of) : NULL;
    uint32_t *seen_len = tables->nselectors ? xcalloc(tables->nselectors, sizeof *seen_len) : NULL;
    for (uint32_t i = 0; i < tables->nselectors; i++) {
        row_of[i] = UINT16_MAX;
    }

    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->chains, "chains");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->arguments, "arguments");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->closures, "closures");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->bounds, "bounds");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->equates, "equates");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->typedthrow.kinds,
                       "typedthrow.kinds");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->typedthrow.except,
                       "typedthrow.except");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->conditional.branches,
                       "conditional.branches");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->builder.kinds,
                       "builder.kinds");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->keypath.rootless_in,
                       "keypath.rootless_in");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->typevalue.within,
                       "typevalue.within");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->typevalue.unless,
                       "typevalue.unless");
    mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->levels.around,
                       "levels.around");
    for (uint32_t i = 0; i < tables->neffects; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->effects[i].kinds,
                           "effects.kinds");
    }
    for (uint32_t i = 0; i < tables->nscopes; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->scopes[i].over,
                           "scopes.over");
    }
    for (uint32_t i = 0; i < tables->ndeclares; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->declares[i].fields,
                           "declares.fields");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->declares[i].after,
                           "declares.after");
    }
    for (uint32_t i = 0; i < tables->nskips; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->skips[i].fields,
                           "skips.fields");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->skips[i].except,
                           "skips.except");
    }
    for (uint32_t i = 0; i < tables->nimplicits; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->implicits[i].past,
                           "implicits.past");
        mark_selector_list(reader, tables, &rows, row_of, seen_len,
                           tables->implicits[i].from_around, "implicits.from_around");
    }
    for (uint32_t i = 0; i < tables->nredeclares; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->redeclares[i].branches,
                           "redeclares.branches");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->redeclares[i].fields,
                           "redeclares.fields");
    }
    for (uint32_t i = 0; i < tables->nunuseds; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->unuseds[i].in,
                           "unuseds.in");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->unuseds[i].except,
                           "unuseds.except");
    }
    for (uint32_t i = 0; i < tables->ncalls; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->calls[i].unlabeled,
                           "calls.unlabeled");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->calls[i].within,
                           "calls.within");
    }
    for (uint32_t i = 0; i < tables->nexpects; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->expects[i].around,
                           "expects.around");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->expects[i].in,
                           "expects.in");
    }
    for (uint32_t i = 0; i < tables->nconverts; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->converts[i].in,
                           "converts.in");
    }
    for (uint32_t i = 0; i < tables->ninherits; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->inherits[i].past,
                           "inherits.past");
    }
    for (uint32_t i = 0; i < tables->nliterals; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->literals[i].capture_maybe,
                           "literals.capture_maybe");
    }
    for (uint32_t i = 0; i < tables->nfacts; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->facts[i].fields,
                           "facts.fields");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->facts[i].kinds,
                           "facts.kinds");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->facts[i].alone,
                           "facts.alone");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->facts[i].alone_but,
                           "facts.alone_but");
    }
    for (uint32_t i = 0; i < tables->ncontexts; i++) {
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->contexts[i].kinds,
                           "contexts.kinds");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->contexts[i].except,
                           "contexts.except");
        mark_selector_list(reader, tables, &rows, row_of, seen_len, tables->contexts[i].when_kinds,
                           "contexts.when_kinds");
    }

    free(seen_len);
    tables->selector_bits = rows.v;
    tables->nselector_bits = (uint32_t)rows.n;
    tables->selector_bit_row = row_of;
    tables->nselector_bit_row = tables->nselectors;
}

static void compile_fact_op_bits(MsfSemaTables *tables) {
    uint32_t *op_bits = tables->nfacts ? xcalloc(tables->nfacts, sizeof *op_bits) : NULL;

    for (uint32_t f = 0; f < tables->nfacts; f++) {
        const MsfSemaFact *fact = &tables->facts[f];
        uint32_t ops = 0;

        if (fact->kinds.n)                               ops |= MSF_SEMA_FOP_KINDS;
        if (fact->conforms.n || fact->lacks.n)           ops |= MSF_SEMA_FOP_BLOCKED_TYPE;
        if (fact->names_target || fact->newer || fact->reached)
                                                         ops |= MSF_SEMA_FOP_TARGET;
        if (msf_sema_facts_any(fact->around))            ops |= MSF_SEMA_FOP_AROUND;
        if (msf_sema_facts_any(fact->inherits))          ops |= MSF_SEMA_FOP_INHERITS;
        if (fact->attributed_kind >= 0 && msf_sema_facts_any(fact->attributed_facts))
                                                         ops |= MSF_SEMA_FOP_ATTRIBUTED;
        if (fact->concurrent || fact->placed)            ops |= MSF_SEMA_FOP_PLACED;
        if (fact->alone.n)                               ops |= MSF_SEMA_FOP_ALONE;
        if (fact->of.n)                                  ops |= MSF_SEMA_FOP_OF;
        if (fact->spellings.n)                           ops |= MSF_SEMA_FOP_SPELLINGS;
        if (fact->fields.n)                              ops |= MSF_SEMA_FOP_FIELDS;
        if (fact->before.n)                              ops |= MSF_SEMA_FOP_BEFORE;
        if (fact->words.n)                               ops |= MSF_SEMA_FOP_WORDS;
        if (fact->in)                                    ops |= MSF_SEMA_FOP_IN;
        if (fact->last)                                  ops |= MSF_SEMA_FOP_LAST;
        if (fact->has)                                   ops |= MSF_SEMA_FOP_HAS;
        if (msf_sema_facts_any(fact->but))               ops |= MSF_SEMA_FOP_BUT;
        op_bits[f] = ops;
    }

    tables->fact_op_bits = op_bits;
    tables->nfact_op_bits = tables->nfacts;
}

static void compile_literal_values(const Reader *reader, MsfSemaTables *tables) {
    uint32_t nliterals = tables->nliterals;
    uint32_t *radix_offs = nliterals ? xcalloc(nliterals, sizeof *radix_offs) : NULL;
    uint32_t *value_offs = nliterals ? xcalloc(nliterals, sizeof *value_offs) : NULL;
    VEC(uint8_t) radix_bases = { 0 };
    VEC(uint64_t) spelled_values = { 0 };

    for (uint32_t r = 0; r < nliterals; r++) {
        const MsfSemaLiteral *lit = &tables->literals[r];
        radix_offs[r] = (uint32_t)radix_bases.n;
        for (uint32_t i = 0; i + 1 < lit->radix.n; i += 2) {
            const uint32_t *radix = &tables->spellings[2 * (lit->radix.at + i + 1)];
            uint32_t base = 0;
            for (uint32_t d = 0; d < radix[1]; d++) {
                char ch = tables->text[radix[0] + d];
                if (ch < '0' || ch > '9' || base > 36) {
                    die("%s: literals[%u] invalid radix base", reader->file, r);
                }
                base = base * 10 + (uint32_t)(ch - '0');
            }
            if (base < 2 || base > 36) {
                die("%s: literals[%u] radix base %u out of range 2..36", reader->file, r, base);
            }
            VPUSH(radix_bases, (uint8_t)base);
        }

        value_offs[r] = (uint32_t)spelled_values.n;
        for (uint32_t i = 0; i < lit->values.n && i < lit->spelled.n; i++) {
            const uint32_t *digits = &tables->spellings[2 * (lit->values.at + i)];
            uint64_t mag = 0;
            for (uint32_t d = 0; d < digits[1]; d++) {
                char ch = tables->text[digits[0] + d];
                if (ch < '0' || ch > '9') {
                    die("%s: literals[%u] invalid spelled value digit", reader->file, r);
                }
                uint64_t digit = (uint64_t)(ch - '0');
                if (mag > (UINT64_MAX - digit) / 10) {
                    die("%s: literals[%u] spelled value overflows uint64_t", reader->file, r);
                }
                mag = mag * 10 + digit;
            }
            VPUSH(spelled_values, mag);
        }
    }

    tables->literal_radix_offs = radix_offs;
    tables->nliteral_radix_offs = nliterals;
    tables->literal_radix_bases = radix_bases.v;
    tables->nliteral_radix_bases = (uint32_t)radix_bases.n;
    tables->literal_value_offs = value_offs;
    tables->nliteral_value_offs = nliterals;
    tables->literal_spelled_values = spelled_values.v;
    tables->nliteral_spelled_values = (uint32_t)spelled_values.n;
}

typedef struct {
    uint32_t *v;
    size_t n, cap;
} VocabPairs;

static uint16_t intern_vocab(const Reader *reader, const MsfSemaTables *tables, VocabPairs *pool,
                             uint32_t offset, uint32_t length) {
    uint32_t nvocab = (uint32_t)(pool->n / 2);
    for (uint32_t v = 0; v < nvocab; v++) {
        uint32_t off = pool->v[2 * v];
        uint32_t len = pool->v[2 * v + 1];
        if (len == length &&
            (length == 0 || memcmp(tables->text + off, tables->text + offset, length) == 0)) {
            return (uint16_t)v;
        }
    }
    if (nvocab >= MSF_SEMA_VOCAB_NONE) {
        die("%s: unique vocab spellings exceed uint16_t limit (%u)", reader->file,
            (unsigned)MSF_SEMA_VOCAB_NONE);
    }
    VPUSH(*pool, offset);
    VPUSH(*pool, length);
    return (uint16_t)nvocab;
}

static uint16_t intern_optional_vocab(const Reader *reader, const MsfSemaTables *tables,
                                      VocabPairs *pool, uint32_t offset, uint32_t length) {
    return length == 0 ? MSF_SEMA_VOCAB_NONE : intern_vocab(reader, tables, pool, offset, length);
}

static void compile_spelling_vocab(const Reader *reader, MsfSemaTables *tables) {
    uint32_t count = tables->nspellings;
    uint16_t *vocab = count ? xcalloc(count, sizeof *vocab) : NULL;
    uint8_t *prefix = count ? xcalloc(count, sizeof *prefix) : NULL;
    VocabPairs pool = { 0 };

    for (uint32_t slot = 0; slot < count; slot++) {
        uint32_t offset = tables->spellings[2 * slot];
        uint32_t length = tables->spellings[2 * slot + 1];
        vocab[slot] = intern_vocab(reader, tables, &pool, offset, length);
        prefix[slot] = length > 0 && tables->text[offset + length - 1] == '*' ? 1 : 0;
    }

    tables->vocab_optional =
        intern_optional_vocab(reader, tables, &pool, tables->optional_text, tables->optional_ntext);
    tables->vocab_protocol_kind = intern_optional_vocab(
        reader, tables, &pool, tables->requirements.kind, tables->requirements.nkind
    );
    tables->vocab_none_protocol =
        intern_optional_vocab(reader, tables, &pool, reader->none_text, reader->none_ntext);
    tables->vocab_metatyped =
        intern_optional_vocab(reader, tables, &pool, reader->metatyped, reader->nmetatyped);
    tables->vocab_typedthrow_any = intern_optional_vocab(
        reader, tables, &pool, tables->typedthrow.any, tables->typedthrow.nany
    );
    tables->vocab_init_member = intern_optional_vocab(
        reader, tables, &pool, tables->initializers.call_member, tables->initializers.ncall_member
    );
    tables->vocab_keypath_readonly = intern_optional_vocab(
        reader, tables, &pool, tables->keypath.read_only_type, tables->keypath.nread_only_type
    );
    tables->vocab_keypath_writable = intern_optional_vocab(
        reader, tables, &pool, tables->keypath.writable_type, tables->keypath.nwritable_type
    );
    tables->vocab_keypath_ref_writable = intern_optional_vocab(
        reader, tables, &pool, tables->keypath.reference_writable_type,
        tables->keypath.nreference_writable_type
    );
    uint16_t vocab_dynamic_self = intern_optional_vocab(
        reader, tables, &pool, reader->dynamic_self_text, reader->dynamic_self_ntext
    );
    tables->vocab_empty_tuple = intern_optional_vocab(
        reader, tables, &pool, reader->empty_tuple_text, reader->empty_tuple_ntext
    );
    tables->vocab_spelled_text =
        intern_optional_vocab(reader, tables, &pool, reader->spelled_text, reader->spelled_ntext);
    tables->vocab_unwritten_result = tables->closure_head_type_of >= 0
        ? intern_optional_vocab(
              reader, tables, &pool,
              tables->type_ofs[tables->closure_head_type_of].unwritten_result,
              tables->type_ofs[tables->closure_head_type_of].nunwritten_result
          )
        : MSF_SEMA_VOCAB_NONE;
    tables->vocab_interp_via = intern_optional_vocab(
        reader, tables, &pool, tables->interpolation.via, tables->interpolation.nvia
    );
    tables->vocab_interp_append = intern_optional_vocab(
        reader, tables, &pool, tables->interpolation.append, tables->interpolation.nappend
    );
    tables->vocab_interp_init = intern_optional_vocab(
        reader, tables, &pool, tables->interpolation.init, tables->interpolation.ninit
    );
    tables->vocab_interp_append_literal = intern_optional_vocab(
        reader, tables, &pool, tables->interpolation.append_literal,
        tables->interpolation.nappend_literal
    );
    tables->vocab_levels_outer_word = intern_optional_vocab(
        reader, tables, &pool, tables->levels.outer_word, tables->levels.nouter_word
    );
    for (uint8_t lv = 0; lv < MSF_SEMA_MAX_LEVELS; lv++) {
        tables->levels_word_vocab[lv] = lv < tables->levels.n
            ? intern_optional_vocab(
                  reader, tables, &pool, tables->levels.word[lv], tables->levels.nword[lv]
              )
            : MSF_SEMA_VOCAB_NONE;
        tables->levels_uses_vocab[lv] = lv < tables->levels.n
            ? intern_optional_vocab(
                  reader, tables, &pool, tables->levels.uses[lv], tables->levels.nuses[lv]
              )
            : MSF_SEMA_VOCAB_NONE;
    }

    uint16_t *lit_v = tables->nliterals ? xcalloc(tables->nliterals, sizeof *lit_v) : NULL;
    uint16_t *lit_of_v = tables->nliterals ? xcalloc(tables->nliterals, sizeof *lit_of_v) : NULL;
    for (uint32_t i = 0; i < tables->nliterals; i++) {
        lit_v[i] = intern_optional_vocab(
            reader, tables, &pool, tables->literals[i].text, tables->literals[i].ntext
        );
        lit_of_v[i] = intern_optional_vocab(
            reader, tables, &pool, tables->literals[i].of, tables->literals[i].nof
        );
    }
    tables->literal_text_vocab = lit_v;
    tables->nliteral_text_vocab = tables->nliterals;
    tables->literal_of_vocab = lit_of_v;
    tables->nliteral_of_vocab = tables->nliterals;

    uint16_t *to_test_v = tables->ntype_ofs ? xcalloc(tables->ntype_ofs, sizeof *to_test_v) : NULL;
    for (uint32_t i = 0; i < tables->ntype_ofs; i++) {
        to_test_v[i] = intern_optional_vocab(
            reader, tables, &pool, tables->type_ofs[i].test_type, tables->type_ofs[i].ntest_type
        );
    }
    tables->type_of_test_vocab = to_test_v;
    tables->ntype_of_test_vocab = tables->ntype_ofs;

    uint16_t *imp_v = tables->nimplicits ? xcalloc(tables->nimplicits, sizeof *imp_v) : NULL;
    uint16_t *imp_fb_v = tables->nimplicits ? xcalloc(tables->nimplicits, sizeof *imp_fb_v) : NULL;
    for (uint32_t i = 0; i < tables->nimplicits; i++) {
        imp_v[i] = intern_optional_vocab(
            reader, tables, &pool, tables->implicits[i].text, tables->implicits[i].ntext
        );
        imp_fb_v[i] = intern_optional_vocab(
            reader, tables, &pool, tables->implicits[i].fallback, tables->implicits[i].nfallback
        );
    }
    tables->implicit_text_vocab = imp_v;
    tables->nimplicit_text_vocab = tables->nimplicits;
    tables->implicit_fallback_vocab = imp_fb_v;
    tables->nimplicit_fallback_vocab = tables->nimplicits;

    tables->dynamic_self_matches_itself =
        vocab_dynamic_self != MSF_SEMA_VOCAB_NONE &&
        tables->itself_implicit >= 0 &&
        tables->dynamic_self_kinds.n > 0 &&
        vocab_dynamic_self == imp_v[tables->itself_implicit];

    uint16_t *conv_as = tables->nconverts ? xcalloc(tables->nconverts, sizeof *conv_as) : NULL;
    uint16_t *conv_but = tables->nconverts ? xcalloc(tables->nconverts, sizeof *conv_but) : NULL;
    uint16_t *conv_coerce =
        tables->nconverts ? xcalloc(tables->nconverts, sizeof *conv_coerce) : NULL;
    uint16_t *conv_keys = tables->nconverts ? xcalloc(tables->nconverts, sizeof *conv_keys) : NULL;
    for (uint32_t i = 0; i < tables->nconverts; i++) {
        const MsfSemaConverts *c = &tables->converts[i];
        conv_as[i] = intern_optional_vocab(reader, tables, &pool, c->as, c->nas);
        conv_but[i] = intern_optional_vocab(reader, tables, &pool, c->but, c->nbut);
        conv_coerce[i] = intern_optional_vocab(reader, tables, &pool, c->coerce, c->ncoerce);
        conv_keys[i] = intern_optional_vocab(reader, tables, &pool, c->keys, c->nkeys);
    }
    tables->converts_as_vocab = conv_as;
    tables->nconverts_as_vocab = tables->nconverts;
    tables->converts_but_vocab = conv_but;
    tables->nconverts_but_vocab = tables->nconverts;
    tables->converts_coerce_vocab = conv_coerce;
    tables->nconverts_coerce_vocab = tables->nconverts;
    tables->converts_keys_vocab = conv_keys;
    tables->nconverts_keys_vocab = tables->nconverts;

    uint16_t *exp_match = tables->nexpects ? xcalloc(tables->nexpects, sizeof *exp_match) : NULL;
    uint16_t *exp_fb = tables->nexpects ? xcalloc(tables->nexpects, sizeof *exp_fb) : NULL;
    for (uint32_t i = 0; i < tables->nexpects; i++) {
        const MsfSemaExpects *e = &tables->expects[i];
        exp_match[i] = intern_optional_vocab(reader, tables, &pool, e->match, e->nmatch);
        exp_fb[i] = intern_optional_vocab(reader, tables, &pool, e->fallback, e->nfallback);
    }
    tables->expects_match_vocab = exp_match;
    tables->nexpects_match_vocab = tables->nexpects;
    tables->expects_fallback_vocab = exp_fb;
    tables->nexpects_fallback_vocab = tables->nexpects;

    uint16_t *typed_el = tables->ntypeds ? xcalloc(tables->ntypeds, sizeof *typed_el) : NULL;
    for (uint32_t i = 0; i < tables->ntypeds; i++) {
        typed_el[i] = intern_optional_vocab(
            reader, tables, &pool, tables->typeds[i].element, tables->typeds[i].nelement
        );
    }
    tables->typed_element_vocab = typed_el;
    tables->ntyped_element_vocab = tables->ntypeds;

    uint16_t *step_name = tables->nsteps ? xcalloc(tables->nsteps, sizeof *step_name) : NULL;
    uint16_t *step_dyn = tables->nsteps ? xcalloc(tables->nsteps, sizeof *step_dyn) : NULL;
    for (uint32_t i = 0; i < tables->nsteps; i++) {
        step_name[i] = intern_optional_vocab(
            reader, tables, &pool, tables->steps[i].name, tables->steps[i].nname
        );
        step_dyn[i] = intern_optional_vocab(
            reader, tables, &pool, tables->steps[i].dynamic_label, tables->steps[i].ndynamic_label
        );
    }
    tables->step_name_vocab = step_name;
    tables->nstep_name_vocab = tables->nsteps;
    tables->step_dynamic_label_vocab = step_dyn;
    tables->nstep_dynamic_label_vocab = tables->nsteps;

    tables->vocab_subscript_member = MSF_SEMA_VOCAB_NONE;
    tables->vocab_callable_member = MSF_SEMA_VOCAB_NONE;
    for (uint32_t r = 0; r < tables->nsteps; r++) {
        if (tables->steps[r].how == MSF_SEMA_STEP_SUBSCRIPT &&
            step_name[r] != MSF_SEMA_VOCAB_NONE) {
            if (tables->vocab_subscript_member != MSF_SEMA_VOCAB_NONE &&
                tables->vocab_subscript_member != step_name[r]) {
                die("%s: conflicting `step ... subscript` member names", reader->file);
            }
            tables->vocab_subscript_member = step_name[r];
        } else if (tables->steps[r].how == MSF_SEMA_STEP_CALL &&
                   step_name[r] != MSF_SEMA_VOCAB_NONE) {
            if (tables->vocab_callable_member != MSF_SEMA_VOCAB_NONE &&
                tables->vocab_callable_member != step_name[r]) {
                die("%s: conflicting `step ... call` member names", reader->file);
            }
            tables->vocab_callable_member = step_name[r];
        }
    }

    uint16_t *inh_v = tables->ninherits ? xcalloc(tables->ninherits, sizeof *inh_v) : NULL;
    for (uint32_t i = 0; i < tables->ninherits; i++) {
        inh_v[i] = intern_optional_vocab(
            reader, tables, &pool, tables->inherits[i].name, tables->inherits[i].nname
        );
    }
    tables->inherits_name_vocab = inh_v;
    tables->ninherits_name_vocab = tables->ninherits;

    uint16_t *conf_v = tables->nconforms ? xcalloc(tables->nconforms, sizeof *conf_v) : NULL;
    for (uint32_t i = 0; i < tables->nconforms; i++) {
        conf_v[i] = intern_optional_vocab(
            reader, tables, &pool, tables->conforms[i].name, tables->conforms[i].nname
        );
    }
    tables->conforms_name_vocab = conf_v;
    tables->nconforms_name_vocab = tables->nconforms;

    tables->vocab_text = pool.v;
    tables->nvocab = (uint32_t)(pool.n / 2);
    tables->spelling_vocab = vocab;
    tables->nspelling_vocab = count;
    tables->spelling_prefix = prefix;
    tables->nspelling_prefix = count;

    /* Protocol-indexed candidate masks for `synthesizes` (preserves rule order via bit index). */
    VEC(uint16_t) sp_vocab = { 0 };
    VEC(uint32_t) sp_mask = { 0 };
    uint32_t sp_wild = 0;
    uint32_t sp_members = 0;
    for (uint32_t r = 0; r < tables->nsynthesizes; r++) {
        const MsfSemaSynthesizes *rule = &tables->synthesizes[r];
        uint32_t bit = 1u << r;
        if (rule->members) {
            sp_members |= bit;
        }
        for (uint32_t k = 0; k < rule->protocols.n; k++) {
            uint32_t slot = rule->protocols.at + k;
            if (slot >= count) {
                continue;
            }
            if (prefix[slot]) {
                sp_wild |= bit;
                continue;
            }
            uint16_t v = vocab[slot];
            size_t pos = sp_vocab.n;
            for (size_t j = 0; j < sp_vocab.n; j++) {
                if (sp_vocab.v[j] == v) {
                    pos = j;
                    break;
                }
            }
            if (pos == sp_vocab.n) {
                VPUSH(sp_vocab, v);
                VPUSH(sp_mask, bit);
            } else {
                sp_mask.v[pos] |= bit;
            }
        }
    }
    tables->synth_proto_vocab = sp_vocab.v;
    tables->synth_proto_mask = sp_mask.v;
    tables->nsynth_proto = (uint32_t)sp_vocab.n;
    tables->synth_proto_wildcard_mask = sp_wild;
    tables->synth_members_mask = sp_members;
}


static void compile_fact_name_order(MsfSemaTables *tables) {
    uint32_t n = tables->nfacts;
    uint16_t *order = n ? xcalloc(n, sizeof *order) : NULL;
    for (uint32_t i = 0; i < n; i++) {
        order[i] = (uint16_t)i;
    }
    for (uint32_t i = 1; i < n; i++) {
        uint16_t key = order[i];
        const MsfSemaFact *kf = &tables->facts[key];
        uint32_t j = i;
        while (j > 0) {
            const MsfSemaFact *pf = &tables->facts[order[j - 1]];
            uint32_t min_len = pf->nname < kf->nname ? pf->nname : kf->nname;
            int cmp = min_len ? memcmp(tables->text + pf->name, tables->text + kf->name, min_len)
                              : 0;
            if (cmp == 0) {
                cmp = pf->nname < kf->nname ? -1 : (pf->nname > kf->nname ? 1 : 0);
            }
            if (cmp <= 0) {
                break;
            }
            order[j] = order[j - 1];
            j--;
        }
        order[j] = key;
    }
    tables->fact_name_order = order;
    tables->nfact_name_order = n;
}

static uint64_t fnv_hash_bytes(uint64_t hash, const void *bytes, size_t count) {
    const uint8_t *cursor = bytes;
    for (size_t i = 0; i < count; i++) {
        hash = (hash ^ cursor[i]) * 1099511628211ull;
    }
    return hash;
}

static uint64_t fnv_hash_u32(uint64_t hash, uint32_t v) {
    uint8_t le[4] = {
        (uint8_t)(v & 0xFFu),
        (uint8_t)((v >> 8) & 0xFFu),
        (uint8_t)((v >> 16) & 0xFFu),
        (uint8_t)((v >> 24) & 0xFFu),
    };
    return fnv_hash_bytes(hash, le, sizeof le);
}

static uint64_t fnv_hash_str(uint64_t hash, const char *s) {
    size_t len = s ? strlen(s) : 0;
    hash = fnv_hash_u32(hash, (uint32_t)len);
    return len ? fnv_hash_bytes(hash, s, len) : hash;
}

/* Hashes spec source text with CR/CRLF normalized to LF so LF and CRLF files match identically. */
static uint64_t fnv_hash_spec_text(uint64_t hash, const char *s) {
    if (!s) {
        return fnv_hash_u32(hash, 0);
    }
    uint32_t norm_len = 0;
    for (const uint8_t *p = (const uint8_t *)s; *p; p++) {
        uint8_t byte = *p;
        if (byte == '\r') {
            if (p[1] == '\n') {
                p++;
            }
            byte = '\n';
        }
        hash = (hash ^ byte) * 1099511628211ull;
        norm_len++;
    }
    return fnv_hash_u32(hash, norm_len);
}

static void compile_table_fingerprint(const Reader *reader, MsfSemaTables *tables) {
    enum { SEMA_FINGERPRINT_VERSION = 2 };
    uint64_t h = 14695981039346656037ull;

    /* Schema & generator contract version. */
    h = fnv_hash_u32(h, SEMA_FINGERPRINT_VERSION);

    /* Full syntax vocabulary (node kinds and field names). */
    h = fnv_hash_u32(h, reader->syntax->nnodes);
    for (uint32_t i = 0; i < reader->syntax->nnodes; i++) {
        h = fnv_hash_str(h, reader->syntax->nodes[i]);
    }
    h = fnv_hash_u32(h, reader->syntax->nfields);
    for (uint32_t i = 0; i < reader->syntax->nfields; i++) {
        h = fnv_hash_str(h, reader->syntax->fields[i]);
    }

    /* Full lexer token-kind vocabulary. */
    h = fnv_hash_u32(h, reader->lexer->nkinds);
    for (uint32_t i = 0; i < reader->lexer->nkinds; i++) {
        h = fnv_hash_str(h, reader->lexer->kinds[i].name);
    }

    /*
     * Complete canonical `.scope` spec text: any change to any rule (when, converts, checks,
     * signatures, facts, steps, literals, scopes, inherits, conforms, etc.) automatically
     * invalidates cached `.lxmodule` indexes without relying on a hand-maintained subset list.
     */
    h = fnv_hash_spec_text(h, reader->src);

    /* Key compiled table dimensions for cross-check against generator lowering changes. */
    h = fnv_hash_u32(h, tables->nvocab);
    h = fnv_hash_u32(h, tables->nspellings);
    h = fnv_hash_u32(h, tables->nselectors);
    h = fnv_hash_u32(h, tables->nfacts);
    h = fnv_hash_u32(h, tables->ndeclares);
    h = fnv_hash_u32(h, tables->ntypeds);
    h = fnv_hash_u32(h, tables->nsignatures);
    h = fnv_hash_u32(h, tables->nwhens);
    h = fnv_hash_u32(h, tables->nconverts);
    h = fnv_hash_u32(h, tables->nsteps);
    h = fnv_hash_u32(h, tables->nliterals);
    h = fnv_hash_u32(h, tables->nchecks);
    h = fnv_hash_u32(h, tables->nclauses);
    h = fnv_hash_u32(h, tables->nsynthesizes);

    tables->table_fingerprint = h;
}


/* ============================================================
 * THE WHOLE
 * ============================================================ */

void compile_aot_tables(const Reader *reader, MsfSemaTables *tables) {
    compile_chain_indices(reader, tables);
    compile_node_kind_flags(reader, tables);
    compile_unfounds(reader, tables);
    compile_contexts_and_resets(reader, tables);
    compile_fact_masks_and_roles(reader, tables);
    compile_when_convert_dispatch(tables);
    compile_rule_subsets(reader, tables);
    compile_selector_bits(reader, tables);
    compile_fact_op_bits(tables);
    compile_literal_values(reader, tables);
    compile_spelling_vocab(reader, tables);
    compile_fact_name_order(tables);
    compile_table_fingerprint(reader, tables);
}
