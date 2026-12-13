/*
 * tests/solve/invariants.c — White-box solver rollback & lifetime invariant tests.
 *
 * Inspects `Solver` internal state directly around real solver trial/choice/twin paths on parsed
 * and bound Swift sources without modifying production code in `src/`.
 *
 * Each test records a clear `ok` or `FAIL` line showing the exact invariant status observed.
 * Each invariant verifies the `SolverTrial` and scoped undo log rollback contract.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "msf/frontend.h"
#include "msf/swift.h"

/* Pull in production solve.c and trial.c so hooks can intercept `solve_types` and inject real
 * allocation failures into `solver_save_callee` without modifying production code in `src/`. */
static int g_fail_next_trial_malloc = 0;
static void *test_trial_malloc(size_t n) {
    if (g_fail_next_trial_malloc > 0) {
        g_fail_next_trial_malloc--;
        return NULL;
    }
    return malloc(n);
}

#define solve_types msf_solve_types_prod
#include "sema/solve/solve.c"
#undef solve_types
#define malloc test_trial_malloc
#include "sema/solve/trial.c"
#undef malloc

/* ── Test hook plumbing ────────────────────────────────────────────────── */

typedef void (*SolveHook)(Bind *bind, const Chains *chains, void *ctx);

static SolveHook g_hook = NULL;
static void *g_hook_ctx = NULL;
static bool g_hook_ran = false;

bool solve_types(Bind *bind, const Chains *chains) {
    if (g_hook) {
        g_hook_ran = true;
        g_hook(bind, chains, g_hook_ctx);
        return !bind->out->out_of_memory;
    }
    return msf_solve_types_prod(bind, chains);
}

static int g_passed = 0;
static int g_failed = 0;

static void report_result(const char *name, bool ok, const char *detail) {
    if (ok) {
        g_passed++;
        printf("ok   [A] %s\n", name);
    } else {
        g_failed++;
        printf("FAIL [A] %s: %s\n", name, detail);
    }
}

/* ── Solver helper: init / free / snapshot / ID validation ─────────────── */

static bool init_solver(Solver *solver, Bind *bind, const Chains *chains) {
    *solver = (Solver){
        .bind = bind, .chains = chains, .head_kind = -1, .current = NONE
    };
    size_t count = bind->tree->nnodes;
    solver->of_node = new_zeroed_array(count + 1, sizeof *solver->of_node);
    solver->of_decl = new_zeroed_array(bind->out->ndecls + 1, sizeof *solver->of_decl);
    solver->recorded = new_zeroed_array(count + 1, sizeof *solver->recorded);
    solver->names_type = new_zeroed_array(count + 1, sizeof *solver->names_type);
    solver->decl_first = new_zeroed_array(bind->out->ndecls + 1, sizeof *solver->decl_first);
    solver->decl_end = new_zeroed_array(bind->out->ndecls + 1, sizeof *solver->decl_end);
    bool ok = solver->of_node && solver->of_decl && solver->recorded && solver->names_type &&
              solver->decl_first && solver->decl_end;
    if (!ok) {
        solver_free(solver);
        return false;
    }
    solver->error_type = make_type(solver, TYPE_ERROR, 0, NULL, 0);
    read_rules(solver);
    return !solver->out_of_memory;
}

typedef struct {
    uint32_t ntypes, npool, nfn_param_flags, nconstraints, component_nconstraints;
    uint32_t ncall_args, ncandidates;
    uint32_t nconversion_values, nconversion_parts, napplied_conversions;
    uint32_t napplied_steps, napplied_sources;
    SolverType *types;
    uint8_t *constraint_done;
    uint8_t *constraint_outcome;
    uint32_t *constraint_node;
    size_t nnodes, ndecls;
    OptIndex *of_node, *of_decl, *closure_t, *thrown_of, *dynamic_target;
    uint32_t *decl_first, *decl_end;
    uint8_t *recorded, *names_type;
    OptIndex trying_at;
    bool guessing;
    uint32_t ncallee, callee_named;
    CalleeParam *callee;
} SolverSnapshot;

static SolverSnapshot take_snapshot(const Solver *solver) {
    SolverSnapshot snap = { 0 };
    snap.ntypes = solver->ntypes;
    snap.npool = solver->npool;
    snap.nfn_param_flags = solver->nfn_param_flags;
    snap.nconstraints = solver->nconstraints;
    snap.component_nconstraints =
        solver->current != NONE ? solver->ncurrent_constraints : 0;
    snap.ncall_args = solver->ncall_args;
    snap.ncandidates = solver->ncandidates;
    snap.nconversion_values = solver->nconversion_values;
    snap.nconversion_parts = solver->nconversion_parts;
    snap.napplied_conversions = solver->napplied_conversions;
    snap.napplied_steps = solver->napplied_steps;
    snap.napplied_sources = solver->napplied_sources;
    snap.nnodes = solver->bind->tree->nnodes;
    snap.ndecls = solver->bind->out->ndecls;

    if (snap.ntypes) {
        snap.types = malloc(snap.ntypes * sizeof *snap.types);
        memcpy(snap.types, solver->types, snap.ntypes * sizeof *snap.types);
    }
    if (snap.nconstraints) {
        snap.constraint_done = malloc(snap.nconstraints);
        snap.constraint_outcome = malloc(snap.nconstraints);
        snap.constraint_node = malloc(snap.nconstraints * sizeof *snap.constraint_node);
        for (uint32_t i = 0; i < snap.nconstraints; i++) {
            snap.constraint_done[i] = solver->constraints[i].done;
            snap.constraint_outcome[i] = solver->constraints[i].outcome;
            snap.constraint_node[i] = solver->constraints[i].node;
        }
    }

    snap.of_node = malloc((snap.nnodes + 1) * sizeof *snap.of_node);
    snap.closure_t = malloc((snap.nnodes + 1) * sizeof *snap.closure_t);
    snap.thrown_of = malloc((snap.nnodes + 1) * sizeof *snap.thrown_of);
    snap.dynamic_target = malloc((snap.nnodes + 1) * sizeof *snap.dynamic_target);
    snap.recorded = malloc((snap.nnodes + 1) * sizeof *snap.recorded);
    snap.names_type = malloc((snap.nnodes + 1) * sizeof *snap.names_type);
    memcpy(snap.of_node, solver->of_node, (snap.nnodes + 1) * sizeof *snap.of_node);
    for (size_t n = 0; n <= snap.nnodes; n++) {
        snap.closure_t[n] = node_opt_get(&solver->closure_t, (uint32_t)n);
        snap.thrown_of[n] = node_opt_get(&solver->thrown_of, (uint32_t)n);
        snap.dynamic_target[n] = node_opt_get(&solver->dynamic_target, (uint32_t)n);
    }
    memcpy(snap.recorded, solver->recorded, (snap.nnodes + 1) * sizeof *snap.recorded);
    memcpy(snap.names_type, solver->names_type, (snap.nnodes + 1) * sizeof *snap.names_type);

    snap.of_decl = malloc((snap.ndecls + 1) * sizeof *snap.of_decl);
    snap.decl_first = malloc((snap.ndecls + 1) * sizeof *snap.decl_first);
    snap.decl_end = malloc((snap.ndecls + 1) * sizeof *snap.decl_end);
    memcpy(snap.of_decl, solver->of_decl, (snap.ndecls + 1) * sizeof *snap.of_decl);
    memcpy(snap.decl_first, solver->decl_first, (snap.ndecls + 1) * sizeof *snap.decl_first);
    memcpy(snap.decl_end, solver->decl_end, (snap.ndecls + 1) * sizeof *snap.decl_end);

    snap.trying_at = solver->trying_at;
    snap.guessing = solver->guessing;
    snap.ncallee = solver->ncallee;
    snap.callee_named = solver->callee_named;
    if (snap.ncallee) {
        snap.callee = malloc(snap.ncallee * sizeof *snap.callee);
        memcpy(snap.callee, solver->callee, snap.ncallee * sizeof *snap.callee);
    }
    return snap;
}

static void free_snapshot(SolverSnapshot *snap) {
    free(snap->types);
    free(snap->constraint_done);
    free(snap->constraint_outcome);
    free(snap->constraint_node);
    free(snap->of_node);
    free(snap->closure_t);
    free(snap->thrown_of);
    free(snap->dynamic_target);
    free(snap->recorded);
    free(snap->names_type);
    free(snap->of_decl);
    free(snap->decl_first);
    free(snap->decl_end);
    free(snap->callee);
    memset(snap, 0, sizeof *snap);
}

static bool snapshots_equal(const Solver *solver, const SolverSnapshot *before, char *diff, size_t cap) {
    uint32_t cur_comp_nc =
        solver->current != NONE ? solver->ncurrent_constraints : 0;
    if (solver->ntypes != before->ntypes || solver->npool != before->npool ||
        solver->nfn_param_flags != before->nfn_param_flags ||
        solver->nconstraints != before->nconstraints ||
        cur_comp_nc != before->component_nconstraints ||
        solver->ncallee != before->ncallee ||
        solver->nconversion_values != before->nconversion_values ||
        solver->nconversion_parts != before->nconversion_parts ||
        solver->napplied_conversions != before->napplied_conversions ||
        solver->napplied_steps != before->napplied_steps ||
        solver->napplied_sources != before->napplied_sources) {
        snprintf(
            diff, cap, "counters ntypes %u->%u npool %u->%u nconstraints %u->%u napplied %u->%u",
            before->ntypes, solver->ntypes, before->npool, solver->npool, before->nconstraints,
            solver->nconstraints, before->napplied_conversions, solver->napplied_conversions
        );
        return false;
    }
    if (before->ntypes &&
        memcmp(solver->types, before->types, before->ntypes * sizeof *before->types) != 0) {
        for (uint32_t i = 0; i < before->ntypes; i++) {
            if (memcmp(&solver->types[i], &before->types[i], sizeof solver->types[i]) != 0) {
                snprintf(diff, cap, "types[%u] mutated across rolled-back call", i);
                return false;
            }
        }
    }
    for (uint32_t i = 0; i < before->nconstraints; i++) {
        if (solver->constraints[i].done != before->constraint_done[i] ||
            solver->constraints[i].outcome != before->constraint_outcome[i] ||
            solver->constraints[i].node != before->constraint_node[i]) {
            snprintf(
                diff, cap, "constraints[%u] mutated done:%u->%u outcome:%u->%u node:%u->%u", i,
                before->constraint_done[i], solver->constraints[i].done,
                before->constraint_outcome[i], solver->constraints[i].outcome,
                before->constraint_node[i], solver->constraints[i].node
            );
            return false;
        }
    }
    bool sparse_diff = false;
    for (size_t n = 0; n <= before->nnodes && !sparse_diff; n++) {
        if (!opt_eq(node_opt_get(&solver->closure_t, (uint32_t)n), before->closure_t[n]) ||
            !opt_eq(node_opt_get(&solver->thrown_of, (uint32_t)n), before->thrown_of[n]) ||
            !opt_eq(node_opt_get(&solver->dynamic_target, (uint32_t)n), before->dynamic_target[n])) {
            sparse_diff = true;
        }
    }
    if (memcmp(solver->of_decl, before->of_decl, (before->ndecls + 1) * sizeof *before->of_decl) != 0 ||
        memcmp(solver->decl_first, before->decl_first, (before->ndecls + 1) * sizeof *before->decl_first) != 0 ||
        memcmp(solver->decl_end, before->decl_end, (before->ndecls + 1) * sizeof *before->decl_end) != 0 ||
        memcmp(solver->of_node, before->of_node, (before->nnodes + 1) * sizeof *before->of_node) != 0 ||
        sparse_diff ||
        memcmp(solver->recorded, before->recorded, (before->nnodes + 1) * sizeof *before->recorded) != 0 ||
        memcmp(solver->names_type, before->names_type, (before->nnodes + 1) * sizeof *before->names_type) != 0) {
        snprintf(diff, cap, "permanent node/decl cache mutated across rolled-back call");
        return false;
    }
    if (solver->guessing != before->guessing || !opt_eq(solver->trying_at, before->trying_at) ||
        solver->callee_named != before->callee_named ||
        (before->ncallee && memcmp(solver->callee, before->callee, before->ncallee * sizeof *before->callee) != 0)) {
        snprintf(diff, cap, "trial/callee side-channel mutated across rolled-back call");
        return false;
    }
    return true;
}

/* Counts every invalid/dangling SolverType or Constraint ID across the entire solver. */
static uint32_t count_dangling_ids(const Solver *solver, char *first_msg, size_t cap) {
    uint32_t bad = 0;
    for (uint32_t i = 0; i < solver->ntypes; i++) {
        const SolverType *t = &solver->types[i];
        if (t->kind != TYPE_VARIABLE) {
            continue;
        }
        if (t->as.var.binding != NONE && t->as.var.binding >= solver->ntypes) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "types[%u].binding=%u >= ntypes=%u", i, t->as.var.binding,
                    solver->ntypes
                );
            }
            bad++;
        }
        if (opt_has(solver->vars[t->as.var.info].expect) && opt_get(solver->vars[t->as.var.info].expect) >= solver->ntypes) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "types[%u].expect=%u >= ntypes=%u", i, opt_get(solver->vars[t->as.var.info].expect),
                    solver->ntypes
                );
            }
            bad++;
        }
        if (opt_has(solver->vars[t->as.var.info].into) && opt_get(solver->vars[t->as.var.info].into) >= solver->ntypes) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "types[%u].into=%u >= ntypes=%u", i, opt_get(solver->vars[t->as.var.info].into),
                    solver->ntypes
                );
            }
            bad++;
        }
        if (opt_has(solver->vars[t->as.var.info].given_to) && opt_get(solver->vars[t->as.var.info].given_to) >= solver->nconstraints) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "types[%u].given_to=%u >= nconstraints=%u", i,
                    opt_get(solver->vars[t->as.var.info].given_to), solver->nconstraints
                );
            }
            bad++;
        }
    }
    for (size_t d = 0; d < solver->bind->out->ndecls; d++) {
        if (opt_has(solver->of_decl[d]) && opt_get(solver->of_decl[d]) >= solver->ntypes) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "of_decl[%zu]=%u >= ntypes=%u", d, opt_get(solver->of_decl[d]),
                    solver->ntypes
                );
            }
            bad++;
        }
        if (solver->decl_end[d] > solver->nconstraints) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "decl_end[%zu]=%u > nconstraints=%u", d, solver->decl_end[d],
                    solver->nconstraints
                );
            }
            bad++;
        }
    }
    for (size_t n = 0; n < solver->bind->tree->nnodes; n++) {
        if (opt_has(solver->of_node[n]) && opt_get(solver->of_node[n]) >= solver->ntypes) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "of_node[%zu]=%u >= ntypes=%u", n, opt_get(solver->of_node[n]),
                    solver->ntypes
                );
            }
            bad++;
        }
        OptIndex ct = node_opt_get(&solver->closure_t, (uint32_t)n);
        if (opt_has(ct) && opt_get(ct) >= solver->ntypes) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "closure_t[%zu]=%u >= ntypes=%u", n,
                    opt_get(ct), solver->ntypes
                );
            }
            bad++;
        }
    }
    for (uint32_t i = 0; i < solver->ncallee; i++) {
        if (solver->callee[i].type != NONE && solver->callee[i].type >= solver->ntypes) {
            if (!bad && first_msg) {
                snprintf(
                    first_msg, cap, "callee[%u].type=%u >= ntypes=%u", i, solver->callee[i].type,
                    solver->ntypes
                );
            }
            bad++;
        }
    }
    return bad;
}

/* Helper to run a Swift source through a real MsfSession, triggering `hook` at solve_types. */
static void run_with_session(
    const char *sdk_path, const char *filename, const char *src, SolveHook hook, void *ctx
) {
    MsfSessionOptions opts = { .sdk = sdk_path };
    MsfSession *session = msf_session_new(&opts);
    if (!session) {
        fprintf(stderr, "fatal: msf_session_new failed\n");
        exit(2);
    }
    msf_session_add_source(session, filename, src, strlen(src), NULL);
    g_hook = hook;
    g_hook_ctx = ctx;
    g_hook_ran = false;
    MsfStatus st = msf_session_analyze(session);
    g_hook = NULL;
    g_hook_ctx = NULL;
    if (st != MSF_OK || !g_hook_ran) {
        fprintf(
            stderr, "fatal: %s did not reach solve_types (status=%d, err=%s)\n", filename, (int)st,
            msf_session_error(session) ? msf_session_error(session) : "none"
        );
        msf_session_free(session);
        exit(2);
    }
    msf_session_free(session);
}

/* Finds a declaration by exact name (and optional twin / implicit match). */
static uint32_t find_decl_named(const Bind *bind, const char *text, bool implicit) {
    size_t len = strlen(text);
    for (size_t d = 0; d < bind->out->ndecls; d++) {
        const MsfDecl *decl = &bind->out->decls[d];
        if (decl->implicit != implicit) {
            continue;
        }
        uint32_t nlen = 0;
        const uint8_t *name = msf_names_text(bind->names, decl->name, &nlen);
        if (name && nlen == len && memcmp(name, text, len) == 0) {
            return (uint32_t)d;
        }
    }
    return NONE;
}

/* ── A1: Trial pre/post semantic state equality (T5 CHOICE_WAIT leak) ──── */

static void hook_a1_choice_wait_state_equality(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A1_trial_pre_post_state_equality", false, "init_solver OOM");
        return;
    }
    generate(&solver);

    /* Step unforced constraints and force ONLY outer choices (`withBox`, `[1].map`) — never
     * literal defaults or `Box.pick` itself — so `b` resolves to `Box<T>` and `$0` is linked to
     * the pending integer literal `1`, leaving `Box.pick` ready to hit `choose.c:2939`
     * (`awaited_literals_fit` -> `CHOICE_WAIT`). */
    uint32_t pick_name = msf_names_find(bind->names, (const uint8_t *)"pick", 4);
    uint32_t pick_choice = NONE;
    for (int round = 0; round < 32; round++) {
        bool progressed = false;
        for (int force = 0; force < 2 && !progressed; force++) {
            for (uint32_t i = 0; i < solver.nconstraints; i++) {
                Constraint *c = &solver.constraints[i];
                if (c->done) {
                    continue;
                }
                if (c->kind == CONSTRAINT_CHOICE && c->as.choice.name == pick_name) {
                    pick_choice = i;
                    continue;
                }
                if (c->kind == CONSTRAINT_MEMBER && c->as.member.name == pick_name) {
                    if (solver.types[follow_bindings(&solver, c->as.member.base)].kind != TYPE_VARIABLE) {
                        U32Buf cands = { 0 };
                        bool open = false, on_type = false;
                        uint32_t n = members_on(
                            &solver, c->as.member.base, c->as.member.name, c->node, &cands, &open,
                            &on_type
                        );
                        if (n > 0) {
                            Constraint member = *c;
                            uint32_t stored =
                                store_candidates(&solver, u32_buf_cdata(&cands), NULL, n);
                            *c = (Constraint){ .kind = CONSTRAINT_CHOICE,
                                               .node = member.node,
                                               .as.choice = { .base = member.as.member.base,
                                                              .result = member.as.member.result,
                                                              .name = member.as.member.name,
                                                              .args = member.as.member.args,
                                                              .nargs = member.as.member.nargs,
                                                              .candidates = stored,
                                                              .ncandidates = n,
                                                              .on_value = member.as.member.on_value,
                                                              .call = member.as.member.call,
                                                              .open = open,
                                                              .dynamic = member.as.member.dynamic,
                                                              .advisory = member.as.member.advisory } };
                            pick_choice = i;
                            progressed = true;
                        }
                        u32_buf_free(&cands);
                    }
                    continue;
                }
                if (c->kind == CONSTRAINT_LITERAL_DEFAULT) {
                    continue;
                }
                if (force && c->kind != CONSTRAINT_CHOICE && c->kind != CONSTRAINT_MEMBER) {
                    continue;
                }
                StepResult step = step_constraint(&solver, i, force != 0);
                if (step.schedule == STEP_DONE) {
                    solver_finish_constraint(&solver, i, step.outcome);
                    progressed = true;
                    if (force) {
                        break;
                    }
                }
            }
        }
        if (!progressed) {
            break;
        }
    }

    if (pick_choice == NONE) {
        report_result("A1_trial_pre_post_state_equality", false, "setup failed: pick choice not found");
        solver_free(&solver);
        return;
    }

    SolverSnapshot before = take_snapshot(&solver);
    uint32_t fn = NONE;
    Choice outcome = CHOICE_ONE;
    uint32_t chosen = choose(
        &solver, &solver.constraints[pick_choice], /*force=*/true, &fn, NULL, NULL, &outcome, NULL,
        NULL
    );

    char diff[192] = "";
    char msg[256] = "";
    bool eq = snapshots_equal(&solver, &before, diff, sizeof diff);
    bool ok = chosen == NONE && outcome == CHOICE_WAIT && eq;
    if (!ok) {
        snprintf(
            msg, sizeof msg, "CHOICE_WAIT leaked state: chosen=%u outcome=%d (%s)", chosen, (int)outcome,
            eq ? "unexpected outcome" : diff
        );
    }
    report_result("A1_trial_pre_post_state_equality", ok, msg);
    free_snapshot(&before);
    solver_free(&solver);
}

/* ── A2: Pre-existing binding preserved + dangling/reused ID detection ─── */

static void hook_a2_binding_and_dangling_id(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A2a_preexisting_binding_and_dangling_id", false, "init_solver OOM");
        return;
    }
    generate(&solver);

    /* Locate Holder's instance property `x` (whose value is `makeWrapped(1)`, still an unbound
     * TYPE_VARIABLE) and its twin `$x`. */
    uint32_t x_decl = NONE, dollar_x_decl = NONE, static_dollar_x = NONE;
    for (size_t d = 0; d < bind->out->ndecls; d++) {
        const MsfDecl *decl = &bind->out->decls[d];
        uint32_t nlen = 0;
        const uint8_t *name = msf_names_text(bind->names, decl->name, &nlen);
        if (!name) {
            continue;
        }
        if (x_decl == NONE && nlen == 1 && name[0] == 'x' && !decl->implicit &&
            opt_has(solver.of_decl[d])) {
            uint32_t ty = follow_bindings(&solver, opt_get(solver.of_decl[d]));
            if (solver.types[ty].kind == TYPE_VARIABLE) {
                x_decl = (uint32_t)d;
            }
        } else if (nlen == 2 && name[0] == '$' && name[1] == 'x' && decl->implicit) {
            if (dollar_x_decl == NONE) {
                dollar_x_decl = (uint32_t)d;
            } else {
                static_dollar_x = (uint32_t)d;
            }
        }
    }

    if (x_decl == NONE || dollar_x_decl == NONE || static_dollar_x == NONE) {
        report_result("A2a_preexisting_binding_and_dangling_id", false, "setup failed: decls not found");
        solver_free(&solver);
        return;
    }

    uint32_t var_x = follow_bindings(&solver, opt_get(solver.of_decl[x_decl]));
    uint32_t holder_name = msf_names_find(bind->names, (const uint8_t *)"Holder", 6);
    uint32_t holder_ty = make_type(&solver, TYPE_NOMINAL, holder_name, NULL, 0);
    uint32_t cands[2] = { dollar_x_decl, static_dollar_x };
    uint32_t stored = store_candidates(&solver, cands, NULL, 2);
    uint32_t result_var = new_variable(&solver);
    Constraint choice = { .kind = CONSTRAINT_CHOICE,
                          .node = NONE,
                          .as.choice = { .base = holder_ty,
                                         .result = result_var,
                                         .name = bind->out->decls[dollar_x_decl].name,
                                         .candidates = stored,
                                         .ncandidates = 2,
                                         .call = false } };

    /* Unforced choose with 2 candidates of different types & no expected result -> CHOICE_WAIT!
     * try_candidate runs on candidate 0 (`var x`'s `$x`), calls twin_type -> unify(Inner<W>, var_x),
     * then calls undo_trial without unbinding var_x. */
    uint32_t fn = NONE;
    Choice outcome = CHOICE_ONE;
    (void)choose(&solver, &choice, /*force=*/false, &fn, NULL, NULL, &outcome, NULL, NULL);

    char dangling_msg[128] = "";
    uint32_t dangling = count_dangling_ids(&solver, dangling_msg, sizeof dangling_msg);
    char msg[256];
    bool ok_a = solver.types[var_x].as.var.binding == NONE && dangling == 0;
    if (!ok_a) {
        snprintf(
            msg, sizeof msg, "var_x(%u).binding=%u (ntypes=%u, dangling=%u: %s)", var_x,
            solver.types[var_x].as.var.binding, solver.ntypes, dangling, dangling_msg
        );
    }
    report_result("A2a_preexisting_binding_and_dangling_id", ok_a, msg);

    /* A2b: Allocate unrelated String types on top of rolled-back slots and verify var_x was NOT
     * silently hijacked to String! */
    uint32_t str_name = msf_names_find(bind->names, (const uint8_t *)"String", 6);
    for (int k = 0; k < 6; k++) {
        (void)make_type(&solver, TYPE_NOMINAL, str_name, NULL, 0);
    }
    uint32_t resolved = follow_bindings(&solver, var_x);
    bool ok_b = resolved == var_x && solver.types[resolved].kind == TYPE_VARIABLE;
    if (!ok_b) {
        snprintf(
            msg, sizeof msg, "slot reuse hijacked var_x(%u) -> type %u (kind=%u, name==String:%d)",
            var_x, resolved, solver.types[resolved].kind,
            solver.types[resolved].kind == TYPE_NOMINAL && solver.types[resolved].name == str_name
        );
    }
    report_result("A2b_slot_reuse_hijacks_preexisting_var", ok_b, msg);
    solver_free(&solver);
}

/* ── A3: Pre-existing SolverType.pack flag mutated by rejected trial ───── */

static void hook_a3_pack_flag_leak(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A3_preexisting_pack_flag_preserved", false, "init_solver OOM");
        return;
    }
    generate(&solver);

    /* Build `Ev<C_var, T_var>.Type` with T_var.pack == 0, then run a failing call `Ev(wrong: 1)`
     * against Ev's two initializers (`init(pack: repeat each T)` and `init(other: Int)`). */
    uint32_t ev_name = msf_names_find(bind->names, (const uint8_t *)"Ev", 2);
    uint32_t c_var = new_variable(&solver);
    uint32_t t_var = new_variable(&solver);
    uint32_t ev_args[2] = { c_var, t_var };
    uint32_t ev_ty = make_type(&solver, TYPE_NOMINAL, ev_name, ev_args, 2);
    uint32_t ev_meta = make_type(&solver, TYPE_METATYPE, 0, &ev_ty, 1);

    U32Buf cands = { 0 };
    bool open = false, on_type = false;
    uint32_t ncands =
        members_on(&solver, ev_meta, initializer_name(bind), NONE, &cands, &open, &on_type);
    uint32_t wrong_label = name_add(bind, (const uint8_t *)"wrong", 5);
    uint32_t int_name = msf_names_find(bind->names, (const uint8_t *)"Int", 3);
    ConstraintArg arg = { .t = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0),
                          .label = wrong_label,
                          .node = NONE };
    uint32_t stored_args = store_arguments(&solver, &arg, 1);
    uint32_t stored_cands = store_candidates(&solver, u32_buf_cdata(&cands), NULL, ncands);
    u32_buf_free(&cands);
    Constraint choice = { .kind = CONSTRAINT_CHOICE,
                          .node = NONE,
                          .as.choice = { .base = ev_meta,
                                         .result = new_variable(&solver),
                                         .name = initializer_name(bind),
                                         .args = stored_args,
                                         .nargs = 1,
                                         .candidates = stored_cands,
                                         .ncandidates = ncands,
                                         .call = true } };

    uint8_t pack_before = solver.vars[solver.types[t_var].as.var.info].pack;
    uint32_t fn = NONE;
    Choice outcome = CHOICE_ONE;
    uint32_t chosen =
        choose(&solver, &choice, /*force=*/true, &fn, NULL, NULL, &outcome, NULL, NULL);

    char msg[256];
    bool ok = chosen == NONE && pack_before == 0 && !solver.vars[solver.types[t_var].as.var.info].pack;
    if (!ok) {
        snprintf(
            msg, sizeof msg, "rejected trial mutated pre-existing t_var(%u).pack: %u -> %u (outcome=%d)",
            t_var, pack_before, (unsigned)solver.vars[solver.types[t_var].as.var.info].pack, (int)outcome
        );
    }
    report_result("A3_preexisting_pack_flag_preserved", ok, msg);
    solver_free(&solver);
}

/* ── A4: Side channel `callee_*` clobbered with dangling IDs ───────────── */

static void hook_a4_callee_side_channel(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A4_side_channel_callee_restored", false, "init_solver OOM");
        return;
    }
    generate(&solver);

    uint32_t f_decl = find_decl_named(bind, "genericFn", false);
    if (f_decl == NONE) {
        report_result("A4_side_channel_callee_restored", false, "setup failed: genericFn not found");
        solver_free(&solver);
        return;
    }

    uint32_t stored_cands = store_candidates(&solver, &f_decl, NULL, 1);
    uint32_t wrong_label = name_add(bind, (const uint8_t *)"nope", 4);
    ConstraintArg arg = { .t = new_variable(&solver), .label = wrong_label, .node = NONE };
    uint32_t stored_args = store_arguments(&solver, &arg, 1);
    Constraint choice = { .kind = CONSTRAINT_CHOICE,
                          .node = NONE,
                          .as.choice = { .base = NONE,
                                         .result = new_variable(&solver),
                                         .name = bind->out->decls[f_decl].name,
                                         .args = stored_args,
                                         .nargs = 1,
                                         .candidates = stored_cands,
                                         .ncandidates = 1,
                                         .call = true } };

    solver.ncallee = 0;
    uint32_t fn = NONE;
    Choice outcome = CHOICE_ONE;
    (void)choose(&solver, &choice, /*force=*/true, &fn, NULL, NULL, &outcome, NULL, NULL);

    char dangling_msg[128] = "";
    uint32_t dangling = count_dangling_ids(&solver, dangling_msg, sizeof dangling_msg);
    char msg[256];
    bool ok = solver.ncallee == 0 && dangling == 0;
    if (!ok) {
        snprintf(
            msg, sizeof msg, "ncallee leaked (%u, dangling=%u: %s)", solver.ncallee, dangling,
            dangling_msg
        );
    }
    report_result("A4_side_channel_callee_restored", ok, msg);
    solver_free(&solver);
}

/* ── A5: Property wrapper initializer_parameter_type leaks CONSTRAINT_EQUAL */

static void hook_a5_wrapper_init_leak(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A5_wrapper_init_no_constraint_leak", false, "init_solver OOM");
        return;
    }
    generate(&solver);

    /* Find the `_value` twin of `@Published var value = 42`. */
    uint32_t twin_decl = find_decl_named(bind, "_value", true);
    if (twin_decl == NONE) {
        report_result("A5_wrapper_init_no_constraint_leak", false, "setup failed: _value not found");
        solver_free(&solver);
        return;
    }

    uint32_t nconstraints_before = solver.nconstraints;
    TypeParamMap map = { .count = 0, .fresh = true };
    uint32_t ty = twin_type(&solver, twin_decl, &map);
    type_param_map_free(&map);

    uint32_t leaked_eq = 0;
    for (uint32_t i = nconstraints_before; i < solver.nconstraints; i++) {
        if (solver.constraints[i].kind == CONSTRAINT_EQUAL) {
            leaked_eq++;
        }
    }

    char msg[256];
    bool ok = ty != NONE && leaked_eq == 0;
    if (!ok) {
        snprintf(
            msg, sizeof msg,
            "initializer_parameter_type leaked %u CONSTRAINT_EQUAL constraint(s) from unused init "
            "(nconstraints %u -> %u)",
            leaked_eq, nconstraints_before, solver.nconstraints
        );
    }
    report_result("A5_wrapper_init_no_constraint_leak", ok, msg);
    solver_free(&solver);
}

/* ── A6: Nested trial isolation (outer guessing & state clobbered) ─────── */

static void hook_a6_nested_trial_isolation(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A6_nested_trial_isolation", false, "init_solver OOM");
        return;
    }
    generate(&solver);

    uint32_t f_decl = find_decl_named(bind, "nestedTarget", false);
    if (f_decl == NONE) {
        report_result("A6_nested_trial_isolation", false, "setup failed: nestedTarget not found");
        solver_free(&solver);
        return;
    }

    /* Simulate being inside an active outer trial with `guessing = true` and saved callee params,
     * then invoke an inner `choose` (exactly as `type_if_stepped -> choose` does inside an outer
     * trial). */
    solver.guessing = true;
    uint32_t saved_var = new_variable(&solver);
    solver_reserve_callee(&solver, 1);
    solver.ncallee = 1;
    solver.callee[0] = (CalleeParam){ .name = bind->out->decls[f_decl].name, .type = saved_var, .own = true };
    solver.callee_named = 1;

    uint32_t stored_cands = store_candidates(&solver, &f_decl, NULL, 1);
    Constraint inner_choice = { .kind = CONSTRAINT_CHOICE,
                                .node = NONE,
                                .as.choice = { .base = NONE,
                                               .result = new_variable(&solver),
                                               .name = bind->out->decls[f_decl].name,
                                               .candidates = stored_cands,
                                               .ncandidates = 1,
                                               .call = false } };

    uint32_t fn = NONE;
    Choice outcome = CHOICE_ONE;
    (void)choose(&solver, &inner_choice, /*force=*/true, &fn, NULL, NULL, &outcome, NULL, NULL);

    char msg[256];
    bool ok = solver.guessing == true && solver.ncallee == 1 && solver.callee[0].type == saved_var;
    if (!ok) {
        snprintf(
            msg, sizeof msg,
            "inner choose clobbered outer trial: guessing 1->%d, ncallee 1->%u, callee[0].type %u->%u",
            (int)solver.guessing, solver.ncallee, saved_var,
            solver.ncallee ? solver.callee[0].type : NONE
        );
    }
    report_result("A6_nested_trial_isolation", ok, msg);
    solver_free(&solver);
}

/* ── A7: Permanent cache lifetime (of_decl / of_node dangling after trial) */

static void hook_a7_permanent_cache_lifetime(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A7_permanent_cache_of_decl_lifetime", false, "init_solver OOM");
        return;
    }

    /* Intentionally DO NOT eagerly call generate() on all decls: simulate lazy declaration
     * resolution when a trial evaluates a candidate that triggers wrapper twin synthesis
     * (`declared_value_type -> decl_type`) while `of_decl[x]` is still OPT_NONE. */
    uint32_t x_decl = find_decl_named(bind, "lazyProp", false);
    uint32_t dollar_decl = find_decl_named(bind, "$lazyProp", true);
    uint32_t other_decl = find_decl_named(bind, "otherProp", false);
    if (x_decl == NONE || dollar_decl == NONE || other_decl == NONE) {
        report_result("A7_permanent_cache_of_decl_lifetime", false, "setup failed: lazyProp/otherProp not found");
        solver_free(&solver);
        return;
    }

    uint32_t holder_name = msf_names_find(bind->names, (const uint8_t *)"LazyHolder", 10);
    uint32_t holder_ty = make_type(&solver, TYPE_NOMINAL, holder_name, NULL, 0);
    uint32_t cands[2] = { dollar_decl, other_decl };
    uint32_t stored = store_candidates(&solver, cands, NULL, 2);
    Constraint choice = { .kind = CONSTRAINT_CHOICE,
                          .node = NONE,
                          .as.choice = { .base = holder_ty,
                                         .result = new_variable(&solver),
                                         .name = bind->out->decls[dollar_decl].name,
                                         .candidates = stored,
                                         .ncandidates = 2,
                                         .call = false } };

    /* Before trial: of_decl[x_decl] is OPT_NONE. Run unforced choose over two distinct candidates
     * (`$lazyProp: Bool` and `otherProp: String`) -> both fit, tie -> `CHOICE_WAIT`, both trials
     * rolled back! */
    bool empty_before = !opt_has(solver.of_decl[x_decl]);
    uint32_t ntypes_before = solver.ntypes;
    uint32_t fn = NONE;
    Choice outcome = CHOICE_ONE;
    uint32_t chosen =
        choose(&solver, &choice, /*force=*/false, &fn, NULL, NULL, &outcome, NULL, NULL);

    char dangling_msg[128] = "";
    uint32_t dangling = count_dangling_ids(&solver, dangling_msg, sizeof dangling_msg);
    char msg[256];
    bool ok = chosen == NONE && outcome == CHOICE_WAIT && empty_before &&
              !opt_has(solver.of_decl[x_decl]) && solver.ntypes == ntypes_before && dangling == 0;
    if (!ok) {
        snprintf(
            msg, sizeof msg,
            "lazy decl_type inside discarded trial left permanent cache dangling: "
            "chosen=%u outcome=%d of_decl[lazyProp]=%s(%u) ntypes=%u decl_end=%u nconstraints=%u "
            "(dangling=%u: %s)",
            chosen, (int)outcome, opt_has(solver.of_decl[x_decl]) ? "SOME" : "NONE",
            opt_or(solver.of_decl[x_decl], NONE), solver.ntypes, solver.decl_end[x_decl],
            solver.nconstraints, dangling, dangling_msg
        );
    }
    report_result("A7_permanent_cache_of_decl_lifetime", ok, msg);
    solver_free(&solver);
}

/* ── A8: StepResult dual-axis contract & Constraint.outcome recording ──── */

static void hook_a8_step_result_outcome(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    _Static_assert(sizeof(Constraint) == 36, "Constraint size should stay 36 bytes");
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A8_step_result_outcome_recorded", false, "init_solver OOM");
        return;
    }

    uint32_t int_name = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t str_name = name_add(bind, (const uint8_t *)"String", 6);
    uint32_t int_ty = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    uint32_t str_ty = make_type(&solver, TYPE_NOMINAL, str_name, NULL, 0);
    uint32_t lit_var = new_variable(&solver);

    uint32_t c_ok = add_constraint(
        &solver, (Constraint){ .kind = CONSTRAINT_EQUAL,
                               .node = NONE,
                               .as.equal = { .lhs = int_ty, .rhs = int_ty } }
    );
    uint32_t c_unsat = add_constraint(
        &solver, (Constraint){ .kind = CONSTRAINT_EQUAL,
                               .node = NONE,
                               .as.equal = { .lhs = int_ty, .rhs = str_ty } }
    );
    uint32_t c_wait = add_constraint(
        &solver, (Constraint){ .kind = CONSTRAINT_LITERAL_DEFAULT,
                               .node = NONE,
                               .as.literal_default = { .type = lit_var, .rule = 0 } }
    );

    /* Unforced literal default waits with OUTCOME_UNKNOWN and stays undone (OUTCOME_NONE). */
    StepResult r_wait = step_constraint(&solver, c_wait, false);
    bool wait_ok = r_wait.schedule == STEP_WAIT && r_wait.outcome == OUTCOME_UNKNOWN &&
                   !solver.constraints[c_wait].done &&
                   solver.constraints[c_wait].outcome == OUTCOME_NONE;

    /* Equal(Int, Int) succeeds; Equal(Int, String) finishes with OUTCOME_UNSATISFIED. */
    StepResult r_ok = step_constraint(&solver, c_ok, false);
    if (r_ok.schedule == STEP_DONE) {
        solver_finish_constraint(&solver, c_ok, r_ok.outcome);
    }
    StepResult r_unsat = step_constraint(&solver, c_unsat, false);
    if (r_unsat.schedule == STEP_DONE) {
        solver_finish_constraint(&solver, c_unsat, r_unsat.outcome);
    }
    bool outcomes_ok = r_ok.schedule == STEP_DONE && r_ok.outcome == OUTCOME_OK &&
                       solver.constraints[c_ok].done &&
                       solver.constraints[c_ok].outcome == OUTCOME_OK &&
                       r_unsat.schedule == STEP_DONE && r_unsat.outcome == OUTCOME_UNSATISFIED &&
                       solver.constraints[c_unsat].done &&
                       solver.constraints[c_unsat].outcome == OUTCOME_UNSATISFIED;

    /* Trial discard restores both done and outcome on a pre-existing constraint. */
    SolverTrial trial;
    solver_trial_begin(&solver, &trial);
    solver_finish_constraint(&solver, c_wait, OUTCOME_LIMIT);
    bool in_trial_ok = solver.constraints[c_wait].done &&
                       solver.constraints[c_wait].outcome == OUTCOME_LIMIT;
    solver_trial_discard(&solver, &trial);
    bool rollback_ok = in_trial_ok && !solver.constraints[c_wait].done &&
                       solver.constraints[c_wait].outcome == OUTCOME_NONE;

    char msg[256] = "";
    bool ok = wait_ok && outcomes_ok && rollback_ok;
    if (!ok) {
        snprintf(
            msg, sizeof msg, "wait_ok=%d outcomes_ok=%d rollback_ok=%d", (int)wait_ok,
            (int)outcomes_ok, (int)rollback_ok
        );
    }
    report_result("A8_step_result_outcome_recorded", ok, msg);
    solver_free(&solver);
}

/* ── A9: Phase 6A dynamic TypeParamMap (>16 / >8 own) & CalleeParams ───── */

static void hook_a9_dynamic_callee_and_map(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A9_dynamic_callee_and_type_param_map", false, "init_solver OOM");
        return;
    }

    /* 1. Exercise TypeParamMap past both old limits (16 params, 8 own params). */
    TypeParamMap map = { .fresh = true };
    uint32_t names[24], vars[24];
    bool map_ok = true;
    for (uint32_t i = 0; i < 24; i++) {
        char buf[16];
        int len = snprintf(buf, sizeof buf, "TP_%u", i);
        names[i] = name_add(bind, (const uint8_t *)buf, (uint32_t)len);
        vars[i] = new_variable(&solver);
        map_ok &= type_param_map_add(&solver, &map, names[i], vars[i]);
        if (i < 12) {
            map_ok &= type_param_map_add_own(&solver, &map, names[i]);
        }
    }
    map_ok &= map.count == 24 && map.nown == 12 && map.heap_names != NULL && map.heap_own != NULL;
    for (uint32_t i = 0; i < 24; i++) {
        map_ok &= map_find(&map, names[i]) == vars[i];
        map_ok &= declared_by_candidate(&solver, &map, names[i]) == (i < 12);
    }

    /* 2. Clone and swap-remove without affecting original. */
    TypeParamMap copy;
    bool clone_ok = type_param_map_clone(&solver, &copy, &map);
    if (clone_ok) {
        type_param_map_remove(&copy, 5);
        clone_ok &= copy.count == 23 && map_find(&copy, names[5]) == NONE &&
                    map_find(&copy, names[23]) == vars[23] && map.count == 24 &&
                    map_find(&map, names[5]) == vars[5];
        type_param_map_free(&copy);
    }

    /* 3. Populate Solver.callee past 16 entries and verify trial discard + nested restore. */
    keep_callee_parameters(&solver, &map, 20);
    bool callee_ok = solver.ncallee == 24 && solver.callee_named == 20 &&
                     solver.callee[23].name == names[23] && solver.callee[23].type == vars[23] &&
                     solver.callee[11].own == true && solver.callee[12].own == false;

    SolverTrial outer;
    solver_trial_begin(&solver, &outer);
    solver.ncallee = 2;
    solver.callee[0].name = names[23];
    solver.callee_named = 1;
    SolverTrial inner;
    solver_trial_begin(&solver, &inner);
    solver.ncallee = 0;
    solver_trial_discard(&solver, &inner);
    callee_ok &= solver.ncallee == 2 && solver.callee_named == 1 && solver.callee[0].name == names[23];
    solver_trial_discard(&solver, &outer);
    callee_ok &= solver.ncallee == 24 && solver.callee_named == 20 &&
                 solver.callee[0].name == names[0] && solver.callee[23].type == vars[23];

    type_param_map_free(&map);

    char msg[256] = "";
    bool ok = map_ok && clone_ok && callee_ok && !solver.out_of_memory;
    if (!ok) {
        snprintf(
            msg, sizeof msg, "map_ok=%d clone_ok=%d callee_ok=%d oom=%d", (int)map_ok, (int)clone_ok,
            (int)callee_ok, (int)solver.out_of_memory
        );
    }
    report_result("A9_dynamic_callee_and_type_param_map", ok, msg);
    solver_free(&solver);
}

/* ── A10: Phase 6C 32-bit nargs (>255) and dynamic fn param_flags (>8) ─── */

static void hook_a10_dynamic_fn_flags_and_nargs(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A10_dynamic_fn_param_flags_and_nargs", false, "init_solver OOM");
        return;
    }

    uint32_t int_name = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t int_ty = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);

    /* 1. Build a 300-arg tuple and 300-arg function (299 params + 1 return) past old UINT8_MAX. */
    uint32_t wide_args[300];
    for (uint32_t i = 0; i < 300; i++) {
        wide_args[i] = int_ty;
    }
    uint32_t wide_tuple = make_type(&solver, TYPE_TUPLE, 0, wide_args, 300);
    uint32_t fn_a = make_type(&solver, TYPE_FUNCTION, 0, wide_args, 300);
    uint32_t fn_b = make_type(&solver, TYPE_FUNCTION, 0, wide_args, 300);
    uint32_t fn_plain = make_type(&solver, TYPE_FUNCTION, 0, wide_args, 300);

    bool nargs_ok = solver.types[wide_tuple].kind == TYPE_TUPLE &&
                    solver.types[wide_tuple].nargs == 300 &&
                    solver.types[fn_a].kind == TYPE_FUNCTION && solver.types[fn_a].nargs == 300 &&
                    type_arg(&solver, wide_tuple, 299) == int_ty;

    /* 2. Test elements_used past old uint8_t cap (index 270 -> elements_used == 271). */
    uint32_t res_var = new_variable(&solver);
    solver.vars[solver.types[res_var].as.var.info].chosen = true;
    uint32_t elem_var = new_variable(&solver);
    add_constraint(
        &solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                               .node = NONE,
                               .as.member = { .base = res_var,
                                              .result = elem_var,
                                              .name = MSF_SEMA_NO_NAME,
                                              .tuple_index = 270 } }
    );
    bool elem_ok = solver.vars[solver.types[res_var].as.var.info].elements_used == 271;

    /* 3. Set param_flags past old 8-bit cap: marked at 10 & 260, tail at 298. */
    uint8_t flags_a[299] = { 0 };
    uint8_t flags_b[299] = { 0 };
    uint8_t flags_zero[299] = { 0 };
    flags_a[10] = MSF_SEMA_TY_PARAM_MARKED;
    flags_a[260] = MSF_SEMA_TY_PARAM_MARKED;
    flags_a[298] = MSF_SEMA_TY_PARAM_TAIL;
    memcpy(flags_b, flags_a, sizeof flags_b);

    set_fn_param_flags(&solver, fn_plain, flags_zero, 299);
    bool plain_zero_alloc = !opt_has(solver.types[fn_plain].as.fn.param_flags) &&
                            solver.types[fn_plain].as.fn.marks_known &&
                            solver.nfn_param_flags == 0;

    set_fn_param_flags(&solver, fn_a, flags_a, 299);
    set_fn_param_flags(&solver, fn_b, flags_b, 299);
    bool same_flags_ok =
        fn_param_flag(&solver, &solver.types[fn_a], 0) == 0 &&
        fn_param_flag(&solver, &solver.types[fn_a], 10) == MSF_SEMA_TY_PARAM_MARKED &&
        fn_param_flag(&solver, &solver.types[fn_a], 260) == MSF_SEMA_TY_PARAM_MARKED &&
        fn_param_flag(&solver, &solver.types[fn_a], 298) == MSF_SEMA_TY_PARAM_TAIL &&
        !marks_differ(&solver, &solver.types[fn_a], &solver.types[fn_b]) &&
        marks_differ(&solver, &solver.types[fn_a], &solver.types[fn_plain]);

    /* Flip ONLY param index 260 on fn_c -> marks_differ must detect it! */
    uint32_t fn_c = make_type(&solver, TYPE_FUNCTION, 0, wide_args, 300);
    flags_b[260] = 0;
    set_fn_param_flags(&solver, fn_c, flags_b, 299);
    bool diff_high_idx_ok = marks_differ(&solver, &solver.types[fn_a], &solver.types[fn_c]);

    /* 4. Trial discard rewinds fn_param_flags pool and restores pre-trial fn_plain's OPT_NONE. */
    uint32_t pool_before = solver.nfn_param_flags;
    SolverTrial trial;
    solver_trial_begin(&solver, &trial);
    set_fn_param_flags(&solver, fn_plain, flags_a, 299);
    bool mutated_in_trial = opt_has(solver.types[fn_plain].as.fn.param_flags) &&
                            !marks_differ(&solver, &solver.types[fn_a], &solver.types[fn_plain]) &&
                            solver.nfn_param_flags > pool_before;
    solver_trial_discard(&solver, &trial);
    bool rollback_ok = mutated_in_trial && solver.nfn_param_flags == pool_before &&
                       !opt_has(solver.types[fn_plain].as.fn.param_flags) &&
                       marks_differ(&solver, &solver.types[fn_a], &solver.types[fn_plain]);

    char msg[256] = "";
    bool ok = nargs_ok && elem_ok && plain_zero_alloc && same_flags_ok && diff_high_idx_ok &&
              rollback_ok && !solver.out_of_memory;
    if (!ok) {
        snprintf(
            msg, sizeof msg,
            "nargs=%d elem=%d zero=%d same=%d diff260=%d rollback=%d oom=%d", (int)nargs_ok,
            (int)elem_ok, (int)plain_zero_alloc, (int)same_flags_ok, (int)diff_high_idx_ok,
            (int)rollback_ok, (int)solver.out_of_memory
        );
    }
    report_result("A10_dynamic_fn_param_flags_and_nargs", ok, msg);
    solver_free(&solver);
}

/* ── A11: Phase 6F genuine resource limits report OUTCOME_LIMIT ────────── */

static void hook_a11_resource_limit_outcome(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A11_resource_limit_reports_outcome_limit", false, "init_solver OOM");
        return;
    }

    uint32_t int_name = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t str_name = name_add(bind, (const uint8_t *)"String", 6);
    uint32_t box_name = name_add(bind, (const uint8_t *)"Box", 3);

    /* 1) Unify depth limit (> MATCH_MAX_DEPTH = 16): two 20-deep Box<...<Int/String>> types. */
    uint32_t deep_a = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    uint32_t deep_b = make_type(&solver, TYPE_NOMINAL, str_name, NULL, 0);
    for (int i = 0; i < 20; i++) {
        deep_a = make_type(&solver, TYPE_NOMINAL, box_name, &deep_a, 1);
        deep_b = make_type(&solver, TYPE_NOMINAL, box_name, &deep_b, 1);
    }
    uint32_t eq_ci = add_constraint(
        &solver,
        (Constraint){ .kind = CONSTRAINT_EQUAL,
                      .node = NONE,
                      .as.equal = { .lhs = deep_a, .rhs = deep_b } }
    );
    StepResult eq_res = step_constraint(&solver, eq_ci, false);
    if (eq_res.schedule == STEP_DONE) {
        solver_finish_constraint(&solver, eq_ci, eq_res.outcome);
    }
    bool eq_limit_ok = eq_res.schedule == STEP_DONE && eq_res.outcome == OUTCOME_LIMIT &&
                       solver.constraints[eq_ci].done &&
                       solver.constraints[eq_ci].outcome == OUTCOME_LIMIT;

    /* 2) Converts depth limit (> CONVERTS_MAX_DEPTH = 12): 15-deep nested Optionals. */
    uint32_t opt_a = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    uint32_t opt_b = make_type(&solver, TYPE_NOMINAL, str_name, NULL, 0);
    for (int i = 0; i < 15; i++) {
        opt_a = make_optional(&solver, opt_a);
        opt_b = make_optional(&solver, opt_b);
    }
    uint32_t conv_ci = add_constraint(
        &solver,
        (Constraint){ .kind = CONSTRAINT_CONVERT,
                      .node = NONE,
                      .as.convert = { .have = opt_a, .want = opt_b, .rule = -1 } }
    );
    StepResult conv_res = step_constraint(&solver, conv_ci, true);
    if (conv_res.schedule == STEP_DONE) {
        solver_finish_constraint(&solver, conv_ci, conv_res.outcome);
    }
    bool conv_limit_ok = conv_res.schedule == STEP_DONE && conv_res.outcome == OUTCOME_LIMIT &&
                         solver.constraints[conv_ci].done &&
                         solver.constraints[conv_ci].outcome == OUTCOME_LIMIT;

    /* 3) Round budget exhaustion in solve_rounds: force a 2-round chain with max_rounds = 1. */
    uint32_t v0 = new_variable(&solver);
    uint32_t v1 = new_variable(&solver);
    uint32_t int_ty = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    /* First constraint waits (unwrapping unknown v0); second resolves v0 in round 1 ->
       with max_rounds = 1, the waiting constraint must finish with OUTCOME_LIMIT, not silently! */
    uint32_t wait_ci = add_constraint(
        &solver,
        (Constraint){ .kind = CONSTRAINT_UNWRAP,
                      .node = NONE,
                      .as.unwrap = { .wrapped = v0, .result = v1 } }
    );
    uint32_t resolve_ci = add_constraint(
        &solver,
        (Constraint){ .kind = CONSTRAINT_EQUAL,
                      .node = NONE,
                      .as.equal = { .lhs = v0, .rhs = make_optional(&solver, int_ty) } }
    );
    solver.max_rounds = 1;
    solve_rounds(&solver);
    bool round_limit_ok = solver.constraints[resolve_ci].done &&
                          solver.constraints[resolve_ci].outcome == OUTCOME_OK &&
                          solver.constraints[wait_ci].done &&
                          solver.constraints[wait_ci].outcome == OUTCOME_LIMIT;

    char msg[256] = "";
    bool ok = eq_limit_ok && conv_limit_ok && round_limit_ok && !solver.out_of_memory;
    if (!ok) {
        snprintf(
            msg, sizeof msg,
            "eq=%d(sched=%d out=%d) conv=%d(sched=%d out=%d) round=%d(res=%d wait=%d) oom=%d",
            (int)eq_limit_ok, (int)eq_res.schedule, (int)eq_res.outcome, (int)conv_limit_ok,
            (int)conv_res.schedule, (int)conv_res.outcome, (int)round_limit_ok,
            (int)solver.constraints[resolve_ci].outcome, (int)solver.constraints[wait_ci].outcome,
            (int)solver.out_of_memory
        );
    }
    report_result("A11_resource_limit_reports_outcome_limit", ok, msg);
    solver_free(&solver);
}

static void hook_a12_conversion_trace_rollback(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A12_conversion_trace_rollback", false, "init_solver OOM");
        return;
    }
    bool saved_dec = bind->decisions;
    bind->decisions = true;
    uint32_t int_name = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t int_ty = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    uint32_t opt_int_ty = make_optional(&solver, int_ty);

    uint32_t base_v = solver.nconversion_values;
    uint32_t base_p = solver.nconversion_parts;
    uint32_t base_a = solver.napplied_conversions;
    uint32_t base_s = solver.napplied_steps;
    uint32_t base_src = solver.napplied_sources;

    SolverTrial outer, inner;
    solver_trial_begin(&solver, &outer);
    note_conversion_value(&solver, 0, 0);
    record_applied_conversion(
        &solver, (AppliedConversion){ .constraint = 0,
                                      .have = int_ty,
                                      .want = opt_int_ty,
                                      .rule = -1,
                                      .kind = APPLIED_CONV_RULES }
    );
    uint32_t outer_steps = solver.napplied_steps;
    solver_trial_begin(&solver, &inner);
    note_conversion_part(&solver, 0, 0, 1);
    record_applied_conversion(
        &solver, (AppliedConversion){ .constraint = 0,
                                      .have = int_ty,
                                      .want = opt_int_ty,
                                      .rule = -1,
                                      .kind = APPLIED_CONV_KEYPATH_FN }
    );
    bool in_inner = solver.napplied_conversions == base_a + 2 &&
                    solver.napplied_steps > outer_steps;
    solver_trial_discard(&solver, &inner);

    bool after_inner = in_inner && solver.nconversion_values == base_v + 1 &&
                       solver.nconversion_parts == base_p &&
                       solver.napplied_conversions == base_a + 1 &&
                       solver.napplied_steps == outer_steps &&
                       outer_steps > base_s;
    solver_trial_discard(&solver, &outer);
    bool after_outer = solver.nconversion_values == base_v &&
                       solver.nconversion_parts == base_p &&
                       solver.napplied_conversions == base_a &&
                       solver.napplied_steps == base_s &&
                       solver.napplied_sources == base_src;
    bind->decisions = saved_dec;
    report_result(
        "A12_conversion_trace_rollback", after_inner && after_outer,
        "conversion trace counters failed to rewind across nested trials"
    );
    solver_free(&solver);
}

/* ── A13: Nested inner commit -> outer discard full logical equivalence ── */

static void hook_a13_nested_inner_commit_outer_discard(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A13_nested_inner_commit_outer_discard", false, "init_solver OOM");
        return;
    }

    uint32_t int_name = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t str_name = name_add(bind, (const uint8_t *)"String", 6);
    uint32_t pre_v = new_variable(&solver);
    uint32_t t_int = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    uint32_t t_str = make_type(&solver, TYPE_NOMINAL, str_name, NULL, 0);
    uint32_t eq_ci = add_constraint(
        &solver,
        (Constraint){ .kind = CONSTRAINT_EQUAL, .node = 0, .as.equal = { .lhs = pre_v, .rhs = t_int } }
    );
    uint32_t napplied_before = solver.napplied_conversions;

    SolverSnapshot before = take_snapshot(&solver);

    SolverTrial outer;
    bool outer_started = solver_trial_begin(&solver, &outer);
    uint32_t outer_v = new_variable(&solver);
    solver_set_recorded(&solver, 0, 1);

    SolverTrial inner;
    bool inner_started = solver_trial_begin(&solver, &inner);
    SOLVER_SET_TYPE_U32(&solver, pre_v, as.var.binding, t_int);
    SOLVER_SET_TYPE_U32(&solver, outer_v, as.var.binding, t_str);
    solver_finish_constraint(&solver, eq_ci, OUTCOME_OK);
    solver_set_constraint_node(&solver, eq_ci, 1);
    solver_set_names_type(&solver, 0, 1);
    AppliedConversion ac = { .kind = 1 };
    PUSH(&solver, solver.applied_conversions, solver.napplied_conversions, solver.applied_conversions_cap, ac);
    solver_trial_commit(&solver, &inner);

    bool visible_in_outer = outer_started && inner_started &&
                            solver.types[pre_v].as.var.binding == t_int &&
                            solver.types[outer_v].as.var.binding == t_str &&
                            solver.constraints[eq_ci].done &&
                            solver.constraints[eq_ci].outcome == OUTCOME_OK &&
                            solver.napplied_conversions == napplied_before + 1;

    solver_trial_discard(&solver, &outer);

    char diff[192] = "";
    char dangling[128] = "";
    bool eq = snapshots_equal(&solver, &before, diff, sizeof diff);
    uint32_t bad = count_dangling_ids(&solver, dangling, sizeof dangling);
    bool ok = visible_in_outer && eq && bad == 0 && solver.nundo == 0 && solver.active_trial == NULL;
    char msg[256] = "";
    if (!ok) {
        snprintf(
            msg, sizeof msg, "visible=%d eq=%d(%s) bad=%u(%s) nundo=%u",
            (int)visible_in_outer, (int)eq, diff, bad, dangling, solver.nundo
        );
    }
    report_result("A13_nested_inner_commit_outer_discard", ok, msg);
    free_snapshot(&before);
    solver_free(&solver);
}

/* ── A14: Real snapshot allocation failure & OOM in solver_trial_begin ─── */

static void hook_a14_trial_begin_oom_preserves_state(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A14_trial_begin_oom_preserves_state", false, "init_solver OOM");
        return;
    }

    uint32_t int_name = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t t_int = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    if (!solver_reserve_callee(&solver, 20)) {
        report_result("A14_trial_begin_oom_preserves_state", false, "reserve_callee OOM");
        solver_free(&solver);
        return;
    }
    for (uint32_t i = 0; i < 20; i++) {
        solver.callee[i] = (CalleeParam){ .name = i + 1, .type = t_int };
    }
    solver.ncallee = 20;
    solver.callee_named = 7;

    /* Start a valid outer trial first so we also verify the active_trial chain is preserved. */
    SolverTrial outer;
    bool outer_ok = solver_trial_begin(&solver, &outer);
    SolverSnapshot before = take_snapshot(&solver);

    /* 1) Real malloc failure inside solver_save_callee (ncallee=20 > CALLEE_PARAM_INLINE=16). */
    g_fail_next_trial_malloc = 1;
    SolverTrial inner;
    bool inner_started = solver_trial_begin(&solver, &inner);
    g_fail_next_trial_malloc = 0;

    char diff1[192] = "";
    bool eq1 = snapshots_equal(&solver, &before, diff1, sizeof diff1);
    bool real_oom_ok = outer_ok && !inner_started && !inner.active &&
                       solver.active_trial == &outer && solver.out_of_memory && eq1;

    /* 2) Subsequent trial_begin while out_of_memory is already sticky also fails cleanly. */
    SolverTrial third;
    bool third_started = solver_trial_begin(&solver, &third);
    char diff2[192] = "";
    bool eq2 = snapshots_equal(&solver, &before, diff2, sizeof diff2);
    bool sticky_oom_ok = !third_started && !third.active &&
                         solver.active_trial == &outer && solver.out_of_memory && eq2;

    solver_trial_discard(&solver, &outer);
    bool discard_ok = solver.active_trial == NULL && solver.ncallee == 20 && solver.callee_named == 7;

    bool ok = real_oom_ok && sticky_oom_ok && discard_ok;
    char msg[256] = "";
    if (!ok) {
        snprintf(
            msg, sizeof msg, "real=%d(%s) sticky=%d(%s) discard=%d",
            (int)real_oom_ok, diff1, (int)sticky_oom_ok, diff2, (int)discard_ok
        );
    }
    report_result("A14_trial_begin_oom_preserves_state", ok, msg);
    free_snapshot(&before);
    solver_free(&solver);
}

/* ── A15: Atomic unification, MATCH_ALIKE safety & OOM fast-path ───────── */

static void hook_a15_atomic_unify_no_partial_bind(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A15_atomic_unify_no_partial_bind", false, "init_solver OOM");
        return;
    }

    uint32_t n_box = name_add(bind, (const uint8_t *)"Box", 3);
    uint32_t n_pair = name_add(bind, (const uint8_t *)"Pair", 4);
    uint32_t n_triple = name_add(bind, (const uint8_t *)"Triple", 6);
    uint32_t n_int = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t n_str = name_add(bind, (const uint8_t *)"String", 6);
    uint32_t n_bool = name_add(bind, (const uint8_t *)"Bool", 4);
    uint32_t n_dbl = name_add(bind, (const uint8_t *)"Double", 6);

    uint32_t v0 = new_variable(&solver);
    uint32_t v1 = new_variable(&solver);
    uint32_t t_int = make_type(&solver, TYPE_NOMINAL, n_int, NULL, 0);
    uint32_t t_str = make_type(&solver, TYPE_NOMINAL, n_str, NULL, 0);
    uint32_t t_bool = make_type(&solver, TYPE_NOMINAL, n_bool, NULL, 0);
    uint32_t t_dbl = make_type(&solver, TYPE_NOMINAL, n_dbl, NULL, 0);

    uint32_t box16_int = t_int, box16_bool = t_bool;
    for (int i = 0; i < 16; i++) {
        box16_int = make_type(&solver, TYPE_NOMINAL, n_box, &box16_int, 1);
        box16_bool = make_type(&solver, TYPE_NOMINAL, n_box, &box16_bool, 1);
    }

    /* 1) Triple<$0, Box^16<Int>, $1> vs Triple<String, Box^16<Bool>, Double>:
       arg 1 hits MATCH_LIMIT; arg 2 has unbound $1 in MATCH_ALIKE -> must stay MATCH_LIMIT
       (never spurious MATCH_FAIL), and both $0 and $1 remain NONE. */
    uint32_t lim_l_args[3] = { v0, box16_int, v1 };
    uint32_t lim_r_args[3] = { t_str, box16_bool, t_dbl };
    uint32_t lim_l = make_type(&solver, TYPE_NOMINAL, n_triple, lim_l_args, 3);
    uint32_t lim_r = make_type(&solver, TYPE_NOMINAL, n_triple, lim_r_args, 3);

    /* 2) Pair<Box^16<Int>, $0> vs Pair<Box^16<Bool>, String>:
       unbound TYPE_VARIABLE after MATCH_LIMIT must NOT produce spurious MATCH_FAIL. */
    uint32_t var_after_l_args[2] = { box16_int, v0 };
    uint32_t var_after_r_args[2] = { box16_bool, t_str };
    uint32_t var_after_l = make_type(&solver, TYPE_NOMINAL, n_pair, var_after_l_args, 2);
    uint32_t var_after_r = make_type(&solver, TYPE_NOMINAL, n_pair, var_after_r_args, 2);

    /* 3) Triple<$0, Box^16<Int>, $0> vs Triple<Int, Box^16<Bool>, String>:
       real contradiction ($0 == Int and $0 == String) beats MATCH_LIMIT -> MATCH_FAIL,
       and $0 is rolled back to NONE. */
    uint32_t contra_l_args[3] = { v0, box16_int, v0 };
    uint32_t contra_r_args[3] = { t_int, box16_bool, t_str };
    uint32_t contra_l = make_type(&solver, TYPE_NOMINAL, n_triple, contra_l_args, 3);
    uint32_t contra_r = make_type(&solver, TYPE_NOMINAL, n_triple, contra_r_args, 3);

    /* 4) Triple<$0, Int, $1> vs Triple<String, Bool, Double>: MATCH_FAIL rolls back $0. */
    uint32_t fail_l_args[3] = { v0, t_int, v1 };
    uint32_t fail_r_args[3] = { t_str, t_bool, t_dbl };
    uint32_t fail_l = make_type(&solver, TYPE_NOMINAL, n_triple, fail_l_args, 3);
    uint32_t fail_r = make_type(&solver, TYPE_NOMINAL, n_triple, fail_r_args, 3);

    /* 5) Pair<Box^16<Int>, Int> vs Pair<Box^16<Bool>, String>: concrete mismatch beats limit. */
    uint32_t prec_l_args[2] = { box16_int, t_int };
    uint32_t prec_r_args[2] = { box16_bool, t_str };
    uint32_t prec_l = make_type(&solver, TYPE_NOMINAL, n_pair, prec_l_args, 2);
    uint32_t prec_r = make_type(&solver, TYPE_NOMINAL, n_pair, prec_r_args, 2);

    SolverSnapshot before = take_snapshot(&solver);

    MatchResult r_lim = unify_checked(&solver, lim_l, lim_r, 0);
    bool lim_clean = r_lim == MATCH_LIMIT &&
                     solver.types[v0].as.var.binding == NONE &&
                     solver.types[v1].as.var.binding == NONE;

    MatchResult r_var_after = unify_checked(&solver, var_after_l, var_after_r, 0);
    bool var_after_clean = r_var_after == MATCH_LIMIT &&
                           solver.types[v0].as.var.binding == NONE;

    MatchResult r_contra = unify_checked(&solver, contra_l, contra_r, 0);
    bool contra_clean = r_contra == MATCH_FAIL &&
                        solver.types[v0].as.var.binding == NONE;

    MatchResult r_fail = unify_checked(&solver, fail_l, fail_r, 0);
    bool fail_clean = r_fail == MATCH_FAIL &&
                      solver.types[v0].as.var.binding == NONE &&
                      solver.types[v1].as.var.binding == NONE;

    MatchResult r_prec = unify_checked(&solver, prec_l, prec_r, 0);
    bool prec_ok = r_prec == MATCH_FAIL;

    /* 6) Fast-path under OOM must NOT bind v0. */
    solver.out_of_memory = true;
    MatchResult r_oom = unify_checked(&solver, v0, t_int, 0);
    solver.out_of_memory = false;
    bool oom_clean = r_oom == MATCH_FAIL && solver.types[v0].as.var.binding == NONE;

    char diff[192] = "";
    bool eq = snapshots_equal(&solver, &before, diff, sizeof diff);
    bool ok = lim_clean && var_after_clean && contra_clean && fail_clean && prec_ok && oom_clean && eq;
    char msg[256] = "";
    if (!ok) {
        snprintf(
            msg, sizeof msg, "lim=%d va=%d contra=%d fail=%d prec=%d oom=%d eq=%d(%s)",
            (int)lim_clean, (int)var_after_clean, (int)contra_clean, (int)fail_clean,
            (int)prec_ok, (int)oom_clean, (int)eq, diff
        );
    }
    report_result("A15_atomic_unify_no_partial_bind", ok, msg);
    free_snapshot(&before);
    solver_free(&solver);
}

/* ── A16: MATCH_LIMIT propagation (Box^17, Opt^15/17, overload choice) ─── */

static void hook_a16_match_limit_propagation_and_overload(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A16_match_limit_propagation_and_overload", false, "init_solver OOM");
        return;
    }

    uint32_t n_box = name_add(bind, (const uint8_t *)"Box", 3);
    uint32_t n_int = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t n_str = name_add(bind, (const uint8_t *)"String", 6);
    uint32_t t_int = make_type(&solver, TYPE_NOMINAL, n_int, NULL, 0);
    uint32_t t_str = make_type(&solver, TYPE_NOMINAL, n_str, NULL, 0);

    /* 1) Box^17<Int> vs Box^17<String>: never CONVERTS_YES or MATCH_OK. */
    uint32_t box17_int = t_int, box17_str = t_str;
    for (int i = 0; i < 17; i++) {
        box17_int = make_type(&solver, TYPE_NOMINAL, n_box, &box17_int, 1);
        box17_str = make_type(&solver, TYPE_NOMINAL, n_box, &box17_str, 1);
    }
    bool box17_ok = alike_checked(&solver, box17_int, box17_str, 0) == MATCH_LIMIT &&
                    unify_checked(&solver, box17_int, box17_str, 0) == MATCH_LIMIT &&
                    converts_to(&solver, box17_int, box17_str, -1, 0) == CONVERTS_LIMIT;

    /* 2) Opt^15 and Opt^17 must BOTH return CONVERTS_LIMIT (no depth-17 flip to YES). */
    uint32_t o15_a = t_int, o15_b = t_str;
    for (int i = 0; i < 15; i++) {
        o15_a = make_optional(&solver, o15_a);
        o15_b = make_optional(&solver, o15_b);
    }
    uint32_t o17_a = make_optional(&solver, make_optional(&solver, o15_a));
    uint32_t o17_b = make_optional(&solver, make_optional(&solver, o15_b));
    bool opt_ok = converts_to(&solver, o15_a, o15_b, -1, 0) == CONVERTS_LIMIT &&
                  converts_to(&solver, o17_a, o17_b, -1, 0) == CONVERTS_LIMIT;

    /* 3) CONSTRAINT_CONVERT on Box^17 reports OUTCOME_LIMIT + MSF_SEMA_UNKNOWN_LIMIT. */
    size_t unknowns_before = bind->out->nunknowns;
    uint32_t conv_ci = add_constraint(
        &solver,
        (Constraint){ .kind = CONSTRAINT_CONVERT,
                      .node = 0,
                      .as.convert = { .have = box17_int, .want = box17_str, .rule = -1 } }
    );
    StepResult conv_res = step_constraint(&solver, conv_ci, true);
    bool conv_ok = conv_res.schedule == STEP_DONE && conv_res.outcome == OUTCOME_LIMIT &&
                   bind->out->nunknowns > unknowns_before &&
                   bind->out->unknowns[bind->out->nunknowns - 1].why == MSF_SEMA_UNKNOWN_LIMIT;

    /* 4) Overload choice on Box^17 must return CHOICE_LIMIT (forced) / CHOICE_WAIT (unforced). */
    uint32_t pick_name = msf_names_find(bind->names, (const uint8_t *)"pick", 4);
    uint32_t cands[2] = { NONE, NONE };
    uint32_t ncands = 0;
    for (size_t d = 0; d < bind->out->ndecls && ncands < 2; d++) {
        if (bind->out->decls[d].name == pick_name) {
            cands[ncands++] = (uint32_t)d;
        }
    }
    bool choice_ok = false;
    if (ncands == 2) {
        uint32_t arg_idx = solver.ncall_args;
        ConstraintArg arg = { .t = box17_int, .label = MSF_SEMA_NO_NAME, .node = NONE };
        PUSH(&solver, solver.call_args, solver.ncall_args, solver.call_args_cap, arg);
        uint32_t stored = store_candidates(&solver, cands, NULL, 2);
        uint32_t res_v = new_variable(&solver);
        SOLVER_SET_VAR_OPT(&solver, res_v, expect, opt_some(t_str));
        Constraint ch = { .kind = CONSTRAINT_CHOICE,
                          .node = 0,
                          .as.choice = { .base = NONE,
                                         .result = res_v,
                                         .name = pick_name,
                                         .args = arg_idx,
                                         .nargs = 1,
                                         .candidates = stored,
                                         .ncandidates = 2,
                                         .call = true } };
        uint32_t fn = NONE;
        Choice out_unforced = CHOICE_ONE, out_forced = CHOICE_ONE;
        uint32_t c_u = choose(&solver, &ch, false, &fn, NULL, NULL, &out_unforced, NULL, NULL);
        uint32_t c_f = choose(&solver, &ch, true, &fn, NULL, NULL, &out_forced, NULL, NULL);
        choice_ok = c_u == NONE && out_unforced == CHOICE_WAIT &&
                    c_f == NONE && out_forced == CHOICE_LIMIT;
    }

    bool ok = box17_ok && opt_ok && conv_ok && choice_ok;
    char msg[192] = "";
    if (!ok) {
        snprintf(
            msg, sizeof msg, "box17=%d opt=%d conv=%d choice=%d(ncands=%u)",
            (int)box17_ok, (int)opt_ok, (int)conv_ok, (int)choice_ok, ncands
        );
    }
    report_result("A16_match_limit_propagation_and_overload", ok, msg);
    solver_free(&solver);
}

/* ── Main driver ───────────────────────────────────────────────────────── */

/* ── A21: applied_steps & applied_sources nested rollback + OOM safety ─── */

static void hook_a21_steps_sources_rollback_and_oom(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A21a_steps_sources_nested_rollback_and_oom", false, "init_solver OOM");
        return;
    }
    bool saved_dec = bind->decisions;
    bind->decisions = true;

    uint32_t int_name = name_add(bind, (const uint8_t *)"Int", 3);
    uint32_t str_name = name_add(bind, (const uint8_t *)"String", 6);
    uint32_t a_name = name_add(bind, (const uint8_t *)"a", 1);
    uint32_t b_name = name_add(bind, (const uint8_t *)"b", 1);
    uint32_t int_ty = make_type(&solver, TYPE_NOMINAL, int_name, NULL, 0);
    uint32_t str_ty = make_type(&solver, TYPE_NOMINAL, str_name, NULL, 0);
    uint32_t opt_int_ty = make_optional(&solver, int_ty);
    uint32_t have_elems[2] = { int_ty, str_ty };
    uint32_t have_labels[2] = { a_name, b_name };
    uint32_t want_elems[2] = { str_ty, int_ty };
    uint32_t want_labels[2] = { b_name, a_name };
    uint32_t tup_have = make_type(
        &solver, TYPE_TUPLE, tuple_labels_name(bind, have_labels, 2), have_elems, 2
    );
    uint32_t tup_want = make_type(
        &solver, TYPE_TUPLE, tuple_labels_name(bind, want_labels, 2), want_elems, 2
    );

    SolverSnapshot before = take_snapshot(&solver);

    /* 1) Nested inner commit -> outer discard must rewind applied_conversions, applied_steps,
       and applied_sources (populated by tuple reorder). */
    SolverTrial outer, inner;
    bool outer_ok = solver_trial_begin(&solver, &outer);
    bool inner_ok = outer_ok && solver_trial_begin(&solver, &inner);
    record_applied_conversion(
        &solver, (AppliedConversion){ .constraint = 0,
                                      .have = int_ty,
                                      .want = opt_int_ty,
                                      .rule = -1,
                                      .kind = APPLIED_CONV_RULES }
    );
    record_applied_conversion(
        &solver, (AppliedConversion){ .constraint = 1,
                                      .have = tup_have,
                                      .want = tup_want,
                                      .rule = -1,
                                      .kind = APPLIED_CONV_RULES }
    );
    bool grew = solver.napplied_conversions == before.napplied_conversions + 2 &&
                solver.napplied_steps > before.napplied_steps &&
                solver.napplied_sources >= before.napplied_sources + 2;
    solver_trial_commit(&solver, &inner);
    bool kept_after_inner_commit =
        solver.napplied_conversions == before.napplied_conversions + 2 &&
        solver.napplied_steps > before.napplied_steps &&
        solver.napplied_sources >= before.napplied_sources + 2;
    solver_trial_discard(&solver, &outer);

    char diff[192] = "";
    bool eq_after_outer = snapshots_equal(&solver, &before, diff, sizeof diff);

    /* 2) Under OOM, record_applied_conversion does not grow arrays and keep_conversions fails
       cleanly without leaking or emitting partial conversions. */
    solver.out_of_memory = true;
    record_applied_conversion(
        &solver, (AppliedConversion){ .constraint = 0,
                                      .have = tup_have,
                                      .want = tup_want,
                                      .rule = -1,
                                      .kind = APPLIED_CONV_RULES }
    );
    bool no_growth_on_oom = solver.napplied_conversions == before.napplied_conversions &&
                            solver.napplied_steps == before.napplied_steps &&
                            solver.napplied_sources == before.napplied_sources;
    bool keep_ok_on_oom = keep_conversions(&solver);
    bool oom_handled = no_growth_on_oom && !keep_ok_on_oom;

    bind->decisions = saved_dec;
    bool ok = outer_ok && inner_ok && grew && kept_after_inner_commit && eq_after_outer &&
              oom_handled;
    char msg[256] = "";
    if (!ok) {
        snprintf(
            msg, sizeof msg,
            "outer=%d inner=%d grew=%d keep_inner=%d eq=%d(%s) oom=%d",
            (int)outer_ok, (int)inner_ok, (int)grew, (int)kept_after_inner_commit,
            (int)eq_after_outer, diff, (int)oom_handled
        );
    }
    report_result("A21a_steps_sources_nested_rollback_and_oom", ok, msg);
    free_snapshot(&before);
    solver_free(&solver);
}

/* ── A23 & A24: GenericEnv scope isolation, SolverTrial integrity & real OOM injection ── */

static void hook_a23_a24_generic_env_lifecycle_and_oom(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A23_generic_env_scope_isolation_and_trial_integrity", false, "init_solver OOM");
        report_result("A24_generic_env_real_oom_no_partial_publish", false, "init_solver OOM");
        return;
    }

    /* Locate outer scope (`keepOuter`) and inner shadowed scope (`inner<T> where T == Int`). */
    int32_t outer_scope = -1, inner_scope = -1;
    uint32_t keep_name = name_add(bind, (const uint8_t *)"keepOuter", 9);
    uint32_t inner_name = name_add(bind, (const uint8_t *)"inner", 5);
    uint32_t t_name = name_add(bind, (const uint8_t *)"T", 1);
    for (size_t d = 0; d < bind->out->ndecls; d++) {
        if (bind->out->decls[d].name == keep_name && bind->out->decls[d].own >= 0) {
            outer_scope = bind->out->decls[d].own;
        }
        if (bind->out->decls[d].name == inner_name && bind->out->decls[d].own >= 0) {
            inner_scope = bind->out->decls[d].own;
        }
    }

    /* A24: Real allocation failure injection across consecutive allocation points when building
       `inner_scope`'s GenericEnv: must return NULL, set out_of_memory, and never publish a
       partial environment into `bind->generic_envs.by_scope[inner_scope]`. */
    bool oom_all_clean = inner_scope >= 0;
    int injected_failures = 0;
    for (int k = 1; k <= 6 && inner_scope >= 0; k++) {
        generic_env_cache_free(&bind->generic_envs);
        bind->out->out_of_memory = false;
        generic_env_set_alloc_fail(k);
        const GenericEnv *env = generic_env_for_scope(bind, chains, inner_scope);
        generic_env_set_alloc_fail(0);
        if (!env && bind->out->out_of_memory) {
            injected_failures++;
            bool published = (size_t)inner_scope < bind->generic_envs.cap &&
                             bind->generic_envs.by_scope[inner_scope] != NULL;
            if (published) {
                oom_all_clean = false;
            }
        } else if (env && !bind->out->out_of_memory) {
            break; /* Reached past the total allocation count of building this env. */
        } else {
            oom_all_clean = false;
        }
    }
    generic_env_cache_free(&bind->generic_envs);
    bind->out->out_of_memory = false;
    bool a24_ok = oom_all_clean && injected_failures >= 2;
    char msg24[160] = "";
    if (!a24_ok) {
        snprintf(msg24, sizeof msg24, "clean=%d injected=%d scope=%d", (int)oom_all_clean,
                 injected_failures, inner_scope);
    }
    report_result("A24_generic_env_real_oom_no_partial_publish", a24_ok, msg24);

    /* A23: Scope isolation (inner `T == Int` does NOT pollute outer `T`), parameter identity
       (different decl_id for shadowed `T`), and SolverTrial discard invariance. */
    const GenericEnv *inner_env = inner_scope >= 0 ? generic_env_for_scope(bind, chains, inner_scope) : NULL;
    const GenericEnv *outer_env = outer_scope >= 0 ? generic_env_for_scope(bind, chains, outer_scope) : NULL;
    int32_t outer_t = outer_scope >= 0 ? generic_param_decl_in_scope(bind, outer_scope, t_name) : -1;
    int32_t inner_t = inner_scope >= 0 ? generic_param_decl_in_scope(bind, inner_scope, t_name) : -1;
    MsfSemaTy inner_conc = ty_none(), outer_conc = ty_none();
    GenericEnvResult inner_res =
        inner_env ? generic_env_resolve_chain(inner_env, bind, t_name, inner_t, NULL, 0,
                                              &inner_conc, NULL)
                  : GENERIC_RES_NONE;
    GenericEnvResult outer_res =
        outer_env ? generic_env_resolve_chain(outer_env, bind, t_name, outer_t, NULL, 0,
                                              &outer_conc, NULL)
                  : GENERIC_RES_NONE;
    /* Speculative SolverTrial mutation + discard must not alter declarative GenericEnv. */
    SolverTrial tr;
    bool tr_ok = solver_trial_begin(&solver, &tr);
    uint32_t v = new_variable(&solver);
    uint32_t int_ty = make_type(&solver, TYPE_NOMINAL, name_add(bind, (const uint8_t *)"Int", 3), NULL, 0);
    unify(&solver, v, int_ty, 0);
    if (tr_ok) {
        solver_trial_discard(&solver, &tr);
    }
    const GenericEnv *inner_after = inner_scope >= 0 ? generic_env_for_scope(bind, chains, inner_scope) : NULL;
    MsfSemaTy inner_conc2 = ty_none();
    GenericEnvResult inner_res2 =
        inner_after ? generic_env_resolve_chain(inner_after, bind, t_name, inner_t, NULL, 0,
                                                &inner_conc2, NULL)
                    : GENERIC_RES_NONE;

    bool a23_ok = outer_t >= 0 && inner_t >= 0 && outer_t != inner_t &&
                  inner_res == GENERIC_RES_CONCRETE && outer_res == GENERIC_RES_NONE &&
                  inner_after == inner_env && inner_res2 == GENERIC_RES_CONCRETE &&
                  inner_conc.name == inner_conc2.name;
    char msg23[192] = "";
    if (!a23_ok) {
        snprintf(msg23, sizeof msg23, "ot=%d it=%d ir=%d or=%d same_ptr=%d ir2=%d",
                 outer_t, inner_t, (int)inner_res, (int)outer_res,
                 (int)(inner_after == inner_env), (int)inner_res2);
    }
    report_result("A23_generic_env_scope_isolation_and_trial_integrity", a23_ok, msg23);
    solver_free(&solver);
}

/* ── A25: GenericPath identity (Self & assoc) and resource limits (DEP_MAX_PARTS / LIMIT) ── */

static void hook_a25_generic_env_identity_and_limits(Bind *bind, const Chains *chains, void *ctx) {
    (void)ctx;
    Solver solver;
    if (!init_solver(&solver, bind, chains)) {
        report_result("A25_generic_env_identity_and_limits", false, "init_solver OOM");
        return;
    }

    int32_t p1_scope = -1, p2_scope = -1, f_sep_scope = -1, f_lim_scope = -1;
    uint32_t n_p1 = name_add(bind, (const uint8_t *)"P1", 2);
    uint32_t n_p2 = name_add(bind, (const uint8_t *)"P2", 2);
    uint32_t n_sep = name_add(bind, (const uint8_t *)"fSep", 4);
    uint32_t n_lim = name_add(bind, (const uint8_t *)"fLim", 4);
    uint32_t n_self = self_name(bind);
    uint32_t n_a = name_add(bind, (const uint8_t *)"A", 1);
    uint32_t n_b = name_add(bind, (const uint8_t *)"B", 1);
    uint32_t n_x = name_add(bind, (const uint8_t *)"X", 1);

    for (size_t t = 0; t < bind->out->ntypes; t++) {
        if (!bind->out->types[t].extends && bind->out->types[t].name == n_p1) {
            p1_scope = bind->out->types[t].scope;
        }
        if (!bind->out->types[t].extends && bind->out->types[t].name == n_p2) {
            p2_scope = bind->out->types[t].scope;
        }
    }
    for (size_t d = 0; d < bind->out->ndecls; d++) {
        if (bind->out->decls[d].name == n_sep && bind->out->decls[d].own >= 0) {
            f_sep_scope = bind->out->decls[d].own;
        }
        if (bind->out->decls[d].name == n_lim && bind->out->decls[d].own >= 0) {
            f_lim_scope = bind->out->decls[d].own;
        }
    }

    /* 1) Protocol Self identity: P1.Self and P2.Self have distinct canonical MsfDeclId identities. */
    MsfDeclId self1 = p1_scope >= 0 ? generic_param_decl_id_in_scope(bind, p1_scope, n_self)
                                    : (MsfDeclId){ .where = MSF_DECL_NONE };
    MsfDeclId self2 = p2_scope >= 0 ? generic_param_decl_id_in_scope(bind, p2_scope, n_self)
                                    : (MsfDeclId){ .where = MSF_DECL_NONE };
    bool self_distinct = self1.where != MSF_DECL_NONE && self2.where != MSF_DECL_NONE &&
                         !msf_decl_same(self1, self2);

    /* 2) Distinct protocol associated types A.X (P1) vs B.X (P2) are never merged by name X. */
    const GenericEnv *sep_env =
        f_sep_scope >= 0 ? generic_env_for_scope(bind, chains, f_sep_scope) : NULL;
    int32_t da = f_sep_scope >= 0 ? generic_param_decl_in_scope(bind, f_sep_scope, n_a) : -1;
    int32_t db = f_sep_scope >= 0 ? generic_param_decl_in_scope(bind, f_sep_scope, n_b) : -1;
    bool not_merged = sep_env && da >= 0 && db >= 0 && da != db &&
                      !generic_env_same_class(sep_env, n_a, da, &n_x, 1, n_b, db, &n_x, 1);

    /* 3) Path exceeding DEP_MAX_PARTS (9 members) triggers GENERIC_ENV_LIMIT without silent
       truncation, and consumers receive GENERIC_RES_LIMIT / open=true / same_class=false. */
    int32_t da_lim = f_lim_scope >= 0 ? generic_param_decl_in_scope(bind, f_lim_scope, n_a) : -1;
    size_t saved_nequates = bind->out->nequates;
    if (f_lim_scope >= 0) {
        generic_env_cache_free(&bind->generic_envs);
        chains_free(&bind->file_equates.by_scope);
        bind->file_equates.nequates = 0;
        MsfSemaTy deep = ty_generic_param(n_a, MSF_SEMA_NO_NAME);
        for (int k = 0; k < DEP_MAX_PARTS + 1; k++) {
            deep = ty_make_dependent(bind, deep, n_x, MSF_SEMA_NO_NAME, MSF_SEMA_NO_NAME, 0);
        }
        MsfSemaTy int_ty = ty_nominal(name_add(bind, (const uint8_t *)"Int", 3));
        PUSH(bind->out, bind->out->equates, bind->out->nequates, bind->out->equates_cap,
             ((MsfSemaEquate){ (uint32_t)f_lim_scope, deep, int_ty }));
    }
    const GenericEnv *lim_env =
        f_lim_scope >= 0 ? generic_env_for_scope(bind, chains, f_lim_scope) : NULL;
    GenericEnvStatus lim_st = lim_env ? generic_env_status(lim_env) : GENERIC_ENV_OK;
    bool lim_status_ok = lim_env && lim_st == GENERIC_ENV_LIMIT;
    GenericEnvResult lim_res =
        lim_env ? generic_env_resolve_chain(lim_env, bind, n_a, da_lim, &n_x, 1, NULL, NULL)
                : GENERIC_RES_NONE;
    uint32_t lim_bounds[4];
    bool lim_open = false;
    uint32_t nlim_bounds =
        lim_env ? generic_env_bounds_for_chain(lim_env, n_a, da_lim, &n_x, 1, lim_bounds, 4, &lim_open)
                : 99;
    bool lim_same = lim_env && generic_env_same_class(lim_env, n_a, da_lim, &n_x, 1, n_a, da_lim, &n_x, 1);
    bind->out->nequates = saved_nequates;
    chains_free(&bind->file_equates.by_scope);
    bind->file_equates.nequates = 0;
    generic_env_cache_free(&bind->generic_envs);
    bool lim_contract_ok = lim_status_ok && lim_res == GENERIC_RES_LIMIT &&
                           nlim_bounds == 0 && lim_open && !lim_same;

    bool ok = self_distinct && not_merged && lim_contract_ok;
    char msg[256] = "";
    if (!ok) {
        snprintf(
            msg, sizeof msg, "self=(%u/%u,%u/%u,%d) sep=%d lim=(st=%d res=%d nb=%u open=%d same=%d)",
            (unsigned)self1.where, self1.index, (unsigned)self2.where, self2.index,
            (int)self_distinct, (int)not_merged, (int)lim_st, (int)lim_res, nlim_bounds,
            (int)lim_open, (int)lim_same
        );
    }
    report_result("A25_generic_env_identity_and_limits", ok, msg);
    solver_free(&solver);
}

static void hook_a29_max_nodes(Bind *b, const Chains *chains, void *ctx) {
    bool *passed = (bool *)ctx;
    const MsfSemaResult *out = b->out;
    uint32_t t0_name = msf_names_find(b->names, (const uint8_t *)"T0", 2);
    int32_t scope = -1, t0_decl = -1;
    for (size_t d = 0; d < out->ndecls; d++) {
        if (out->decls[d].parameter && out->decls[d].name == t0_name) {
            scope = (int32_t)out->decls[d].scope;
            t0_decl = (int32_t)d;
            break;
        }
    }
    if (scope < 0 || t0_decl < 0) {
        return;
    }
    const GenericEnv *env = generic_env_for_scope(b, chains, scope);
    const GenericEnv *env2 = generic_env_for_scope(b, chains, scope);
    MsfSemaTy concrete = ty_none();
    uint32_t bounds[8];
    bool open = false;
    bool status_lim = env && env == env2 && generic_env_status(env) == GENERIC_ENV_LIMIT;
    bool res_lim = env && generic_env_resolve_chain(env, b, t0_name, t0_decl, NULL, 0, &concrete, NULL) ==
                              GENERIC_RES_LIMIT;
    bool bnd_lim = env && generic_env_bounds_for_chain(env, t0_name, t0_decl, NULL, 0, bounds, 8, &open) == 0 &&
                   open;
    bool cls_lim = env && !generic_env_same_class(env, t0_name, t0_decl, NULL, 0, t0_name, t0_decl, NULL, 0);
    if (status_lim && res_lim && bnd_lim && cls_lim) {
        *passed = true;
    }
}

static void hook_a29_max_iters(Bind *b, const Chains *chains, void *ctx) {
    bool *passed = (bool *)ctx;
    const MsfSemaResult *out = b->out;
    uint32_t a0_name = msf_names_find(b->names, (const uint8_t *)"A0", 2);
    uint32_t b0_name = msf_names_find(b->names, (const uint8_t *)"B0", 2);
    int32_t scope = -1, a0_decl = -1, b0_decl = -1;
    for (size_t d = 0; d < out->ndecls; d++) {
        if (out->decls[d].parameter && out->decls[d].name == a0_name) {
            scope = (int32_t)out->decls[d].scope;
            a0_decl = (int32_t)d;
        } else if (out->decls[d].parameter && out->decls[d].name == b0_name) {
            b0_decl = (int32_t)d;
        }
    }
    if (scope < 0 || a0_decl < 0 || b0_decl < 0) {
        return;
    }
    const GenericEnv *env = generic_env_for_scope(b, chains, scope);
    MsfSemaTy concrete = ty_none();
    uint32_t bounds[8];
    bool open = false;
    bool status_lim = env && generic_env_status(env) == GENERIC_ENV_LIMIT;
    bool res_lim = env && generic_env_resolve_chain(env, b, a0_name, a0_decl, NULL, 0, &concrete, NULL) ==
                              GENERIC_RES_LIMIT;
    bool bnd_lim = env && generic_env_bounds_for_chain(env, a0_name, a0_decl, NULL, 0, bounds, 8, &open) == 0 &&
                   open;
    bool cls_lim = env && !generic_env_same_class(env, a0_name, a0_decl, NULL, 0, b0_name, b0_decl, NULL, 0);
    if (status_lim && res_lim && bnd_lim && cls_lim) {
        *passed = true;
    }
}

static void hook_a28_d1_d2_conflict(Bind *b, const Chains *chains, void *ctx) {
    bool *passed = (bool *)ctx;
    const MsfSemaResult *out = b->out;
    uint32_t t_name = msf_names_find(b->names, (const uint8_t *)"T", 1);
    int32_t scope = -1;
    for (size_t d = 0; d < out->ndecls; d++) {
        if (out->decls[d].parameter && out->decls[d].name == t_name) {
            scope = (int32_t)out->decls[d].scope;
            break;
        }
    }
    if (scope < 0) {
        return;
    }
    const GenericEnv *env = generic_env_for_scope(b, chains, scope);
    if (env && generic_env_status(env) == GENERIC_ENV_CONFLICT) {
        *passed = true;
    }
}

int main(int argc, char **argv) {
    const char *sdk = argc > 1 && argv[1][0] ? argv[1] : NULL;

    /* A1: T5 CHOICE_WAIT state leak (SDK-independent) */
    static const char src_a1[] =
        "protocol OnlyStr {}\n"
        "protocol MyInt {}\n"
        "struct MyStr: OnlyStr {}\n"
        "struct MyDouble {}\n"
        "protocol P { associatedtype Item }\n"
        "struct Box<T>: P { typealias Item = T }\n"
        "extension Box where T == MyDouble {\n"
        "    static func pick<U: OnlyStr>(_ b: Box<T>, _ u: U) -> Int { 0 }\n"
        "}\n"
        "extension P where Item == Int {\n"
        "    static func pick<V: MyInt>(_ b: Self, _ v: V) -> Int { 1 }\n"
        "}\n"
        "func myMap<E, R>(_ x: E, _ f: (E) -> R) -> R { f(x) }\n"
        "func withBox<T>(_ body: (Box<T>) -> Int) -> Box<T> { Box<T>() }\n"
        "func test() {\n"
        "    let _ = withBox { b in myMap(1) { Box.pick(b, $0) } }\n"
        "}\n";
    run_with_session(sdk, "a1_choice_wait.swift", src_a1, hook_a1_choice_wait_state_equality, NULL);

    /* A2: dangling binding & slot-reuse hijack across trial rollback */
    static const char src_a2[] =
        "struct Inner<T> { var v: T }\n"
        "@propertyWrapper struct Wrap<T> {\n"
        "    var wrappedValue: Inner<T>\n"
        "    var projectedValue: Bool { true }\n"
        "}\n"
        "@propertyWrapper struct OtherWrap<U> {\n"
        "    var wrappedValue: U\n"
        "    var projectedValue: (String, String) { (\"\", \"\") }\n"
        "}\n"
        "func makeWrapped(_ n: Int) -> Inner<Int> { Inner(v: n) }\n"
        "func makeWrapped(_ s: String) -> Inner<String> { Inner(v: s) }\n"
        "struct Holder {\n"
        "    @Wrap var x = makeWrapped(1)\n"
        "    @OtherWrap static var x = 1\n"
        "}\n";
    run_with_session(sdk, "a2_twin_dangling.swift", src_a2, hook_a2_binding_and_dangling_id, NULL);

    /* A3: T1 pre-existing SolverType.pack flag mutation */
    static const char src_a3[] =
        "struct Ev<C, each T> {\n"
        "    init(c: C, pack: repeat each T) {}\n"
        "    init(c: C, other: Int) {}\n"
        "}\n";
    run_with_session(sdk, "a3_pack_flag.swift", src_a3, hook_a3_pack_flag_leak, NULL);

    /* A4: T1 callee_* side-channel clobbering with dangling IDs */
    static const char src_a4[] =
        "func genericFn<T>(_ x: T, label: Int) -> T { x }\n";
    run_with_session(sdk, "a4_callee_channel.swift", src_a4, hook_a4_callee_side_channel, NULL);

    /* A5: T6 initializer_parameter_type leaking CONSTRAINT_EQUAL from unrelated init */
    if (sdk) {
        static const char src_a5[] =
            "import Combine\n"
            "extension Published where Value == Double {\n"
            "    init(other: Int) { self.init(wrappedValue: 0.0) }\n"
            "}\n"
            "final class Model {\n"
            "    @Published var value = 42\n"
            "}\n";
        run_with_session(sdk, "a5_wrapper_init.swift", src_a5, hook_a5_wrapper_init_leak, NULL);
    } else {
        printf("skip [A] A5_wrapper_init_no_constraint_leak (no SDK)\n");
    }

    /* A6: Nested trial clobbering outer guessing & callee_* */
    static const char src_a6[] =
        "func nestedTarget<T>(_ x: T) -> T { x }\n";
    run_with_session(sdk, "a6_nested_trial.swift", src_a6, hook_a6_nested_trial_isolation, NULL);

    /* A7: Permanent cache (of_decl / of_node / decl_end) dangling after lazy trial rollback */
    static const char src_a7[] =
        "@propertyWrapper struct Box<T> {\n"
        "    var wrappedValue: T\n"
        "    var projectedValue: Bool { true }\n"
        "}\n"
        "struct LazyHolder {\n"
        "    @Box var lazyProp = 42\n"
        "    var otherProp: String = \"\"\n"
        "}\n";
    run_with_session(sdk, "a7_cache_lifetime.swift", src_a7, hook_a7_permanent_cache_lifetime, NULL);

    /* A8: StepResult dual-axis contract & Constraint.outcome recording + trail rollback */
    static const char src_a8[] = "let x = 1\n";
    run_with_session(sdk, "a8_step_result.swift", src_a8, hook_a8_step_result_outcome, NULL);

    /* A9: Phase 6A dynamic TypeParamMap (>16 params, >8 own) and CalleeParams trial rollback */
    static const char src_a9[] = "let y = 1\n";
    run_with_session(sdk, "a9_dynamic_maps.swift", src_a9, hook_a9_dynamic_callee_and_map, NULL);

    /* A10: Phase 6C 32-bit nargs (>255) and dynamic fn param_flags (>8) with trial rollback */
    static const char src_a10[] = "let z = 1\n";
    run_with_session(
        sdk, "a10_fn_flags_nargs.swift", src_a10, hook_a10_dynamic_fn_flags_and_nargs, NULL
    );

    /* A11: Phase 6F genuine resource limits report OUTCOME_LIMIT */
    static const char src_a11[] = "let lim = 1\n";
    run_with_session(
        sdk, "a11_resource_limit.swift", src_a11, hook_a11_resource_limit_outcome, NULL
    );

    static const char src_a12[] = "let cv = 1\n";
    run_with_session(
        sdk, "a12_conv_rollback.swift", src_a12, hook_a12_conversion_trace_rollback, NULL
    );

    static const char src_a13[] = "let nested = 1\n";
    run_with_session(
        sdk, "a13_nested_commit_discard.swift", src_a13,
        hook_a13_nested_inner_commit_outer_discard, NULL
    );

    static const char src_a14[] = "let oom = 1\n";
    run_with_session(
        sdk, "a14_trial_begin_oom.swift", src_a14,
        hook_a14_trial_begin_oom_preserves_state, NULL
    );

    static const char src_a15[] = "struct Box<T> {}\n";
    run_with_session(
        sdk, "a15_atomic_unify.swift", src_a15,
        hook_a15_atomic_unify_no_partial_bind, NULL
    );

    static const char src_a16[] =
        "struct Box<T> {}\n"
        "func pick(_ x: Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<String>>>>>>>>>>>>>>>>>) -> String { \"\" }\n"
        "func pick(_ x: Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Int>>>>>>>>>>>>>>>>>) -> Int { 0 }\n";
    run_with_session(
        sdk, "a16_match_limit_overload.swift", src_a16,
        hook_a16_match_limit_propagation_and_overload, NULL
    );

    /* A17: End-to-end semantic output contract on depth-17 overload & conversion:
       no definite winner (DECIDED_ONE), no fake conversion record, MSF_SEMA_UNKNOWN_LIMIT recorded. */
    {
        static const char src_a17[] =
            "struct Box<T> {}\n"
            "struct A {}\n"
            "struct B {}\n"
            "func pick(_ x: Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<B>>>>>>>>>>>>>>>>>) -> B { B() }\n"
            "func pick(_ x: Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<A>>>>>>>>>>>>>>>>>) -> A { A() }\n"
            "func test(_ x: Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<A>>>>>>>>>>>>>>>>>) {\n"
            "    let _: Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<Box<B>>>>>>>>>>>>>>>>> = x\n"
            "    let _: B = pick(x)\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *sess = msf_session_new(&opts);
        msf_session_add_source(sess, "a17_e2e_limit.swift", src_a17, strlen(src_a17), NULL);
        MsfStatus st = msf_session_analyze(sess);
        const MsfFile *file = msf_session_file(sess, 0);
        const MsfSemaResult *sema = file ? file->bound : NULL;
        bool has_limit_unknown = false;
        bool has_definite_pick = false;
        size_t nconv = sema ? sema->nconversions : 999;
        if (sema) {
            for (size_t i = 0; i < sema->nunknowns; i++) {
                if (sema->unknowns[i].why == MSF_SEMA_UNKNOWN_LIMIT) {
                    has_limit_unknown = true;
                }
            }
            for (size_t i = 0; i < sema->ndecisions; i++) {
                if (sema->decisions[i].how == MSF_SEMA_DECIDED_ONE &&
                    !sema->decisions[i].initializer) {
                    has_definite_pick = true;
                }
            }
        }
        bool ok = st == MSF_OK && sema && has_limit_unknown && !has_definite_pick && nconv == 0;
        char msg[192] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "st=%d limit_unk=%d def_pick=%d nconv=%zu",
                (int)st, (int)has_limit_unknown, (int)has_definite_pick, nconv
            );
        }
        report_result("A17_e2e_limit_no_false_winner_or_conversion", ok, msg);
        msf_session_free(sess);
    }

    /* A18: AppliedConversion ownership, nested inner-commit->outer-discard rollback, and
       zero leak from failed/limit-hit/discarded conversions. */
    {
        static const char src_a18[] =
            "class Base {}\n"
            "class Sub: Base {}\n"
            "struct Unrelated {}\n"
            "func failTest(_ u: Unrelated) {\n"
            "    let _: Base = u\n"
            "}\n"
            "func okTest(_ s: Sub) {\n"
            "    let _: Base = s\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *sess = msf_session_new(&opts);
        msf_session_add_source(sess, "a18_ownership.swift", src_a18, strlen(src_a18), NULL);
        MsfStatus st = msf_session_analyze(sess);
        const MsfFile *file = msf_session_file(sess, 0);
        const MsfSemaResult *sema = file ? file->bound : NULL;
        bool has_failed = false;
        bool has_ok_conv = false;
        bool has_bad_node = false;
        if (sema && file->parsed) {
            for (size_t i = 0; i < sema->nconversions; i++) {
                const MsfSemaConversion *c = &sema->conversions[i];
                if (c->converts == 0) {
                    has_failed = true;
                }
                if (c->node == UINT32_MAX || c->node >= file->parsed->nnodes) {
                    has_bad_node = true;
                }
                if (c->converts != 0 && !c->parent) {
                    has_ok_conv = true;
                }
            }
        }
        bool ok = st == MSF_OK && sema && !has_failed && !has_bad_node && has_ok_conv &&
                  sema->nconversions == 1;
        char msg[192] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "st=%d failed=%d bad_node=%d ok_conv=%d nconv=%zu", (int)st,
                (int)has_failed, (int)has_bad_node, (int)has_ok_conv,
                sema ? sema->nconversions : 0
            );
        }
        report_result("A18_applied_conversion_ownership_and_no_failed_leak", ok, msg);
        msf_session_free(sess);
    }

    /* A19: Tuple element and apply_step preserve real AST node identity (no 0:0, queryable via
       msf_sema_conversions_at) and compound conversion order is preserved. */
    {
        static const char src_a19[] =
            "class Base {}\n"
            "class Sub: Base {}\n"
            "func tup() -> (Base, Base) {\n"
            "    return (Sub(), Sub())\n"
            "}\n"
            "func app(_ f: (Base) -> Void) {\n"
            "    f(Sub())\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *sess = msf_session_new(&opts);
        msf_session_add_source(sess, "a19_node_identity.swift", src_a19, strlen(src_a19), NULL);
        MsfStatus st = msf_session_analyze(sess);
        const MsfFile *file = msf_session_file(sess, 0);
        const MsfSemaResult *sema = file ? file->bound : NULL;
        bool sorted = true;
        bool all_valid_nodes = true;
        bool all_queryable = true;
        size_t top_count = 0;
        uint32_t prev_node = 0;
        if (sema && file->parsed) {
            for (size_t i = 0; i < sema->nconversions; i++) {
                const MsfSemaConversion *c = &sema->conversions[i];
                if (c->node == UINT32_MAX || c->node >= file->parsed->nnodes || c->first == UINT32_MAX) {
                    all_valid_nodes = false;
                }
                if (i > 0 && c->node < prev_node) {
                    sorted = false;
                }
                prev_node = c->node;
                if (!c->parent) {
                    top_count++;
                    uint32_t first = 0;
                    uint32_t found = msf_sema_conversions_at(sema, c->node, &first);
                    if (found == 0) {
                        all_queryable = false;
                    }
                }
            }
        }
        /* Expect 3 distinct Sub() -> Base conversions: 2 tuple elements + 1 apply_step arg. */
        bool ok = st == MSF_OK && sema && sorted && all_valid_nodes && all_queryable &&
                  top_count == 3;
        char msg[192] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "st=%d sorted=%d valid=%d query=%d tops=%zu", (int)st,
                (int)sorted, (int)all_valid_nodes, (int)all_queryable, top_count
            );
        }
        report_result("A19_tuple_and_apply_node_identity_sorted_queryable", ok, msg);
        msf_session_free(sess);
    }

    /* A20: Typed throws vs untyped throws vs do-catch + fn effect conversion + no spurious parts
       under unwrap for identical function types. */
    {
        static const char src_a20[] =
            "protocol Error {}\n"
            "enum MyErr: Error { case bad }\n"
            "func typed() throws(MyErr) { throw MyErr.bad }\n"
            "func generic<E: Error>(_ e: E) throws(E) { throw e }\n"
            "func untyped() throws { throw MyErr.bad }\n"
            "func inDo() { do { throw MyErr.bad } catch {} }\n"
            "func takeT(_ f: () throws -> Void) {}\n"
            "func useT() { takeT {} }\n"
            "func takeOpt(_ f: ((Int) -> Int)?) {}\n"
            "func useOpt(_ g: (Int) -> Int) { takeOpt(g) }\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *sess = msf_session_new(&opts);
        msf_session_add_source(sess, "a20_throws_fn_opt.swift", src_a20, strlen(src_a20), NULL);
        MsfStatus st = msf_session_analyze(sess);
        const MsfFile *file = msf_session_file(sess, 0);
        const MsfSemaResult *sema = file ? file->bound : NULL;
        /* Count conversions by 1-based source line via token offsets. */
        uint32_t on_line[12] = { 0 };
        bool spurious_parts_under_unwrap = false;
        if (sema && file->lexed && file->text) {
            for (size_t i = 0; i < sema->nconversions; i++) {
                const MsfSemaConversion *c = &sema->conversions[i];
                if (c->parent && c->says == MSF_SEMA_SAYS_PARTS &&
                    sema->conversions[c->parent - 1].says == MSF_SEMA_SAYS_UNWRAP) {
                    spurious_parts_under_unwrap = true;
                }
                if (c->parent || c->first >= file->lexed->ntoks) {
                    continue;
                }
                uint32_t off = file->lexed->toks[c->first].pos;
                uint32_t ln = 1;
                for (uint32_t p = 0; p < off && p < file->length; p++) {
                    if (file->text[p] == '\n') {
                        ln++;
                    }
                }
                if (ln < 12) {
                    on_line[ln]++;
                }
            }
        }
        /* Line 3 (typed): 0, Line 4 (generic): 0, Line 5 (untyped): 1, Line 6 (inDo): 1,
           Line 8 (useT): 1, Line 10 (useOpt): 1 (unwrap only, no spurious parts). */
        bool ok = st == MSF_OK && sema && !spurious_parts_under_unwrap &&
                  on_line[3] == 0 && on_line[4] == 0 && on_line[5] == 1 && on_line[6] == 1 &&
                  on_line[8] == 1 && on_line[10] == 1;
        char msg[256] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg,
                "st=%d spur=%d L3=%u L4=%u L5=%u L6=%u L8=%u L10=%u",
                (int)st, (int)spurious_parts_under_unwrap,
                on_line[3], on_line[4], on_line[5], on_line[6], on_line[8], on_line[10]
            );
        }
        report_result("A20_typed_throws_fn_effects_and_no_spurious_parts", ok, msg);
        msf_session_free(sess);
    }

    /* A21a: applied_steps & applied_sources nested inner-commit->outer-discard rollback + OOM */
    static const char src_a21a[] = "let s = 1\n";
    run_with_session(
        sdk, "a21a_steps_sources.swift", src_a21a, hook_a21_steps_sources_rollback_and_oom, NULL
    );

    /* A21b: Compound IUO + erasure, optional + erasure, and nested tuple-element optional +
       erasure preserve AppliedStep order, source/target types, node identity, and parent/part
       paths through the public API (msf_sema_conversions_at). */
    {
        static const char src_a21b[] =
            "protocol P {}\n"
            "class Sub: P {}\n"
            "func test(_ u: Sub!, _ s: Sub) {\n"
            "    let _: any P = u\n"
            "    let _: (any P)? = u\n"
            "    let _: ((any P)?, Int) = (s, 1)\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *sess = msf_session_new(&opts);
        msf_session_add_source(sess, "a21b_compound.swift", src_a21b, strlen(src_a21b), NULL);
        MsfStatus st = msf_session_analyze(sess);
        const MsfFile *file = msf_session_file(sess, 0);
        const MsfSemaResult *sema = file ? file->bound : NULL;
        bool iuo_erasure_ok = false;
        bool opt_erasure_ok = false;
        bool tup_opt_erasure_ok = false;
        bool all_queryable = true;
        if (sema && file->parsed && file->lexed && file->text) {
            for (size_t i = 0; i < sema->nconversions; i++) {
                const MsfSemaConversion *c = &sema->conversions[i];
                if (c->parent) {
                    continue;
                }
                uint32_t first = 0;
                uint32_t count = msf_sema_conversions_at(sema, c->node, &first);
                if (count == 0 || first != i) {
                    all_queryable = false;
                }
                uint32_t ln = 1;
                if (c->first < file->lexed->ntoks) {
                    uint32_t off = file->lexed->toks[c->first].pos;
                    for (uint32_t p = 0; p < off && p < file->length; p++) {
                        if (file->text[p] == '\n') {
                            ln++;
                        }
                    }
                }
                /* Line 4: IUO (Sub? -> any P) followed by child reaches (Sub -> any P). */
                if (ln == 4 && count == 2) {
                    const MsfSemaConversion *p0 = &sema->conversions[first];
                    const MsfSemaConversion *p1 = &sema->conversions[first + 1];
                    iuo_erasure_ok = p0->by == MSF_SEMA_CONVERTED_BY_IUO &&
                                     p0->parent == 0 && p0->have.kind == MSF_SEMA_TY_OPTIONAL &&
                                     p0->want.kind == MSF_SEMA_TY_EXISTENTIAL &&
                                     p1->parent == first + 1 &&
                                     p1->by == MSF_SEMA_CONVERTED_BY_LINE &&
                                     p1->says == MSF_SEMA_SAYS_REACHES &&
                                     p1->have.kind == MSF_SEMA_TY_NOMINAL &&
                                     p1->want.kind == MSF_SEMA_TY_EXISTENTIAL &&
                                     p1->node == p0->node;
                }
                /* Line 5: Optional (Sub? -> (any P)?) followed by child reaches (Sub -> any P). */
                if (ln == 5 && count == 2) {
                    const MsfSemaConversion *p0 = &sema->conversions[first];
                    const MsfSemaConversion *p1 = &sema->conversions[first + 1];
                    opt_erasure_ok = p0->by == MSF_SEMA_CONVERTED_BY_LINE &&
                                     p0->says == MSF_SEMA_SAYS_UNWRAP && p0->parent == 0 &&
                                     p0->have.kind == MSF_SEMA_TY_OPTIONAL &&
                                     p0->want.kind == MSF_SEMA_TY_OPTIONAL &&
                                     p1->parent == first + 1 &&
                                     p1->says == MSF_SEMA_SAYS_REACHES &&
                                     p1->have.kind == MSF_SEMA_TY_NOMINAL &&
                                     p1->want.kind == MSF_SEMA_TY_EXISTENTIAL &&
                                     p1->node == p0->node;
                }
                /* Line 6: Tuple element `s` at its own node: unwrap (Sub -> (any P)?) +
                   child reaches (Sub -> any P). */
                if (ln == 6 && count == 2) {
                    const MsfSemaConversion *p0 = &sema->conversions[first];
                    const MsfSemaConversion *p1 = &sema->conversions[first + 1];
                    tup_opt_erasure_ok = p0->by == MSF_SEMA_CONVERTED_BY_LINE &&
                                         p0->says == MSF_SEMA_SAYS_UNWRAP && p0->parent == 0 &&
                                         p0->have.kind == MSF_SEMA_TY_NOMINAL &&
                                         p0->want.kind == MSF_SEMA_TY_OPTIONAL &&
                                         p1->parent == first + 1 &&
                                         p1->says == MSF_SEMA_SAYS_REACHES &&
                                         p1->have.kind == MSF_SEMA_TY_NOMINAL &&
                                         p1->want.kind == MSF_SEMA_TY_EXISTENTIAL &&
                                         p1->node == p0->node;
                }
            }
        }
        bool ok = st == MSF_OK && sema && all_queryable && iuo_erasure_ok && opt_erasure_ok &&
                  tup_opt_erasure_ok;
        char msg[256] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "st=%d query=%d iuo=%d opt=%d tup=%d nconv=%zu", (int)st,
                (int)all_queryable, (int)iuo_erasure_ok, (int)opt_erasure_ok,
                (int)tup_opt_erasure_ok, sema ? sema->nconversions : 0
            );
        }
        report_result("A21b_compound_iuo_optional_erasure_public_api", ok, msg);
        msf_session_free(sess);
    }

    /* A22: End-to-end GenericEnv closure verification: order independence, 3-hop chain,
       bound propagation (a.x.ping()), concrete member lookup (a.x.val()), concrete substitution
       (needR(a.x) -> T=S), structural generic equality ([T] == [Int] -> T=Int), cycle termination,
       and concrete contradiction (Int vs String -> diagnostic, no silent winner). */
    {
        static const char src_a22[] =
            "struct Int {}\n"
            "struct String {}\n"
            "struct Box { func val() -> Int { Int() } }\n"
            "protocol R { func ping() -> Int }\n"
            "struct S: R { func ping() -> Int { Int() } }\n"
            "protocol P { associatedtype X; var x: X { get } }\n"
            "protocol Q { associatedtype Y; var y: Y { get } }\n"
            "protocol W { associatedtype Z }\n"
            "struct Arr<E> {}\n"
            "func needR<T: R>(_ t: T) {}\n"
            "func f1<A: P, B: Q>(_ a: A, _ b: B) -> Int where A.X == B.Y, B.Y == Int { a.x }\n"
            "func f2<A: P, B: Q>(_ a: A, _ b: B) -> Int where B.Y == Int, A.X == B.Y { a.x }\n"
            "func f3<A: P, B: Q>(_ a: A, _ b: B) -> Int where A.X == B.Y, B.Y: R { a.x.ping() }\n"
            "func f5<A: P, B: Q>(_ a: A, _ b: B) -> Int where A.X == B.Y, B.Y == Box { a.x.val() }\n"
            "func f7<A: P, B: Q>(_ a: A, _ b: B) -> A.X where A.X == B.Y, B.Y == A.X { b.y }\n"
            "func f8<A: P, B: Q>(_ a: A, _ b: B) where A.X == B.Y, B.Y == S { needR(a.x) }\n"
            "func f9<A: P, B: Q, C: W>(_ a: A, _ b: B, _ c: C) -> Int where A.X == B.Y, B.Y == C.Z, C.Z == Int { a.x }\n"
            "func f10<A: P, T>(_ a: A, _ t: T) -> Int where A.X == Arr<T>, A.X == Arr<Int> { t }\n"
            "func f11<A: P>(_ a: A) -> Int where A.X == Int, A.X == String { return a.x }\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *sess = msf_session_new(&opts);
        msf_session_add_source(sess, "a22_generic_env.swift", src_a22, strlen(src_a22), NULL);
        MsfStatus st = msf_session_analyze(sess);
        const MsfFile *file = msf_session_file(sess, 0);
        const MsfSemaResult *sema = file ? file->bound : NULL;
        /* Verify:
           - f1 (L11), f2 (L12), f9 (L17): P.x resolves to nominal Int (order-independent & 3-hop)
           - f3 (L13): a.x.ping() resolves to R.ping() call decision
           - f5 (L14): a.x.val() resolves to Box.val() call decision
           - f8 (L16): needR(a.x) resolves with substitution T = S
           - f11 (L19): concrete contradiction (Int vs String) does NOT pick Int/String; P.x stays
             MSF_SEMA_TY_DEPENDENT_MEMBER (A.X), and with SDK emits a conversion error. */
        bool f1_int = false, f2_int = false, f9_int = false;
        bool f11_stays_dep = false;
        bool has_ping_dec = false, has_val_dec = false, has_needr_sub_s = false;
        if (file && sema) {
            for (size_t i = 0; i < sema->ndecisions; i++) {
                const MsfSemaDecision *dec = &sema->decisions[i];
                if (dec->how != MSF_SEMA_DECIDED_ONE || !file->lexed || !file->text) {
                    continue;
                }
                uint32_t tok = file->parsed->nodes[dec->node].first;
                if (tok >= file->lexed->ntoks) {
                    continue;
                }
                uint32_t off = file->lexed->toks[tok].pos;
                uint32_t ln = 1;
                for (uint32_t p = 0; p < off && p < file->length; p++) {
                    if (file->text[p] == '\n') {
                        ln++;
                    }
                }
                bool is_int = false;
                if (dec->type.kind == MSF_SEMA_TY_NOMINAL) {
                    uint32_t nl = 0;
                    const uint8_t *nm = msf_names_text(file->names, dec->type.name, &nl);
                    is_int = nm && nl == 3 && memcmp(nm, "Int", 3) == 0;
                }
                if (ln == 11 && !dec->call && is_int) {
                    f1_int = true;
                }
                if (ln == 12 && !dec->call && is_int) {
                    f2_int = true;
                }
                if (ln == 17 && !dec->call && is_int) {
                    f9_int = true;
                }
                if (ln == 19 && !dec->call && dec->type.kind == MSF_SEMA_TY_DEPENDENT_MEMBER) {
                    f11_stays_dep = true;
                }
                if (ln == 13 && dec->call) {
                    has_ping_dec = true;
                }
                if (ln == 14 && dec->call) {
                    has_val_dec = true;
                }
                if (ln == 16 && dec->call) {
                    for (uint32_t s = 0; s < dec->nsubs; s++) {
                        const MsfSemaSubstitution *sub = &sema->substitutions[dec->subs + s];
                        if (sub->own && sub->known && sub->type.kind == MSF_SEMA_TY_NOMINAL) {
                            uint32_t nl = 0;
                            const uint8_t *nm = msf_names_text(file->names, sub->type.name, &nl);
                            if (nm && nl == 1 && nm[0] == 'S') {
                                has_needr_sub_s = true;
                            }
                        }
                    }
                }
            }
        }
        bool ok = st == MSF_OK && sema && f1_int && f2_int && f9_int && f11_stays_dep &&
                  has_ping_dec && has_val_dec && has_needr_sub_s;
        char msg[256] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "st=%d f1=%d f2=%d f9=%d f11_dep=%d ping=%d val=%d needr_s=%d",
                (int)st, (int)f1_int, (int)f2_int, (int)f9_int, (int)f11_stays_dep,
                (int)has_ping_dec, (int)has_val_dec, (int)has_needr_sub_s
            );
        }
        report_result("A22_generic_env_closure_structural_bounds_and_conflict", ok, msg);
        msf_session_free(sess);
    }

    /* A23 & A24: Scope isolation, shadowing, SolverTrial invariance, and real OOM injection */
    static const char src_a23_a24[] =
        "struct Int {}\n"
        "struct Outer<T> {\n"
        "    func keepOuter(_ x: T) -> T { x }\n"
        "    func inner<T>(_ y: T) -> Int where T == Int { y }\n"
        "}\n";
    run_with_session(
        sdk, "a23_a24_generic_env.swift", src_a23_a24,
        hook_a23_a24_generic_env_lifecycle_and_oom, NULL
    );

    /* A25: Protocol Self identity, distinct associated type names, and >DEP_MAX_PARTS limit */
    static const char src_a25[] =
        "struct Int {}\n"
        "protocol P1 { associatedtype X: P1 }\n"
        "protocol P2 { associatedtype X }\n"
        "protocol Rec: P1 where X: Rec {}\n"
        "func fSep<A: P1, B: P2>(_ a: A, _ b: B) where A.X == Int {}\n"
        "func fLim<A: Rec>(_ a: A) {}\n";
    run_with_session(
        sdk, "a25_identity_limits.swift", src_a25, hook_a25_generic_env_identity_and_limits, NULL
    );

    /* A26: Protocol requirement propagation (direct, transitive, same-type, recursive) +
       empty-body declaration-level contradiction diagnostic. */
    {
        static const char src_a26[] =
            "struct Int {}\n"
            "struct String {}\n"
            "protocol R { func ping() -> Int }\n"
            "protocol P { associatedtype X; var x: X { get } }\n"
            "protocol Q: P where X: R {}\n"
            "protocol S: Q {}\n"
            "protocol RecP { associatedtype X: RecP; var x: X { get } }\n"
            "protocol RecQ: RecP where X: RecQ {}\n"
            "func direct<A: Q>(_ a: A) -> Int { return a.x.ping() }\n"
            "func trans<A: S>(_ a: A) -> Int { return a.x.ping() }\n"
            "func viaEq<A: P, B: Q>(_ a: A, _ b: B) -> Int where A.X == B.X { return a.x.ping() }\n"
            "func rec<A: RecQ>(_ a: A) -> A.X.X { return a.x.x }\n"
            "func emptyBad<T: P>(_ v: T) where T.X == Int, T.X == String {}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *sess = msf_session_new(&opts);
        msf_session_add_source(sess, "a26_proto_and_conflict.swift", src_a26, strlen(src_a26), NULL);
        MsfStatus st = msf_session_analyze(sess);
        const MsfFile *file = msf_session_file(sess, 0);
        const MsfSemaResult *sema = file ? file->bound : NULL;
        bool has_direct = false, has_trans = false, has_via_eq = false;
        bool has_empty_conflict_diag = false;
        if (file && sema && file->parsed && file->lexed && file->text) {
            for (size_t i = 0; i < sema->ndecisions; i++) {
                const MsfSemaDecision *dec = &sema->decisions[i];
                if (dec->how != MSF_SEMA_DECIDED_ONE || !dec->call) {
                    continue;
                }
                uint32_t tok = file->parsed->nodes[dec->node].first;
                if (tok >= file->lexed->ntoks) {
                    continue;
                }
                uint32_t off = file->lexed->toks[tok].pos;
                uint32_t ln = 1;
                for (uint32_t p = 0; p < off && p < file->length; p++) {
                    if (file->text[p] == '\n') {
                        ln++;
                    }
                }
                if (ln == 9) {
                    has_direct = true;
                }
                if (ln == 10) {
                    has_trans = true;
                }
                if (ln == 11) {
                    has_via_eq = true;
                }
            }
            for (size_t i = 0; i < sema->ndiags; i++) {
                uint32_t tok = sema->diags[i].token;
                if (tok < file->lexed->ntoks) {
                    uint32_t off = file->lexed->toks[tok].pos;
                    uint32_t ln = 1;
                    for (uint32_t p = 0; p < off && p < file->length; p++) {
                        if (file->text[p] == '\n') {
                            ln++;
                        }
                    }
                    if (ln == 13) {
                        has_empty_conflict_diag = true;
                    }
                }
            }
        }
        bool ok = st == MSF_OK && sema && has_direct && has_trans && has_via_eq &&
                  has_empty_conflict_diag;
        char msg[256] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "st=%d direct=%d trans=%d viaEq=%d emptyDiag=%d ndiags=%zu",
                (int)st, (int)has_direct, (int)has_trans, (int)has_via_eq,
                (int)has_empty_conflict_diag, sema ? sema->ndiags : 0
            );
        }
        report_result("A26_proto_propagation_and_empty_body_conflict", ok, msg);
        msf_session_free(sess);
    }

    /* A27: Typed throws effect inference, generic E = Never / E1 / any Error binding,
       throws(Never) equivalence, rethrows preservation, negative diagnostics, and trial rollback. */
    {
        static const char prelude_nosdk[] =
            "protocol Error {}\n"
            "enum Never: Error {}\n"
            "struct Int {}\n";
        static const char body_ok[] =
            "enum E1: Error { case a }\n"
            "enum E2: Error { case b }\n"
            "func run<E: Error>(_ body: () throws(E) -> Int) throws(E) -> Int { try body() }\n"
            "func run2<E: Error>(_ a: () throws(E) -> Int, _ b: () throws(E) -> Int) throws(E) -> Int { try a(); return try b() }\n"
            "func plainFn() -> Int { 1 }\n"
            "func throwE1() throws(E1) -> Int { throw E1.a }\n"
            "func applyRethrows(_ body: () throws -> Int) rethrows -> Int { try body() }\n"
            "func o1() -> Int { run { 42 } }\n"
            "func o2() -> Int { run(plainFn) }\n"
            "func o3() throws(E1) -> Int { try run { () throws(E1) -> Int in throw E1.a } }\n"
            "func o4() throws -> Int { try run { throw E1.a } }\n"
            "func o7() throws -> Int { try run2({ 1 }, { throw E1.a }) }\n"
            "func o7rev() throws -> Int { try run2({ throw E1.a }, { 1 }) }\n"
            "func o8() -> Int { run { do { throw E1.a } catch {}; return plainFn() } }\n"
            "func o10() -> Int { applyRethrows { 1 } }\n"
            "func o11(_ f: () throws(Never) -> Int) -> (() -> Int) { f }\n"
            "func o12() throws(E1) -> Int { try run { 1 } }\n";
        static const char body_neg[] =
            "enum E1: Error { case a }\n"
            "enum E2: Error { case b }\n"
            "func run2<E: Error>(_ a: () throws(E) -> Int, _ b: () throws(E) -> Int) throws(E) -> Int { try a(); return try b() }\n"
            "func throwE1() throws(E1) -> Int { throw E1.a }\n"
            "func throwE2() throws(E2) -> Int { throw E2.b }\n"
            "func makeErr() throws -> E1 { E1.a }\n"
            "func takeNonThrowing(_ body: () -> Int) -> Int { body() }\n"
            "func bad1() -> Int { takeNonThrowing { throw E1.a } }\n"
            "func bad2() -> Int { takeNonThrowing(throwE1) }\n"
            "func bad3(_ f: () throws(E1) -> Int) -> (() -> Int) { f }\n"
            "func bad4() throws -> Int { try run2(throwE1, throwE2) }\n"
            "func bad5() throws { throw makeErr() }\n";

        char src_ok[4096], src_neg[4096];
        snprintf(src_ok, sizeof src_ok, "%s%s", sdk ? "" : prelude_nosdk, body_ok);
        snprintf(src_neg, sizeof src_neg, "%s%s", sdk ? "" : prelude_nosdk, body_neg);
        uint32_t base_ln = sdk ? 0 : 3;

        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *s_ok = msf_session_new(&opts);
        msf_session_add_source(s_ok, "a27_ok.swift", src_ok, strlen(src_ok), NULL);
        MsfStatus st_ok = msf_session_analyze(s_ok);
        const MsfFile *f_ok = msf_session_file(s_ok, 0);
        const MsfSemaResult *r_ok = f_ok ? f_ok->bound : NULL;

        bool o1_never = false, o2_never = false, o3_e1 = false, o4_err = false;
        bool o7_err = false, o7rev_err = false, o8_never = false, o12_never = false;
        bool o2_noesc_only = false;
        uint32_t fn_conv_o1 = 0, fn_conv_o2 = 0, fn_conv_o3 = 0, fn_conv_o4 = 0;
        uint32_t fn_conv_o7 = 0, fn_conv_o7rev = 0, fn_conv_o8 = 0, fn_conv_o10 = 0;
        uint32_t fn_conv_o11 = 0, fn_conv_o12 = 0;

        if (f_ok && r_ok && f_ok->parsed && f_ok->lexed && f_ok->text) {
            for (size_t i = 0; i < r_ok->ndecisions; i++) {
                const MsfSemaDecision *dec = &r_ok->decisions[i];
                if (!dec->call || !dec->nsubs) {
                    continue;
                }
                uint32_t tok = f_ok->parsed->nodes[dec->node].first;
                if (tok >= f_ok->lexed->ntoks) {
                    continue;
                }
                uint32_t off = f_ok->lexed->toks[tok].pos;
                uint32_t ln = 1;
                for (uint32_t p = 0; p < off && p < f_ok->length; p++) {
                    if (f_ok->text[p] == '\n') {
                        ln++;
                    }
                }
                for (uint32_t k = 0; k < dec->nsubs; k++) {
                    const MsfSemaSubstitution *sub = &r_ok->substitutions[dec->subs + k];
                    uint32_t plen = 0, tlen = 0;
                    const uint8_t *pname = msf_names_text(f_ok->names, sub->name, &plen);
                    if (!pname || plen != 1 || pname[0] != 'E') {
                        continue;
                    }
                    const uint8_t *tname = (sub->known && sub->type.name != MSF_SEMA_NO_NAME)
                                               ? msf_names_text(f_ok->names, sub->type.name, &tlen)
                                               : NULL;
                    bool is_never = tname && tlen == 5 && memcmp(tname, "Never", 5) == 0;
                    bool is_e1 = tname && tlen == 2 && memcmp(tname, "E1", 2) == 0;
                    bool is_err = tname && tlen == 5 && memcmp(tname, "Error", 5) == 0;
                    if (ln == base_ln + 8 && is_never) o1_never = true;
                    if (ln == base_ln + 9 && is_never) o2_never = true;
                    if (ln == base_ln + 10 && is_e1) o3_e1 = true;
                    if (ln == base_ln + 11 && is_err) o4_err = true;
                    if (ln == base_ln + 12 && is_err) o7_err = true;
                    if (ln == base_ln + 13 && is_err) o7rev_err = true;
                    if (ln == base_ln + 14 && is_never) o8_never = true;
                    if (ln == base_ln + 17 && is_never) o12_never = true;
                }
            }
            for (size_t i = 0; i < r_ok->nconversions; i++) {
                const MsfSemaConversion *cv = &r_ok->conversions[i];
                if (cv->have.kind != MSF_SEMA_TY_FUNCTION || cv->want.kind != MSF_SEMA_TY_FUNCTION) {
                    continue;
                }
                uint32_t tok = f_ok->parsed->nodes[cv->node].first;
                if (tok >= f_ok->lexed->ntoks) {
                    continue;
                }
                uint32_t off = f_ok->lexed->toks[tok].pos;
                uint32_t ln = 1;
                for (uint32_t p = 0; p < off && p < f_ok->length; p++) {
                    if (f_ok->text[p] == '\n') {
                        ln++;
                    }
                }
                if (ln == base_ln + 8) fn_conv_o1++;
                if (ln == base_ln + 9) {
                    fn_conv_o2++;
                    if (cv->have.effects == cv->want.effects && !cv->have.non_escaping &&
                        cv->want.non_escaping) {
                        o2_noesc_only = true;
                    }
                }
                if (ln == base_ln + 10) fn_conv_o3++;
                if (ln == base_ln + 11) fn_conv_o4++;
                if (ln == base_ln + 12) fn_conv_o7++;
                if (ln == base_ln + 13) fn_conv_o7rev++;
                if (ln == base_ln + 14) fn_conv_o8++;
                if (ln == base_ln + 15) fn_conv_o10++;
                if (ln == base_ln + 16) fn_conv_o11++;
                if (ln == base_ln + 17) fn_conv_o12++;
            }
        }

        MsfSession *s_neg = msf_session_new(&opts);
        msf_session_add_source(s_neg, "a27_neg.swift", src_neg, strlen(src_neg), NULL);
        MsfStatus st_neg = msf_session_analyze(s_neg);
        const MsfFile *f_neg = msf_session_file(s_neg, 0);
        const MsfSemaResult *r_neg = f_neg ? f_neg->bound : NULL;
        bool has_bad1 = false, has_bad2 = false, has_bad3 = false, has_bad4 = false, has_bad5 = false;
        if (f_neg && r_neg && f_neg->lexed && f_neg->text) {
            for (size_t i = 0; i < r_neg->ndiags; i++) {
                uint32_t tok = r_neg->diags[i].token;
                if (tok >= f_neg->lexed->ntoks) {
                    continue;
                }
                uint32_t off = f_neg->lexed->toks[tok].pos;
                uint32_t ln = 1;
                for (uint32_t p = 0; p < off && p < f_neg->length; p++) {
                    if (f_neg->text[p] == '\n') {
                        ln++;
                    }
                }
                if (ln == base_ln + 8) has_bad1 = true;
                if (ln == base_ln + 9) has_bad2 = true;
                if (ln == base_ln + 10) has_bad3 = true;
                if (ln == base_ln + 11) has_bad4 = true;
                if (ln == base_ln + 12) has_bad5 = true;
            }
        }

        bool neg_ok = has_bad1 && has_bad5 && (!sdk || (has_bad2 && has_bad3 && has_bad4));
        bool ok = st_ok == MSF_OK && st_neg == MSF_OK && r_ok && r_ok->ndiags == 0 &&
                  o1_never && o2_never && o3_e1 && o4_err && o7_err && o7rev_err && o8_never &&
                  o12_never && fn_conv_o1 == 0 && fn_conv_o2 == 1 && o2_noesc_only &&
                  fn_conv_o3 == 0 && fn_conv_o4 == 0 && fn_conv_o7 == 1 && fn_conv_o7rev == 1 &&
                  fn_conv_o8 == 0 && fn_conv_o10 == 1 && fn_conv_o11 == 0 && fn_conv_o12 == 0 &&
                  neg_ok;
        char msg[320] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg,
                "diags=%zu subs=(%d,%d,%d,%d,%d,%d) fnconv=(%u,%u,%u,%u,%u,%u,%u,%u) neg=(%d,%d,%d,%d,%d)",
                r_ok ? r_ok->ndiags : 999, (int)o1_never, (int)o2_never, (int)o3_e1, (int)o4_err,
                (int)o7_err, (int)o8_never, fn_conv_o1, fn_conv_o2, fn_conv_o3, fn_conv_o4,
                fn_conv_o7, fn_conv_o8, fn_conv_o10, fn_conv_o11, (int)has_bad1, (int)has_bad2,
                (int)has_bad3, (int)has_bad4, (int)has_bad5
            );
        }
        report_result("A27_typed_throws_inference_and_conversions", ok, msg);
        msf_session_free(s_ok);
        msf_session_free(s_neg);
    }

    /* A28: GenericEnv identity (cross-module same-named protocols, canonical same_path
       transitivity & D1&D2 conflict) and deep finite dependent path DECIDED_ONE resolution. */
    {
        static const char src_deep[] =
            "struct Int {}\n"
            "protocol R { func ping() -> Int }\n"
            "protocol Step { associatedtype X: Step; var x: X { get } }\n"
            "protocol Q: Step where X: Q, X: R {}\n"
            "func deepWhere<A: Step>(_ a: A) -> Int where A.X.X.X: R { return a.x.x.x.ping() }\n"
            "func deepProto<A: Q>(_ a: A) -> Int { return a.x.x.x.ping() }\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *s_deep = msf_session_new(&opts);
        msf_session_add_source(s_deep, "a28_deep.swift", src_deep, strlen(src_deep), NULL);
        MsfStatus st_deep = msf_session_analyze(s_deep);
        const MsfFile *f_deep = msf_session_file(s_deep, 0);
        const MsfSemaResult *r_deep = f_deep ? f_deep->bound : NULL;
        uint32_t deep_ping_one = 0;
        if (f_deep && r_deep && f_deep->parsed && f_deep->lexed && f_deep->text) {
            for (size_t i = 0; i < r_deep->ndecisions; i++) {
                const MsfSemaDecision *dec = &r_deep->decisions[i];
                if (dec->how != MSF_SEMA_DECIDED_ONE || !dec->call) {
                    continue;
                }
                const MsfDecl *d = dec->target < r_deep->ndecls
                                       ? &r_deep->decls[dec->target]
                                       : NULL;
                uint32_t dlen = 0;
                const uint8_t *dn = d ? msf_names_text(f_deep->names, d->name, &dlen) : NULL;
                if (dn && dlen == 4 && memcmp(dn, "ping", 4) == 0 && dec->nsubs > 0) {
                    deep_ping_one++;
                }
            }
        }

        /* Cross-module same-named protocols: ModA.P (Self.X == Int) vs ModB.P (Self.X == String)
           must keep distinct MsfDeclId Self roots with zero cross-module conflict. */
        static const char src_moda[] =
            "public protocol P { associatedtype X; var x: X { get } }\n";
        static const char src_modb[] =
            "public protocol P { associatedtype X; var x: X { get } }\n";
        static const char src_user[] =
            "import ModA\n"
            "import ModB\n"
            "struct Int {}\n"
            "struct String {}\n"
            "extension ModA.P where Self.X == Int { func getA() -> Int { return x } }\n"
            "extension ModB.P where Self.X == String { func getB() -> String { return x } }\n";
        MsfSession *s_xmod = msf_session_new(&opts);
        MsfSourceOptions opt_a = { .module = "ModA" };
        MsfSourceOptions opt_b = { .module = "ModB" };
        MsfSourceOptions opt_u = { .module = "User" };
        msf_session_add_source(s_xmod, "ModA.swift", src_moda, strlen(src_moda), &opt_a);
        msf_session_add_source(s_xmod, "ModB.swift", src_modb, strlen(src_modb), &opt_b);
        msf_session_add_source(s_xmod, "User.swift", src_user, strlen(src_user), &opt_u);
        MsfStatus st_xmod = msf_session_analyze(s_xmod);
        const MsfFile *f_user = msf_session_file(s_xmod, 2);
        const MsfSemaResult *r_user = f_user ? f_user->bound : NULL;
        bool xmod_ok = (st_xmod == MSF_OK && r_user && r_user->ndiags == 0);

        /* Canonical same_path transitivity: T: D1 & D2 where D1.X == Int and D2.X == String
           must merge T.X into one class and detect GENERIC_ENV_CONFLICT. */
        static const char src_d1d2[] =
            "struct Int {}\n"
            "struct String {}\n"
            "protocol B { associatedtype X }\n"
            "protocol D1: B where X == Int {}\n"
            "protocol D2: B where X == String {}\n"
            "func fConflict<T: D1 & D2>(_ t: T) {}\n";
        bool d1d2_conflict = false;
        run_with_session(sdk, "a28_d1d2.swift", src_d1d2, hook_a28_d1_d2_conflict, &d1d2_conflict);

        /* Declaration-level empty-body conflict validation via report_generic_conflicts:
           direct same-type, inherited protocol requirement, and protocol composition conflicts
           must each emit a diagnostic, while consistent compositions emit 0 diagnostics. */
        static const char src_decl_conf[] =
            "struct Int {}\n"
            "struct String {}\n"
            "protocol P { associatedtype X }\n"
            "protocol P2 { associatedtype X }\n"
            "protocol D1: P where X == Int {}\n"
            "protocol D1b: P where X == Int {}\n"
            "protocol D2: P where X == String {}\n"
            "protocol InheritBad: D1 where X == String {}\n"
            "func badDirect<T: P>(_ x: T) where T.X == Int, T.X == String {}\n"
            "func badInherited<T: InheritBad>(_ x: T) {}\n"
            "func badComposition<T: D1 & D2>(_ x: T) {}\n"
            "func okCompositionSame<T: D1 & D1b>(_ x: T) {}\n"
            "func okCompositionWhere<T: P & P2>(_ x: T) where T.X == Int {}\n"
            "func okSingle<T: D1>(_ x: T) {}\n";
        MsfSession *s_dconf = msf_session_new(&opts);
        msf_session_add_source(s_dconf, "a28_decl_conf.swift", src_decl_conf, strlen(src_decl_conf), NULL);
        MsfStatus st_dconf = msf_session_analyze(s_dconf);
        const MsfFile *f_dconf = msf_session_file(s_dconf, 0);
        const MsfSemaResult *r_dconf = f_dconf ? f_dconf->bound : NULL;
        bool has_bad_dir = false, has_bad_inh = false, has_bad_comp = false;
        bool unexpected_ok_diag = false;
        if (f_dconf && r_dconf && f_dconf->lexed && f_dconf->text) {
            for (size_t i = 0; i < r_dconf->ndiags; i++) {
                uint32_t tok = r_dconf->diags[i].token;
                if (tok >= f_dconf->lexed->ntoks) {
                    continue;
                }
                uint32_t off = f_dconf->lexed->toks[tok].pos;
                uint32_t ln = 1;
                for (uint32_t p = 0; p < off && p < f_dconf->length; p++) {
                    if (f_dconf->text[p] == '\n') {
                        ln++;
                    }
                }
                if (ln == 9) has_bad_dir = true;
                else if (ln == 10) has_bad_inh = true;
                else if (ln == 11) has_bad_comp = true;
                else if (ln >= 12) unexpected_ok_diag = true;
            }
        }
        bool dconf_ok = st_dconf == MSF_OK && has_bad_dir && has_bad_inh && has_bad_comp &&
                        !unexpected_ok_diag;

        bool ok = st_deep == MSF_OK && r_deep && r_deep->ndiags == 0 && deep_ping_one == 2 &&
                  xmod_ok && d1d2_conflict && dconf_ok;
        char msg[256] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg,
                "st_deep=%d diags=%zu ping_one=%u xmod=%d(diags=%zu) d1d2=%d dconf=(%d,%d,%d,unexp=%d)",
                (int)st_deep, r_deep ? r_deep->ndiags : 999, deep_ping_one, (int)xmod_ok,
                r_user ? r_user->ndiags : 999, (int)d1d2_conflict, (int)has_bad_dir,
                (int)has_bad_inh, (int)has_bad_comp, (int)unexpected_ok_diag
            );
        }
        report_result("A28_generic_env_identity_and_decisions", ok, msg);
        msf_session_free(s_deep);
        msf_session_free(s_xmod);
        msf_session_free(s_dconf);
    }

    /* A29: Separate deterministic tests for GENERIC_ENV_MAX_NODES (256) and
       GENERIC_ENV_MAX_ITERS (32), verifying GENERIC_ENV_LIMIT and no partial-closure promotion. */
    {
        /* 1. MAX_NODES (256): 270 generic params in one function. */
        char *src_nodes = malloc(16384);
        size_t pos = 0;
        pos += (size_t)snprintf(
            src_nodes + pos, 16384 - pos, "struct Int {}\nprotocol P {}\nfunc many<"
        );
        for (int i = 0; i < 270; i++) {
            pos += (size_t)snprintf(src_nodes + pos, 16384 - pos, "%sT%d: P", i ? ", " : "", i);
        }
        pos += (size_t)snprintf(src_nodes + pos, 16384 - pos, ">(_ x: T0) where T0 == Int {}\n");
        bool max_nodes_ok = false;
        run_with_session(sdk, "a29_max_nodes.swift", src_nodes, hook_a29_max_nodes, &max_nodes_ok);
        free(src_nodes);

        /* 2. MAX_ITERS (32): 34-step reverse-ordered prefix-congruence cascade using 140 nodes
           (< 256) so MAX_ITERS is hit independently of MAX_NODES. */
        char *src_iters = malloc(32768);
        pos = 0;
        pos += (size_t)snprintf(
            src_iters + pos, 32768 - pos, "protocol P { associatedtype X: P }\nfunc cascade<"
        );
        for (int i = 0; i < 35; i++) {
            pos += (size_t)snprintf(
                src_iters + pos, 32768 - pos, "%sA%d: P, B%d: P", i ? ", " : "", i, i
            );
        }
        pos += (size_t)snprintf(src_iters + pos, 32768 - pos, ">(_ x: A0) where ");
        for (int i = 33; i >= 0; i--) {
            pos += (size_t)snprintf(
                src_iters + pos, 32768 - pos, "A%d.X == A%d, B%d.X == B%d, ", i, i + 1, i, i + 1
            );
        }
        pos += (size_t)snprintf(src_iters + pos, 32768 - pos, "A0 == B0 {}\n");
        bool max_iters_ok = false;
        run_with_session(sdk, "a29_max_iters.swift", src_iters, hook_a29_max_iters, &max_iters_ok);
        free(src_iters);

        bool ok = max_nodes_ok && max_iters_ok;
        char msg[128] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "max_nodes=%d max_iters=%d", (int)max_nodes_ok, (int)max_iters_ok
            );
        }
        report_result("A29_generic_env_resource_limits", ok, msg);
    }

    /* A30: Partial order non-dominated ranking (all 6 permutations of 3-way partial order +
       4-candidate incomparable & unique-maximal sets) and declaration identity vs signature
       equality (no false collapsing of distinct overloads). */
    {
        static const char *const perms3[6][3] = {
            { "func po<T: PA>(_ x: T) -> Int { Int() }\n",
              "func po<T: PB>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA2>(_ x: T) -> Int { Int() }\n" },
            { "func po<T: PA>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA2>(_ x: T) -> Int { Int() }\n",
              "func po<T: PB>(_ x: T) -> Int { Int() }\n" },
            { "func po<T: PB>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA2>(_ x: T) -> Int { Int() }\n" },
            { "func po<T: PB>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA2>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA>(_ x: T) -> Int { Int() }\n" },
            { "func po<T: PA2>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA>(_ x: T) -> Int { Int() }\n",
              "func po<T: PB>(_ x: T) -> Int { Int() }\n" },
            { "func po<T: PA2>(_ x: T) -> Int { Int() }\n",
              "func po<T: PB>(_ x: T) -> Int { Int() }\n",
              "func po<T: PA>(_ x: T) -> Int { Int() }\n" },
        };
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        int perms_ok = 0;
        for (int p = 0; p < 6; p++) {
            char src[1024];
            snprintf(
                src, sizeof src,
                "struct Int {}\n"
                "protocol PA {}\nprotocol PB {}\nprotocol PA2: PA {}\n"
                "struct S: PA2, PB {}\n"
                "%s%s%s"
                "func run(_ s: S) { _ = po(s) }\n",
                perms3[p][0], perms3[p][1], perms3[p][2]
            );
            MsfSession *s = msf_session_new(&opts);
            msf_session_add_source(s, "a30_perm.swift", src, strlen(src), NULL);
            MsfStatus st = msf_session_analyze(s);
            const MsfFile *f = msf_session_file(s, 0);
            const MsfSemaResult *r = f ? f->bound : NULL;
            bool amb = false, leaked = false;
            if (st == MSF_OK && r) {
                for (size_t i = 0; i < r->ndecisions; i++) {
                    if (r->decisions[i].call && r->decisions[i].how == MSF_SEMA_DECIDED_AMBIGUOUS) {
                        amb = true;
                        if (r->decisions[i].nsubs > 0) {
                            leaked = true;
                        }
                    }
                }
                if (r->nconversions > 0) {
                    leaked = true;
                }
            }
            if (amb && !leaked && r && (!sdk || r->ndiags >= 1)) {
                perms_ok++;
            }
            msf_session_free(s);
        }

        /* 4-candidate incomparable (PA, PB, PA2, PB2 -> ambiguous) + 4-candidate unique maximal
           (PA, PB, PA2, PAB: PA2 & PB -> DECIDED_ONE PAB). */
        static const char src4[] =
            "struct Int {}\n"
            "protocol PA {}\nprotocol PB {}\n"
            "protocol PA2: PA {}\nprotocol PB2: PB {}\n"
            "protocol PAB: PA2, PB {}\n"
            "struct S4: PA2, PB2 {}\n"
            "struct STop: PAB {}\n"
            "func f4<T: PA>(_ x: T) -> Int { 1 }\n"
            "func f4<T: PB>(_ x: T) -> Int { 2 }\n"
            "func f4<T: PA2>(_ x: T) -> Int { 3 }\n"
            "func f4<T: PB2>(_ x: T) -> Int { 4 }\n"
            "func ftop<T: PA>(_ x: T) -> Int { 1 }\n"
            "func ftop<T: PB>(_ x: T) -> Int { 2 }\n"
            "func ftop<T: PA2>(_ x: T) -> Int { 3 }\n"
            "func ftop<T: PAB>(_ x: T) -> Int { 4 }\n"
            "func run4(_ a: S4, _ b: STop) { _ = f4(a); _ = ftop(b) }\n";
        MsfSession *s4 = msf_session_new(&opts);
        msf_session_add_source(s4, "a30_4cand.swift", src4, strlen(src4), NULL);
        MsfStatus st4 = msf_session_analyze(s4);
        const MsfFile *f4 = msf_session_file(s4, 0);
        const MsfSemaResult *r4 = f4 ? f4->bound : NULL;
        bool f4_amb = false, ftop_one = false;
        if (st4 == MSF_OK && r4) {
            for (size_t i = 0; i < r4->ndecisions; i++) {
                const MsfSemaDecision *dec = &r4->decisions[i];
                if (!dec->call) {
                    continue;
                }
                if (dec->how == MSF_SEMA_DECIDED_AMBIGUOUS) {
                    f4_amb = true;
                } else if (dec->how == MSF_SEMA_DECIDED_ONE) {
                    ftop_one = true;
                }
            }
        }
        msf_session_free(s4);

        /* 3-cycle in lexicographic partial order (A < B by omitted, B < C by omitted,
           C < A by specialized): must never drop to NONE or fabricate DECIDED_ONE. */
        static const char src_cycle[] =
            "struct Int {}\n"
            "protocol PA {}\nprotocol PB {}\nprotocol PA2: PA {}\n"
            "struct SC: PA2, PB {}\n"
            "func cyc<T: PA>(_ x: T) -> Int { Int() }\n"
            "func cyc<T: PB>(_ x: T, _ y: Int = Int()) -> Int { Int() }\n"
            "func cyc<T: PA2>(_ x: T, _ y: Int = Int(), _ z: Int = Int()) -> Int { Int() }\n"
            "func runCyc(_ s: SC) { _ = cyc(s) }\n";
        MsfSession *sc = msf_session_new(&opts);
        msf_session_add_source(sc, "a30_cycle.swift", src_cycle, strlen(src_cycle), NULL);
        MsfStatus stc = msf_session_analyze(sc);
        const MsfFile *fc = msf_session_file(sc, 0);
        const MsfSemaResult *rc = fc ? fc->bound : NULL;
        bool cyc_safe = false;
        if (stc == MSF_OK && rc) {
            for (size_t i = 0; i < rc->ndecisions; i++) {
                const MsfSemaDecision *dec = &rc->decisions[i];
                if (dec->call && dec->several) {
                    cyc_safe = (dec->how == MSF_SEMA_DECIDED_AMBIGUOUS ||
                                dec->how == MSF_SEMA_DECIDED_TIE) &&
                               dec->nsubs == 0;
                }
            }
        }
        msf_session_free(sc);

        bool ok = (perms_ok == 6) && f4_amb && ftop_one && cyc_safe;
        char msg[128] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "perms=%d/6 f4_amb=%d ftop_one=%d cyc_safe=%d", perms_ok,
                (int)f4_amb, (int)ftop_one, (int)cyc_safe
            );
        }
        report_result("A30_overload_partial_order_and_identity", ok, msg);
    }

    /* A31: Ranking & GenericEnv specialization: subclass upcast, existential erasure, variadic vs
       non-variadic/default, where same-type & transitive same-type specialization, and equivalent
       requirement ambiguity (both declaration orders). */
    {
        static const char src_rank[] =
            "struct Int {}\nstruct String {}\n"
            "protocol P {}\n"
            "class BaseC: P {}\nclass SubC: BaseC {}\nstruct S: P {}\n"
            "protocol Seq { associatedtype Elem }\n"
            "struct IntSeq: Seq { typealias Elem = Int }\n"
            "func subA(_ x: BaseC) -> Int { 1 }\nfunc subA(_ x: SubC) -> Int { 2 }\n"
            "func subB(_ x: SubC) -> Int { 2 }\nfunc subB(_ x: BaseC) -> Int { 1 }\n"
            "func exA(_ x: any P) -> Int { 1 }\nfunc exA(_ x: S) -> Int { 2 }\n"
            "func exB(_ x: S) -> Int { 2 }\nfunc exB(_ x: any P) -> Int { 1 }\n"
            "func upEx(_ x: BaseC) -> Int { 1 }\nfunc upEx(_ x: any P) -> Int { 2 }\n"
            "func varA(_ x: Int) -> Int { 1 }\nfunc varA(_ x: Int...) -> Int { 2 }\n"
            "func varB(_ x: Int...) -> Int { 2 }\nfunc varB(_ x: Int) -> Int { 1 }\n"
            "func vdef(_ x: Int...) -> Int { 1 }\nfunc vdef(_ x: Int = Int()) -> Int { 2 }\n"
            "func gsA<T: Seq>(_ x: T) -> Int { 1 }\n"
            "func gsA<U: Seq>(_ x: U) -> Int where U.Elem == Int { 2 }\n"
            "func gsB<U: Seq>(_ x: U) -> Int where U.Elem == Int { 2 }\n"
            "func gsB<T: Seq>(_ x: T) -> Int { 1 }\n"
            "func trA<T: Seq, U>(_ x: T, _ y: U) -> Int where T.Elem == U { 1 }\n"
            "func trA<T: Seq, U>(_ x: T, _ y: U) -> Int where T.Elem == Int, U == Int { 2 }\n"
            "func run(_ sub: SubC, _ s: S, _ i: Int, _ seq: IntSeq) {\n"
            "  _ = subA(sub); _ = subB(sub)\n"
            "  _ = exA(s); _ = exB(s); _ = upEx(sub)\n"
            "  _ = varA(i); _ = varB(i); _ = vdef()\n"
            "  _ = gsA(seq); _ = gsB(seq); _ = trA(seq, i)\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *s = msf_session_new(&opts);
        msf_session_add_source(s, "a31_rank.swift", src_rank, strlen(src_rank), NULL);
        MsfStatus st = msf_session_analyze(s);
        const MsfFile *f = msf_session_file(s, 0);
        const MsfSemaResult *r = f ? f->bound : NULL;
        uint32_t call_ones = 0, call_non_ones = 0;
        if (st == MSF_OK && r) {
            for (size_t i = 0; i < r->ndecisions; i++) {
                const MsfSemaDecision *dec = &r->decisions[i];
                if (!dec->call) {
                    continue;
                }
                if (dec->how == MSF_SEMA_DECIDED_ONE) {
                    call_ones++;
                } else {
                    call_non_ones++;
                }
            }
        }
        bool ok = (st == MSF_OK && r && r->ndiags == 0 && call_ones >= 11 && call_non_ones == 0);
        char msg[128] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg, "diags=%zu ones=%u non_ones=%u", r ? r->ndiags : 999, call_ones,
                call_non_ones
            );
        }
        report_result("A31_overload_ranking_and_specialization", ok, msg);
        msf_session_free(s);
    }

    /* A32: Ambiguity diagnostics & CHOICE_TIE side-effect isolation:
       - 5 true ambiguities report diagnostics with 0 leaked substitutions & 0 leaked conversions.
       - Closure-body tie stays DECIDED_TIE (not false ambiguity) with 0 leaked subs & 0 convs. */
    {
        static const char src_amb[] =
            "enum Optional<Wrapped> { case none; case some(Wrapped) }\n"
            "struct Int {}\nstruct String {}\n"
            "protocol PA {}\nprotocol PB {}\nstruct S: PA, PB {}\n"
            "func ambRet() -> Int { Int() }\nfunc ambRet() -> String { String() }\n"
            "func ambProto(_ x: any PA) -> Int { Int() }\nfunc ambProto(_ x: any PB) -> Int { Int() }\n"
            "func ambGen<T: PA>(_ x: T) -> Int { Int() }\nfunc ambGen<T: PB>(_ x: T) -> Int { Int() }\n"
            "func ambOpt(_ a: Int, _ b: Int?) -> Int { Int() }\nfunc ambOpt(_ a: Int?, _ b: Int) -> Int { Int() }\n"
            "func ambDef(_ x: Int = Int()) -> Int { Int() }\nfunc ambDef(_ y: String = String()) -> Int { Int() }\n"
            "func runAmb(_ s: S, _ i: Int) {\n"
            "  _ = ambRet()\n"
            "  _ = ambProto(s)\n"
            "  _ = ambGen(s)\n"
            "  _ = ambOpt(i, i)\n"
            "  _ = ambDef()\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *s = msf_session_new(&opts);
        msf_session_add_source(s, "a32_amb.swift", src_amb, strlen(src_amb), NULL);
        MsfStatus st = msf_session_analyze(s);
        const MsfFile *f = msf_session_file(s, 0);
        const MsfSemaResult *r = f ? f->bound : NULL;
        uint32_t amb_count = 0, leaked_subs = 0;
        if (st == MSF_OK && r) {
            for (size_t i = 0; i < r->ndecisions; i++) {
                const MsfSemaDecision *dec = &r->decisions[i];
                if (dec->how == MSF_SEMA_DECIDED_AMBIGUOUS) {
                    amb_count++;
                    leaked_subs += dec->nsubs;
                }
            }
        }
        bool amb_ok = (st == MSF_OK && r && amb_count == 5 && (!sdk || r->ndiags == 5) &&
                       leaked_subs == 0 && r->nconversions == 0);
        msf_session_free(s);

        /* Closure-body tie (out of scope): must stay DECIDED_TIE with 0 leaked subs/convs. */
        static const char src_tie[] =
            "struct T1 {}\nstruct T2 {}\n"
            "func clo(_ f: (T1) -> T1) -> T1 { T1() }\n"
            "func clo(_ f: (T2) -> T2) -> T2 { T2() }\n"
            "func runTie() { _ = clo { x in x } }\n";
        MsfSession *stie = msf_session_new(&opts);
        msf_session_add_source(stie, "a32_tie.swift", src_tie, strlen(src_tie), NULL);
        MsfStatus st2 = msf_session_analyze(stie);
        const MsfFile *ftie = msf_session_file(stie, 0);
        const MsfSemaResult *rtie = ftie ? ftie->bound : NULL;
        bool tie_found = false, tie_clean = true;
        if (st2 == MSF_OK && rtie) {
            for (size_t i = 0; i < rtie->ndecisions; i++) {
                const MsfSemaDecision *dec = &rtie->decisions[i];
                if (dec->how == MSF_SEMA_DECIDED_TIE) {
                    tie_found = true;
                    if (dec->nsubs > 0 || dec->requirement.where != MSF_DECL_NONE) {
                        tie_clean = false;
                    }
                }
            }
        }
        bool tie_ok = (st2 == MSF_OK && rtie && tie_found && tie_clean && rtie->ndiags == 0 &&
                       rtie->nconversions == 0);
        msf_session_free(stie);

        /* Downstream transaction isolation: ambiguous call's return type must NOT steer a
           subsequent overload choice to either candidate's return type. */
        static const char src_down[] =
            "struct A {}\nstruct B {}\n"
            "func amb() -> A { A() }\n"
            "func amb() -> B { B() }\n"
            "func consume(_ x: A) -> A { x }\n"
            "func consume(_ x: B) -> B { x }\n"
            "func runDown() {\n"
            "  let r = amb()\n"
            "  _ = consume(r)\n"
            "}\n";
        MsfSession *sd = msf_session_new(&opts);
        msf_session_add_source(sd, "a32_down.swift", src_down, strlen(src_down), NULL);
        MsfStatus std = msf_session_analyze(sd);
        const MsfFile *fd = msf_session_file(sd, 0);
        const MsfSemaResult *rd = fd ? fd->bound : NULL;
        bool down_amb = false, down_no_false_one = true;
        if (std == MSF_OK && rd) {
            for (size_t i = 0; i < rd->ndecisions; i++) {
                const MsfSemaDecision *dec = &rd->decisions[i];
                if (!dec->call) {
                    continue;
                }
                if (dec->how == MSF_SEMA_DECIDED_AMBIGUOUS) {
                    down_amb = true;
                } else if (dec->how == MSF_SEMA_DECIDED_ONE && dec->several) {
                    /* `consume(r)` must NOT become DECIDED_ONE because `r` is error/unknown. */
                    down_no_false_one = false;
                }
            }
        }
        bool down_ok = (std == MSF_OK && rd && down_amb && down_no_false_one &&
                        rd->nconversions == 0);
        msf_session_free(sd);

        bool ok = amb_ok && tie_ok && down_ok;
        char msg[160] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg,
                "amb_ok=%d (amb=%u) tie_ok=%d (found=%d clean=%d) down_ok=%d (amb=%d no_one=%d)",
                (int)amb_ok, amb_count, (int)tie_ok, (int)tie_found, (int)tie_clean,
                (int)down_ok, (int)down_amb, (int)down_no_false_one
            );
        }
        report_result("A32_overload_ambiguity_and_tie_isolation", ok, msg);
    }

    /* A33: Function Type Semantics:
       - @escaping vs non-escaping parameter polarity on MsfSemaTy.non_escaping
       - @convention(c) / @convention(block) / @convention(thin) on MsfSemaTy.convention
       - Generic substitution preserves convention / concurrent / effects on MsfSemaTy
       - Invariant mismatch between distinct conventions (Box<@convention(c)...> vs Box<...>)
       - AppliedConversion records escaping and convention function conversions */
    {
        static const char src_fn[] =
            "struct Int32 {}\n"
            "struct Box<T> { var v: T }\n"
            "func id<T>(_ x: T) -> T { x }\n"
            "func takeNoEsc(_ f: () -> ()) {}\n"
            "func takeEsc(_ f: @escaping () -> ()) {}\n"
            "func takeC(_ f: @convention(c) (Int32) -> Int32) {}\n"
            "func takeBlock(_ f: @convention(block) (Int32) -> Int32) {}\n"
            "func takeThin(_ f: @convention(thin) (Int32) -> Int32) {}\n"
            "func takeSwift(_ f: @escaping (Int32) -> Int32) {}\n"
            "func takeBoxC(_ b: Box<@convention(c) (Int32) -> Int32>) {}\n"
            "func testFn(\n"
            "  _ noesc: () -> (),\n"
            "  _ esc: @escaping () -> (),\n"
            "  _ cfn: @convention(c) (Int32) -> Int32,\n"
            "  _ bfn: @convention(block) (Int32) -> Int32,\n"
            "  _ tfn: @convention(thin) (Int32) -> Int32,\n"
            "  _ sfn: @escaping (Int32) -> Int32,\n"
            "  _ boxSwift: Box<(Int32) -> Int32>\n"
            ") {\n"
            "  let _ = id(cfn)\n"
            "  let _ = id(bfn)\n"
            "  let _ = id(tfn)\n"
            "  takeNoEsc(esc)\n"
            "  takeSwift(cfn)\n"
            "  takeBlock(sfn)\n"
            "  takeBlock(cfn)\n"
            "  takeC { x in x }\n"
            "  takeBoxC(boxSwift)\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *s = msf_session_new(&opts);
        msf_session_add_source(s, "a33_fn.swift", src_fn, strlen(src_fn), NULL);
        MsfStatus st = msf_session_analyze(s);
        const MsfFile *f = msf_session_file(s, 0);
        const MsfSemaResult *r = f ? f->bound : NULL;

        bool decl_noesc_ok = false, decl_esc_ok = false, decl_cfn_ok = false, decl_bfn_ok = false,
             decl_tfn_ok = false;
        uint32_t sub_c = 0, sub_block = 0, sub_thin = 0;
        uint32_t fn_convs = 0;
        bool box_mismatch = false;

        if (st == MSF_OK && r && f->names) {
            for (size_t i = 0; i < r->ndecls; i++) {
                const MsfDecl *d = &r->decls[i];
                if (d->type.kind != MSF_SEMA_TY_FUNCTION) {
                    continue;
                }
                uint32_t len = 0;
                const uint8_t *txt = msf_names_text(f->names, d->name, &len);
                if (!txt) {
                    continue;
                }
                if (len == 5 && memcmp(txt, "noesc", 5) == 0) {
                    decl_noesc_ok = d->type.non_escaping &&
                                    d->type.convention == MSF_SEMA_CONVENTION_DEFAULT;
                } else if (len == 3 && memcmp(txt, "esc", 3) == 0) {
                    decl_esc_ok = !d->type.non_escaping &&
                                  d->type.convention == MSF_SEMA_CONVENTION_DEFAULT;
                } else if (len == 3 && memcmp(txt, "cfn", 3) == 0) {
                    decl_cfn_ok = !d->type.non_escaping &&
                                  d->type.convention == MSF_SEMA_CONVENTION_C;
                } else if (len == 3 && memcmp(txt, "bfn", 3) == 0) {
                    decl_bfn_ok = d->type.non_escaping &&
                                  d->type.convention == MSF_SEMA_CONVENTION_BLOCK;
                } else if (len == 3 && memcmp(txt, "tfn", 3) == 0) {
                    decl_tfn_ok = !d->type.non_escaping &&
                                  d->type.convention == MSF_SEMA_CONVENTION_THIN;
                }
            }
            for (size_t i = 0; i < r->nsubstitutions; i++) {
                const MsfSemaSubstitution *sub = &r->substitutions[i];
                if (sub->known && sub->type.kind == MSF_SEMA_TY_FUNCTION) {
                    if (sub->type.convention == MSF_SEMA_CONVENTION_C) {
                        sub_c++;
                    } else if (sub->type.convention == MSF_SEMA_CONVENTION_BLOCK) {
                        sub_block++;
                    } else if (sub->type.convention == MSF_SEMA_CONVENTION_THIN) {
                        sub_thin++;
                    }
                }
            }
            for (size_t i = 0; i < r->nconversions; i++) {
                if (r->conversions[i].have.kind == MSF_SEMA_TY_FUNCTION &&
                    r->conversions[i].want.kind == MSF_SEMA_TY_FUNCTION) {
                    fn_convs++;
                }
            }
            for (size_t i = 0; i < r->ndecisions; i++) {
                const MsfSemaDecision *dec = &r->decisions[i];
                if (dec->call && (dec->how == MSF_SEMA_DECIDED_NONE ||
                                  dec->how == MSF_SEMA_DECIDED_RECOVERY)) {
                    box_mismatch = true;
                }
            }
            if (r->ndiags >= 1) {
                box_mismatch = true;
            }
        }
        bool ok = decl_noesc_ok && decl_esc_ok && decl_cfn_ok && decl_bfn_ok && decl_tfn_ok &&
                  sub_c >= 1 && sub_block >= 1 && sub_thin >= 1 && fn_convs >= 5 && box_mismatch;
        char msg[200] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg,
                "decls=(%d,%d,%d,%d,%d) subs=(c:%u,b:%u,t:%u) fn_convs=%u box_mismatch=%d diags=%zu",
                (int)decl_noesc_ok, (int)decl_esc_ok, (int)decl_cfn_ok, (int)decl_bfn_ok,
                (int)decl_tfn_ok, sub_c, sub_block, sub_thin, fn_convs, (int)box_mismatch,
                r ? r->ndiags : 999
            );
        }
        report_result("A33_function_type_escaping_convention_and_conversions", ok, msg);
        msf_session_free(s);
    }

    /* A34: Semantic output contract query helpers (msf_sema_literal_at, msf_sema_opaque_of,
       msf_sema_override_of, msf_sema_captures_of, msf_sema_access_at) and decl_tys function
       representation preservation. */
    {
        static const char *const src_a34 =
            "protocol P {}\n"
            "struct S: P { var x: Int32 = 1 }\n"
            "class Base { func ping() {} }\n"
            "class Sub: Base { override func ping() {} }\n"
            "func makeOpaque() -> some P { return S() }\n"
            "func withDefault(_ v: Int32 = 42) -> Int32 { return v }\n"
            "func takesC(_ cb: @convention(c) (Int32) -> Int32) {}\n"
            "func useAll() {\n"
            "  var s = S()\n"
            "  s.x = 7\n"
            "  let local: Int32 = 9\n"
            "  let cap: () -> Int32 = { return local }\n"
            "  let nocap: @convention(c) (Int32) -> Int32 = { a in a }\n"
            "  takesC(nocap)\n"
            "  _ = cap()\n"
            "  _ = makeOpaque()\n"
            "  _ = withDefault()\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *s = msf_session_new(&opts);
        msf_session_add_source(s, "a34_contract.swift", src_a34, strlen(src_a34), NULL);
        MsfStatus st = msf_session_analyze(s);
        const MsfFile *f = msf_session_file(s, 0);
        const MsfSemaResult *r = f ? f->bound : NULL;

        bool lit_ok = false, lit_miss_ok = false;
        bool opaque_ok = false, opaque_miss_ok = false;
        bool override_ok = false, override_miss_ok = false;
        bool cap_ok = false, cap_miss_ok = false;
        bool access_ok = false, access_miss_ok = false;
        bool decl_ty_c_ok = false;

        if (st == MSF_OK && r && f->names) {
            /* 1. msf_sema_literal_at: every recorded literal is found by binary search, plus miss -> NULL */
            lit_ok = r->nliterals > 0;
            bool saw_42 = false;
            for (size_t i = 0; i < r->nliterals; i++) {
                const MsfSemaLiteralValue *got = msf_sema_literal_at(r, r->literals[i].node);
                if (got != &r->literals[i]) {
                    lit_ok = false;
                }
                if (got && got->known && got->integer && got->magnitude == 42) {
                    saw_42 = true;
                }
            }
            lit_ok = lit_ok && saw_42;
            lit_miss_ok = msf_sema_literal_at(r, UINT32_MAX) == NULL &&
                          msf_sema_literal_at(NULL, 0) == NULL;

            /* 2. msf_sema_opaque_of: makeOpaque has known underlying S; non-opaque decl -> NULL */
            opaque_ok = r->nopaques > 0;
            for (size_t i = 0; i < r->nopaques; i++) {
                const MsfSemaOpaque *got = msf_sema_opaque_of(r, r->opaques[i].decl);
                if (got != &r->opaques[i] || !got->known) {
                    opaque_ok = false;
                }
            }
            opaque_miss_ok = msf_sema_opaque_of(r, UINT32_MAX) == NULL &&
                             msf_sema_opaque_of(NULL, 0) == NULL;

            /* 3. msf_sema_override_of: Sub.ping overrides Base.ping; non-override -> NULL */
            override_ok = r->noverrides > 0;
            for (size_t i = 0; i < r->noverrides; i++) {
                const MsfSemaOverride *got = msf_sema_override_of(r, r->overrides[i].decl);
                if (got != &r->overrides[i] || !got->known ||
                    got->overridden.where == MSF_DECL_NONE) {
                    override_ok = false;
                }
            }
            override_miss_ok = msf_sema_override_of(r, UINT32_MAX) == NULL &&
                               msf_sema_override_of(NULL, 0) == NULL;

            /* 4. msf_sema_captures_of: capturing closure returns contiguous slice; miss -> 0 */
            if (r->ncaptures > 0) {
                uint32_t first = 9999;
                uint32_t n = msf_sema_captures_of(r, r->captures[0].closure, &first);
                cap_ok = n >= 1 && first == 0 && r->captures[first].closure == r->captures[0].closure;
            }
            {
                uint32_t first = 123;
                cap_miss_ok = msf_sema_captures_of(r, UINT32_MAX, &first) == 0 && first == 0 &&
                              msf_sema_captures_of(NULL, 0, NULL) == 0;
            }

            /* 5. msf_sema_access_at: s.x = 7 write path found; miss -> NULL */
            access_ok = r->naccesses > 0;
            for (size_t i = 0; i < r->naccesses; i++) {
                const MsfSemaAccess *got = msf_sema_access_at(r, r->accesses[i].node);
                if (!got || got->node != r->accesses[i].node) {
                    access_ok = false;
                }
            }
            access_miss_ok = msf_sema_access_at(r, UINT32_MAX) == NULL &&
                             msf_sema_access_at(NULL, 0) == NULL;

            /* 6. decl_tys preserves @convention(c) on Func param and local Var */
            bool fn_c_ok = false, var_c_ok = false;
            for (size_t i = 0; i < r->ndecls; i++) {
                uint32_t len = 0;
                const uint8_t *txt = msf_names_text(f->names, r->decls[i].name, &len);
                if (!txt || !r->decl_tys) {
                    continue;
                }
                if (len == 6 && memcmp(txt, "takesC", 6) == 0 &&
                    r->decl_tys[i].kind == MSF_SEMA_TY_FUNCTION && r->decl_tys[i].nargs >= 2) {
                    MsfSemaTy p0 = r->tyargs[r->decl_tys[i].args];
                    fn_c_ok = p0.kind == MSF_SEMA_TY_FUNCTION &&
                              p0.convention == MSF_SEMA_CONVENTION_C;
                } else if (len == 5 && memcmp(txt, "nocap", 5) == 0) {
                    var_c_ok = r->decl_tys[i].kind == MSF_SEMA_TY_FUNCTION &&
                               r->decl_tys[i].convention == MSF_SEMA_CONVENTION_C;
                }
            }
            decl_ty_c_ok = fn_c_ok && var_c_ok;
        }

        bool ok = lit_ok && lit_miss_ok && opaque_ok && opaque_miss_ok &&
                  override_ok && override_miss_ok && cap_ok && cap_miss_ok &&
                  access_ok && access_miss_ok && decl_ty_c_ok;
        char msg[256] = "";
        if (!ok) {
            snprintf(
                msg, sizeof msg,
                "lit=(%d,%d) opq=(%d,%d) ov=(%d,%d) cap=(%d,%d) acc=(%d,%d) decl_c=%d",
                (int)lit_ok, (int)lit_miss_ok, (int)opaque_ok, (int)opaque_miss_ok,
                (int)override_ok, (int)override_miss_ok, (int)cap_ok, (int)cap_miss_ok,
                (int)access_ok, (int)access_miss_ok, (int)decl_ty_c_ok
            );
        }
        report_result("A34_semantic_output_contract_queries", ok, msg);
        msf_session_free(s);
    }

    /* A35: Tuple reorder conversion recording (including identical element types & literal
       elements), nested generic enum under extension, contextual-keyword callee, and memoized
       msf_sema_conforms. */
    {
        static const char *const src_a35 =
            "struct Outer<Value> { let value: Value }\n"
            "extension Outer {\n"
            "  struct Attributed {\n"
            "    enum Inner { case number(Outer<Value>) }\n"
            "    let inner: Inner\n"
            "  }\n"
            "}\n"
            "func get(_ x: Int) -> Int { return x }\n"
            "func testAll() {\n"
            "  let a = Outer<Int>.Attributed(inner: .number(Outer<Int>(value: 4)))\n"
            "  switch a.inner { case .number(let box): _ = box.value }\n"
            "  let t1: (x: Int, y: Int) = (y: 1, x: 2)\n"
            "  let t2: (x: Int, y: String) = (y: \"a\", x: 2)\n"
            "  let s = (y: 1, x: 2)\n"
            "  let t3: (x: Int, y: Int) = s\n"
            "  _ = (t1, t2, t3, get(1))\n"
            "}\n";
        MsfSessionOptions opts = { .sdk = sdk,
                                   .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS,
                                   .sema_flags = MSF_SEMA_DECISIONS };
        MsfSession *s = msf_session_new(&opts);
        msf_session_add_source(s, "a35_upstream.swift", src_a35, strlen(src_a35), NULL);
        MsfStatus st = msf_session_analyze(s);
        const MsfFile *f = msf_session_file(s, 0);
        const MsfSemaResult *r = f ? f->bound : NULL;

        uint32_t reorders = 0, errors = 0;
        if (st == MSF_OK && r) {
            for (size_t i = 0; i < f->ndiagnostics; i++) {
                if (f->diagnostics[i].severity == MSF_ERROR) {
                    errors++;
                }
            }
            for (size_t i = 0; i < r->nconversions; i++) {
                const MsfSemaConversion *c = &r->conversions[i];
                if (c->by == MSF_SEMA_CONVERTED_BY_LINE && c->says == MSF_SEMA_SAYS_REORDER &&
                    c->converts == 1 && c->nsources == 2 &&
                    r->conversion_sources[c->sources] == 1 &&
                    r->conversion_sources[c->sources + 1] == 0) {
                    reorders++;
                }
            }
        }
        bool ok = st == MSF_OK && r && errors == 0 && reorders == 3;
        char msg[128] = "";
        if (!ok) {
            snprintf(msg, sizeof msg, "st=%d errors=%u reorders=%u", (int)st, errors, reorders);
        }
        report_result("A35_tuple_reorder_and_nested_generic_enum", ok, msg);
        msf_session_free(s);
    }

    /* A36: A copied module parameter still refers to the module's type arguments. */
    {
        MsfSemaTy file_types[] = { { .kind = MSF_SEMA_TY_NOMINAL } };
        MsfSemaTy module_types[] = { { .kind = MSF_SEMA_TY_FUNCTION } };
        MsfSemaResult out = { .tyargs = file_types, .ntyargs = 1 };
        Bind bind = { .out = &out };
        const MsfSemaParam parameter = {
            .label = MSF_SEMA_NO_NAME,
            .type = { .kind = MSF_SEMA_TY_OPTIONAL, .nargs = 1 }
        };
        CallArgs call = { .forward = true };
        call.items.count = 1;
        call.items.inline_items[0] = (CallArg){ .label = MSF_SEMA_NO_NAME, .trailing = true };
        U32Buf matched = { 0 };
        bool accepts = call_args_to_params(&bind, module_types, &parameter, 1, &call, &matched) &&
                       matched.count == 1 && u32_buf_cdata(&matched)[0] == 0;
        bool rejects = !call_args_to_params(&bind, file_types, &parameter, 1, &call, &matched);
        report_result("A36_optional_trailing_parameter_uses_defining_arena", accepts && rejects, "");
        u32_buf_free(&matched);
    }

    /* A37 (B8): solver_replace_constraint records full pre-trial rewrite and restores it on rollback. */
    {
        MsfParserResult tree = { 0 };
        MsfSemaResult out = { 0 };
        Bind bind = { .tree = &tree, .out = &out };
        Solver solver = { .bind = &bind, .current = NONE };
        Constraint orig = {
            .kind = CONSTRAINT_CONVERT,
            .node = 42,
            .as.convert = { .have = 7, .want = 9, .rule = 3 }
        };
        Constraint next = {
            .kind = CONSTRAINT_EQUAL,
            .node = 99,
            .as.equal = { .lhs = 1, .rhs = 2 }
        };
        PUSH(&solver, solver.constraints, solver.nconstraints, solver.constraints_cap, orig);
        SolverTrial trial = { 0 };
        bool began = !solver.out_of_memory && solver_trial_begin(&solver, &trial);
        if (began) {
            solver_replace_constraint(&solver, 0, next);
        }
        bool mutated = began && !solver.out_of_memory &&
                       solver.constraints[0].kind == CONSTRAINT_EQUAL &&
                       solver.constraints[0].node == 99 &&
                       solver.constraints[0].as.equal.lhs == 1 &&
                       solver.constraints[0].as.equal.rhs == 2;
        if (began) {
            solver_trial_discard(&solver, &trial);
        }
        bool restored = solver.nconstraints == 1 &&
                        solver.constraints[0].kind == CONSTRAINT_CONVERT &&
                        solver.constraints[0].node == 42 &&
                        solver.constraints[0].as.convert.have == 7 &&
                        solver.constraints[0].as.convert.want == 9 &&
                        solver.constraints[0].as.convert.rule == 3;
        report_result("A37_replace_constraint_full_rollback", mutated && restored, "");
        solver_free(&solver);
    }

    /* A38 (I2): multi-bound imported generic parameter enforces every protocol bound, not only the first. */
    {
        static const char *const mod_src =
            "public protocol P1 {}\n"
            "public protocol P2 {}\n"
            "public struct Box<T: P1> where T: P2 { public init() {} }\n";
        static const char *const use_src =
            "import BoundMod\n"
            "struct OnlyP1: P1 {}\n"
            "struct Both: P1, P2 {}\n"
            "func f(_ a: Box<OnlyP1>, _ b: Box<Both>) {}\n";
        MsfLexerResult ml = { 0 }, ul = { 0 };
        MsfParserResult mp = { 0 }, up = { 0 };
        MsfNames mn, un;
        MsfSemaResult mr = { 0 }, ur = { 0 };
        msf_names_init(&mn);
        msf_names_init(&un);
        msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)mod_src, (uint32_t)strlen(mod_src), &ml);
        msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)mod_src, &ml);
        msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift, (const uint8_t *)mod_src,
                         ml.toks, ml.ntoks, NULL, &mp);
        msf_sema_declare(&msf_sema_tables_swift, &msf_parser_tables_swift, (const uint8_t *)mod_src,
                         ml.toks, &mp, &mn, NULL, NULL, 0, &mr);
        MsfModule *bound_mod = msf_module_new();
        msf_module_named(bound_mod, "BoundMod", 0);
        msf_module_add(bound_mod, 0, &mr, &mn, ml.toks);
        msf_module_seal(bound_mod);

        msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)use_src, (uint32_t)strlen(use_src), &ul);
        msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)use_src, &ul);
        msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift, (const uint8_t *)use_src,
                         ul.toks, ul.ntoks, NULL, &up);
        MsfModule *app_mod = msf_module_new();
        msf_module_named(app_mod, "App", 1);
        msf_module_seal(app_mod);
        const MsfModule *outside[1] = { bound_mod };
        bool ok_bind = msf_sema_bind(&msf_sema_tables_swift, &msf_parser_tables_swift,
                                     (const uint8_t *)use_src, ul.toks, &up, &un, app_mod, 1,
                                     outside, NULL, 1,
                                     MSF_SEMA_KNOWN_IMPORTS | MSF_SEMA_KNOWN_MEMBERS, NULL, &ur);
        bool saw_p2_error = false;
        bool saw_unexpected = false;
        for (size_t i = 0; i < ur.ndiags; i++) {
            char buf[256];
            msf_sema_diag_message(&msf_sema_tables_swift, &ur, i, "use.swift", buf, sizeof buf);
            bool is_warn = msf_sema_tables_swift.diags[ur.diags[i].diag].warning;
            if (!is_warn && strstr(buf, "OnlyP1") && strstr(buf, "P2")) {
                saw_p2_error = true;
            } else if (!is_warn) {
                saw_unexpected = true;
            }
        }
        char msg[128] = "";
        if (!ok_bind || !saw_p2_error || saw_unexpected) {
            snprintf(msg, sizeof msg, "ok=%d ndiags=%zu p2=%d unexp=%d",
                     (int)ok_bind, ur.ndiags, (int)saw_p2_error, (int)saw_unexpected);
        }
        report_result("A38_multi_bound_imported_generic_param",
                      ok_bind && saw_p2_error && !saw_unexpected, msg);
        msf_sema_free(&ur);
        msf_sema_free(&mr);
        msf_module_free(app_mod);
        msf_module_free(bound_mod);
        msf_names_free(&un);
        msf_names_free(&mn);
        msf_parser_free(&up);
        msf_parser_free(&mp);
        msf_lexer_free(&ul);
        msf_lexer_free(&ml);
    }

    printf("Layer A summary: %d ok, %d FAIL\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
