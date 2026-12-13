/*
 * candidate_places.c
 *
 * Member candidate lookup (`members_on`), literal viability (`literal_fits`, `literal_may_take`),
 * call argument & parameter-pack destinations (`argument_place`, `pack_slot`, `empty_packs`,
 * `note_closure_place`), expected result propagation (`expected_of`), and literal/collection
 * placement checks.
 *
 * Core question: which member declarations exist on a base type, into which parameter/pack slots
 * do call arguments land, and how do untyped literals or collection literals fit those places?
 */
#include "candidate_internal.h"


/* ── A member's candidates ─────────────────────────────────────────────── */

/*
 * The types a member of `type` is looked up in, written into owners[] (at most `room`); returns
 * how many. A named type is its own, an optional is Optional. A type parameter's are the
 * protocols it conforms to: its own constraint and what the requirements of the scopes around
 * node `at` add (`extension Pair where Base1: Collection`: Collection too; NONE: no scope).
 * *open is set when one of them cannot be named. Any other type has none.
 */
static uint32_t member_owners(
    Solver *solver, uint32_t type_id, uint32_t at, uint32_t *owners, uint32_t room, bool *open
) {
    type_id = follow_bindings(solver, type_id);
    const SolverType *type = &solver->types[type_id];
    if (type->kind == TYPE_PARAMETER || type->kind == TYPE_DYNAMIC_SELF) {
        return parameter_bounds(solver, type->name, type_bound(solver, type), at, owners, room, open);
    }
    if (type->kind == TYPE_DEPENDENT_MEMBER) {
        uint32_t count = 0;
        if (type->as.dep.bound != MSF_SEMA_NO_NAME && room) {
            owners[count++] = type->as.dep.bound;
        }
        uint32_t site = at != NONE ? at : opt_or(type->as.dep.seen_at, NONE);
        if (site != NONE && count < room) {
            uint32_t wbounds[8];
            uint32_t nw = dependent_where_bounds(solver, type_id, site, wbounds, 8, open);
            for (uint32_t k = 0; k < nw && count < room; k++) {
                bool seen = wbounds[k] == MSF_SEMA_NO_NAME;
                for (uint32_t j = 0; j < count && !seen; j++) {
                    seen = owners[j] == wbounds[k];
                }
                if (!seen) {
                    owners[count++] = wbounds[k];
                }
            }
        }
        return count;
    }
    if (type->kind == TYPE_OPAQUE && type->nargs == 1) {
        return member_owners(solver, type_arg(solver, type_id, 0), at, owners, room, open);
    }
    if (type->kind == TYPE_EXISTENTIAL && type->nargs > 0) {
        uint32_t count = 0;
        for (uint32_t i = 0; i < type->nargs && count < room; i++) {
            count += member_owners(
                solver, type_arg(solver, type_id, i), at, owners + count, room - count, open
            );
        }
        return count;
    }

    uint32_t owner = (type->kind == TYPE_NOMINAL ||
                      (type->kind == TYPE_EXISTENTIAL && type->nargs == 0))
                         ? type->name
                     : type->kind == TYPE_OPTIONAL
                         ? optional_type_name(solver->bind)
                         : MSF_SEMA_NO_NAME;
    if (owner == MSF_SEMA_NO_NAME || !room) {
        return 0;
    }
    owners[0] = owner;
    return 1;
}


/*
 * The initializers found for a class that it does not inherit from its superclasses, taken out
 * of targets[]; returns how many targets are left (kept in order). A class that declares a
 * designated initializer, or a stored property without a value, inherits none of its
 * superclasses' designated initializers (`inherits_initializers`), and their `convenience` ones
 * only when it overrides all of the designated ones (`inherits_convenience_initializers`). A
 * class with no superclass, or one that inherits them, keeps all.
 */
static uint32_t
without_uninherited_designated(Bind *bind, uint32_t type_name, uint32_t *targets, uint32_t count) {
    if (superclass_named(bind, type_name) == MSF_SEMA_NO_NAME ||
        inherits_initializers(bind, type_name)) {
        return count;
    }

    bool keeps_convenience = inherits_convenience_initializers(bind, type_name);
    uint32_t kept = 0;
    for (uint32_t k = 0; k < count; k++) {
        bool uninherited = false;
        uint32_t owner =
            targets[k] == MSF_SEMA_OUTSIDE ? MSF_SEMA_NO_NAME : target_owner_name(bind, targets[k]);
        for (uint32_t superclass = superclass_named(bind, type_name), hops = 0;
             superclass != MSF_SEMA_NO_NAME && hops < SUPERCLASS_LIMIT && !uninherited;
             superclass = superclass_named(bind, superclass), hops++) {
            uninherited = superclass == owner &&
                          (!keeps_convenience || !target_is_convenience(bind, targets[k]));
        }
        if (!uninherited) {
            targets[kept++] = targets[k];
        }
    }
    return kept;
}


/*
 * A member's candidates on a type: the declarations of `name` found on the owners of `base`
 * (member_owners), each once, written into targets[] (at most `room`); returns how many. `at` is
 * the node it is looked up from (NONE: anywhere). *meta is set when `base` is a metatype: the
 * member is looked up on the type itself (`Int.max`), not on a value of it. *open is set when the
 * set may have more than were written: a type whose members are not all known, or more than
 * `room` of them. An initializer's candidates leave out those a class does not inherit
 * (without_uninherited_designated). The lookup's own targets are let go of afterwards.
 */
uint32_t members_on(
    Solver *solver,
    uint32_t base,
    uint32_t name,
    uint32_t at,
    U32Buf *targets,
    bool *open,
    bool *meta
) {
    Bind *bind = solver->bind;
    u32_buf_clear(targets);
    base = follow_bindings(solver, base);
    *open = false;
    *meta = false;
    if (base != NONE && solver->types[base].kind == TYPE_METATYPE) {
        *meta = true;
        base = follow_bindings(solver, type_arg(solver, base, 0));
    }
    if (base == NONE) {
        return 0;
    }

    uint32_t owners[BOUNDS_ROOM];
    uint32_t nowners = member_owners(solver, base, at, owners, BOUNDS_ROOM, open);
    for (uint32_t i = 0; i < nowners; i++) {
        size_t targets_before = bind->out->ntargets; /* the lookup's targets: read, then let go */
        MsfSemaRef lookup = { .name = name, .first = (uint32_t)targets_before, .leaf = UINT32_MAX };
        bool known = false, owner_open = false;
        if (look_in_types(bind, solver->chains, owners[i], &lookup, &owner_open, &known)) {
            for (uint32_t k = 0; k < lookup.count; k++) {
                uint32_t target = bind->out->targets[lookup.first + k];
                bool seen = target == MSF_SEMA_OUTSIDE;
                const uint32_t *cur = u32_buf_cdata(targets);
                for (uint32_t j = 0; j < targets->count && !seen; j++) {
                    seen = cur[j] == target;
                }
                if (!seen && !u32_buf_push(targets, target, &solver->out_of_memory)) {
                    break;
                }
            }
        }
        *open |= owner_open;
        bind->out->ntargets = targets_before;
    }

    if (init_name(bind, name) && solver->types[base].kind == TYPE_NOMINAL) {
        targets->count = without_uninherited_designated(
            bind, solver->types[base].name, u32_buf_data(targets), targets->count
        );
    }
    return targets->count;
}


/* ── Literals: may one be of a type ────────────────────────────────────── */

/*
 * Is a literal excluded where a candidate's own type parameter is (`place`, a variable with the
 * parameter's constraint P: `T: P`)? It is when P reaches none of the protocols the literal may
 * be of (`as`: a float literal for `BinaryFloatingPoint` may, a string literal for
 * `BinaryInteger` may not) and the literal's own type does not reach P either (`"s"` where `T:
 * BinaryInteger` is). False when it may be one, or when that is not known.
 */
static bool
literal_excluded_by_bound(Solver *solver, const MsfSemaLiteral *rule, MsfSemaList as, uint32_t place) {
    Bind *bind = solver->bind;
    const SolverType *place_type = &solver->types[place];
    uint32_t literal_type_name_id = literal_type_name(bind, rule);
    if (place_type->kind != TYPE_VARIABLE || solver->vars[place_type->as.var.info].bound == MSF_SEMA_NO_NAME ||
        literal_type_name_id == MSF_SEMA_NO_NAME) {
        return false;
    }

    bool open = false;
    if (type_reaches(bind, solver->vars[place_type->as.var.info].bound, as, &open) || open) {
        return false;
    }
    return !type_reaches_name(bind, literal_type_name_id, solver->vars[place_type->as.var.info].bound, &open) && !open;
}


/*
 * May the argument `arg`, when it is a literal (a variable of a literal rule), be of the
 * parameter's type? The literal's rule says which types it may be (unify.c literal_place: its
 * `as`, narrowed by its node's text when `arg_node` is the literal itself), and an optional
 * parameter is tried as what it wraps, as the rules say. A collection literal answers for its
 * elements, deep (`["a"]` for `[Int8]`): the least of their answers (NO < MAY < YES). An argument
 * that is no literal says nothing against the parameter: LITERAL_YES. Past TYPE_DEPTH_LIMIT the
 * answer is LITERAL_MAY.
 */
LiteralFit
literal_fits(Solver *solver, uint32_t arg, uint32_t param, uint32_t arg_node, int depth) {
    Bind *bind = solver->bind;
    arg = follow_bindings(solver, arg), param = follow_bindings(solver, param);
    OptIndex literal = type_lit_of(solver, &solver->types[arg]);
    if (!opt_has(literal)) {
        return LITERAL_YES;
    }
    if (depth > TYPE_DEPTH_LIMIT) {
        return LITERAL_MAY;
    }

    if (solver->types[arg].kind == TYPE_VARIABLE) { /* `f("s")`: a parameter a string literal may be */
        uint32_t lit_index = opt_get(literal);
        const MsfSemaLiteral *rule = &bind->rules->literals[lit_index];
        MsfSemaList as = literal_protocols(solver, arg, lit_index, arg_node);
        uint32_t place = param;
        LiteralFit fit = literal_place(solver, rule, as, &place);
        if (fit == LITERAL_MAY && literal_excluded_by_bound(solver, rule, as, place)) {
            fit = LITERAL_NO;
        }
        bool top_place =
            (solver->types[place].kind == TYPE_NOMINAL ||
             (solver->types[place].kind == TYPE_EXISTENTIAL && !solver->types[place].nargs)) &&
            top_name(solver, solver->types[place].name);
        return fit == LITERAL_NO && top_place ? LITERAL_YES : fit;
    }

    while (solver->types[param].kind == TYPE_OPTIONAL && convert_unwraps(solver, arg, param)) {
        param = follow_bindings(solver, type_arg(solver, param, 0)); /* `[0, 1]` where `[UInt32]?` is */
    }
    LiteralFit least = LITERAL_YES;
    if (collection_literal_of(solver, arg, param) &&
        solver->types[param].nargs == solver->types[arg].nargs) {
        for (uint32_t i = 0; i < solver->types[arg].nargs && least != LITERAL_NO; i++) {
            LiteralFit element = literal_fits(
                solver, type_arg(solver, arg, i), type_arg(solver, param, i), NONE, depth + 1
            );
            least = element < least ? element : least;
        }
    }
    return least;
}


/* May the literal (a type with lit_of; any other type: yes) be of the place's type (literal_fits)? */
bool literal_may_take(Solver *solver, uint32_t literal, uint32_t place) {
    return literal_fits(solver, literal, place, NONE, 0) != LITERAL_NO;
}


/* ── Where the chosen's arguments go ───────────────────────────────────── */

/*
 * The type an argument of parameter `index` of the function type `fn` goes into: the parameter's
 * type. A parameter passed by name (`signature … byname`) takes the result of its function type
 * instead (`() -> Bool`: a Bool).
 */
uint32_t argument_place(Solver *solver, uint32_t fn, const MsfSemaParam *params, uint32_t index) {
    uint32_t place = type_arg(solver, fn, index);
    uint32_t resolved = follow_bindings(solver, place);
    if ((params[index].flags & MSF_SEMA_PARAM_BYNAME) && solver->types[resolved].kind == TYPE_FUNCTION &&
        solver->types[resolved].nargs == 1) {
        return type_arg(solver, resolved, 0);
    }
    return place;
}


/*
 * Notes a closure (`value`, a node) given where a function type is (`place`, maybe an optional
 * of one) in Bind.closure_places, for the checks that run once all is solved: whether the
 * function may run concurrently, its effects, and who placed it. `given` is the target of the
 * declaration whose parameter the closure is (NULL: no declaration's, `let f: @Sendable () ->
 * Void = { … }`); ClosurePlace.by keeps it as target + CONCURRENT_BY, CONCURRENT_UNKNOWN when it
 * does not fit that encoding. Nothing is noted for a value that is no closure, a place that is no
 * function, or a function isolated to what an attribute names. The array is made at the first
 * note; when memory runs out, Solver.out_of_memory is set.
 */
void note_closure_place(Solver *solver, uint32_t value, uint32_t place, const uint32_t *given) {
    Bind *bind = solver->bind;
    if (solver->probing_closure || value == NONE || value >= bind->tree->nnodes ||
        !is_closure_kind(bind, node(bind, value)->kind)) {
        return;
    }

    uint32_t wanted = follow_bindings(solver, place);
    while (solver->types[wanted].kind == TYPE_OPTIONAL) {
        wanted = follow_bindings(solver, type_arg(solver, wanted, 0));
    }
    if (solver->types[wanted].kind != TYPE_FUNCTION || solver->types[wanted].as.fn.isolated) {
        return; /* (`@MainActor () -> Void`: the closure isolated to it, not as any place says) */
    }

    if (!bind->closure_places &&
        !(bind->closure_places = new_zeroed_array(bind->tree->nnodes, sizeof *bind->closure_places))) {
        solver->out_of_memory = true;
        return;
    }
    const SolverType *function = &solver->types[wanted];
    bind->closure_places[value] =
        (ClosurePlace){ .by = !given                                ? CONCURRENT_UNGIVEN
                              : *given > UINT32_MAX - CONCURRENT_BY ? CONCURRENT_UNKNOWN /* (outside) */
                                                                    : *given + CONCURRENT_BY,
                        .concurrent = function->as.fn.concurrent,
                        .effects_known = function->as.fn.effects_known,
                        .effects = function->as.fn.effects };
}


/*
 * The type argument `arg_index` goes into (argument_place). A parameter pack (`input: repeat
 * each T`) takes all the arguments that go to it, one element each: argument `arg_index` goes
 * into its own element, the one at its position among them. When `bind_pack` is set (the chosen
 * candidate applied), a pack not bound yet is bound now to a tuple of new variables, as many as
 * those arguments (`Ev(c: 1, input: 2, "b")`: T is the pack of (Int, String)). When it is not (a
 * candidate tried), the pack is left alone and the argument goes into a new variable. Returns
 * Solver.error_type when the pack has no element at that position.
 */
uint32_t pack_slot(
    Solver *solver,
    uint32_t fn,
    const MsfSemaParam *params,
    const uint32_t *param_of,
    uint32_t nargs,
    uint32_t arg_index,
    bool bind_pack
) {
    uint32_t place = argument_place(solver, fn, params, param_of[arg_index]),
             pack = follow_bindings(solver, place);
    if (solver->types[pack].kind == TYPE_VARIABLE && solver->vars[solver->types[pack].as.var.info].pack && !bind_pack) {
        return new_variable(solver); /* (a candidate tried: its pack, maybe the base's, is not bound) */
    }

    if (solver->types[pack].kind == TYPE_VARIABLE && solver->vars[solver->types[pack].as.var.info].pack) { /* one element each */
        U32Buf parts = { 0 }, labels = { 0 };
        for (uint32_t j = 0; j < nargs; j++) {
            if (param_of[j] == param_of[arg_index]) {
                if (!u32_buf_push(&labels, MSF_SEMA_NO_NAME, &solver->out_of_memory) ||
                    !u32_buf_push(&parts, new_variable(solver), &solver->out_of_memory)) {
                    u32_buf_free(&parts);
                    u32_buf_free(&labels);
                    return place;
                }
            }
        }
        uint32_t tuple = make_type(
            solver, TYPE_TUPLE,
            tuple_labels_name(solver->bind, u32_buf_cdata(&labels), labels.count),
            u32_buf_cdata(&parts), parts.count
        );
        u32_buf_free(&parts);
        u32_buf_free(&labels);
        if (tuple == solver->error_type) {
            return place;
        }
        solver->types[tuple].as.tuple.pack = true;
        SOLVER_SET_TYPE_U32(solver, pack, as.var.binding, tuple);
        pack = tuple;
    }
    if (solver->types[pack].kind != TYPE_TUPLE || !solver->types[pack].as.tuple.pack) {
        return place;
    }

    uint32_t position = 0;
    for (uint32_t j = 0; j < arg_index; j++) {
        position += param_of[j] == param_of[arg_index];
    }
    return position < solver->types[pack].nargs ? type_arg(solver, pack, position) : solver->error_type;
}


/*
 * Binds each parameter pack of the chosen's function type `fn` that is still unbound (no
 * argument went to it, so pack_slot never bound it) to an empty pack (`Ev(c: "k")`: none).
 */
void empty_packs(Solver *solver, uint32_t fn, const MsfSemaParam *params, uint32_t nparams) {
    for (uint32_t i = 0; i < nparams && i + 1 < solver->types[follow_bindings(solver, fn)].nargs; i++) {
        uint32_t pack = follow_bindings(solver, argument_place(solver, fn, params, i));
        if (solver->types[pack].kind != TYPE_VARIABLE || !solver->vars[solver->types[pack].as.var.info].pack) {
            continue;
        }
        uint32_t tuple =
            make_type(solver, TYPE_TUPLE, tuple_labels_name(solver->bind, NULL, 0), NULL, 0);
        if (tuple == solver->error_type) {
            continue;
        }
        solver->types[tuple].as.tuple.pack = true;
        SOLVER_SET_TYPE_U32(solver, pack, as.var.binding, tuple);
    }
}


typedef struct {
    uint32_t var;
    uint32_t count;
} PackLength;

static bool arg_is_symbolic_pack(Solver *solver, uint32_t arg_type) {
    arg_type = follow_bindings(solver, arg_type);
    const SolverType *st = &solver->types[arg_type];
    if (st->kind == TYPE_PACK_EXPANSION ||
        (st->kind == TYPE_PARAMETER && st->as.param.pack) ||
        (st->kind == TYPE_VARIABLE && solver->vars[st->as.var.info].pack)) {
        return true;
    }
    return st->kind == TYPE_TUPLE && st->as.tuple.pack && !is_concrete_pack_tuple(solver, arg_type);
}

static uint32_t find_pack_length(const PackLength *lens, uint32_t nlens, uint32_t var, bool *found) {
    for (uint32_t i = 0; i < nlens; i++) {
        if (lens[i].var == var) {
            *found = true;
            return lens[i].count;
        }
    }
    *found = false;
    return 0;
}

static bool check_pattern_pack_lengths(
    Solver *solver,
    uint32_t type,
    const PackLength *lens,
    uint32_t nlens,
    uint32_t *ref_var,
    uint32_t *ref_count,
    uint32_t *mismatch_var,
    int depth
) {
    if (depth > TYPE_DEPTH_LIMIT) {
        return false;
    }
    type = follow_bindings(solver, type);
    const SolverType *st = &solver->types[type];
    if (st->kind == TYPE_PACK_EXPANSION) {
        return false;
    }
    if (st->kind == TYPE_VARIABLE && solver->vars[st->as.var.info].pack) {
        bool found = false;
        uint32_t len = find_pack_length(lens, nlens, type, &found);
        if (found) {
            if (*ref_var == NONE) {
                *ref_var = type;
                *ref_count = len;
            } else if (*ref_count != len) {
                *mismatch_var = type;
                return true;
            }
        }
        return false;
    }
    if (st->kind == TYPE_TUPLE && st->as.tuple.pack && is_concrete_pack_tuple(solver, type)) {
        if (*ref_var == NONE) {
            *ref_var = type;
            *ref_count = st->nargs;
        } else if (*ref_count != st->nargs) {
            *mismatch_var = type;
            return true;
        }
        return false;
    }
    for (uint32_t i = 0; i < st->nargs; i++) {
        if (check_pattern_pack_lengths(
                solver, type_arg(solver, type, i), lens, nlens, ref_var, ref_count, mismatch_var,
                depth + 1
            )) {
            return true;
        }
    }
    return false;
}

static bool scan_expansion_pack_shapes(
    Solver *solver,
    uint32_t type,
    const PackLength *lens,
    uint32_t nlens,
    uint32_t *first_var_out,
    uint32_t *second_var_out,
    int depth
) {
    if (depth > TYPE_DEPTH_LIMIT) {
        return false;
    }
    type = follow_bindings(solver, type);
    const SolverType *st = &solver->types[type];
    if (st->kind == TYPE_PACK_EXPANSION && st->nargs == 1) {
        uint32_t ref_var = NONE, ref_count = 0, mismatch_var = NONE;
        if (check_pattern_pack_lengths(
                solver, type_arg(solver, type, 0), lens, nlens, &ref_var, &ref_count,
                &mismatch_var, 0
            )) {
            if (first_var_out) {
                *first_var_out = ref_var;
            }
            if (second_var_out) {
                *second_var_out = mismatch_var;
            }
            return true;
        }
        return scan_expansion_pack_shapes(
            solver, type_arg(solver, type, 0), lens, nlens, first_var_out, second_var_out, depth + 1
        );
    }
    for (uint32_t i = 0; i < st->nargs; i++) {
        if (scan_expansion_pack_shapes(
                solver, type_arg(solver, type, i), lens, nlens, first_var_out, second_var_out,
                depth + 1
            )) {
            return true;
        }
    }
    return false;
}

/*
 * Checks whether a call supplies concrete argument counts that violate same-shape pack
 * requirements of `fn`: either two pack parameters referencing the same pack variable receive
 * different concrete counts, or two pack variables appearing together inside a pack expansion
 * in `fn`'s signature receive different concrete counts. Symbolic forwarded pack arguments
 * (`repeat each xs`) are treated as unknown length and never trigger a mismatch.
 */
bool pack_call_shape_mismatch(
    Solver *solver,
    uint32_t fn,
    const MsfSemaParam *params,
    uint32_t nparams,
    const ConstraintArg *args,
    uint32_t nargs,
    const uint32_t *param_of,
    uint32_t *first_var_out,
    uint32_t *second_var_out
) {
    fn = follow_bindings(solver, fn);
    const SolverType *fn_type = &solver->types[fn];
    if (fn_type->kind != TYPE_FUNCTION) {
        return false;
    }

    PackLength lens[32];
    uint32_t nlens = 0;
    for (uint32_t p = 0; p < nparams && p + 1 < fn_type->nargs; p++) {
        uint32_t place = follow_bindings(solver, argument_place(solver, fn, params, p));
        const SolverType *pt = &solver->types[place];
        bool is_pack_var = pt->kind == TYPE_VARIABLE && solver->vars[pt->as.var.info].pack;
        bool is_bound_pack = pt->kind == TYPE_TUPLE && pt->as.tuple.pack &&
                             is_concrete_pack_tuple(solver, place);
        if (!is_pack_var && !is_bound_pack) {
            continue;
        }

        uint32_t count = 0;
        bool symbolic = false;
        for (uint32_t j = 0; j < nargs; j++) {
            if (param_of[j] == p) {
                if (arg_is_symbolic_pack(solver, args[j].t)) {
                    symbolic = true;
                    break;
                }
                count++;
            }
        }
        if (symbolic) {
            continue;
        }
        if (is_bound_pack) {
            if (count != pt->nargs) {
                if (first_var_out) {
                    *first_var_out = place;
                }
                if (second_var_out) {
                    *second_var_out = place;
                }
                return true;
            }
            continue;
        }

        bool found = false;
        uint32_t prev = find_pack_length(lens, nlens, place, &found);
        if (found) {
            if (prev != count) {
                if (first_var_out) {
                    *first_var_out = place;
                }
                if (second_var_out) {
                    *second_var_out = place;
                }
                return true;
            }
        } else if (nlens < sizeof lens / sizeof *lens) {
            lens[nlens++] = (PackLength){ .var = place, .count = count };
        }
    }

    if (!nlens) {
        return false;
    }
    return scan_expansion_pack_shapes(
        solver, fn, lens, nlens, first_var_out, second_var_out, 0
    );
}


/* ── Result expectation & literal/collection placement ─────────────────── */

/*
 * Does a candidate's value go with what is expected of the choice's result (`expected`, known)?
 * It converts to the expected type; but when the result is an assignment's target
 * (SolverType.assigned), the value assigned converts to it instead. converts_to's answer: 1 yes,
 * 0 no, -1 not known.
 */
int candidate_result_converts(
    Solver *solver, uint32_t result, uint32_t candidate_value, uint32_t expected
) {
    return type_is_assigned(solver, &solver->types[follow_bindings(solver, result)])
               ? converts_to(solver, expected, candidate_value, -1, 0)
               : converts_to(solver, candidate_value, expected, -1, 0);
}


/*
 * The type a choice's result is expected to be: the result itself when it is known, else what its
 * place expects (SolverType.expect). Without one, the place a conversion of it goes into when that
 * is known by now (`r.d = digs.reversed()`: r.d chosen this round, before the conversion is
 * stepped), followed through at most CHAIN_LIMIT such conversions (`c ? s.reversed() : s` where an
 * `[Int]` is). A variable when nothing is expected yet.
 */
uint32_t expected_of(Solver *solver, uint32_t result) {
    uint32_t type = follow_bindings(solver, result);
    if (solver->types[type].kind == TYPE_VARIABLE && opt_has(solver->vars[solver->types[type].as.var.info].expect)) {
        return follow_bindings(solver, opt_get(solver->vars[solver->types[type].as.var.info].expect));
    }
    for (int hop = 0;
         hop < CHAIN_LIMIT && solver->types[type].kind == TYPE_VARIABLE &&
         opt_has(solver->vars[solver->types[type].as.var.info].into);
         hop++) {
        type = follow_bindings(solver, opt_get(solver->vars[solver->types[type].as.var.info].into));
    }
    return type;
}


/*
 * Is the value a literal not typed yet, the result of literals (SolverType.of_literals), or a
 * variable that every value converting into it makes one (`c ? 1 : 0`'s join: what its place says
 * too)? A variable no conversion goes into is not. Past CHAIN_LIMIT conversions: no.
 */
bool made_of_literals(Solver *solver, uint32_t value, int depth) {
    const SolverType *resolved = &solver->types[follow_bindings(solver, value)];
    if (resolved->kind != TYPE_VARIABLE || solver->vars[resolved->as.var.info].awaited) {
        return false;
    }
    if (opt_has(solver->vars[resolved->as.var.info].lit_of) || solver->vars[resolved->as.var.info].of_literals) {
        return true;
    }
    if (depth > CHAIN_LIMIT) {
        return false;
    }

    bool any_conversion = false;
    for (uint32_t solving_at = 0, i; next_solving(solver, &solving_at, &i);) {
        const Constraint *conversion = &solver->constraints[i];
        if (conversion->kind != CONSTRAINT_CONVERT || conversion->done ||
            follow_bindings(solver, conversion->as.convert.want) != follow_bindings(solver, value) ||
            follow_bindings(solver, conversion->as.convert.have) == follow_bindings(solver, value)) {
            continue;
        }
        if (!made_of_literals(solver, conversion->as.convert.have, depth + 1)) {
            return false;
        }
        any_conversion = true;
    }
    return any_conversion;
}


/*
 * Is the argument a literal not typed yet (a variable of a literal rule) going where a named type
 * other than its rule's own type is (`rank by literal`: `f(1)` of `f(_: Double)`)? An optional
 * parameter is looked at for what it wraps. A literal already typed is not.
 */
bool candidate_literal_not_own(Solver *solver, uint32_t arg, uint32_t param) {
    Bind *bind = solver->bind;
    arg = follow_bindings(solver, arg), param = follow_bindings(solver, param);
    OptIndex literal = type_lit_of(solver, &solver->types[arg]);
    while (solver->types[param].kind == TYPE_OPTIONAL) {
        param = follow_bindings(solver, type_arg(solver, param, 0));
    }
    if (!opt_has(literal) || solver->types[arg].kind != TYPE_VARIABLE ||
        solver->types[param].kind != TYPE_NOMINAL) {
        return false;
    }

    const MsfSemaLiteral *rule = &bind->rules->literals[opt_get(literal)];
    return !vocab_equals_name(
        bind, bind->rules->literal_text_vocab[rule - bind->rules->literals],
        solver->types[param].name
    );
}


/*
 * Is the argument a `none` leaf (`nil`, whose own type is an optional) going where a named type
 * is that only adopts it, no optional (`rank by literal`)? Unlike a literal's, its type is known
 * from the start.
 */
bool candidate_none_not_own(Solver *solver, uint32_t arg, uint32_t param) {
    arg = follow_bindings(solver, arg), param = follow_bindings(solver, param);
    return type_is_none(&solver->types[arg]) && solver->types[param].kind == TYPE_NOMINAL;
}


/*
 * Does an argument that is no optional go into an optional parameter, wrapped (`rank by exact`:
 * `x` where `T?` is)? A literal not typed yet counts as no optional: its type is its rule's, which
 * the optional wraps (`x ?? 0` of `??(T?, T?)`).
 */
bool candidate_wraps_into(Solver *solver, uint32_t arg, uint32_t param) {
    arg = follow_bindings(solver, arg), param = follow_bindings(solver, param);
    bool not_optional = solver->types[arg].kind == TYPE_VARIABLE
                            ? opt_has(solver->vars[solver->types[arg].as.var.info].lit_of)
                            : solver->types[arg].kind != TYPE_OPTIONAL;
    return not_optional && solver->types[param].kind == TYPE_OPTIONAL;
}


/*
 * A collection literal going where a type its rule may be is (collection_literal_of: `["a": x]`
 * where `KeyValuePairs<String, Any>` is), an optional parameter looked through as the rules
 * unwrap it: do its elements each convert to the place's arguments? ARGUMENT_UNFIT when one
 * surely does not, ARGUMENT_NOT_KNOWN when one is not known, else ARGUMENT_FITS.
 * ARGUMENT_NOT_THAT_KIND: the argument is no such literal.
 */
ArgumentFit candidate_collection_converts(Solver *solver, uint32_t arg, uint32_t param) {
    arg = follow_bindings(solver, arg), param = follow_bindings(solver, param);
    while (solver->types[param].kind == TYPE_OPTIONAL && convert_unwraps(solver, arg, param)) {
        param = follow_bindings(solver, type_arg(solver, param, 0));
    }
    if (!collection_literal_of(solver, arg, param)) {
        return ARGUMENT_NOT_THAT_KIND;
    }
    if (solver->types[param].nargs != solver->types[arg].nargs) {
        return ARGUMENT_FITS;
    }

    ArgumentFit all = ARGUMENT_FITS;
    for (uint32_t i = 0; i < solver->types[arg].nargs && all != ARGUMENT_UNFIT; i++) {
        uint32_t from = type_arg(solver, arg, i), to = type_arg(solver, param, i);
        MatchResult eq = alike_checked(solver, from, to, 0);
        int part = eq == MATCH_OK      ? ARGUMENT_FITS
                   : eq == MATCH_LIMIT ? ARGUMENT_LIMIT
                                       : converts_to(solver, from, to, -1, 0);
        if (part == ARGUMENT_UNFIT) {
            all = ARGUMENT_UNFIT;
        } else if (part == ARGUMENT_LIMIT || all == ARGUMENT_LIMIT) {
            all = ARGUMENT_LIMIT;
        } else if (part < 0) {
            all = ARGUMENT_NOT_KNOWN;
        }
    }
    return all;
}
