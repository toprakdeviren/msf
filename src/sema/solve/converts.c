/*
 * converts.c
 *
 * Rule-table `when convert` dispatch and structural conversion queries:
 * `converts_to`, tuple label reordering (`tuple_reorder`, `convert_reorders`),
 * function part variance/tuple-splatting (`function_part`, `convert_parts`),
 * optional promotion (`promotes`, `convert_unwraps`, `place_unwraps`),
 * protocol/superclass reachability, type erasure, and metatype subtyping.
 */

#include "internal.h"


enum {
    CONVERTS_MAX_DEPTH = 12,
    MENTIONS_MAX_DEPTH = 8
};

static int reaches_converts(Solver *solver, uint32_t have, uint32_t want);


/* ============================================================================
 * STRUCTURAL SHAPES AND RULE PREDICATES FOR `when convert`
 * ============================================================================ */

uint32_t erased_protocol(Bind *bind, uint32_t name) {
    const MsfSemaList pairs = bind->rules->erases;

    for (uint32_t i = 0; i + 1 < pairs.n; i += 2) {
        if (vocab_slot_equals_name(bind, pairs.at + i, name)) {
            return spelling_name(bind, pairs, i + 1);
        }
    }
    return MSF_SEMA_NO_NAME;
}

bool top_name(Solver *solver, uint32_t name) {
    return spelled_in(solver->bind, solver->bind->rules->tops, name);
}

static bool type_is_top_target(Solver *solver, const SolverType *type) {
    return (type->kind == TYPE_NOMINAL || (type->kind == TYPE_EXISTENTIAL && type->nargs == 0)) &&
           top_name(solver, type->name);
}

bool concrete_name(Bind *bind, uint32_t name) {
    uint32_t kind;
    bool final;
    if (!kind_of_type(bind, name, &kind, &final)) {
        return false;
    }

    return !name_is_protocol_kind(bind, kind);
}

static bool sealed_name(Bind *bind, uint32_t name) {
    uint32_t kind;
    bool final;
    if (!kind_of_type(bind, name, &kind, &final)) {
        return false;
    }

    return spelled_in(bind, bind->rules->all_sealed_kinds, kind);
}

bool interconverts_pair(Bind *bind, uint32_t have, uint32_t want) {
    const MsfSemaList pairs = bind->rules->interconverts;
    for (uint32_t i = 0; i + 1 < pairs.n; i += 2) {
        uint32_t slot_a = pairs.at + i;
        uint32_t slot_b = pairs.at + i + 1;
        if ((vocab_slot_equals_name(bind, slot_a, have) &&
             vocab_slot_equals_name(bind, slot_b, want)) ||
            (vocab_slot_equals_name(bind, slot_b, have) &&
             vocab_slot_equals_name(bind, slot_a, want))) {
            return true;
        }
    }
    return false;
}

static MatchResult ordered_place_pair(
    Solver *solver, const MsfSemaList pairs, uint32_t have, uint32_t want
) {
    Bind *bind = solver->bind;
    const SolverType *ht = &solver->types[have], *wt = &solver->types[want];
    MatchResult best = MATCH_FAIL;
    for (uint32_t i = 0; i + 1 < pairs.n; i += 2) {
        if (!vocab_slot_equals_name(bind, pairs.at + i, ht->name) ||
            !vocab_slot_equals_name(bind, pairs.at + i + 1, wt->name)) {
            continue;
        }
        if (wt->nargs == 0) {
            return MATCH_OK;
        }
        if (ht->nargs != wt->nargs) {
            continue;
        }
        MatchResult args_res = MATCH_OK;
        for (uint32_t k = 0; args_res != MATCH_FAIL && k < wt->nargs; k++) {
            MatchResult part =
                alike_checked(solver, type_arg(solver, have, k), type_arg(solver, want, k), 0);
            if (part == MATCH_FAIL) {
                args_res = MATCH_FAIL;
            } else if (part == MATCH_LIMIT) {
                args_res = MATCH_LIMIT;
            }
        }
        if (args_res == MATCH_OK) {
            return MATCH_OK;
        }
        if (args_res == MATCH_LIMIT) {
            best = MATCH_LIMIT;
        }
    }
    return best;
}

static MatchResult converts_pair(Solver *solver, int32_t rule, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    const SolverType *ht = &solver->types[have], *wt = &solver->types[want];
    if (ht->kind != TYPE_NOMINAL || wt->kind != TYPE_NOMINAL || ht->name == wt->name) {
        return MATCH_FAIL;
    }
    if (!ht->nargs && !wt->nargs && interconverts_pair(bind, ht->name, wt->name)) {
        return MATCH_OK;
    }
    if (rule >= 0 && (uint32_t)rule < bind->rules->nconverts) {
        return ordered_place_pair(solver, bind->rules->converts[rule].pairs, have, want);
    }
    return MATCH_FAIL;
}

const uint8_t *tuple_label(Bind *bind, const SolverType *tuple, uint32_t i, uint32_t *length) {
    MsfSemaTy shape = ty_plain(MSF_SEMA_TY_TUPLE, tuple->name);
    return msf_sema_tuple_label(bind->names, shape, i, length);
}

static bool labels_differ(Solver *solver, const SolverType *have_type, const SolverType *want_type) {
    if (have_type->kind != TYPE_TUPLE || want_type->kind != TYPE_TUPLE ||
        have_type->nargs != want_type->nargs) {
        return false;
    }

    for (uint32_t i = 0; i < have_type->nargs; i++) {
        uint32_t have_length, want_length;
        const uint8_t *have_label = tuple_label(solver->bind, have_type, i, &have_length);
        const uint8_t *want_label = tuple_label(solver->bind, want_type, i, &want_length);
        if (have_label && want_label && !same_bytes(have_label, have_length, want_label, want_length)) {
            return true;
        }
    }
    return false;
}

bool tuple_reorder(Solver *solver, uint32_t have, uint32_t want, U32Buf *order) {
    const SolverType *source = &solver->types[have], *destination = &solver->types[want];
    uint32_t count = source->nargs;
    if (source->kind != TYPE_TUPLE || destination->kind != TYPE_TUPLE ||
        source->as.tuple.pack || destination->as.tuple.pack ||
        count != destination->nargs || count < 2 || source->name == destination->name) {
        return false;
    }

    BoolBuf used = { 0 };
    if (!u32_buf_reserve(order, count, &solver->out_of_memory) ||
        !bool_buf_reserve(&used, count, &solver->out_of_memory)) {
        bool_buf_free(&used);
        return false;
    }
    uint32_t *indices = u32_buf_data(order);
    bool *taken = bool_buf_data(&used);
    memset(taken, 0, count * sizeof *taken);
    for (uint32_t to = 0; to < count; to++) {
        indices[to] = NONE;
        uint32_t to_length;
        const uint8_t *label = tuple_label(solver->bind, destination, to, &to_length);
        if (!label) {
            continue;
        }
        for (uint32_t from = 0; from < count; from++) {
            uint32_t from_length;
            const uint8_t *candidate = tuple_label(solver->bind, source, from, &from_length);
            if (!taken[from] && candidate && same_bytes(candidate, from_length, label, to_length)) {
                indices[to] = from;
                taken[from] = true;
                break;
            }
        }
    }
    bool moved = false;
    uint32_t next = 0;
    for (uint32_t to = 0; to < count; to++) {
        if (indices[to] == NONE) {
            while (taken[next]) {
                next++;
            }
            uint32_t length;
            if (tuple_label(solver->bind, source, next, &length) &&
                tuple_label(solver->bind, destination, to, &length)) {
                bool_buf_free(&used);
                return false;
            }
            indices[to] = next++;
        }
        moved |= indices[to] != to;
    }
    bool_buf_free(&used);
    order->count = moved ? count : 0;
    return moved;
}

static bool spreads(Solver *solver, uint32_t have, uint32_t want) {
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    if (have_type->kind != TYPE_FUNCTION || want_type->kind != TYPE_FUNCTION || want_type->nargs != 2 ||
        have_type->nargs < 3) {
        return false;
    }

    const SolverType *parameter = &solver->types[follow_bindings(solver, type_arg(solver, want, 0))];
    return parameter->kind == TYPE_TUPLE && parameter->nargs == have_type->nargs - 1;
}

bool function_part(
    Solver *solver, uint32_t have, uint32_t want, bool spread, uint32_t i, uint32_t *from, uint32_t *to
) {
    bool result = i + 1 == solver->types[follow_bindings(solver, have)].nargs;

    if (result) {
        *from = type_arg(solver, have, i);
        *to = type_arg(solver, want, solver->types[follow_bindings(solver, want)].nargs - 1);
    } else {
        *from = spread ? type_arg(solver, follow_bindings(solver, type_arg(solver, want, 0)), i)
                       : type_arg(solver, want, i);
        *to = type_arg(solver, have, i);
    }
    return result;
}

static bool type_is_abstract(const SolverType *type) {
    return type_is_param_like(type) || type->kind == TYPE_OPAQUE;
}

static bool type_is_nominal_or_proto(const SolverType *type) {
    return type->kind == TYPE_NOMINAL || (type->kind == TYPE_EXISTENTIAL && type->nargs > 0);
}

static bool mentions_parameter(Solver *solver, uint32_t type, int depth) {
    type = follow_bindings(solver, type);
    if (type_is_abstract(&solver->types[type]) || depth > MENTIONS_MAX_DEPTH) {
        return true;
    }

    for (uint32_t i = 0; i < solver->types[type].nargs; i++) {
        if (mentions_parameter(solver, type_arg(solver, type, i), depth + 1)) {
            return true;
        }
    }
    return false;
}

static bool abstract_has_bound(Solver *solver, uint32_t id) {
    const SolverType *t = &solver->types[id];
    if (t->kind == TYPE_OPAQUE) {
        return t->nargs > 0;
    }
    if (type_bound(solver, t) != MSF_SEMA_NO_NAME) {
        return true;
    }
    if ((t->kind == TYPE_PARAMETER || t->kind == TYPE_DYNAMIC_SELF) && opt_has(type_seen_at(t))) {
        uint32_t bounds[4];
        bool open = false;
        return parameter_bounds(
                   solver, t->name, MSF_SEMA_NO_NAME, opt_get(type_seen_at(t)), bounds, 4, &open
               ) > 0;
    }
    return false;
}


/* ============================================================================
 * `when convert` CELL DISPATCH AND LINE EVALUATION
 * ============================================================================ */

enum {
    CONVERT_KIND_BITS = MSF_SEMA_CV_HAVE_OPTIONAL | MSF_SEMA_CV_WANT_OPTIONAL |
                        MSF_SEMA_CV_HAVE_PARAMETER | MSF_SEMA_CV_WANT_PARAMETER |
                        MSF_SEMA_CV_HAVE_NOMINAL | MSF_SEMA_CV_HAVE_FUNCTION |
                        MSF_SEMA_CV_WANT_FUNCTION | MSF_SEMA_CV_HAVE_TUPLE |
                        MSF_SEMA_CV_WANT_TUPLE | MSF_SEMA_CV_HAVE_NONE
};

static inline uint32_t convert_kind_mask(const SolverType *have_type, const SolverType *want_type) {
    uint32_t mask = 0;
    if (have_type->kind == TYPE_OPTIONAL) {
        mask |= MSF_SEMA_CV_HAVE_OPTIONAL;
    }
    if (want_type->kind == TYPE_OPTIONAL) {
        mask |= MSF_SEMA_CV_WANT_OPTIONAL;
    }
    if (type_is_abstract(have_type)) {
        mask |= MSF_SEMA_CV_HAVE_PARAMETER;
    }
    if (type_is_abstract(want_type)) {
        mask |= MSF_SEMA_CV_WANT_PARAMETER;
    }
    if (type_is_nominal_or_proto(have_type)) {
        mask |= MSF_SEMA_CV_HAVE_NOMINAL;
    }
    if (have_type->kind == TYPE_FUNCTION) {
        mask |= MSF_SEMA_CV_HAVE_FUNCTION;
    }
    if (want_type->kind == TYPE_FUNCTION) {
        mask |= MSF_SEMA_CV_WANT_FUNCTION;
    }
    if (have_type->kind == TYPE_TUPLE) {
        mask |= MSF_SEMA_CV_HAVE_TUPLE;
    }
    if (want_type->kind == TYPE_TUPLE) {
        mask |= MSF_SEMA_CV_WANT_TUPLE;
    }
    if (type_is_none(have_type)) {
        mask |= MSF_SEMA_CV_HAVE_NONE;
    }
    return mask;
}

static MatchResult convert_holds(
    Solver *solver, uint32_t words, uint32_t kind_mask, uint32_t have, uint32_t want, int32_t rule
) {
    if ((words & CONVERT_KIND_BITS & ~kind_mask) != 0) {
        return MATCH_FAIL;
    }
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    if (words & MSF_SEMA_CV_WANT_NOMINAL) {
        bool ok = (words & MSF_SEMA_CV_HAVE_NONE) ? want_type->kind == TYPE_NOMINAL
                                                  : type_is_nominal_or_proto(want_type);
        if (!ok) {
            return MATCH_FAIL;
        }
    }
    if (words & MSF_SEMA_CV_SAME) {
        bool same_head =
            have_type->kind == want_type->kind && have_type->name != MSF_SEMA_NO_NAME &&
            (have_type->kind == TYPE_NOMINAL ? unify_same_nominal(solver, have_type->name, want_type->name)
                                             : have_type->name == want_type->name);
        if (!same_head) {
            return MATCH_FAIL;
        }
    }
    if ((words & MSF_SEMA_CV_BOUND) &&
        !(type_is_abstract(have_type) && abstract_has_bound(solver, have))) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_LABELS) && !labels_differ(solver, have_type, want_type)) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_SPREAD) && !spreads(solver, have, want)) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_COVARIANT) &&
        !(want_type->kind == TYPE_NOMINAL &&
          spelled_in(solver->bind, solver->bind->rules->covariants, want_type->name))) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_OPEN) &&
        !(mentions_parameter(solver, have, 0) || mentions_parameter(solver, want, 0))) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_WANT_TOP) && !type_is_top_target(solver, want_type)) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_WANT_ERASING) &&
        !(want_type->kind == TYPE_NOMINAL &&
          erased_protocol(solver->bind, want_type->name) != MSF_SEMA_NO_NAME)) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_WANT_CONCRETE) &&
        !(want_type->kind == TYPE_NOMINAL && concrete_name(solver->bind, want_type->name))) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_WANT_SEALED) &&
        !(want_type->kind == TYPE_NOMINAL && sealed_name(solver->bind, want_type->name))) {
        return MATCH_FAIL;
    }
    if ((words & MSF_SEMA_CV_HAVE_BOTTOM) &&
        !(have_type->kind == TYPE_NOMINAL &&
          spelled_in(solver->bind, solver->bind->rules->bottoms, have_type->name))) {
        return MATCH_FAIL;
    }
    if (words & MSF_SEMA_CV_PAIR) {
        MatchResult pr = converts_pair(solver, rule, have, want);
        if (pr != MATCH_OK) {
            return pr;
        }
    }
    if (words & MSF_SEMA_CV_REORDERED) {
        U32Buf order = { 0 };
        bool reorders = tuple_reorder(solver, have, want, &order);
        u32_buf_free(&order);
        if (!reorders) {
            return MATCH_FAIL;
        }
    }
    if (words & MSF_SEMA_CV_ALIKE) {
        MatchResult eq = alike_checked(solver, have, want, 0);
        if (eq != MATCH_OK) {
            return eq;
        }
    }
    return MATCH_OK;
}

static inline uint32_t convert_class_of(const SolverType *type) {
    switch (type->kind) {
    case TYPE_NOMINAL:
        return MSF_SEMA_CVCLS_NOMINAL;
    case TYPE_OPTIONAL:
        return type->as.optional.none ? MSF_SEMA_CVCLS_OPTIONAL_NONE : MSF_SEMA_CVCLS_OPTIONAL;
    case TYPE_FUNCTION:
        return MSF_SEMA_CVCLS_FUNCTION;
    case TYPE_TUPLE:
        return MSF_SEMA_CVCLS_TUPLE;
    case TYPE_EXISTENTIAL:
        return MSF_SEMA_CVCLS_EXISTENTIAL;
    case TYPE_PARAMETER:
    case TYPE_DYNAMIC_SELF:
    case TYPE_DEPENDENT_MEMBER:
    case TYPE_OPAQUE:
        return MSF_SEMA_CVCLS_ABSTRACT;
    default:
        return MSF_SEMA_CVCLS_OTHER;
    }
}

static inline uint32_t convert_dispatch_cell(
    const SolverType *have_type, const SolverType *want_type
) {
    return convert_class_of(have_type) * MSF_SEMA_NCVCLS + convert_class_of(want_type);
}

static const MsfSemaWhen *
first_holding_line(Solver *solver, uint32_t have, uint32_t want, int32_t rule) {
    const MsfSemaTables *rules = solver->bind->rules;
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    uint32_t kind_mask = convert_kind_mask(have_type, want_type);
    uint32_t cell = convert_dispatch_cell(have_type, want_type);
    uint32_t from = rules->convert_offs[cell], end = rules->convert_offs[cell + 1];

    for (uint32_t idx = from; idx < end; idx++) {
        int32_t r = rules->convert_rules[idx];
        const MsfSemaWhen *line = &rules->whens[r];
        MatchResult holds = convert_holds(solver, line->words, kind_mask, have, want, rule);
        if (holds == MATCH_LIMIT) {
            return NULL;
        }
        if (holds == MATCH_OK) {
            return line;
        }
    }
    return NULL;
}


/* ============================================================================
 * RECURSIVE CONVERSION ACTIONS AND `converts_to`
 * ============================================================================ */

static int function_variable_converts(Solver *solver, uint32_t want) {
    const SolverType *want_type = &solver->types[want];
    if (want_type->kind == TYPE_FUNCTION) {
        return CONVERTS_YES;
    }

    bool other_kind = want_type->kind == TYPE_TUPLE || want_type->kind == TYPE_METATYPE ||
                      want_type->kind == TYPE_OPAQUE ||
                      (want_type->kind == TYPE_EXISTENTIAL && want_type->nargs > 0) ||
                      (want_type->kind == TYPE_NOMINAL && !top_name(solver, want_type->name));
    return other_kind ? CONVERTS_NO : CONVERTS_UNKNOWN;
}

static int with_part(int all, int part) {
    if (part == CONVERTS_NO) {
        return CONVERTS_NO;
    }
    if (part == CONVERTS_LIMIT || all == CONVERTS_LIMIT) {
        return CONVERTS_LIMIT;
    }
    return part < 0 ? CONVERTS_UNKNOWN : all;
}

static int wrapped_converts(Solver *solver, uint32_t have, uint32_t want, int32_t rule, int depth) {
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    if (want_type->kind != TYPE_OPTIONAL) {
        return CONVERTS_NO;
    }

    solver->trace_part = CONVERSION_WRAPPED;
    uint32_t value = have_type->kind == TYPE_OPTIONAL ? type_arg(solver, have, 0) : have;
    return converts_to(solver, value, type_arg(solver, want, 0), rule, depth + 1);
}

static int parts_convert(Solver *solver, uint32_t have, uint32_t want, bool spread, int depth) {
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    uint32_t nargs = have_type->nargs;
    if ((nargs != want_type->nargs && !spread) || !nargs ||
        marks_differ(solver, have_type, want_type)) {
        return CONVERTS_NO;
    }

    int all = CONVERTS_YES;
    for (uint32_t i = 0; i < nargs && all != CONVERTS_NO; i++) {
        uint32_t from, to;
        function_part(solver, have, want, spread, i, &from, &to);
        solver->trace_part = i;
        MatchResult eq = alike_checked(solver, from, to, 0);
        int part = eq == MATCH_OK      ? CONVERTS_YES
                   : eq == MATCH_LIMIT ? CONVERTS_LIMIT
                                       : converts_to(solver, from, to, -1, depth + 1);
        all = with_part(all, part);
    }
    return all;
}

static int elements_convert(Solver *solver, uint32_t have, uint32_t want, int depth, bool reorder) {
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    uint32_t nargs = have_type->nargs;
    if (nargs != want_type->nargs) {
        return CONVERTS_NO;
    }

    U32Buf order = { 0 };
    if (reorder && !tuple_reorder(solver, have, want, &order)) {
        u32_buf_free(&order);
        return CONVERTS_NO;
    }
    const uint32_t *sources = u32_buf_cdata(&order);
    int all = CONVERTS_YES;
    for (uint32_t i = 0; i < nargs && all != CONVERTS_NO; i++) {
        uint32_t from = type_arg(solver, have, reorder ? sources[i] : i);
        uint32_t to = type_arg(solver, want, i);
        solver->trace_part = i;
        MatchResult eq = alike_checked(solver, from, to, 0);
        int part = eq == MATCH_OK      ? CONVERTS_YES
                   : eq == MATCH_LIMIT ? CONVERTS_LIMIT
                                       : converts_to(solver, from, to, -1, depth + 1);
        all = with_part(all, part);
    }
    u32_buf_free(&order);
    return all;
}

static int name_reaches(Bind *bind, uint32_t from, uint32_t to) {
    bool open = false;
    if (from == to || aliased_type_name(bind, from) == aliased_type_name(bind, to) ||
        type_reaches_name(bind, from, to, &open)) {
        return CONVERTS_YES;
    }
    const MsfSemaList pairs = bind->rules->implicit_bridges;
    for (uint32_t i = 0; i + 1 < pairs.n; i += 2) {
        uint32_t first = spelling_name(bind, pairs, i);
        uint32_t second = spelling_name(bind, pairs, i + 1);
        bool bridge_open = false;
        if ((from == first || type_reaches_name(bind, from, first, &bridge_open)) &&
            (second == to || type_reaches_name(bind, second, to, &bridge_open))) {
            return CONVERTS_YES;
        }
    }
    return open ? CONVERTS_UNKNOWN : CONVERTS_NO;
}

static int single_target_reaches(Solver *solver, uint32_t have, uint32_t to) {
    Bind *bind = solver->bind;
    if (to == MSF_SEMA_NO_NAME) {
        return CONVERTS_UNKNOWN;
    }
    const SolverType *ht = &solver->types[have];
    switch (ht->kind) {
    case TYPE_NOMINAL:
        return name_reaches(bind, ht->name, to);

    case TYPE_OPAQUE:
        return ht->nargs
                   ? single_target_reaches(solver, follow_bindings(solver, type_arg(solver, have, 0)), to)
                   : CONVERTS_UNKNOWN;

    case TYPE_EXISTENTIAL: {
        if (ht->nargs == 0) {
            return name_reaches(bind, ht->name, to);
        }
        bool any_unknown = false;
        for (uint32_t i = 0; i < ht->nargs; i++) {
            uint32_t member = follow_bindings(solver, type_arg(solver, have, i));
            int r = single_target_reaches(solver, member, to);
            if (r == CONVERTS_YES) {
                return CONVERTS_YES;
            }
            if (r < 0) {
                any_unknown = true;
            }
        }
        return any_unknown ? CONVERTS_UNKNOWN : CONVERTS_NO;
    }

    case TYPE_PARAMETER:
    case TYPE_DYNAMIC_SELF: {
        uint32_t bounds[LITERAL_BOUNDS_ROOM];
        bool open = false;
        uint32_t seen = opt_or(type_seen_at(ht), NONE);
        uint32_t nb = parameter_bounds(
            solver, ht->name, type_bound(solver, ht), seen, bounds, LITERAL_BOUNDS_ROOM, &open
        );
        bool any_unknown = false;
        for (uint32_t i = 0; i < nb; i++) {
            int r = name_reaches(bind, bounds[i], to);
            if (r == CONVERTS_YES) {
                return CONVERTS_YES;
            }
            if (r < 0) {
                any_unknown = true;
            }
        }
        if (any_unknown || open || (seen == NONE && nb == 0)) {
            return CONVERTS_UNKNOWN;
        }
        return CONVERTS_NO;
    }

    case TYPE_DEPENDENT_MEMBER: {
        uint32_t bound = ht->as.dep.bound;
        if (bound != MSF_SEMA_NO_NAME) {
            int r = name_reaches(bind, bound, to);
            if (r == CONVERTS_YES) {
                return CONVERTS_YES;
            }
        }
        if (opt_has(ht->as.dep.seen_at)) {
            int wres = dependent_where_meets_bound(
                solver, have, opt_get(ht->as.dep.seen_at), to, false, true
            );
            if (wres > 0) {
                return CONVERTS_YES;
            }
            if (wres < 0) {
                return CONVERTS_UNKNOWN;
            }
        }
        return bound != MSF_SEMA_NO_NAME ? CONVERTS_NO : CONVERTS_UNKNOWN;
    }

    default:
        return CONVERTS_NO;
    }
}

static int reaches_converts(Solver *solver, uint32_t have, uint32_t want) {
    const SolverType *want_type = &solver->types[want];
    if (want_type->kind == TYPE_NOMINAL) {
        return single_target_reaches(solver, have, want_type->name);
    }
    if (want_type->kind == TYPE_EXISTENTIAL && want_type->nargs > 0) {
        int all = CONVERTS_YES;
        for (uint32_t j = 0; j < want_type->nargs && all != CONVERTS_NO; j++) {
            uint32_t target = follow_bindings(solver, type_arg(solver, want, j));
            const SolverType *tt = &solver->types[target];
            int part = tt->kind == TYPE_NOMINAL ? single_target_reaches(solver, have, tt->name)
                                                : reaches_converts(solver, have, target);
            all = with_part(all, part);
        }
        return all;
    }
    return CONVERTS_UNKNOWN;
}

static int erases_converts(Solver *solver, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    uint32_t protocol = erased_protocol(bind, want_type->name);
    if (protocol == MSF_SEMA_NO_NAME) {
        return CONVERTS_UNKNOWN;
    }
    if (single_target_reaches(solver, have, protocol) == CONVERTS_YES) {
        return CONVERTS_YES;
    }
    if (have_type->kind == TYPE_NOMINAL && type_conforms_name(bind, have_type->name, protocol)) {
        return CONVERTS_YES;
    }
    return CONVERTS_UNKNOWN;
}

static int adopts_converts(Solver *solver, uint32_t want) {
    Bind *bind = solver->bind;
    const SolverType *want_type = &solver->types[want];
    uint32_t protocol = vocab_name(bind, bind->rules->vocab_none_protocol);
    if (want_type->kind != TYPE_NOMINAL || protocol == MSF_SEMA_NO_NAME) {
        return want_type->kind == TYPE_EXISTENTIAL ? CONVERTS_NO : CONVERTS_UNKNOWN;
    }
    return name_reaches(bind, want_type->name, protocol);
}

bool is_any_object_name(Bind *bind, uint32_t name) {
    const MsfSemaList tops = bind->rules->tops;
    return tops.n >= 2 && vocab_slot_equals_name(bind, tops.at + 1, name);
}

static int metatype_converts(Solver *solver, uint32_t have, uint32_t want) {
    Bind *bind = solver->bind;
    const SolverType *ht = &solver->types[have], *wt = &solver->types[want];
    uint32_t h_inner = follow_bindings(solver, type_arg(solver, have, 0));
    uint32_t w_inner = follow_bindings(solver, type_arg(solver, want, 0));
    const SolverType *hi = &solver->types[h_inner], *wi = &solver->types[w_inner];

    if (hi->kind == TYPE_VARIABLE || wi->kind == TYPE_VARIABLE || hi->kind == TYPE_ERROR ||
        wi->kind == TYPE_ERROR) {
        return CONVERTS_UNKNOWN;
    }
    if (wt->as.metatype.metatype_kind == MSF_SEMA_METATYPE_PROTOCOL) {
        return CONVERTS_NO;
    }
    if (wi->kind == TYPE_EXISTENTIAL && wi->nargs == 0 && top_name(solver, wi->name)) {
        if (!is_any_object_name(bind, wi->name)) {
            return CONVERTS_YES;
        }
        if (ht->as.metatype.metatype_kind != MSF_SEMA_METATYPE_TYPE) {
            return CONVERTS_NO;
        }
        if (hi->kind == TYPE_DYNAMIC_SELF ||
            (hi->kind == TYPE_EXISTENTIAL && hi->nargs == 0 && is_any_object_name(bind, hi->name))) {
            return CONVERTS_YES;
        }
        if (hi->kind == TYPE_NOMINAL) {
            if (sealed_name(bind, hi->name)) {
                return CONVERTS_NO;
            }
            return concrete_name(bind, hi->name) ? CONVERTS_YES : CONVERTS_UNKNOWN;
        }
        return CONVERTS_NO;
    }
    if (ht->as.metatype.metatype_kind != MSF_SEMA_METATYPE_TYPE) {
        return CONVERTS_NO;
    }
    if (wi->kind == TYPE_EXISTENTIAL && wi->nargs > 0) {
        return reaches_converts(solver, h_inner, w_inner);
    }
    if (wi->kind == TYPE_NOMINAL && !wi->nargs && !sealed_name(bind, wi->name) &&
        concrete_name(bind, wi->name)) {
        return reaches_converts(solver, h_inner, w_inner);
    }
    return CONVERTS_NO;
}

static void
trace_line(Solver *solver, uint32_t line, uint32_t have, uint32_t want, uint8_t says, int depth) {
    if (!solver->tracing || (uint32_t)depth > solver->trace_limit) {
        return;
    }

    TracedConvertLine traced = { (uint32_t)depth, line, solver->trace_part, have, want, says };
    PUSH(solver, solver->trace, solver->ntrace, solver->trace_cap, traced);
}

int converts_to(Solver *solver, uint32_t have, uint32_t want, int32_t rule, int depth) {
    Bind *bind = solver->bind;
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);
    uint8_t have_kind = solver->types[have].kind, want_kind = solver->types[want].kind;

    if (have_kind == TYPE_VARIABLE && solver->vars[solver->types[have].as.var.info].function && want_kind != TYPE_ERROR) {
        return function_variable_converts(solver, want);
    }
    if (depth > CONVERTS_MAX_DEPTH) {
        return CONVERTS_LIMIT;
    }
    if (have_kind == TYPE_ERROR || want_kind == TYPE_ERROR || have_kind == TYPE_VARIABLE ||
        want_kind == TYPE_VARIABLE) {
        return CONVERTS_UNKNOWN;
    }
    int through_path = keypath_converts_to_function(solver, have, want, depth);
    if (through_path != NOT_THIS_CONVERSION) {
        return through_path;
    }

    if (have_kind == TYPE_NOMINAL) {
        uint32_t aliased = unify_metatype_alias(solver, have);
        if (aliased != NONE) {
            have = aliased;
            have_kind = solver->types[have].kind;
        }
    }
    if (want_kind == TYPE_NOMINAL) {
        uint32_t aliased = unify_metatype_alias(solver, want);
        if (aliased != NONE) {
            want = aliased;
            want_kind = solver->types[want].kind;
        }
    }

    if (type_is_implicit_opt(&solver->types[have]) && want_kind != TYPE_OPTIONAL) {
        if (converts_to(solver, type_arg(solver, have, 0), want, rule, depth + 1) == CONVERTS_YES) {
            return CONVERTS_YES;
        }
    }
    if (have_kind == TYPE_OPTIONAL &&
        is_void_type(solver, follow_bindings(solver, type_arg(solver, have, 0))) &&
        is_void_type(solver, want)) {
        return CONVERTS_YES;
    }
    if (rule >= 0 && bind->rules->converts[rule].with >= 0 && depth < 4) {
        uint32_t from = have_kind == TYPE_PARAMETER ? solver->types[have].as.param.bound
                        : have_kind == TYPE_NOMINAL ? solver->types[have].name
                        : have_kind == TYPE_EXISTENTIAL && solver->types[have].nargs == 1 &&
                                solver->types[follow_bindings(solver, type_arg(solver, have, 0))].kind ==
                                    TYPE_NOMINAL
                            ? solver->types[follow_bindings(solver, type_arg(solver, have, 0))].name
                            : MSF_SEMA_NO_NAME;
        const MsfSemaList pairs = bind->rules->bridges;
        if (from != MSF_SEMA_NO_NAME) {
            for (uint32_t i = 0; i + 1 < pairs.n; i += 2) {
                uint32_t first = spelling_name(bind, pairs, i);
                uint32_t second = spelling_name(bind, pairs, i + 1);
                bool open = false;
                if ((from == first || type_reaches_name(bind, from, first, &open)) &&
                    converts_to(
                        solver, make_type(solver, TYPE_NOMINAL, second, NULL, 0), want, -1, depth + 1
                    ) == CONVERTS_YES) {
                    return CONVERTS_YES;
                }
            }
        }
    }

    const SolverType *have_type = &solver->types[have], *want_type = &solver->types[want];
    uint32_t kind_mask = convert_kind_mask(have_type, want_type);
    uint32_t cell = convert_dispatch_cell(have_type, want_type);
    uint32_t from = bind->rules->convert_offs[cell], end = bind->rules->convert_offs[cell + 1];
    for (uint32_t idx = from; idx < end; idx++) {
        int32_t r = bind->rules->convert_rules[idx];
        const MsfSemaWhen *line = &bind->rules->whens[r];
        MatchResult holds = convert_holds(solver, line->words, kind_mask, have, want, rule);
        if (holds == MATCH_LIMIT) {
            return CONVERTS_LIMIT;
        }
        if (holds == MATCH_FAIL) {
            continue;
        }
        if (rule < 0 && (line->words & MSF_SEMA_CV_PAIR)) {
            return CONVERTS_UNKNOWN;
        }

        if (line->words == 0 && line->result == MSF_SEMA_SAYS_NO &&
            solver->types[have].kind == TYPE_METATYPE &&
            solver->types[want].kind == TYPE_METATYPE) {
            int mc = metatype_converts(solver, have, want);
            if (mc != CONVERTS_NO) {
                trace_line(solver, (uint32_t)r, have, want, MSF_SEMA_SAYS_REACHES, depth);
                return mc;
            }
        }

        when_fired(bind, line);
        trace_line(solver, (uint32_t)r, have, want, (uint8_t)line->result, depth);

        switch (line->result) {
        case MSF_SEMA_SAYS_YES:
            return CONVERTS_YES;
        case MSF_SEMA_SAYS_NO:
            return CONVERTS_NO;
        case MSF_SEMA_SAYS_UNKNOWN:
            return CONVERTS_UNKNOWN;
        case MSF_SEMA_SAYS_UNWRAP:
            return wrapped_converts(solver, have, want, rule, depth);
        case MSF_SEMA_SAYS_PARTS:
            return parts_convert(solver, have, want, line->words & MSF_SEMA_CV_SPREAD, depth);
        case MSF_SEMA_SAYS_ELEMENTS:
            return elements_convert(solver, have, want, depth, false);
        case MSF_SEMA_SAYS_REORDER:
            return elements_convert(solver, have, want, depth, true);
        case MSF_SEMA_SAYS_REACHES:
            return reaches_converts(solver, have, want);
        case MSF_SEMA_SAYS_ERASES:
            return erases_converts(solver, have, want);
        case MSF_SEMA_SAYS_ADOPTS:
            return adopts_converts(solver, want);
        }
    }
    return CONVERTS_NO;
}


/* ============================================================================
 * PUBLIC RULE-LINE CONVERSION QUERIES
 * ============================================================================ */

bool promotes(Solver *solver, uint32_t have, uint32_t want, int32_t rule) {
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);
    if (solver->types[have].kind == TYPE_OPTIONAL || solver->types[want].kind != TYPE_OPTIONAL) {
        return false;
    }

    const MsfSemaWhen *line = first_holding_line(solver, have, want, rule);
    return line && line->result == MSF_SEMA_SAYS_UNWRAP;
}

const MsfSemaWhen *convert_line(Solver *solver, uint32_t have, uint32_t want) {
    have = follow_bindings(solver, have);
    want = follow_bindings(solver, want);
    return first_holding_line(solver, have, want, -1);
}

bool convert_reorders(Solver *solver, uint32_t have, uint32_t want) {
    const MsfSemaWhen *line = convert_line(solver, have, want);
    return line && line->result == MSF_SEMA_SAYS_REORDER;
}

bool convert_unwraps(Solver *solver, uint32_t have, uint32_t want) {
    const MsfSemaWhen *line = convert_line(solver, have, want);
    return line && line->result == MSF_SEMA_SAYS_UNWRAP;
}

bool place_unwraps(Solver *solver, uint32_t want) {
    return solver->bind->rules->optional_place_unwraps &&
           solver->types[follow_bindings(solver, want)].kind == TYPE_OPTIONAL;
}

bool convert_parts(Solver *solver, uint32_t have, uint32_t want, bool *spread) {
    const MsfSemaWhen *line = convert_line(solver, have, want);
    const SolverType *have_type = &solver->types[follow_bindings(solver, have)];
    const SolverType *want_type = &solver->types[follow_bindings(solver, want)];

    *spread = line && (line->words & MSF_SEMA_CV_SPREAD);
    return line && line->result == MSF_SEMA_SAYS_PARTS &&
           (have_type->nargs == want_type->nargs || *spread) &&
           !marks_differ(solver, have_type, want_type);
}
