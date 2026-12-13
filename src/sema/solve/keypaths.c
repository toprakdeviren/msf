/*
 * keypaths.c
 *
 * Key-path expression typing (`\S.a.b`, `\.a`, dynamic-member single-step
 * paths), rule key-path type/capability queries, and key-path-to-function
 * conversion (`xs.map(\.x)`).
 *
 * Constraint stepping and diagnostics once members and root are chosen live
 * in keypath_step.c.
 */

#include "keypath_internal.h"


/* Inline fast-path capacity for parsed key-path parts before spilling to heap. */
enum { KEYPATH_PARTS_INLINE = 16 };

typedef enum {
    PART_MEMBER,    /* named member (`.a`) */
    PART_ELEMENT,   /* positional tuple element (`.0`) */
    PART_ITSELF,    /* identity step (`.self`) */
    PART_UNWRAP,    /* force unwrap (`!`) */
    PART_CHAIN,     /* optional chain (`?`) */
    PART_SUBSCRIPT  /* subscript (`[i]`) */
} PartKind;

typedef struct {
    uint32_t leaf;  /* leaf or step AST node (`!`, `?`, `[i]`) */
    uint32_t name;  /* PART_MEMBER: member name; else MSF_SEMA_NO_NAME */
    uint32_t index; /* PART_ELEMENT: tuple element index */
    uint32_t at;    /* child index inside the key-path AST node */
    PartKind how;
} Part;

DEFINE_INLINE_BUF(PartBuf, part_buf, Part, PART_BUF_INLINE, KEYPATH_PARTS_INLINE)


/* ============================================================================
 * KEY-PATH AST PARSING AND CONSTRAINT GENERATION
 * ============================================================================ */

/*
 * Does the path write its root (`\S.x`)? True when its first child starts at
 * the token immediately following the leading backslash.
 */
static bool root_written(const Bind *bind, const MsfParserNode *path) {
    return path->nkids && node(bind, kid(bind, path, 0))->first == path->first + 1;
}

bool keypath_rooted(const Bind *bind, uint32_t node_id) {
    return (int32_t)node(bind, node_id)->kind == bind->rules->keypath.node &&
           root_written(bind, node(bind, node_id));
}

/* The root type a rooted path starts from (`S` of `\S.x`, `[Int]`); NONE if unknown. */
static uint32_t root_type(Solver *solver, uint32_t root_id) {
    uint32_t meta = node(solver->bind, root_id)->kind == MSF_PARSER_LEAF
                        ? named_type(solver, root_id)
                        : type_value_type(solver, root_id);

    if (meta == NONE || solver->types[meta].kind != TYPE_METATYPE) {
        return NONE;
    }

    meta = bare_generic(solver, meta);
    return type_arg(solver, meta, 0);
}

/*
 * Returns the chain member step rule (`step Member`) when `node_id` is a key
 * path, so key-path member lookups follow the same member step rules as chains.
 */
const MsfSemaStep *keypath_member_rule(const Bind *bind, uint32_t node_id) {
    if (bind->rules->keypath.node < 0 ||
        (int32_t)node(bind, node_id)->kind != bind->rules->keypath.node) {
        return NULL;
    }

    int32_t idx = bind->rules->member_step_rule;
    return idx >= 0 ? &bind->rules->steps[idx] : NULL;
}

/* True when `leaf` spells the identity member step (`step Member ... itself`: `.self`). */
bool keypath_itself_leaf(Bind *bind, uint32_t leaf) {
    return spelled_as(bind, &bind->tokens[node(bind, leaf)->first], bind->rules->all_step_itself);
}

/* The step rule of a non-leaf part (`!`, `?`, `[i]`), or NULL for leaves. */
const MsfSemaStep *keypath_part_step_rule(Bind *bind, uint32_t part) {
    return node(bind, part)->kind == MSF_PARSER_LEAF ? NULL : step_rule(bind, node(bind, part)->kind);
}

static bool part_of(Bind *bind, uint32_t kid_id, uint32_t at, Part *part) {
    *part = (Part){ .leaf = kid_id, .name = MSF_SEMA_NO_NAME, .at = at };

    if (node(bind, kid_id)->kind != MSF_PARSER_LEAF) {
        const MsfSemaStep *step = keypath_part_step_rule(bind, kid_id);

        if (!step) {
            return false;
        }

        part->how = step->how == MSF_SEMA_STEP_CHAIN    ? PART_CHAIN
                    : step->how == MSF_SEMA_STEP_UNWRAP ? PART_UNWRAP
                                                        : PART_SUBSCRIPT;
        return step->how == MSF_SEMA_STEP_CHAIN || step->how == MSF_SEMA_STEP_UNWRAP ||
               step->how == MSF_SEMA_STEP_SUBSCRIPT;
    }

    if (keypath_itself_leaf(bind, kid_id)) {
        part->how = PART_ITSELF;
    } else if (member_name_leaf(bind, kid_id, &part->name)) {
        part->how = PART_MEMBER;
    } else if (tuple_index_leaf(bind, kid_id, &part->index)) {
        part->how = PART_ELEMENT;
    } else {
        return false;
    }

    return true;
}

static uint32_t path_parts(Solver *solver, const MsfParserNode *path, uint32_t first, PartBuf *parts) {
    Bind *bind = solver->bind;
    for (uint32_t i = first; i < path->nkids; i++) {
        Part part;
        if (!part_of(bind, kid(bind, path, i), i, &part) ||
            !part_buf_push(parts, part, &solver->out_of_memory)) {
            parts->count = 0;
            return 0;
        }
    }

    return parts->count;
}

static uint32_t part_type(Solver *solver, uint32_t path_id, const Part *part, uint32_t on, int depth) {
    Bind *bind = solver->bind;
    uint32_t member = new_variable(solver);

    switch (part->how) {
    case PART_MEMBER:
    case PART_ELEMENT:
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                                  .node = part->leaf,
                                  .as.member = { .base = on,
                                                 .result = member,
                                                 .name = part->name,
                                                 .tuple_index =
                                                     part->how == PART_ELEMENT ? part->index : 0 } }
        );
        return member;
    case PART_UNWRAP:
    case PART_CHAIN:
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_UNWRAP,
                                  .node = part->leaf,
                                  .as.unwrap = { .wrapped = on, .result = member } }
        );
        return member;
    case PART_SUBSCRIPT:
        return subscript_step(
            solver, node(bind, path_id), part->at, keypath_part_step_rule(bind, part->leaf), on,
            depth
        );
    case PART_ITSELF:
        break;
    }

    return on;
}

/*
 * Folds leading nested-nominal parts into a concrete root (`\Outer.Inner.v` ->
 * root `Outer.Inner`, remaining parts `.v`).
 */
static uint32_t root_through_nested(Solver *solver, uint32_t root, uint32_t *count, Part *parts) {
    Bind *bind = solver->bind;
    uint32_t skipped = 0;

    while (skipped < *count && parts[skipped].how == PART_MEMBER &&
           solver->types[follow_bindings(solver, root)].kind == TYPE_NOMINAL &&
           !solver->types[follow_bindings(solver, root)].nargs) {
        uint32_t nested =
            dotted_name(bind, solver->types[follow_bindings(solver, root)].name, parts[skipped].name);

        if (nested == MSF_SEMA_NO_NAME || !nominal_named(bind, nested)) {
            break;
        }

        root = make_type(solver, TYPE_NOMINAL, nested, NULL, 0);
        skipped++;
    }

    for (uint32_t i = skipped; i < *count; i++) {
        parts[i - skipped] = parts[i];
    }

    *count -= skipped;
    return root;
}

uint32_t keypath_type(Solver *solver, uint32_t path_id, int depth) {
    Bind *bind = solver->bind;
    const MsfParserNode *path = node(bind, path_id);
    bool rooted = root_written(bind, path), chained = false;
    PartBuf parts = { 0 };
    uint32_t first_part = rooted ? 1 : 0;
    uint32_t count = path_parts(solver, path, first_part, &parts);
    Part *part_items = part_buf_data(&parts);
    uint32_t root = !count   ? NONE
                    : rooted ? root_type(solver, kid(bind, path, 0))
                             : new_variable(solver);

    if (root != NONE && rooted) {
        root = root_through_nested(solver, root, &count, part_items);
    }

    if (root == NONE || !count) {
        part_buf_free(&parts);
        return solver->error_type;
    }

    /* Emit CONSTRAINT_KEYPATH first so rootless paths pick up contextual root before member steps. */
    ConstraintArgBuf part_args = { 0 };
    if (!constraint_arg_buf_reserve(&part_args, count, &solver->out_of_memory)) {
        part_buf_free(&parts);
        return solver->error_type;
    }
    ConstraintArg *arg_items = constraint_arg_buf_data(&part_args);
    for (uint32_t i = 0; i < count; i++) {
        arg_items[i] =
            (ConstraintArg){ .t = root, .label = MSF_SEMA_NO_NAME, .node = part_items[i].leaf };
    }

    uint32_t args = store_arguments(solver, arg_items, count), made = new_variable(solver);
    constraint_arg_buf_free(&part_args);
    uint32_t path_constraint = add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_KEYPATH,
                              .node = path_id,
                              .as.keypath = { .root = root,
                                              .result = made,
                                              .parts = args,
                                              .nparts = count } }
    );

    uint32_t on = root;
    for (uint32_t i = 0; i < count && path_constraint != NONE; i++) {
        on = part_type(solver, path_id, &part_items[i], on, depth);
        solver->call_args[args + i].t = on;
        chained |= part_items[i].how == PART_CHAIN;
    }
    part_buf_free(&parts);

    uint32_t value = chained ? new_variable(solver) : on;
    if (chained) {
        add_constraint(
            solver, (Constraint){ .kind = CONSTRAINT_UNWRAP,
                                  .node = path_id,
                                  .as.unwrap = { .wrapped = value,
                                                 .result = on,
                                                 .mode = WHOLE_NOT_VALUE } }
        );
    }

    if (path_constraint != NONE) {
        Constraint updated = solver->constraints[path_constraint];
        updated.as.keypath.value = value;
        solver_replace_constraint(solver, path_constraint, updated);
    }

    return made;
}

/*
 * Builds a single-member rootless key path (`\.name`) synthesized for a
 * `@dynamicMemberLookup` subscript on `subscripted` (dynamics.c).
 */
uint32_t keypath_of_member(Solver *solver, uint32_t leaf, uint32_t name, uint32_t subscripted) {
    uint32_t root = new_variable(solver), made = new_variable(solver);
    ConstraintArg member = { .t = root, .label = MSF_SEMA_NO_NAME, .node = leaf };
    uint32_t args = store_arguments(solver, &member, 1);
    uint32_t path_constraint = add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_KEYPATH,
                              .node = leaf,
                              .as.keypath = { .root = root,
                                              .result = made,
                                              .parts = args,
                                              .nparts = 1,
                                              .of_dynamic_member = true } }
    );
    uint32_t value = new_variable(solver);

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                              .node = leaf,
                              .as.member = { .base = root,
                                             .result = value,
                                             .name = name,
                                             .dynamic_owner = subscripted,
                                             .dynamic = true } }
    );

    if (path_constraint != NONE) {
        solver->call_args[args].t = value;
        Constraint updated = solver->constraints[path_constraint];
        updated.as.keypath.value = value;
        solver_replace_constraint(solver, path_constraint, updated);
    }

    return made;
}


/* ============================================================================
 * CHOSEN MEMBER FACTS AND RULE KEY-PATH TYPES
 * ============================================================================ */

bool keypath_chosen_target(Solver *solver, uint32_t leaf, uint32_t *target) {
    Bind *bind = solver->bind;

    OptIndex dyn = node_opt_get(&solver->dynamic_target, leaf);
    if (opt_has(dyn)) {
        *target = opt_get(dyn);
        return true;
    }

    MsfSemaRef ref;
    if (!any_ref_at(bind, node(bind, leaf)->first, &ref) || ref.count != 1) {
        return false;
    }

    *target = bind->out->targets[ref.first];
    return true;
}

bool keypath_member_facts(Solver *solver, uint32_t leaf, MsfSemaFacts *facts) {
    Bind *bind = solver->bind;
    uint32_t target;

    if (!keypath_chosen_target(solver, leaf, &target)) {
        return false;
    }

    return is_twin(bind, target) ? twin_facts(solver, target, facts)
                                 : facts_of_target(bind, target, facts);
}

bool keypath_member_writable(const MsfSemaKeyPath *rule, MsfSemaFacts facts) {
    bool plain = msf_sema_facts_all(facts, rule->writable) || msf_sema_facts_some(facts, rule->indexed);

    return msf_sema_facts_some(facts, rule->also) || (plain && !msf_sema_facts_some(facts, rule->but));
}

bool keypath_through_reference(Solver *solver, uint32_t type) {
    Bind *bind = solver->bind;
    uint32_t kind;
    bool final;

    type = follow_bindings(solver, type);

    const SolverType *followed = &solver->types[type];
    uint32_t name = type_is_param_like(followed)     ? type_bound(solver, followed)
                    : followed->kind == TYPE_NOMINAL ? followed->name
                                                     : MSF_SEMA_NO_NAME;

    return name != MSF_SEMA_NO_NAME && kind_of_type(bind, name, &kind, &final) &&
           spelled_name(bind, kind, bind->rules->keypath.reference);
}

uint32_t keypath_expected_place(Solver *solver, const Constraint *keypath) {
    OptIndex expect = type_expect(solver, &solver->types[follow_bindings(solver, keypath->as.keypath.result)]);

    if (!opt_has(expect)) {
        return NONE;
    }

    uint32_t place = follow_bindings(solver, opt_get(expect));
    while (solver->types[place].kind == TYPE_OPTIONAL) {
        place = follow_bindings(solver, type_arg(solver, place, 0));
    }

    return place;
}

uint32_t keypath_type_name(Bind *bind, uint32_t kind) {
    const MsfSemaTables *rules = bind->rules;

    switch (kind) {
    case PATH_READ_ONLY:
        return vocab_name(bind, rules->vocab_keypath_readonly);
    case PATH_WRITABLE:
        return vocab_name(bind, rules->vocab_keypath_writable);
    case PATH_REFERENCE:
        return vocab_name(bind, rules->vocab_keypath_ref_writable);
    default:
        return MSF_SEMA_NO_NAME;
    }
}

int key_path_kind(Bind *bind, uint32_t name) {
    for (uint32_t kind = 0; kind < PATH_KINDS; kind++) {
        if (name == keypath_type_name(bind, kind)) {
            return (int)kind;
        }
    }

    return PATH_KIND_NONE;
}

bool key_path_name(Bind *bind, uint32_t name) {
    return key_path_kind(bind, name) != PATH_KIND_NONE ||
           spelled_name(bind, name, bind->rules->keypath.erased);
}

int member_path_kind(Solver *solver, uint32_t root, uint32_t name) {
    const MsfSemaKeyPath *rule = &solver->bind->rules->keypath;
    U32Buf targets = { 0 };
    bool open = false, on_type = false;
    MsfSemaFacts facts;

    uint32_t count = members_on(solver, root, name, NONE, &targets, &open, &on_type);
    uint32_t first = count == 1 ? u32_buf_cdata(&targets)[0] : MSF_SEMA_OUTSIDE;
    u32_buf_free(&targets);
    if (count != 1 || open || first == MSF_SEMA_OUTSIDE || !facts_of_target(solver->bind, first, &facts)) {
        return PATH_KIND_NONE;
    }

    if (!keypath_member_writable(rule, facts)) {
        return PATH_READ_ONLY;
    }

    return keypath_through_reference(solver, root) ? PATH_REFERENCE : PATH_WRITABLE;
}


/* ============================================================================
 * KEY-PATH-TO-FUNCTION CONVERSION (`(Root) -> Value`)
 * ============================================================================ */

uint32_t keypath_root_of_place(Solver *solver, const Constraint *keypath) {
    uint32_t place = keypath_expected_place(solver, keypath);

    if (place == NONE) {
        return NONE;
    }

    const SolverType *type = &solver->types[place];

    if (type->kind == TYPE_FUNCTION && solver->bind->rules->keypath.function) {
        return type->nargs == ONE_PARAMETER_FUNCTION_ARGUMENTS
                   ? type_arg(solver, place, FUNCTION_PARAMETER)
                   : NONE;
    }

    return type->kind == TYPE_NOMINAL && type->nargs && key_path_name(solver->bind, type->name)
               ? type_arg(solver, place, KEY_PATH_ROOT)
               : NONE;
}

static bool path_fits_function(Solver *solver, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    const SolverType *path = &solver->types[have], *function = &solver->types[want];

    return bind->rules->keypath.function && function->kind == TYPE_FUNCTION &&
           function->nargs == ONE_PARAMETER_FUNCTION_ARGUMENTS && path->kind == TYPE_NOMINAL &&
           path->nargs == KEY_PATH_ARGUMENTS && key_path_name(bind, path->name) &&
           !spelled_name(bind, path->name, bind->rules->keypath.erased);
}

int keypath_converts_to_function(Solver *solver, uint32_t have, uint32_t want, int depth) {
    if (!path_fits_function(solver, have, want)) {
        return -2;
    }

    uint32_t from[2] = {
        type_arg(solver, want, FUNCTION_PARAMETER),
        type_arg(solver, have, KEY_PATH_VALUE),
    };
    uint32_t to[2] = {
        type_arg(solver, have, KEY_PATH_ROOT),
        type_arg(solver, want, FUNCTION_RESULT),
    };
    int all = 1;

    for (uint32_t i = 0; i < 2 && all != 0; i++) {
        MatchResult eq = alike_checked(solver, from[i], to[i], 0);
        int part = eq == MATCH_OK      ? 1
                   : eq == MATCH_LIMIT ? CONVERTS_LIMIT
                                       : converts_to(solver, from[i], to[i], -1, depth + 1);

        if (part == 0) {
            all = 0;
        } else if (part == CONVERTS_LIMIT || all == CONVERTS_LIMIT) {
            all = CONVERTS_LIMIT;
        } else if (part < 0) {
            all = -1;
        }
    }

    return all;
}

bool keypath_pending(Solver *solver, uint32_t type) {
    type = follow_bindings(solver, type);

    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        if (solver->constraints[i].kind == CONSTRAINT_KEYPATH && !solver->constraints[i].done &&
            follow_bindings(solver, solver->constraints[i].as.keypath.result) == type) {
            return true;
        }
    }

    return false;
}

static int32_t path_value_rule(Bind *bind, uint32_t path_node) {
    if (path_node == NONE) {
        return -1;
    }

    return msf_sema_chain_first(&bind->rules->by_converts, node(bind, path_node)->kind);
}

bool keypath_into_function(Solver *solver, uint32_t have, uint32_t want, uint32_t path_node) {
    if (!path_fits_function(solver, have, want)) {
        return false;
    }

    uint32_t param_c = add_constraint(
        solver,
        (Constraint){ .kind = CONSTRAINT_CONVERT,
                      .node = NONE,
                      .as.convert = { .have = type_arg(solver, want, FUNCTION_PARAMETER),
                                      .want = type_arg(solver, have, KEY_PATH_ROOT),
                                      .rule = -1 } }
    );
    if (path_node != NONE) {
        note_conversion_value(solver, param_c, path_node);
    }

    int32_t rule = path_value_rule(solver->bind, path_node);
    uint32_t value_c = add_constraint(
        solver,
        (Constraint){ .kind = CONSTRAINT_CONVERT,
                      .node = rule < 0 ? NONE : path_node,
                      .as.convert = { .have = type_arg(solver, have, KEY_PATH_VALUE),
                                      .want = type_arg(solver, want, FUNCTION_RESULT),
                                      .rule = rule } }
    );
    if (rule < 0 && path_node != NONE) {
        note_conversion_value(solver, value_c, path_node);
    }
    return true;
}
