/*
 * places.c
 *
 * What an expression is expected to be where it is: the places the `expects` rules name, and the
 * values the `converts … as` rules give a type of their own.
 *
 * `let x: Int = e`: e converts to Int; `return e`: to the function's result; `case .a, .b:` of a
 * switch: each to the subject's type. Each such place is one conversion constraint from the
 * value's type to the type expected, made once while the constraints are generated (places, from
 * solve.c). A `converts` rule of the place says the diagnostic when it fails (report.c).
 *
 * An `expects` rule names:
 *
 *   - the node kind (`with` / `without` a kid of a kind; `in`: right under a node of a kind);
 *   - the value: the node's field `where`, or every kid (`kids`; with `alone`, its one kid);
 *   - the node the type is read at: the node itself, or the nearest around it of the `around`
 *     kinds (expects_owner, expects_nearest: types/expected.c);
 *   - the type there: its field `from`, a type node or, with `expr`, an expression's type; at a
 *     closure, the closure's result.
 *
 * With `match` (`match '~='`), a value that is an operator applied, or a tuple of such, is matched
 * by that operator instead of converted (`case 65...90:`); with `casts`, a pattern that tests the
 * value's type (`case let i as Int`, `case is String`) is kept as a test (Solver.tests, then
 * MsfSemaResult.tests). The values of a place whose type its declaration hides (`-> some P`) are
 * kept too (Solver.opaque_values), for MsfSemaResult.opaques and the rule's `differs` diagnostic.
 *
 * A `converts K <place> … as "T"` rule (`if c`: a Bool) says the type its values expect, whatever
 * the place says (as_places); expected_by_rule tells visit.c, chains.c and report.c which values
 * those are.
 *
 * The rules with `operands`, `outer` or `elementwise` are visit.c's. The closures given where a
 * function type is expected are noted by choose.c (note_closure_place); the builders' bodies are
 * builders.c's.
 */

#include "internal.h"


/*
 * The layout of Solver.tests: per pattern that tests the value without `~=` (note_pattern_test),
 * four words, turned into MsfSemaResult.tests by keep_tests.
 */
enum {
    TEST_HOW,     /* MSF_SEMA_TEST_CAST or MSF_SEMA_TEST_IS */
    TEST_NODE,    /* the pattern's node */
    TEST_SUBJECT, /* the type of the value it tests (the type expected there) */
    TEST_TYPE,    /* the type it casts to or tests; NONE not known */
    TEST_WORDS    /* the stride */
};


/*
 * The layout of Solver.opaque_values: per value that goes where its declaration's type is one it
 * hides (note_opaque_value), three words. solve.c keep_opaques and report.c report_opaque_differs
 * read them with the same layout, written out there.
 */
enum {
    OPAQUE_TYPE_NODE, /* the type node that hides the type (`some P` of `-> some P`) */
    OPAQUE_VALUE,     /* the value's node */
    OPAQUE_DIFFERS,   /* the rule's `differs` diagnostic: an int32_t kept as uint32_t, -1 none */
    OPAQUE_WORDS      /* the stride */
};





static bool converts_here(Bind *bind, const MsfSemaConverts *rule, uint32_t id);


/*
 * Whether a `converts` rule names only a field (`converts Return value …`): none of the words that
 * make it about other values (kids, the last kid, a lone kid, operands, a forced value, an
 * ambiguous call, mixed values, a `with` kid). The list is kept by hand: a word added to the
 * format that makes a rule about other values belongs here too.
 */
static bool converts_field_only(const MsfSemaConverts *rule) {
    return !rule->kids && !rule->last && !rule->alone;
}


/*
 * The `converts` rule that says the diagnostic of a value in the field `field` of the node `id`:
 * of the field-only rules that speak of the node (converts_here), one that says where the node is
 * (`in Closure`) before one that does not (`Return value`), whatever their order. -1: none.
 */
static int32_t converts_rule(Bind *bind, uint32_t id, uint16_t field) {
    int32_t kind = node(bind, id)->kind;
    for (int says_where = 1; says_where >= 0; says_where--) {
        for (int32_t k = msf_sema_chain_first(&bind->rules->by_place_converts, kind); k >= 0;
             k = bind->rules->by_place_converts.next[k]) {
            const MsfSemaConverts *rule = &bind->rules->converts[k];

            if (converts_field_only(rule) && rule->field == field &&
                (rule->in.n != 0) == (says_where == 1) && converts_here(bind, rule, id)) {
                return k;
            }
        }
    }

    return -1;
}


/*
 * Whether the `expects` rule speaks of the node `id`: its kind, a kid of kind `with` and none of
 * kind `without`, right under a node of the `in` kinds; and not a rule of visit.c's (`operands`,
 * `outer`, `elementwise`).
 */
static bool expects_here(Bind *bind, const MsfSemaExpects *rule, uint32_t id) {
    const MsfParserNode *here = node(bind, id);

    return rule->node == here->kind && !rule->operands && !rule->outer && !rule->elementwise &&
           (rule->with < 0 || has_kid_of_kind(bind, here, rule->with)) &&
           (rule->without < 0 || !has_kid_of_kind(bind, here, rule->without)) &&
           expects_in_matches(bind, rule, id);
}


/*
 * The value a rule without `kids` is about: the node's field `where`, through the `through` nodes
 * around it (`= x`: x). UINT32_MAX: the node has no such field.
 */
static uint32_t expected_value(Bind *bind, const MsfSemaExpects *rule, const MsfParserNode *here) {
    uint32_t value = kid_in(bind, here, rule->where);

    if (value == UINT32_MAX) {
        return value;
    }

    for (uint32_t inner = through_kid(bind, value);
         inner != UINT32_MAX && !through_optional(bind, value);
         inner = through_kid(bind, value)) {
        value = inner;
    }

    return value;
}


/*
 * A closure's function type (Solver.closure_t, kept + 1), the closure visited first when it is not
 * yet. NONE: it has none.
 */
static uint32_t closure_function(Solver *solver, uint32_t closure) {
    OptIndex closure_fn = node_opt_get(&solver->closure_t, closure);
    if (!opt_has(closure_fn)) {
        visit(solver, closure, 0);
        closure_fn = node_opt_get(&solver->closure_t, closure);
    }

    return opt_has(closure_fn)
               ? follow_bindings(solver, opt_get(closure_fn))
               : NONE;
}


/* The type of the declaration that the type node types (`let s: Set = …`: s's); NONE: none. */
static uint32_t declared_by_type_node(Solver *solver, uint32_t type_node) {
    const MsfSemaResult *out = solver->bind->out;

    for (uint32_t d = 0; d < out->ndecls; d++) {
        if (out->decls[d].typed_node == type_node) {
            return decl_type(solver, d, 0);
        }
    }

    return NONE;
}


/*
 * The type expected at the rule's place, read at `owner_node` (expects_owner). At a closure, the
 * closure's result (`return x` in a closure: a function type's last argument). Else at the node's
 * field `from`: with `expr`, that expression's type (visited); else the type the type node names,
 * or, when it names a generic type without its arguments (`let s: Set = [1, 2]`), the type of the
 * declaration it types, whose arguments the value tells.
 *
 * Not known comes in two kinds. NONE: no constraint is made. The error type, when the type node
 * names a composition (`-> any G & H`): there is no one type here, and the constraint to the
 * error keeps the values from being joined into one another's type.
 */
/* Whether `param_node` is a parameter whose signature rule marks it passed by name (`@autoclosure`). */
static bool is_byname_param(Bind *bind, uint32_t param_node) {
    int32_t kind = node(bind, param_node)->kind;

    for (int32_t s = msf_sema_chain_first(&bind->rules->by_signature_param, kind); s >= 0;
         s = bind->rules->by_signature_param.next[s]) {
        const MsfSemaSignature *sig = &bind->rules->signatures[s];
        MsfSemaFactId byname = sig->facts[MSF_SEMA_SIG_BYNAME];

        if (byname >= 0 &&
            msf_sema_facts_has(
                facts_of_node(bind, param_node, msf_sema_fact((unsigned)byname)),
                (unsigned)byname
            )) {
            return true;
        }
    }

    return false;
}


static uint32_t expected_type(Solver *solver, const MsfSemaExpects *rule, uint32_t owner_node) {
    Bind *bind = solver->bind;

    if (is_closure_kind(bind, node(bind, owner_node)->kind)) {
        uint32_t function = closure_function(solver, owner_node);

        if (function == NONE || solver->types[function].kind != TYPE_FUNCTION) {
            return NONE;
        }
        if (bind->rules->typedthrow.diag >= 0 && rule->from == bind->rules->typedthrow.field) {
            uint32_t thrown = opt_or(solver->types[function].as.fn.thrown, NONE);
            if (thrown != NONE) {
                return thrown;
            }
            if (rule->nfallback) {
                uint32_t fb = expects_fallback_name(bind, rule);
                return fb != MSF_SEMA_NO_NAME
                           ? instantiate_written(
                                 solver, upgrade_protocol_value(bind, ty_nominal(fb)), owner_node
                             )
                           : NONE;
            }
            return NONE;
        }
        return type_arg(solver, function, solver->types[function].nargs - 1);
    }

    uint32_t from = kid_in(bind, node(bind, owner_node), rule->from);

    if (from == UINT32_MAX) {
        if (rule->nfallback) {
            uint32_t fb = expects_fallback_name(bind, rule);
            return fb != MSF_SEMA_NO_NAME
                       ? instantiate_written(
                             solver, upgrade_protocol_value(bind, ty_nominal(fb)), owner_node
                         )
                       : NONE;
        }
        return NONE;
    }

    if (rule->expr) {
        return visit(solver, from, 0);
    }

    MsfSemaTy type = type_node_ty(bind, solver->chains, from, 0);

    if (type.kind == MSF_SEMA_TY_NONE && names_composition(bind, from, 0)) {
        return solver->error_type;
    }

    if (type.kind == MSF_SEMA_TY_NONE) {
        return NONE;
    }

    /* At an opaque declaration's own defining site (`func f() -> some P { return x }`,
       `let v: some P = x`), the body's value converts to the constraint inside `some P`. */
    if (msf_sema_ty_is_opaque(type)) {
        type = msf_sema_ty_inner(bind->out->tyargs, type);
    }

    uint32_t expected = instantiate_written(solver, type, from);

    if (bare_generic_type(solver, expected)) {
        uint32_t declared = declared_by_type_node(solver, from);

        if (declared != NONE) {
            return declared;
        }
    }

    if (expected != NONE && solver->types[expected].kind == TYPE_FUNCTION &&
        solver->types[expected].nargs == 1 && is_byname_param(bind, owner_node)) {
        return type_arg(solver, expected, 0);
    }

    return expected;
}


/*
 * A value matched by the rule's operator instead of converted (`case 65...90:` of `match '~='`):
 * a constraint that the operator is applied to the value and to the type expected, so that the
 * operator's candidates tell the value's type (`~=(ClosedRange<Bound>, Bound)`). Its result is a
 * new variable.
 */
static void
match_with_operator(Solver *solver, const MsfSemaExpects *rule, uint32_t value, uint32_t want) {
    Bind *bind = solver->bind;
    ConstraintArg args[2] = { { visit(solver, value, 0), MSF_SEMA_NO_NAME, false, value, false },
                              { want, MSF_SEMA_NO_NAME, false, NONE, false } };
    uint32_t name = expects_match_name(bind, rule);

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_OPERATOR,
                              .node = value,
                              .as.op = { .result = new_variable(solver),
                                         .name = name,
                                         .args = store_arguments(solver, args, 2),
                                         .nargs = 2 } }
    );
}


/*
 * Whether the node is an operator applied: of an `apply` rule's kind (`65...90`, `...5`), or a
 * chain whose last step is an `operator` step (`0x80...`).
 */
static bool operator_applied(Bind *bind, uint32_t id) {
    const MsfParserNode *here = node(bind, id);

    if (node_has_kind_flag(bind, here->kind, MSF_SEMA_NK_APPLY)) {
        return true;
    }

    if (here->kind == MSF_PARSER_LEAF || !here->nkids ||
        !node_has_kind_flag(bind, here->kind, MSF_SEMA_NK_CHAIN)) {
        return false;
    }

    const MsfSemaStep *step = step_rule(bind, node(bind, kid(bind, here, here->nkids - 1))->kind);

    return step && step->how == MSF_SEMA_STEP_OPERATOR;
}


/*
 * The type node the rule reads the type expected at, when it is one its declaration hides (`->
 * some P`: MsfSemaTy.opaque); not an expression's type, not a closure's result. UINT32_MAX: not
 * such a type node.
 */
static uint32_t opaque_type_node(Solver *solver, const MsfSemaExpects *rule, uint32_t owner_node) {
    Bind *bind = solver->bind;

    if (rule->expr || is_closure_kind(bind, node(bind, owner_node)->kind)) {
        return UINT32_MAX;
    }

    uint32_t from = kid_in(bind, node(bind, owner_node), rule->from);

    if (from == UINT32_MAX) {
        return UINT32_MAX;
    }

    /* The type is read for its kind only: the arguments it adds to the result are taken back. */
    size_t args = bind->out->ntyargs;
    MsfSemaTy ty = type_node_ty(bind, solver->chains, from, 0);
    MsfSemaTy inner = msf_sema_ty_peel_optionals(bind->out->tyargs, ty, NULL, NULL);
    bool opaque = msf_sema_ty_is_opaque(inner);
    bind->out->ntyargs = args;

    return opaque ? from : UINT32_MAX;
}


/*
 * Keeps a value that goes to an opaque place (Solver.opaque_values, OPAQUE_…): its type is the
 * declaration's (keep_opaques), and values of different types are the rule's `differs`
 * (report_opaque_differs). An entry is kept whole or not at all: when memory runs out, the table
 * is cut back to where it was and the solver fails.
 */
static void
note_opaque_value(Solver *solver, const MsfSemaExpects *rule, uint32_t type_node, uint32_t value) {
    uint32_t entry[OPAQUE_WORDS] = {
        [OPAQUE_TYPE_NODE] = type_node,
        [OPAQUE_VALUE] = value,
        [OPAQUE_DIFFERS] = (uint32_t)(int32_t)rule->differs,
    };
    size_t before = solver->nopaque_values;

    for (int word = 0; word < OPAQUE_WORDS; word++) {
        PUSH(
            solver, solver->opaque_values, solver->nopaque_values, solver->opaque_values_cap,
            entry[word]
        );
    }

    if (solver->nopaque_values != before + OPAQUE_WORDS) {
        solver->nopaque_values = before;
        solver->out_of_memory = true;
    }
}


/* The type a type node names, as the solver's, its parameters rigid; NONE: not known. */
static uint32_t type_node_type(Solver *solver, uint32_t type_node) {
    MsfSemaTy type = type_node_ty(solver->bind, solver->chains, type_node, 0);

    if (type.kind == MSF_SEMA_TY_NONE) {
        return NONE;
    }

    return instantiate_written(solver, type, type_node);
}


/*
 * A pattern that tests the value without `~=` (the rule's `casts`), kept in Solver.tests (TEST_…):
 * an apply with a kid of the cast kind is a checked cast (`let i as Int`: the pattern is visited,
 * of the cast's type), a node of the test kind a test of the type (`is String`: the type its last
 * kid that is no word). The value tested is of `want`. False: not such a pattern, nothing done.
 */
static bool
note_pattern_test(Solver *solver, const MsfSemaExpects *rule, uint32_t pattern_id, uint32_t want) {
    Bind *bind = solver->bind;
    const MsfParserNode *pattern = node(bind, pattern_id);

    if (rule->cast < 0 || pattern->kind == MSF_PARSER_LEAF) {
        return false;
    }

    uint32_t how = UINT32_MAX, type_node = UINT32_MAX;

    if (pattern->kind == rule->test) {
        how = MSF_SEMA_TEST_IS;

        for (uint32_t i = 0; i < pattern->nkids; i++) {
            if (!word_leaf(bind, kid(bind, pattern, i))) {
                type_node = kid(bind, pattern, i);
            }
        }
    } else if (node_has_kind_flag(bind, pattern->kind, MSF_SEMA_NK_APPLY)) {
        for (uint32_t i = 0; i < pattern->nkids; i++) {
            if (node(bind, kid(bind, pattern, i))->kind == rule->cast) {
                how = MSF_SEMA_TEST_CAST;
                type_node = kid(bind, pattern, i); /* (the cast's type rule names it) */
            }
        }
    }

    if (how == UINT32_MAX) {
        return false;
    }

    if (how == MSF_SEMA_TEST_CAST) {
        visit(solver, pattern_id, 0);
    }

    uint32_t type = type_node == UINT32_MAX ? NONE : type_node_type(solver, type_node);
    uint32_t entry[TEST_WORDS] = {
        [TEST_HOW] = how,
        [TEST_NODE] = pattern_id,
        [TEST_SUBJECT] = want,
        [TEST_TYPE] = type,
    };

    MAKE_ROOM_FOR(solver, solver->tests, solver->ntests, solver->tests_cap, TEST_WORDS);
    if (solver->ntests + TEST_WORDS <= solver->tests_cap) {
        memcpy(solver->tests + solver->ntests, entry, sizeof entry);
        solver->ntests += TEST_WORDS;
    }

    return true;
}


/*
 * A tuple pattern of a `match` rule (`case (0...5, "x")`) where a tuple of as many elements is
 * expected: each element meets the expected tuple's, an operator applied or a literal matched by
 * the operator (match_with_operator), any other converted. False: not a tuple of two or more, or
 * the type expected not a tuple of as many; nothing done.
 */
static bool
match_tuple_pattern(Solver *solver, const MsfSemaExpects *rule, uint32_t tuple_id, uint32_t want) {
    Bind *bind = solver->bind;
    const MsfParserNode *tuple = node(bind, tuple_id);
    const MsfSemaTupleOf *shape = tuple->kind == MSF_PARSER_LEAF ? NULL : tuple_rule(bind, tuple->kind);
    uint32_t expected = follow_bindings(solver, want);

    if (!shape || solver->types[expected].kind != TYPE_TUPLE) {
        return false;
    }

    U32Buf values = { 0 }, labels = { 0 };
    uint32_t count = tuple_elements(bind, tuple, shape, &values, &labels);

    if (count < 2 || count != solver->types[expected].nargs) {
        u32_buf_free(&values);
        u32_buf_free(&labels);
        return false;
    }

    const uint32_t *val_items = u32_buf_cdata(&values);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t element = val_items[i], part = type_arg(solver, expected, i);

        if (operator_applied(bind, element) || literal_of(bind, element) >= 0) {
            match_with_operator(solver, rule, element, part);
        } else {
            add_constraint(
                solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                      .node = element,
                                      .as.convert = { .have = visit(solver, element, 0),
                                                      .want = part,
                                                      .rule = -1 } }
            );
        }
    }
    u32_buf_free(&values);
    u32_buf_free(&labels);

    return true;
}


/*
 * A value of a `match` rule that is a pattern of its own: a test of its type (note_pattern_test)
 * or a tuple matched element by element (match_tuple_pattern). False: neither (or the rule has no
 * `match`), nothing done.
 */
static bool match_pattern(Solver *solver, const MsfSemaExpects *rule, uint32_t value, uint32_t want) {
    return rule->nmatch && (note_pattern_test(solver, rule, value, want) ||
                            match_tuple_pattern(solver, rule, value, want));
}


/*
 * The values of a `kids` rule (`case .a, .b:`): each kid that is no word, or with `alone` the one
 * kid when it is an expression (a body that is one expression). Each is a pattern of its own
 * (match_pattern), an operator applied matched (with `match`), or else converted to `want`. When
 * the place is opaque (`opaque`: its type node; UINT32_MAX not), each value not a pattern is kept
 * for it.
 */
static void expect_kids(
    Solver *solver,
    const MsfSemaExpects *rule,
    const MsfParserNode *here,
    uint32_t want,
    uint32_t opaque
) {
    Bind *bind = solver->bind;
    bool alone = rule->alone;
    uint32_t one = alone ? only_kid(bind, here) : UINT32_MAX;

    if (alone && (one == UINT32_MAX || !expression_node(solver, one) ||
                  (outer_branch_node(solver, one, 0) && is_void_type(solver, want)))) {
        return;
    }

    for (uint32_t i = 0; i < here->nkids; i++) {
        uint32_t value = kid(bind, here, i);

        if (word_leaf(bind, value) || (alone && value != one)) {
            continue;
        }

        if (match_pattern(solver, rule, value, want)) {
            continue;
        }

        if (rule->nmatch && operator_applied(bind, value)) {
            match_with_operator(solver, rule, value, want);
        } else {
            if (alone && !is_void_type(solver, want)) {
                bind->marks[value] |= VALUE_USED;
            }
            add_constraint(
                solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                      .node = value,
                                      .as.convert = { .have = visit(solver, value, 0),
                                                      .want = want,
                                                      .rule = -1 } }
            );
        }

        if (opaque != UINT32_MAX) {
            note_opaque_value(solver, rule, opaque, value);
        }
    }
}


/*
 * The value of a rule without `kids` (the field `where` of the node `id`): a pattern of its own
 * (match_pattern: `if case let p as Greeter = a`), an operator applied matched (with `match`), or
 * else converted to `want`, its diagnostic the place's `converts` rule (converts_rule); a closure
 * converted so is noted for the checks of a closure given where a function type is
 * (note_closure_place: `let f: @Sendable () -> Void = { … }`). When the place is opaque (`opaque`:
 * its type node; UINT32_MAX not), the value is kept for it, a pattern too.
 */
static void expect_value(
    Solver *solver,
    const MsfSemaExpects *rule,
    uint32_t id,
    uint32_t value,
    uint32_t want,
    uint32_t opaque
) {
    Bind *bind = solver->bind;
    bool pattern = match_pattern(solver, rule, value, want);

    if (!pattern && rule->nmatch && operator_applied(bind, value)) {
        match_with_operator(solver, rule, value, want);
    } else if (!pattern) {
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                  .node = value,
                                  .as.convert = { .have = visit(solver, value, 0),
                                                  .want = want,
                                                  .rule = converts_rule(bind, id, rule->where) } }
        );
        note_closure_place(solver, value, want, NULL);
    }

    if (opaque != UINT32_MAX) {
        note_opaque_value(solver, rule, opaque, value);
    }
}


/*
 * The place an `expects` rule names at the node `id` (the rule speaks of it): its value or its
 * kids, and the type expected, read where the rule says. Nothing when the node has no such value,
 * when the type is not known (NONE), or when the kids are a body a result builder makes
 * (`@ListBuilder func`: its calls make the result, builders.c). The opaque place is looked for only when
 * something keeps it (MSF_SEMA_DECISIONS, or the rule's `differs`).
 */
/* Does `id` itself have a `match` expects rule (e.g., CatchItem inside Catch)? */
static bool has_own_match_rule(Bind *bind, uint32_t id) {
    const MsfParserNode *child = node(bind, id);
    if (child->kind == MSF_PARSER_LEAF) {
        return false;
    }
    for (int32_t r = msf_sema_chain_first(&bind->rules->by_expects, child->kind); r >= 0;
         r = bind->rules->by_expects.next[r]) {
        if (bind->rules->expects[r].nmatch) {
            return true;
        }
    }
    return false;
}


static void expect_place(Solver *solver, const MsfSemaExpects *rule, uint32_t id) {
    Bind *bind = solver->bind;
    const MsfParserNode *here = node(bind, id);

    if (!rule->kids && expected_value(bind, rule, here) == UINT32_MAX) {
        return;
    }

    uint32_t owner_node = expects_owner(bind, rule, id);

    uint32_t want = NONE;
    if (bind->rules->typedthrow.diag >= 0 && rule->from == bind->rules->typedthrow.field &&
        (owner_node == UINT32_MAX ||
         !node_has_kind_flag(bind, node(bind, owner_node)->kind, MSF_SEMA_NK_TYPEDTHROW_EXCEPT))) {
        uint32_t at[MSF_SEMA_MAX_FLAGS];
        if (msf_sema_flags_some(flags_at(bind, id, bind->rules->typedthrow.under, at),
                                bind->rules->typedthrow.under)) {
            if (!rule->nfallback) {
                return;
            }
            uint32_t fb = expects_fallback_name(bind, rule);
            if (fb == MSF_SEMA_NO_NAME) {
                return;
            }
            want = instantiate_written(solver, upgrade_protocol_value(bind, ty_nominal(fb)), id);
        }
    }

    if (rule->kids && owner_node != UINT32_MAX && builder_type(bind, owner_node) != MSF_SEMA_NO_NAME) {
        return;
    }

    if (want == NONE) {
        want = owner_node == UINT32_MAX ? NONE : expected_type(solver, rule, owner_node);
    }

    if (want == NONE) {
        return;
    }

    uint32_t opaque =
        bind->decisions || rule->differs >= 0 ? opaque_type_node(solver, rule, owner_node) : UINT32_MAX;

    if (rule->kids) {
        expect_kids(solver, rule, here, want, opaque);
    } else {
        for (uint32_t i = 0; i < here->nkids; i++) {
            uint32_t value = kid(bind, here, i);
            if (node(bind, value)->field != rule->where) {
                continue;
            }
            if (rule->nmatch && has_own_match_rule(bind, value)) {
                continue;
            }
            for (uint32_t inner = through_kid(bind, value);
                 inner != UINT32_MAX && !through_optional(bind, value);
                 inner = through_kid(bind, value)) {
                value = inner;
            }
            expect_value(solver, rule, id, value, want, opaque);
        }
    }
}


/* ============================================================
 * PLACES A RULE NAMES THE TYPE OF (`converts K … as "T"`)
 * ============================================================ */

/*
 * Whether the `converts` rule speaks of the node `id`: its kind, a kid of kind `with`, right under
 * a node of the `in` kinds.
 */
static bool converts_here(Bind *bind, const MsfSemaConverts *rule, uint32_t id) {
    const MsfParserNode *here = node(bind, id);
    uint32_t parent = bind->parent[id];

    return rule->node == here->kind && (rule->with < 0 || has_kid_of_kind(bind, here, rule->with)) &&
           (!rule->in.n || (parent != UINT32_MAX && selects(bind, rule->in, node(bind, parent)->kind)));
}


/*
 * The values a `converts` rule names in the node `id`, into values[] (at most `room`; the rest left
 * out): its kids that are expressions (`kids`), then its first or last kid that is no word
 * (`first`, `last`), or else its field. How many.
 */
static uint32_t
rule_values(Solver *solver, uint32_t id, const MsfSemaConverts *rule, U32Buf *values) {
    Bind *bind = solver->bind;
    const MsfParserNode *here = node(bind, id);
    uint32_t first = UINT32_MAX, last = UINT32_MAX;

    values->count = 0;
    for (uint32_t i = 0; i < here->nkids; i++) {
        uint32_t k = kid(bind, here, i);

        if (word_leaf(bind, k)) {
            continue;
        }

        if (first == UINT32_MAX) {
            first = k;
        }

        last = k;

        if (rule->kids && expression_node(solver, k)) {
            u32_buf_push(values, k, &solver->out_of_memory);
        }
    }

    uint32_t one = rule->first                  ? first
                   : rule->last                 ? last
                   : !rule->kids && rule->field ? kid_in(bind, here, rule->field)
                                                : UINT32_MAX;

    if (one != UINT32_MAX) {
        u32_buf_push(values, one, &solver->out_of_memory);
    }

    return values->count;
}


/*
 * Whether a `converts … as "T"` rule says what the kid `kid_id` of the node `id` expects (`c` of
 * `c ? a : b`): then as_places made its constraint, and the place's own rules leave it alone.
 */
bool expected_by_rule(Solver *solver, uint32_t id, uint32_t kid_id) {
    Bind *bind = solver->bind;
    int32_t kind = node(bind, id)->kind;
    U32Buf values = { 0 };
    bool found = false;

    for (int32_t k = msf_sema_chain_first(&bind->rules->by_as_converts, kind); !found && k >= 0;
         k = bind->rules->by_as_converts.next[k]) {
        const MsfSemaConverts *rule = &bind->rules->converts[k];

        if (!converts_here(bind, rule, id)) {
            continue;
        }

        uint32_t count = rule_values(solver, id, rule, &values);
        const uint32_t *items = u32_buf_cdata(&values);
        for (uint32_t i = 0; i < count; i++) {
            if (items[i] == kid_id) {
                found = true;
                break;
            }
        }
    }

    u32_buf_free(&values);
    return found;
}


/* Visits any enclosing closures of `id` from outermost to innermost so `closure_t` is set before
   a place inside the closure (`if $0`, `let y: Int = $0`) visits numbered parameters. */
static void ensure_enclosing_closures(Solver *solver, uint32_t id) {
    Bind *bind = solver->bind;
    if (bind->rules->closures.n == 0 || id == UINT32_MAX) {
        return;
    }
    for (uint32_t up = bind->parent[id]; up != UINT32_MAX; up = bind->parent[up]) {
        if (is_closure_kind(bind, node(bind, up)->kind)) {
            ensure_enclosing_closures(solver, up);
            if (!opt_has(node_opt_get(&solver->closure_t, up))) {
                visit(solver, up, 0);
            }
            return;
        }
    }
}


/*
 * `if c`, `case … where c`, `c ? a : b` (`converts … as "Bool"`): each value a rule names converts
 * to the type it names, whatever else the place says; a failure is the rule's diagnostic
 * (as.convert.rule: the rule).
 */
static void as_places(Solver *solver) {
    Bind *bind = solver->bind;

    for (uint32_t idx = 0; idx < bind->rules->nas_converts_rules; idx++) {
        uint32_t k = (uint32_t)bind->rules->as_converts_rules[idx];
        const MsfSemaConverts *rule = &bind->rules->converts[k];
        uint32_t name = converts_as_name(bind, rule);

        U32Buf values = { 0 };
        for (uint32_t id = 0; name != MSF_SEMA_NO_NAME && id < bind->tree->nnodes; id++) {
            if (node_is_dropped(bind, id) || node(bind, id)->kind == MSF_PARSER_LEAF ||
                !converts_here(bind, rule, id)) {
                continue;
            }

            ensure_enclosing_closures(solver, id);
            uint32_t count = rule_values(solver, id, rule, &values);
            const uint32_t *items = u32_buf_cdata(&values);

            for (uint32_t i = 0; i < count; i++) {
                add_constraint(
                    solver,
                    (Constraint){ .kind = CONSTRAINT_CONVERT,
                                  .node = items[i],
                                  .as.convert = { .have = visit(solver, items[i], 0),
                                                  .want = make_type(solver, TYPE_NOMINAL, name, NULL, 0),
                                                  .rule = (int32_t)k } }
                );
            }
        }
        u32_buf_free(&values);
    }
}


/* ============================================================
 * THE PLACES OF THE FILE
 * ============================================================ */

/*
 * Raw-value expressions of a raw-typed declaration (`rawtype EnumElement params value raw`): each
 * element's raw-value kid expects the nearest enclosing raw-kind type declaration's first
 * inherited non-protocol type (`enum E: UInt8 { case a = 1 }` -> `1: UInt8`).
 */
static void raw_value_places(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaRawType *rawtype = &bind->rules->rawtype;

    if (rawtype->element < 0 || rawtype->value_field == UINT16_MAX ||
        !bind->rules->requirements.raw.n) {
        return;
    }

    const MsfSemaResult *out = bind->out;

    for (uint32_t id = 0; id < bind->tree->nnodes; id++) {
        const MsfParserNode *here = node(bind, id);

        if (node_is_dropped(bind, id) || here->kind != rawtype->element ||
            (bind->marks[id] & SKIPPED)) {
            continue;
        }

        uint32_t value = kid_in(bind, here, rawtype->value_field);

        if (value == UINT32_MAX) {
            continue;
        }

        uint32_t raw_node = UINT32_MAX;

        for (uint32_t up = bind->parent[id]; up != UINT32_MAX; up = bind->parent[up]) {
            if (msf_sema_chain_first(&bind->rules->by_members, node(bind, up)->kind) < 0) {
                continue;
            }
            for (size_t t = 0; t < out->ntypes; t++) {
                if (bind->type_kept.v[t].node != up) {
                    continue;
                }
                const MsfSemaType *type = &out->types[t];
                if (!type->extends && type->ninherits > 0 && type->kind != MSF_SEMA_NO_NAME &&
                    spelled_in(bind, bind->rules->requirements.raw, type->kind) &&
                    !type_is_protocol(bind, out->inherits[type->inherits])) {
                    raw_node = bind->inherit_node.v[type->inherits];
                }
                break;
            }
            break;
        }

        uint32_t want = raw_node == UINT32_MAX ? NONE : type_node_type(solver, raw_node);
        uint32_t have = visit(solver, value, 0);

        if (want != NONE) {
            add_constraint(
                solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                                      .node = value,
                                      .as.convert = { .have = have, .want = want, .rule = -1 } }
            );
        }
    }
}


/*
 * Visits the expression field of every `needs` rule (`needs For sequence "Sequence"`): ensures
 * sequences are typed even when the loop binds no name (`for _ in xs {}`).
 */
static void needs_places(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaTables *rules = bind->rules;

    if (!rules->nneeds) {
        return;
    }

    for (uint32_t id = 0; id < bind->tree->nnodes; id++) {
        const MsfParserNode *here = node(bind, id);

        if (node_is_dropped(bind, id) || here->kind == MSF_PARSER_LEAF ||
            (bind->marks[id] & SKIPPED)) {
            continue;
        }

        for (int32_t k = msf_sema_chain_first(&rules->by_needs, here->kind); k >= 0;
             k = rules->by_needs.next[k]) {
            const MsfSemaNeeds *rule = &rules->needs[k];
            uint32_t value = kid_in(bind, here, rule->field);
            if (value == UINT32_MAX) {
                continue;
            }
            ensure_enclosing_closures(solver, id);
            visit(solver, value, 0);
            break;
        }
    }
}


/*
 * The constraints of every place of the file (generate, once): first the values the `converts …
 * as` rules give a type (as_places), then raw-type case values (raw_value_places), then `needs`
 * fields (needs_places), then, node by node, each `expects` rule that speaks of the node and is
 * the nearest of its kind there (expects_nearest).
 */
void places(Solver *solver) {
    Bind *bind = solver->bind;

    as_places(solver);
    raw_value_places(solver);
    needs_places(solver);

    for (uint32_t id = 0; id < bind->tree->nnodes; id++) {
        int32_t kind = node(bind, id)->kind;
        if (node_is_dropped(bind, id) || kind == MSF_PARSER_LEAF) {
            continue;
        }

        for (int32_t r = msf_sema_chain_first(&bind->rules->by_expects, kind); r >= 0;
             r = bind->rules->by_expects.next[r]) {
            const MsfSemaExpects *rule = &bind->rules->expects[r];

            if (expects_here(bind, rule, id) && expects_nearest(bind, rule, id)) {
                ensure_enclosing_closures(solver, id);
                expect_place(solver, rule, id);
            }
        }
    }
}


/* ============================================================
 * THE PATTERNS KEPT (MSF_SEMA_DECISIONS)
 * ============================================================ */

/*
 * MSF_SEMA_DECISIONS: each pattern test of Solver.tests as MsfSemaResult.tests, once all is solved
 * (a type not known: none). False when memory ran out.
 */
bool keep_tests(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;

    if (!bind->decisions) {
        return true;
    }

    for (size_t i = 0; i + TEST_WORDS <= solver->ntests; i += TEST_WORDS) {
        const uint32_t *entry = &solver->tests[i];
        MsfSemaPatternTest test = { .node = entry[TEST_NODE], .how = (uint8_t)entry[TEST_HOW] };
        uint32_t subject = entry[TEST_SUBJECT], type = entry[TEST_TYPE];

        if (subject == NONE || !export_type(solver, subject, &test.subject, 0)) {
            test.subject = ty_none();
        }

        if (type == NONE || !export_type(solver, type, &test.type, 0)) {
            test.type = ty_none();
        }

        PUSH(out, out->tests, out->ntests, out->tests_cap, test);
    }

    return !out->out_of_memory;
}
