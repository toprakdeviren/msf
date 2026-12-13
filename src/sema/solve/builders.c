/*
 * builders.c
 *
 * A body a result builder makes (the spec's `builder` rule; swiftc's result builder transform).
 *
 * A function with an attribute naming a builder type (`@ListBuilder func make()`) has a body that is not
 * run as statements: the builder type's static members make its value. So does a closure given
 * to a parameter whose signature has such an attribute (the rule's `given`: `func make(@ListBuilder _ c:
 * () -> [String])`, `make { "a" }`).
 *
 *   an expression statement   expression(e), when the type has it; else e itself
 *   if c { A } else { B }     either(first: A) or either(second: B), the two of one type
 *   if c { A }                optional(A as an optional)
 *   if #available(…) { A }    limited(A), when the type has it, inside the above
 *   for x in s { A }          array(an array of A)
 *   a block                   block(each of its parts), or partial(first:), then
 *                             partial(accumulated:next:) of each part after, when the type has it
 *   the body                  final(its block), when the type has it, into the declared result
 *                             (a closure's: its function type's result)
 *
 * Each of these is a call of a member of the builder type, a CONSTRAINT_MEMBER whose decision is
 * at the node it is made for (the statement, the `if`, the loop, the block). A statement that is
 * no part (a declaration) stays as it is.
 *
 *   builder_type          the builder a declaration's attribute names, when it has one
 *   find_built_closures   the closures given to a parameter with a builder's attribute, kept in
 *                         solver->built_closures (first in generate: their types are made as of
 *                         such; built_closure asks)
 *   builder_bodies        the bodies of the file made so (generate, before the expressions alone)
 *
 * Every function here that returns a type makes it: new variables, and the member calls that will
 * tell them. NONE means "no part": no value of the builder's (a declaration, or a member's name
 * the rule does not give, so that the construct is no part either).
 *
 * The spec gives the names: the builder type's fact, the declarations and parameters whose
 * attribute counts, the node kinds of an `if`, a loop, a block and an availability condition, the
 * fields of a body and of its declared result, and the members' names and labels, as positional
 * lists (the *_SPELLINGS positions below). Which construct becomes which call, and in what order
 * the parts fold, is decided here, in C. Choosing among each call's candidates and converting the
 * values is the solver's (step.c, choose.c).
 */

#include "internal.h"


/*
 * The positions in the rule's lists of spellings (sema_tables.h MsfSemaBuilder). Each list's first
 * spelling is the member's name; `either` then has its two labels, `array` the array type's name,
 * `partial` its three labels. A list shorter than its *_SPELLINGS names no member: the construct
 * is no part (`either`, `array`), or the block is not folded (`partial`).
 */
enum { MEMBER_NAME = 0 };
enum { EITHER_FIRST_LABEL = 1, EITHER_SECOND_LABEL, EITHER_SPELLINGS };
enum { ARRAY_TYPE_NAME = 1, ARRAY_SPELLINGS };
enum { PARTIAL_FIRST_LABEL = 1, PARTIAL_ACCUMULATED_LABEL, PARTIAL_NEXT_LABEL, PARTIAL_SPELLINGS };

/* solver->built_closures holds pairs: a closure, then the builder that makes its body. */
enum { BUILT_CLOSURE_PAIR = 2 };

/*
 * The depth a body's statements are visited at (visit counts its depth to bound its recursion):
 * one level in from the body, which is not itself visited.
 */
enum { STATEMENT_DEPTH = 1 };


/* What a body is made with. */
typedef struct {
    uint32_t on; /* the builder type's metatype: its static members */
    const MsfSemaBuilder *rule;
} Building;


/* The name of the builder's member that the list names; MSF_SEMA_NO_NAME when the rule names none. */
static uint32_t member_named(Bind *bind, MsfSemaList list) {
    return list.n ? spelling_name(bind, list, MEMBER_NAME) : MSF_SEMA_NO_NAME;
}


/*
 * Is the type of the name declared with the fact? Its first declaration that is no extension says:
 * the file's, else each module's of the universe in turn. False when there is none.
 */
static bool type_has_fact(Bind *bind, uint32_t name, MsfSemaFactId fact) {
    const MsfSemaResult *out = bind->out;

    for (size_t type_index = 0; type_index < out->ntypes; type_index++) {
        if (out->types[type_index].name == name && !out->types[type_index].extends) {
            return msf_sema_facts_has(out->types[type_index].facts, fact);
        }
    }

    for (size_t module_index = 0; module_index < bind->nuniverse; module_index++) {
        const MsfModule *module = bind->universe[module_index];
        uint32_t own = in_module(bind, module_index, name);

        for (int32_t at = own == UINT32_MAX ? -1 : chain(&module->types_by_name, own); at >= 0;
             at = module->types_by_name.next[at]) {
            if (!module->types.v[at].extends) {
                return msf_sema_facts_has(module->types.v[at].facts, fact);
            }
        }
    }

    return false;
}


/*
 * The builder that an attribute kid of the declaration names (`@ListBuilder`): a type with the rule's
 * builder fact. MSF_SEMA_NO_NAME when none does.
 */
static uint32_t attribute_builder(Bind *bind, const MsfParserNode *declaring) {
    const MsfSemaBuilder *rule = &bind->rules->builder;

    for (uint32_t i = 0; i < declaring->nkids; i++) {
        uint32_t attribute = kid(bind, declaring, i);
        const MsfParserNode *written = node(bind, attribute);

        if (written->kind != rule->attribute) {
            continue;
        }

        for (uint32_t k = 0; k < written->nkids; k++) {
            uint32_t attr_kid = kid(bind, written, k);
            uint32_t name;

            if (name_leaf(bind, attr_kid, &name) && type_has_fact(bind, name, rule->type)) {
                return name;
            }
            /* Qualified attribute (`@Module.Builder`): check the rightmost name leaf. */
            if (node(bind, attr_kid)->kind != MSF_PARSER_LEAF) {
                uint32_t tail = attr_kid;
                while (node(bind, tail)->kind != MSF_PARSER_LEAF && node(bind, tail)->nkids > 0) {
                    tail = kid(bind, node(bind, tail), node(bind, tail)->nkids - 1);
                }
                if (name_leaf(bind, tail, &name) && type_has_fact(bind, name, rule->type)) {
                    return name;
                }
            }
        }
    }

    return MSF_SEMA_NO_NAME;
}


/*
 * The builder whose calls make the body of the declaration node `node_id` (a node of the rule's
 * `kinds` with a builder's attribute): the builder type's name. MSF_SEMA_NO_NAME when its body is
 * made of plain statements.
 */
uint32_t builder_type(Bind *bind, uint32_t node_id) {
    const MsfSemaBuilder *rule = &bind->rules->builder;
    const MsfParserNode *declaring = node(bind, node_id);

    if (rule->type < 0 || declaring->kind == MSF_PARSER_LEAF ||
        !selects(bind, rule->kinds, declaring->kind)) {
        return MSF_SEMA_NO_NAME;
    }

    return attribute_builder(bind, declaring);
}


/* Is the closure one whose body a builder makes (find_built_closures kept it)? */
bool built_closure(const Solver *solver, uint32_t closure) {
    for (size_t i = 0; i + 1 < solver->nbuilt_closures; i += BUILT_CLOSURE_PAIR) {
        if (solver->built_closures[i] == closure) {
            return true;
        }
    }

    return false;
}


/* ============================================================
 * THE CALLS
 * ============================================================ */

/*
 * Has the builder type a static member of the name? A type whose members are not all known
 * (members_on's `open`) is taken to have it.
 */
static bool has_member(Solver *solver, const Building *building, uint32_t name) {
    U32Buf targets = { 0 };
    bool open, meta;
    bool has = members_on(solver, building->on, name, NONE, &targets, &open, &meta) > 0 || open;
    u32_buf_free(&targets);
    return has;
}


/*
 * A call of the builder's member `name` with the arguments (`args`, `nargs` of them), as a
 * CONSTRAINT_MEMBER whose decision is at the node `at`. Returns the call's result.
 */
static uint32_t call_builder(
    Solver *solver,
    const Building *building,
    uint32_t name,
    const ConstraintArg *args,
    uint32_t nargs,
    uint32_t at
) {
    uint32_t result = new_variable(solver);

    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_MEMBER,
                              .node = at,
                              .as.member = { .base = building->on,
                                             .result = result,
                                             .name = name,
                                             .args = store_arguments(solver, args, nargs),
                                             .nargs = nargs,
                                             .call = true } }
    );
    return result;
}


/*
 * A call of the builder's member `name` with one argument: of the type `value`, labeled `label`
 * (MSF_SEMA_NO_NAME: none), its node `value_node` (NONE: none). Its decision is at `at`.
 */
static uint32_t call_builder_with(
    Solver *solver,
    const Building *building,
    uint32_t name,
    uint32_t label,
    uint32_t value,
    uint32_t value_node,
    uint32_t at
) {
    ConstraintArg argument = { .t = value, .label = label, .node = value_node };

    return call_builder(solver, building, name, &argument, 1, at);
}


/* ============================================================
 * THE BODY
 * ============================================================ */

static uint32_t block_value(Solver *solver, const Building *building, uint32_t block);
static uint32_t branch_value(Solver *solver, const Building *building, uint32_t branch);


/*
 * Has the `if` a condition of the kind (`#available`): a kid of the kind, or a kid's kid? A
 * condition deeper than that is not looked for. False when the kind is -1 (the rule has none).
 */
static bool conditioned_by(Bind *bind, uint32_t if_id, int16_t kind) {
    const MsfParserNode *branch = node(bind, if_id);

    for (uint32_t i = 0; kind >= 0 && i < branch->nkids; i++) {
        const MsfParserNode *condition = node(bind, kid(bind, branch, i));

        if (condition->kind == kind) {
            return true;
        }

        for (uint32_t k = 0; condition->kind != MSF_PARSER_LEAF && k < condition->nkids; k++) {
            if (node(bind, kid(bind, condition, k))->kind == kind) {
                return true;
            }
        }
    }

    return false;
}


/*
 * An `if` statement's part (the node `if_id`). Its branches are its first two kids, kid 0 aside,
 * that are a block or an `if` (`else if`); its other kids that are nodes (its conditions) are
 * visited as any expression.
 *
 *   - `if c { A }`: optional(A as an optional);
 *   - `if c { A } else { B }`: either(first: A) and either(second: B), unified, so that the two
 *     are of one type whichever is taken;
 *   - an `if #available` makes its first branch's value limited(A) first, when the type has
 *     `limited`.
 *
 * NONE when it has no branch, or the rule names no `optional` (`either`) member it needs.
 */
static uint32_t if_part(Solver *solver, const Building *building, uint32_t if_id) {
    Bind *bind = solver->bind;
    const MsfSemaBuilder *rule = building->rule;
    const MsfParserNode *branch = node(bind, if_id);
    uint32_t branches[2], count = 0; /* its `then` block, its `else` (a block, or `else if`) */

    for (uint32_t i = 0; i < branch->nkids && count < 2; i++) {
        uint32_t kid_id = kid(bind, branch, i);
        int32_t kind = node(bind, kid_id)->kind;

        if (i > 0 && (kind == rule->block || kind == rule->branch)) {
            branches[count++] = kid_id;
        }
    }

    if (count == 0) {
        return NONE;
    }

    for (uint32_t i = 0; i < branch->nkids; i++) {
        uint32_t kid_id = kid(bind, branch, i);

        if (kid_id != branches[0] && (count < 2 || kid_id != branches[1]) &&
            node(bind, kid_id)->kind != MSF_PARSER_LEAF) {
            visit(solver, kid_id, STATEMENT_DEPTH);
        }
    }

    uint32_t first = branch_value(solver, building, branches[0]);
    uint32_t limited = member_named(bind, rule->limited);

    if (limited != MSF_SEMA_NO_NAME && conditioned_by(bind, if_id, rule->availability) &&
        has_member(solver, building, limited)) {
        first = call_builder_with(solver, building, limited, MSF_SEMA_NO_NAME, first, NONE, branches[0]);
    }

    if (count == 1) {
        if (!rule->optional.n) {
            return NONE;
        }

        uint32_t optional = spelling_name(bind, rule->optional, MEMBER_NAME);

        return call_builder_with(
            solver, building, optional, MSF_SEMA_NO_NAME, make_optional(solver, first), NONE, if_id
        );
    }

    uint32_t second = branch_value(solver, building, branches[1]);

    if (rule->either.n < EITHER_SPELLINGS) {
        return NONE;
    }

    uint32_t either = spelling_name(bind, rule->either, MEMBER_NAME);
    uint32_t made_first = call_builder_with(
        solver, building, either, spelling_name(bind, rule->either, EITHER_FIRST_LABEL), first, NONE,
        branches[0]
    );
    uint32_t made_second = call_builder_with(
        solver, building, either, spelling_name(bind, rule->either, EITHER_SECOND_LABEL), second, NONE,
        branches[1]
    );

    unify(solver, made_first, made_second, 0);
    return made_first;
}


/*
 * A loop statement's part (`for x in s { A }`, the node `loop_id`): array(an array of A), A its
 * block's value. Its other kids that are nodes (the sequence, the pattern) are visited as any
 * expression. NONE when it has no block, or the rule names no `array` member with its type.
 */
static uint32_t loop_part(Solver *solver, const Building *building, uint32_t loop_id) {
    Bind *bind = solver->bind;
    const MsfSemaBuilder *rule = building->rule;
    const MsfParserNode *loop = node(bind, loop_id);
    uint32_t block = UINT32_MAX;

    for (uint32_t i = 0; i < loop->nkids; i++) {
        uint32_t kid_id = kid(bind, loop, i);

        if (node(bind, kid_id)->kind == rule->block) {
            block = kid_id;
        } else if (node(bind, kid_id)->kind != MSF_PARSER_LEAF) {
            visit(solver, kid_id, STATEMENT_DEPTH);
        }
    }

    if (block == UINT32_MAX || rule->array.n < ARRAY_SPELLINGS) {
        return NONE;
    }

    uint32_t each = block_value(solver, building, block);
    uint32_t array =
        make_type(solver, TYPE_NOMINAL, spelling_name(bind, rule->array, ARRAY_TYPE_NAME), &each, 1);

    return call_builder_with(
        solver, building, spelling_name(bind, rule->array, MEMBER_NAME), MSF_SEMA_NO_NAME, array, NONE,
        loop_id
    );
}


/*
 * A statement's part of its block: an `if`'s, a loop's, or an expression's value, through the
 * builder's `expression` member when the type has it. NONE when the statement is no part (a
 * declaration).
 */
static uint32_t statement_part(Solver *solver, const Building *building, uint32_t statement) {
    Bind *bind = solver->bind;
    const MsfSemaBuilder *rule = building->rule;
    int32_t kind = node(bind, statement)->kind;

    if (kind == rule->branch) {
        return if_part(solver, building, statement);
    }

    if (kind == rule->loop) {
        return loop_part(solver, building, statement);
    }

    if (!expression_node(solver, statement)) {
        return NONE;
    }

    uint32_t value = visit(solver, statement, STATEMENT_DEPTH);
    uint32_t expression = member_named(bind, rule->expression);

    if (expression == MSF_SEMA_NO_NAME || !has_member(solver, building, expression)) {
        return value;
    }

    return call_builder_with(
        solver, building, expression, MSF_SEMA_NO_NAME, value, statement, statement
    );
}


/*
 * A block's value, made of its statements' parts: folded through the builder's `partial` member
 * when the type has it (partial(first:) of the first part, then partial(accumulated:next:) of
 * each part after, each call's decision at its part's statement); else one call of its `block`
 * member of all the parts, its decision at the block. NONE when the rule names neither.
 */
static uint32_t block_value(Solver *solver, const Building *building, uint32_t block) {
    Bind *bind = solver->bind;
    bind->marks[block] |= BUILT_BODY;
    const MsfParserNode *statements = node(bind, block);
    ConstraintArgBuf parts = { 0 };
    U32Buf part_statements = { 0 };

    for (uint32_t i = 0; i < statements->nkids; i++) {
        uint32_t stmt = kid(bind, statements, i);
        uint32_t part = statement_part(solver, building, stmt);

        if (part != NONE) {
            if (!u32_buf_push(&part_statements, stmt, &solver->out_of_memory) ||
                !constraint_arg_buf_push(
                    &parts,
                    (ConstraintArg){ .t = part, .label = MSF_SEMA_NO_NAME, .node = NONE },
                    &solver->out_of_memory
                )) {
                constraint_arg_buf_free(&parts);
                u32_buf_free(&part_statements);
                return NONE;
            }
        }
    }

    const MsfSemaBuilder *rule = building->rule;
    uint32_t partial = rule->partial.n >= PARTIAL_SPELLINGS
                           ? spelling_name(bind, rule->partial, MEMBER_NAME)
                           : MSF_SEMA_NO_NAME;
    const ConstraintArg *part_items = constraint_arg_buf_cdata(&parts);
    const uint32_t *stmt_items = u32_buf_cdata(&part_statements);

    if (parts.count && partial != MSF_SEMA_NO_NAME && has_member(solver, building, partial)) {
        uint32_t value = call_builder_with(
            solver, building, partial, spelling_name(bind, rule->partial, PARTIAL_FIRST_LABEL),
            part_items[0].t, NONE, stmt_items[0]
        );

        for (uint32_t i = 1; i < parts.count; i++) {
            ConstraintArg pair[2] = {
                { .t = value,
                  .label = spelling_name(bind, rule->partial, PARTIAL_ACCUMULATED_LABEL),
                  .node = NONE },
                { .t = part_items[i].t,
                  .label = spelling_name(bind, rule->partial, PARTIAL_NEXT_LABEL),
                  .node = NONE },
            };

            value = call_builder(solver, building, partial, pair, 2, stmt_items[i]);
        }

        constraint_arg_buf_free(&parts);
        u32_buf_free(&part_statements);
        return value;
    }

    uint32_t result = rule->combine.n
                          ? call_builder(
                                solver, building, spelling_name(bind, rule->combine, MEMBER_NAME),
                                part_items, parts.count, block
                            )
                          : NONE;
    constraint_arg_buf_free(&parts);
    u32_buf_free(&part_statements);
    return result;
}


/* An `if`'s branch: a block's value, or the part of the `if` after its `else` (`else if`). */
static uint32_t branch_value(Solver *solver, const Building *building, uint32_t branch) {
    if (node(solver->bind, branch)->kind == building->rule->branch) {
        return if_part(solver, building, branch);
    }

    return block_value(solver, building, branch);
}


/*
 * The value a builder makes of a whole body, `block` (a function's body, a closure): its block's
 * value, through the builder's `final` member when the type has it (its decision at the block).
 * NONE when the block makes none.
 */
static uint32_t built_body_value(Solver *solver, uint32_t builder, uint32_t block) {
    Bind *bind = solver->bind;
    const MsfSemaBuilder *rule = &bind->rules->builder;
    uint32_t type = make_type(solver, TYPE_NOMINAL, builder, NULL, 0);
    Building building = { .on = make_type(solver, TYPE_METATYPE, 0, &type, 1), .rule = rule };
    uint32_t value = block_value(solver, &building, block);

    if (value == NONE) {
        return NONE;
    }

    uint32_t final = member_named(bind, rule->final);

    if (final != MSF_SEMA_NO_NAME && has_member(solver, &building, final)) {
        value = call_builder_with(solver, &building, final, MSF_SEMA_NO_NAME, value, NONE, block);
    }

    return value;
}


/* The `converts … alone` rule of a declaration's body (`converts Block alone in Func`,
   `converts Accessors alone`) for reporting a result builder's return-type mismatch; -1 none. */
static int32_t body_convert_rule(const Bind *bind, uint32_t body, uint32_t declaration) {
    int32_t body_kind = node(bind, body)->kind;
    int32_t decl_kind = node(bind, declaration)->kind;
    for (int32_t k = msf_sema_chain_first(&bind->rules->by_converts, body_kind); k >= 0;
         k = bind->rules->by_converts.next[k]) {
        const MsfSemaConverts *converts = &bind->rules->converts[k];
        if (!converts->alone || converts->operands || converts->forced || converts->ambiguous ||
            converts->mixed || converts->with >= 0 || converts->nas) {
            continue;
        }
        if (converts->in.n && !selects(bind, converts->in, decl_kind)) {
            continue;
        }
        return k;
    }
    return -1;
}


/*
 * The body of the declaration node `declaration`, made by the builder `builder`: its value
 * converts to the declared result's type, reported by the body's `converts … alone` rule when
 * there is one (`@Bozuk func bozuk() -> String { 1 }`). Nothing is made when the declaration has
 * no body; nothing converts when it declares no result.
 */
static void builder_body(Solver *solver, uint32_t declaration, uint32_t builder) {
    Bind *bind = solver->bind;
    const MsfSemaBuilder *rule = &bind->rules->builder;
    uint32_t body = kid_in(bind, node(bind, declaration), rule->body);

    if (body == UINT32_MAX) {
        return;
    }

    uint32_t value = built_body_value(solver, builder, body);

    if (value == NONE) {
        return;
    }

    uint32_t result = kid_in(bind, node(bind, declaration), rule->result);
    MsfSemaTy declared =
        result == UINT32_MAX ? ty_none() : type_node_ty(bind, solver->chains, result, 0);

    if (declared.kind == MSF_SEMA_TY_NONE) {
        return;
    }

    int32_t convert_rule = body_convert_rule(bind, body, declaration);
    add_constraint(
        solver, (Constraint){ .kind = CONSTRAINT_CONVERT,
                              .node = convert_rule >= 0 ? body : NONE,
                              .as.convert = { .have = value,
                                              .want = instantiate_written(solver, declared, result),
                                              .rule = convert_rule } }
    );
}


/* ============================================================
 * A CLOSURE GIVEN TO A PARAMETER WITH THE ATTRIBUTE (`given`)
 * ============================================================ */

/*
 * The call that a closure is an argument of, whether a direct call (`make { ... }`), a nominal
 * initializer (`VStack { ... }`), or a chained member call (`View().sheet { ... }`), trailing
 * closures included: its arguments in *call, the callee leaf in *callee, whether it is a member
 * step in *is_member, and the closure's index among the arguments in *index.
 */
static bool closure_argument(
    Bind *bind, uint32_t closure, CallArgs *call, uint32_t *callee, bool *is_member, uint32_t *index
) {
    uint32_t step_id = bind->parent[closure];

    while (step_id != UINT32_MAX && bind->parent[step_id] != UINT32_MAX &&
           !node_has_kind_flag(bind, node(bind, bind->parent[step_id])->kind, MSF_SEMA_NK_CHAIN)) {
        step_id = bind->parent[step_id];
    }

    if (step_id == UINT32_MAX || bind->parent[step_id] == UINT32_MAX) {
        return false;
    }

    const MsfParserNode *chain = node(bind, bind->parent[step_id]);
    uint32_t at = 0;

    while (at < chain->nkids && kid(bind, chain, at) != step_id) {
        at++;
    }

    if (at == 0 || at >= chain->nkids) {
        return false;
    }

    uint32_t first_step = call_first_step(bind, chain, at);
    if (first_step == 0 || call_last_step(bind, chain, first_step) < at) {
        return false;
    }

    *is_member = false;
    if (first_step == 1) {
        *callee = chain->nkids ? kid(bind, chain, 0) : UINT32_MAX;
    } else {
        uint32_t prev_id = kid(bind, chain, first_step - 1);
        const MsfSemaStep *prev_step = step_rule(bind, node(bind, prev_id)->kind);
        if (prev_step == NULL || prev_step->how != MSF_SEMA_STEP_MEMBER) {
            return false;
        }
        *callee = kid_in(bind, node(bind, prev_id), prev_step->field);
        *is_member = true;
    }

    if (*callee == UINT32_MAX || node(bind, *callee)->kind != MSF_PARSER_LEAF ||
        !call_args(bind, chain, first_step, call) || call->unsure) {
        return false;
    }

    *index = UINT32_MAX;
    const CallArg *args = call_args_cdata(call);
    uint32_t arg_count = call_args_count(call);
    for (uint32_t j = 0; j < arg_count && *index == UINT32_MAX; j++) {
        if (args[j].node == closure) {
            *index = j;
        }
    }

    return *index != UINT32_MAX;
}


/* Checks one callable signature against `call`, merging its builder attribute at `index` into *found. */
static bool merge_builder_from_sig(
    Bind *bind,
    const MsfSemaTy *parameter_tyargs,
    const MsfSemaParam *params,
    uint32_t nparams,
    const CallArgs *call,
    uint32_t index,
    U32Buf *param_of,
    bool *saw_match,
    uint32_t *found
) {
    if (!call_args_to_params(bind, parameter_tyargs, params, nparams, call, param_of)) {
        return true;
    }
    uint32_t attribute = params[u32_buf_cdata(param_of)[index]].attribute;
    uint32_t builder = attribute && type_has_fact(bind, attribute - 1, bind->rules->builder.type)
                           ? attribute - 1
                           : MSF_SEMA_NO_NAME;
    if (*saw_match && *found != builder) {
        *found = MSF_SEMA_NO_NAME;
        return false;
    }
    *saw_match = true;
    *found = builder;
    return builder != MSF_SEMA_NO_NAME;
}

/*
 * The builder that the parameter taking the call's argument `index` names (its signature's
 * attribute: `func make(@ListBuilder _ c: ...)`, `VStack { ... }` initializer, or a module's
 * `@ViewBuilder content: () -> Content`), the same for every matching declaration of `ref`.
 */
static uint32_t parameter_builder(
    Bind *bind, const Chains *chains, const MsfSemaRef *ref, const CallArgs *call, uint32_t index
) {
    uint32_t found = MSF_SEMA_NO_NAME;
    bool saw_match = false;
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };

    for (uint32_t k = 0; k < ref->count; k++) {
        uint32_t target = bind->out->targets[ref->first + k];

        if (target == MSF_SEMA_OUTSIDE) {
            continue;
        }
        if (target_signature(bind, target, &params)) {
            if (!merge_builder_from_sig(
                    bind, bind->out->tyargs, param_buf_cdata(&params), params.count, call, index, &param_of,
                    &saw_match, &found)) {
                break;
            }
            continue;
        }

        /* Nominal type target (`VStack { ... }`): inspect the type's initializers. */
        uint32_t type_name = MSF_SEMA_NO_NAME;
        if (!msf_sema_is_place(target)) {
            type_name = bind->out->decls[target].name;
        } else {
            const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
            if (from->from == FROM_TOP || from->from == FROM_MEMBER) {
                const MsfModule *module = bind->universe[from->module];
                const ModuleDecl *md = module_decl_at(module, from->from, from->index);
                type_name = msf_names_add_from(bind->names, &module->names, md->name);
                if (type_name == UINT32_MAX) {
                    bind->out->out_of_memory = true;
                    found = MSF_SEMA_NO_NAME;
                    break;
                }
            }
        }
        uint32_t init_id = type_name != MSF_SEMA_NO_NAME ? initializer_name(bind) : MSF_SEMA_NO_NAME;
        if (init_id == MSF_SEMA_NO_NAME) {
            continue;
        }
        size_t mark = bind->out->ntargets;
        MsfSemaRef init_ref = { .name = init_id, .first = (uint32_t)mark, .leaf = UINT32_MAX };
        bool open = false, known = false;
        if (look_in_types(bind, chains, type_name, &init_ref, &open, &known)) {
            bool keep_going = true;
            for (uint32_t m = 0; keep_going && m < init_ref.count; m++) {
                uint32_t init_target = bind->out->targets[init_ref.first + m];
                if (init_target != MSF_SEMA_OUTSIDE &&
                    target_signature(bind, init_target, &params)) {
                    keep_going = merge_builder_from_sig(
                        bind, bind->out->tyargs, param_buf_cdata(&params), params.count, call, index, &param_of,
                        &saw_match, &found
                    );
                }
            }
            bind->out->ntargets = mark;
            if (!keep_going) {
                break;
            }
        } else {
            bind->out->ntargets = mark;
        }
    }

    param_buf_free(&params);
    u32_buf_free(&param_of);
    return found;
}

/*
 * For chained member calls (`View().sheet { ... }`) whose receiver type is not solved yet, scan
 * member declarations named `member_name` in the file and imported modules; if every matching
 * overload agrees on a single result builder at argument `index`, return it.
 */
static uint32_t member_parameter_builder(
    Bind *bind, uint32_t member_name, const CallArgs *call, uint32_t index
) {
    uint32_t found = MSF_SEMA_NO_NAME;
    bool saw_match = false;
    ParamBuf params = { 0 };
    U32Buf param_of = { 0 };
    bool keep_going = true;

    for (size_t d = 0; keep_going && d < bind->out->ndecls; d++) {
        const MsfDecl *decl = &bind->out->decls[d];
        if (decl->name != member_name || decl->scope == 0 ||
            !target_signature(bind, (uint32_t)d, &params)) {
            continue;
        }
        keep_going = merge_builder_from_sig(
            bind, bind->out->tyargs, param_buf_cdata(&params), params.count, call, index, &param_of,
            &saw_match, &found
        );
    }

    for (size_t mi = 0; keep_going && mi < bind->nuniverse; mi++) {
        const MsfModule *module = bind->universe[mi];
        uint32_t mod_name = in_module(bind, mi, member_name);
        if (mod_name == UINT32_MAX) {
            continue;
        }
        for (size_t ti = 0; keep_going && ti < module->types.n; ti++) {
            const ModuleType *mt = &module->types.v[ti];
            for (uint32_t k = 0; keep_going && k < mt->nmembers; k++) {
                const ModuleDecl *md = &module->members.v[mt->members + k];
                if (md->name != mod_name || md->sig == MSF_SEMA_NO_NAME || !module->sigs.v) {
                    continue;
                }
                if (!param_buf_reserve(&params, md->nsig, &bind->out->out_of_memory)) {
                    keep_going = false;
                    found = MSF_SEMA_NO_NAME;
                    break;
                }
                params.count = 0;
                for (uint32_t p = 0; p < md->nsig; p++) {
                    MsfSemaParam mp = module->sigs.v[md->sig + p];
                    if (mp.label != MSF_SEMA_NO_NAME) {
                        mp.label = msf_names_add_from(bind->names, &module->names, mp.label);
                    }
                    if (mp.attribute != 0) {
                        uint32_t attr_id =
                            msf_names_add_from(bind->names, &module->names, mp.attribute - 1);
                        mp.attribute = attr_id == UINT32_MAX ? 0 : attr_id + 1;
                    }
                    param_buf_push(&params, mp, &bind->out->out_of_memory);
                }
                keep_going = merge_builder_from_sig(
                    bind, module->tyargs.v, param_buf_cdata(&params), params.count, call, index, &param_of,
                    &saw_match, &found
                );
            }
        }
    }

    param_buf_free(&params);
    u32_buf_free(&param_of);
    return found;
}


/*
 * The builder that makes the body of a closure given to a parameter with a builder's attribute,
 * of the function, initializer, or member its call refers to; MSF_SEMA_NO_NAME when there is none.
 */
static uint32_t given_builder(Bind *bind, const Chains *chains, uint32_t closure) {
    CallArgs call = { 0 };
    uint32_t callee, index;
    bool is_member = false;
    MsfSemaRef ref;

    uint32_t builder = MSF_SEMA_NO_NAME;
    if (closure_argument(bind, closure, &call, &callee, &is_member, &index)) {
        if (ref_at(bind, node(bind, callee)->first, &ref) && ref.count) {
            builder = parameter_builder(bind, chains, &ref, &call, index);
        } else if (is_member) {
            uint32_t member_name;
            if (name_leaf(bind, callee, &member_name)) {
                builder = member_parameter_builder(bind, member_name, &call, index);
            }
        }
    }

    call_args_free(&call);
    return builder;
}


/*
 * Keeps each closure of the file that is given to a parameter with a builder's attribute, with
 * its builder, in solver->built_closures (pairs). Nothing when the rule has no `given`.
 */
void find_built_closures(Solver *solver) {
    Bind *bind = solver->bind;
    const MsfSemaBuilder *rule = &bind->rules->builder;

    if (rule->type < 0 || rule->given < 0 || bind->rules->closures.n == 0) {
        return;
    }

    for (uint32_t id = 0; id < bind->tree->nnodes && !solver->out_of_memory; id++) {
        if (node_is_dropped(bind, id) || !is_closure_kind(bind, node(bind, id)->kind)) {
            continue;
        }

        uint32_t builder = given_builder(bind, solver->chains, id);

        if (builder != MSF_SEMA_NO_NAME) {
            PUSH(
                solver, solver->built_closures, solver->nbuilt_closures, solver->built_closures_cap, id
            );
            PUSH(
                solver, solver->built_closures, solver->nbuilt_closures, solver->built_closures_cap,
                builder
            );
        }
    }
}


/*
 * A closure's body made by the builder `builder`: its value converts to the result of the
 * closure's function type (not reported), when the closure's type is a function.
 */
static void built_closure_body(Solver *solver, uint32_t closure, uint32_t builder) {
    uint32_t value = built_body_value(solver, builder, closure);

    if (value == NONE) {
        return;
    }

    uint32_t function = follow_bindings(solver, visit(solver, closure, 0));

    if (solver->types[function].kind == TYPE_FUNCTION && solver->types[function].nargs) {
        add_constraint(
            solver,
            (Constraint){ .kind = CONSTRAINT_CONVERT,
                          .node = NONE,
                          .as.convert = { .have = value,
                                          .want = type_arg(
                                              solver, function, solver->types[function].nargs - 1
                                          ),
                                          .rule = -1 } }
        );
    }
}


/*
 * Makes the file's bodies that a builder makes as the builder's calls: first the closures
 * find_built_closures kept, then each declaration with a builder's attribute (builder_type).
 * Nothing when the rule has no builder fact; it stops when memory runs out.
 */
void builder_bodies(Solver *solver) {
    Bind *bind = solver->bind;

    if (bind->rules->builder.type < 0) {
        return;
    }

    for (size_t i = 0; i + 1 < solver->nbuilt_closures && !solver->out_of_memory;
         i += BUILT_CLOSURE_PAIR) {
        built_closure_body(solver, solver->built_closures[i], solver->built_closures[i + 1]);
    }

    for (uint32_t id = 0; id < bind->tree->nnodes && !solver->out_of_memory; id++) {
        if (node_is_dropped(bind, id)) {
            continue;
        }
        uint32_t builder = builder_type(bind, id);

        if (builder != MSF_SEMA_NO_NAME) {
            builder_body(solver, id, builder);
        }
    }
}
