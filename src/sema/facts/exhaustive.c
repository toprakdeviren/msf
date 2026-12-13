/*
 * exhaustive.c
 *
 * Pattern-matrix exhaustiveness checking for `switch` statements (`exhaustive` rule).
 *
 * A switch without a plain `default` arm is checked in three phases:
 *   1. Each unguarded case-label item is lowered to a constructor pattern (`Pattern`: an enum
 *      case, a literal word from `rule->values`, an optional case, or a tuple) or the wildcard
 *      pattern `0`. Any unrecognized value test aborts checking without emitting a false error.
 *   2. Case-label patterns form a pattern matrix (`rows`).
 *   3. `matrix_covers` applies Maranget's column-by-column usefulness/exhaustiveness recursion
 *      under a bounded work budget (`MAX_COVER_WORK`).
 */

#include "internal.h"


enum {
    MAX_PATTERNS   = 4096,
    MAX_COVER_WORK = 20000,
    MAX_PAYLOAD    = 64,
    MAX_CASES      = 256,
    MAX_ROWS       = 1024
};

#define OWNER_VALUES   (UINT64_MAX - 1)
#define OWNER_OPTIONAL (UINT64_MAX - 2)
#define OWNER_TUPLE    (UINT64_MAX - 3)
#define OWNER_FILE_BIT ((uint64_t)1 << 63)

typedef struct {
    bool wild;
    uint64_t owner;
    uint64_t which;
    uint32_t total;
    uint32_t nsub;
    uint32_t sub;
} Pattern;

typedef struct {
    Pattern *patterns;
    uint32_t npatterns;
    uint32_t *subs;
    uint32_t nsubs;
    uint32_t work;
    bool give_up;
    bool oom;
} PatternSpace;

static uint32_t add_pattern(PatternSpace *space, Pattern pattern) {
    if (space->npatterns == MAX_PATTERNS) {
        return UINT32_MAX;
    }
    space->patterns[space->npatterns] = pattern;
    return space->npatterns++;
}


/* ============================================================================
 * AST PATTERN LOWERING
 * ============================================================================ */

static bool leaf_only_binds(const Bind *bind, uint32_t node_id) {
    return (bind->marks[node_id] & DECLARED) != 0 ||
           word_leaf(bind, node_id) ||
           spelled_as(bind, &bind->tokens[node(bind, node_id)->first], bind->rules->names_except);
}

static bool pattern_binds_only(const Bind *bind, uint32_t node_id) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    const MsfParserNode *cur_node = node(bind, node_id);

    if (cur_node->kind == MSF_PARSER_LEAF) {
        const MsfLexerToken *token = &bind->tokens[cur_node->first];
        bool tests_value = spelled_as(bind, token, rule->values) ||
                           (rule->optional.n != 0 &&
                            spelled_as(bind, token, (MsfSemaList) { rule->optional.at, 1 }));
        return leaf_only_binds(bind, node_id) && !tests_value;
    }

    const MsfSemaStep *step = step_rule(bind, cur_node->kind);
    if (step != NULL && step->how == MSF_SEMA_STEP_CHAIN) {
        return false;
    }

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        if (!pattern_binds_only(bind, kid(bind, cur_node, idx))) {
            return false;
        }
    }
    return true;
}

static uint32_t lower_pattern(
    Bind *bind,
    PatternSpace *space,
    uint32_t node_id,
    const MsfSemaTy *expected,
    int depth
);

static uint32_t build_pattern_with_payload(
    Bind *bind,
    PatternSpace *space,
    Pattern base_pat,
    uint32_t payload_node,
    const MsfSemaTy *expected,
    int depth
) {
    const MsfParserNode *cur_node = node(bind, payload_node);
    uint32_t payload[MAX_PAYLOAD];
    uint32_t count = 0;

    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t child_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, child_id)) {
            continue;
        }
        if (count == MAX_PAYLOAD) {
            return UINT32_MAX;
        }
        payload[count] = lower_pattern(bind, space, child_id, expected, depth + 1);
        if (payload[count] == UINT32_MAX) {
            return UINT32_MAX;
        }
        count++;
    }

    if (space->nsubs + count > MAX_PATTERNS) {
        return UINT32_MAX;
    }
    base_pat.sub = space->nsubs;
    base_pat.nsub = count;
    memcpy(space->subs + space->nsubs, payload, count * sizeof *payload);
    space->nsubs += count;
    return add_pattern(space, base_pat);
}

static bool is_optional_rule_spelling(
    Bind *bind,
    uint32_t name,
    MsfSemaList optional_list,
    uint32_t slot
) {
    return slot < optional_list.n &&
           spelled_name(bind, name, (MsfSemaList) { optional_list.at + slot, 1 });
}

typedef struct {
    uint64_t owner;
    uint64_t which;
    uint32_t total;
    uint32_t owner_name;
    bool generic;
} EnumCaseInfo;

static bool load_file_enum_case(Bind *bind, uint32_t target, EnumCaseInfo *out_info) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    MsfSemaResult *out = bind->out;
    uint32_t scope = out->decls[target].scope;
    int32_t type_idx = scope < out->nscopes ? bind->scope_kept.v[scope].type_of : -1;
    if (type_idx < 0) {
        return false;
    }

    out_info->owner = OWNER_FILE_BIT | scope;
    out_info->which = OWNER_FILE_BIT | target;
    out_info->generic = out->types[type_idx].nparams != 0;
    out_info->owner_name = out->types[type_idx].name;
    out_info->total = 0;

    for (size_t decl_idx = 0; decl_idx < out->ndecls; decl_idx++) {
        if (!out->decls[decl_idx].implicit &&
            out->decls[decl_idx].scope == scope &&
            msf_sema_facts_has(out->decls[decl_idx].facts, rule->element)) {
            out_info->total++;
        }
    }
    return true;
}

static bool load_module_enum_case(Bind *bind, uint32_t target, EnumCaseInfo *out_info) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(target)];
    const MsfModule *module = bind->universe[from->module];
    if (from->from != FROM_MEMBER) {
        return false;
    }

    const ModuleDecl *mod_decl = module_decl_at(module, from->from, from->index);
    if (mod_decl->owner == UINT32_MAX) {
        return false;
    }

    const ModuleType *mod_type = &module->types.v[mod_decl->owner];
    out_info->owner = ((uint64_t)from->module << 32) | mod_decl->owner;
    out_info->which = ((uint64_t)from->module << 32) | from->index;
    out_info->generic = mod_type->nparams != 0;
    out_info->owner_name = msf_names_add_from(bind->names, &module->names, mod_type->name);
    if (out_info->owner_name == UINT32_MAX) {
        bind->out->out_of_memory = true;
        return false;
    }
    out_info->total = 0;

    for (uint32_t idx = 0; idx < mod_type->nmembers; idx++) {
        if (msf_sema_facts_has(module->members.v[mod_type->members + idx].facts, rule->element)) {
            out_info->total++;
        }
    }
    return true;
}

static uint32_t lookup_single_member_in_type(
    Bind *bind,
    uint32_t owner_name,
    uint32_t member_name,
    uint32_t token
) {
    MsfSemaResult *out = bind->out;
    size_t saved_targets = out->ntargets;
    MsfSemaRef found = {
        .token = token,
        .name = member_name,
        .first = (uint32_t)saved_targets,
        .leaf = UINT32_MAX,
    };
    bool open = false;
    bool known = false;
    uint32_t target = MSF_SEMA_OUTSIDE;
    if (look_in_types(bind, bind->decl_chains, owner_name, &found, &open, &known) &&
        found.count == 1 &&
        !open) {
        target = out->targets[found.first];
    }
    out->ntargets = saved_targets;
    return target;
}

static bool resolve_case_reference(
    Bind *bind,
    uint32_t member_id,
    const MsfSemaTy *expected,
    EnumCaseInfo *out_info,
    uint32_t *name_out
) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    const MsfParserNode *member_node = node(bind, member_id);
    uint32_t leaf_id = UINT32_MAX;
    uint32_t target = MSF_SEMA_OUTSIDE;

    for (uint32_t idx = 0; idx < member_node->nkids && leaf_id == UINT32_MAX; idx++) {
        uint32_t child_id = kid(bind, member_node, idx);
        if (is_name(bind, child_id)) {
            leaf_id = child_id;
        }
    }
    if (leaf_id == UINT32_MAX) {
        return false;
    }

    const MsfSemaRef *ref = ref_for(bind, bind->ix, node(bind, leaf_id)->first);
    if (ref != NULL) {
        *name_out = ref->name;
        target = ref->count == 1 ? bind->out->targets[ref->first] : MSF_SEMA_OUTSIDE;
    } else if (expected != NULL &&
               expected->kind == MSF_SEMA_TY_NOMINAL &&
               name_of(bind, leaf_id, name_out)) {
        target = lookup_single_member_in_type(
            bind,
            expected->name,
            *name_out,
            node(bind, leaf_id)->first
        );
    }

    MsfSemaFacts facts = { { 0 } };
    if (!facts_of_target(bind, target, &facts) || !msf_sema_facts_has(facts, rule->element)) {
        return false;
    }
    return msf_sema_is_place(target)
        ? load_module_enum_case(bind, target, out_info)
        : load_file_enum_case(bind, target, out_info);
}

static uint32_t lower_case_pattern(
    Bind *bind,
    PatternSpace *space,
    uint32_t member_id,
    uint32_t call_id,
    const MsfSemaTy *expected,
    int depth
) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    EnumCaseInfo info;
    uint32_t case_name = MSF_SEMA_NO_NAME;
    if (!resolve_case_reference(bind, member_id, expected, &info, &case_name)) {
        return UINT32_MAX;
    }

    Pattern pat = { .owner = info.owner, .which = info.which, .total = info.total };
    bool is_optional = info.owner_name != MSF_SEMA_NO_NAME &&
                       is_optional_rule_spelling(bind, info.owner_name, rule->optional, 1);
    if (is_optional) {
        bool is_first = is_optional_rule_spelling(bind, case_name, rule->optional, 2);
        bool is_second = is_optional_rule_spelling(bind, case_name, rule->optional, 3);
        if (!is_first && !is_second) {
            return UINT32_MAX;
        }
        pat = (Pattern) { .owner = OWNER_OPTIONAL, .which = is_second, .total = 2 };
    } else if (info.generic) {
        return UINT32_MAX;
    }

    if (call_id == UINT32_MAX) {
        return add_pattern(space, pat);
    }

    const MsfParserNode *call_node = node(bind, call_id);
    uint32_t arg_count = 0;
    uint32_t only_arg = UINT32_MAX;
    for (uint32_t idx = 0; idx < call_node->nkids; idx++) {
        uint32_t child_id = kid(bind, call_node, idx);
        if (!word_leaf(bind, child_id)) {
            arg_count++;
            only_arg = child_id;
        }
    }
    if (arg_count == 1 && pattern_binds_only(bind, only_arg)) {
        return add_pattern(space, pat);
    }

    MsfSemaTy wrapped = ty_none();
    bool unwraps = is_optional &&
                   pat.which == 1 &&
                   expected != NULL &&
                   msf_sema_ty_is_optional(*expected);
    if (unwraps) {
        wrapped = msf_sema_ty_inner(bind->out->tyargs, *expected);
    }
    return build_pattern_with_payload(
        bind,
        space,
        pat,
        call_id,
        unwraps ? &wrapped : NULL,
        depth
    );
}

static uint32_t lower_chain_pattern(
    Bind *bind,
    PatternSpace *space,
    uint32_t chain_id,
    uint32_t upto,
    const MsfSemaTy *expected,
    int depth
) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    const MsfParserNode *chain_node = node(bind, chain_id);
    if (upto < 2) {
        return UINT32_MAX;
    }

    uint32_t last_id = kid(bind, chain_node, upto - 1);
    uint32_t first_id = kid(bind, chain_node, 0);
    const MsfSemaStep *step = step_rule(bind, node(bind, last_id)->kind);

    if (step != NULL && step->how == MSF_SEMA_STEP_CHAIN && rule->optional.n != 0) {
        MsfSemaTy wrapped = ty_none();
        const MsfSemaTy *inner_expected = NULL;
        if (expected != NULL && msf_sema_ty_is_optional(*expected)) {
            wrapped = msf_sema_ty_inner(bind->out->tyargs, *expected);
            inner_expected = &wrapped;
        }
        uint32_t inner_pat = upto == 2
            ? lower_pattern(bind, space, first_id, inner_expected, depth + 1)
            : lower_chain_pattern(bind, space, chain_id, upto - 1, inner_expected, depth + 1);
        if (inner_pat == UINT32_MAX || space->nsubs + 1 > MAX_PATTERNS) {
            return UINT32_MAX;
        }
        space->subs[space->nsubs] = inner_pat;
        return add_pattern(
            space,
            (Pattern) {
                .owner = OWNER_OPTIONAL,
                .which = 1,
                .total = 2,
                .nsub = 1,
                .sub = space->nsubs++,
            }
        );
    }

    if (upto == 2 &&
        step != NULL &&
        step->how == MSF_SEMA_STEP_CALL &&
        node_has_kind_flag(bind, node(bind, first_id)->kind, MSF_SEMA_NK_CONTEXTUAL)) {
        return lower_case_pattern(bind, space, first_id, last_id, expected, depth);
    }
    return UINT32_MAX;
}

static uint32_t lower_word_pattern(Bind *bind, PatternSpace *space, uint32_t node_id) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    const MsfLexerToken *token = &bind->tokens[node(bind, node_id)->first];

    for (uint32_t val_idx = 0; val_idx < rule->values.n; val_idx++) {
        if (spelled_as(bind, token, (MsfSemaList) { rule->values.at + val_idx, 1 })) {
            return add_pattern(
                space,
                (Pattern) {
                    .owner = OWNER_VALUES,
                    .which = val_idx,
                    .total = rule->values.n,
                }
            );
        }
    }
    if (rule->optional.n != 0 &&
        spelled_as(bind, token, (MsfSemaList) { rule->optional.at, 1 })) {
        return add_pattern(
            space,
            (Pattern) { .owner = OWNER_OPTIONAL, .which = 0, .total = 2 }
        );
    }
    return UINT32_MAX;
}

static uint32_t lower_pattern(
    Bind *bind,
    PatternSpace *space,
    uint32_t node_id,
    const MsfSemaTy *expected,
    int depth
) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    const MsfParserNode *cur_node = node(bind, node_id);
    if (depth > 32) {
        return UINT32_MAX;
    }
    if (pattern_binds_only(bind, node_id)) {
        return 0;
    }
    if (cur_node->kind == MSF_PARSER_LEAF) {
        return lower_word_pattern(bind, space, node_id);
    }
    if (cur_node->kind == rule->tuple) {
        return build_pattern_with_payload(
            bind,
            space,
            (Pattern) { .owner = OWNER_TUPLE, .total = 1 },
            node_id,
            NULL,
            depth
        );
    }
    if (node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CHAIN)) {
        return lower_chain_pattern(bind, space, node_id, cur_node->nkids, expected, depth);
    }
    if (node_has_kind_flag(bind, cur_node->kind, MSF_SEMA_NK_CONTEXTUAL)) {
        return lower_case_pattern(bind, space, node_id, UINT32_MAX, expected, depth);
    }

    uint32_t only_child = UINT32_MAX;
    for (uint32_t idx = 0; idx < cur_node->nkids; idx++) {
        uint32_t child_id = kid(bind, cur_node, idx);
        if (word_leaf(bind, child_id)) {
            continue;
        }
        if (only_child != UINT32_MAX) {
            return UINT32_MAX;
        }
        only_child = child_id;
    }
    return only_child == UINT32_MAX
        ? UINT32_MAX
        : lower_pattern(bind, space, only_child, expected, depth + 1);
}


/* ============================================================================
 * MARANGET PATTERN-MATRIX COVERAGE
 * ============================================================================ */

typedef struct {
    uint64_t owner;
    uint64_t which[MAX_CASES];
    uint32_t arity[MAX_CASES];
    uint32_t count;
    uint32_t total;
    uint32_t width;
    bool any;
} MatrixColumn;

static bool read_first_column(
    PatternSpace *space,
    const uint32_t *rows,
    uint32_t row_count,
    uint32_t col_count,
    MatrixColumn *column
) {
    *column = (MatrixColumn) { 0 };
    for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
        const Pattern *pat = &space->patterns[rows[row_idx * col_count]];
        if (pat->wild) {
            continue;
        }
        if (column->any && pat->owner != column->owner) {
            return false;
        }
        column->owner = pat->owner;
        column->total = pat->total;
        column->any = true;

        uint32_t ctor_idx = 0;
        while (ctor_idx < column->count && column->which[ctor_idx] != pat->which) {
            ctor_idx++;
        }
        if (ctor_idx == column->count) {
            if (ctor_idx == MAX_CASES) {
                return false;
            }
            column->which[ctor_idx] = pat->which;
            column->arity[ctor_idx] = pat->nsub;
            column->count++;
        } else if (pat->nsub != 0 &&
                   column->arity[ctor_idx] != 0 &&
                   column->arity[ctor_idx] != pat->nsub) {
            return false;
        } else if (pat->nsub != 0) {
            column->arity[ctor_idx] = pat->nsub;
        }
    }

    for (uint32_t idx = 0; idx < column->count; idx++) {
        if (column->arity[idx] > column->width) {
            column->width = column->arity[idx];
        }
    }
    return true;
}

static bool matrix_covers(
    PatternSpace *space,
    const uint32_t *rows,
    uint32_t row_count,
    uint32_t col_count
);

static bool covers_wildcard_default(
    PatternSpace *space,
    const uint32_t *rows,
    uint32_t row_count,
    uint32_t col_count,
    uint32_t *next_rows
) {
    uint32_t kept = 0;
    for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
        if (space->patterns[rows[row_idx * col_count]].wild) {
            memcpy(
                next_rows + (size_t)kept++ * (col_count - 1),
                rows + (size_t)row_idx * col_count + 1,
                (col_count - 1) * sizeof *rows
            );
        }
    }
    return matrix_covers(space, next_rows, kept, col_count - 1);
}

static bool covers_specialized_constructor(
    PatternSpace *space,
    const uint32_t *rows,
    uint32_t row_count,
    uint32_t col_count,
    const MatrixColumn *column,
    uint32_t ctor_idx,
    uint32_t *next_rows
) {
    uint32_t arity = column->arity[ctor_idx];
    uint32_t kept = 0;
    uint32_t next_cols = arity + col_count - 1;

    for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
        const Pattern *pat = &space->patterns[rows[row_idx * col_count]];
        if (!pat->wild && pat->which != column->which[ctor_idx]) {
            continue;
        }
        uint32_t *dst_row = next_rows + (size_t)kept++ * next_cols;
        for (uint32_t sub_idx = 0; sub_idx < arity; sub_idx++) {
            dst_row[sub_idx] = (pat->wild || pat->nsub == 0)
                ? 0
                : space->subs[pat->sub + sub_idx];
        }
        memcpy(
            dst_row + arity,
            rows + (size_t)row_idx * col_count + 1,
            (col_count - 1) * sizeof *rows
        );
    }
    return matrix_covers(space, next_rows, kept, next_cols);
}

static bool matrix_covers(
    PatternSpace *space,
    const uint32_t *rows,
    uint32_t row_count,
    uint32_t col_count
) {
    if (space->give_up) {
        return true;
    }
    if (col_count == 0) {
        return row_count > 0;
    }
    if (row_count == 0) {
        return false;
    }
    if (++space->work > MAX_COVER_WORK) {
        space->give_up = true;
        return true;
    }

    MatrixColumn column;
    if (!read_first_column(space, rows, row_count, col_count, &column)) {
        space->give_up = true;
        return true;
    }

    uint32_t *next_rows = malloc(
        (size_t)row_count * (column.width + col_count) * sizeof *next_rows + 1
    );
    if (next_rows == NULL) {
        space->oom = true;
        space->give_up = true;
        return true;
    }

    bool is_covered = true;
    if (!column.any || column.count < column.total) {
        is_covered = covers_wildcard_default(space, rows, row_count, col_count, next_rows);
    } else {
        for (uint32_t ctor_idx = 0; ctor_idx < column.count && is_covered; ctor_idx++) {
            is_covered = covers_specialized_constructor(
                space,
                rows,
                row_count,
                col_count,
                &column,
                ctor_idx,
                next_rows
            );
        }
    }

    free(next_rows);
    return is_covered;
}

static bool matrix_covers_pattern(
    PatternSpace *space,
    const uint32_t *rows,
    uint32_t row_count,
    const uint32_t *query,
    uint32_t col_count,
    bool top_level
) {
    if (space->give_up || space->oom) {
        return false;
    }
    if (col_count == 0) {
        return row_count > 0;
    }
    if (row_count == 0) {
        return false;
    }
    if (++space->work > MAX_COVER_WORK) {
        space->give_up = true;
        return false;
    }

    const Pattern *q0 = &space->patterns[query[0]];
    if (!q0->wild) {
        uint32_t arity = q0->nsub;
        bool has_same_ctor = false;
        for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
            const Pattern *pat = &space->patterns[rows[row_idx * col_count]];
            if (pat->wild) {
                continue;
            }
            if (pat->owner != q0->owner) {
                space->give_up = true;
                return false;
            }
            if (pat->which == q0->which) {
                has_same_ctor = true;
                if (pat->nsub != 0) {
                    if (arity != 0 && arity != pat->nsub) {
                        space->give_up = true;
                        return false;
                    }
                    arity = pat->nsub;
                }
            }
        }

        if (col_count == 1 && arity == 0) {
            for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
                const Pattern *pat = &space->patterns[rows[row_idx]];
                if (pat->wild || (pat->owner == q0->owner && pat->which == q0->which)) {
                    return true;
                }
            }
            return false;
        }
        if (!has_same_ctor) {
            /* Only wildcard rows can match this constructor; specialize directly without arity expansion. */
            if (col_count == 1) {
                for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
                    if (space->patterns[rows[row_idx]].wild) {
                        return true;
                    }
                }
                return false;
            }
        }

        uint32_t next_cols = arity + col_count - 1;
        uint32_t *next_rows = malloc((size_t)(row_count + 1) * next_cols * sizeof *next_rows + 1);
        if (next_rows == NULL) {
            space->oom = true;
            space->give_up = true;
            return false;
        }
        uint32_t *next_query = next_rows + (size_t)row_count * next_cols;
        uint32_t kept = 0;

        for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
            const Pattern *pat = &space->patterns[rows[row_idx * col_count]];
            if (!pat->wild && pat->which != q0->which) {
                continue;
            }
            uint32_t *dst_row = next_rows + (size_t)kept++ * next_cols;
            for (uint32_t sub_idx = 0; sub_idx < arity; sub_idx++) {
                dst_row[sub_idx] = (pat->wild || pat->nsub == 0)
                    ? 0
                    : space->subs[pat->sub + sub_idx];
            }
            memcpy(
                dst_row + arity,
                rows + (size_t)row_idx * col_count + 1,
                (col_count - 1) * sizeof *rows
            );
        }

        for (uint32_t sub_idx = 0; sub_idx < arity; sub_idx++) {
            next_query[sub_idx] = (q0->nsub == 0) ? 0 : space->subs[q0->sub + sub_idx];
        }
        memcpy(
            next_query + arity,
            query + 1,
            (col_count - 1) * sizeof *query
        );

        bool covered = matrix_covers_pattern(space, next_rows, kept, next_query, next_cols, false);
        free(next_rows);
        return covered;
    }

    if (top_level) {
        /* A top-level wildcard (`case _:`) is only redundant when an earlier pattern is already a wildcard. */
        for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
            if (space->patterns[rows[row_idx * col_count]].wild) {
                return true;
            }
        }
        return false;
    }

    MatrixColumn column;
    if (!read_first_column(space, rows, row_count, col_count, &column)) {
        space->give_up = true;
        return false;
    }

    uint32_t alloc_cols = column.width + col_count;
    uint32_t *next_rows = malloc((size_t)(row_count + 1) * alloc_cols * sizeof *next_rows + 1);
    if (next_rows == NULL) {
        space->oom = true;
        space->give_up = true;
        return false;
    }

    bool covered = true;
    if (!column.any || column.count < column.total) {
        uint32_t kept = 0;
        for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
            if (space->patterns[rows[row_idx * col_count]].wild) {
                memcpy(
                    next_rows + (size_t)kept++ * (col_count - 1),
                    rows + (size_t)row_idx * col_count + 1,
                    (col_count - 1) * sizeof *rows
                );
            }
        }
        covered = matrix_covers_pattern(space, next_rows, kept, query + 1, col_count - 1, false);
    } else {
        for (uint32_t ctor_idx = 0; ctor_idx < column.count && covered; ctor_idx++) {
            uint32_t arity = column.arity[ctor_idx];
            uint32_t next_cols = arity + col_count - 1;
            uint32_t *next_query = next_rows + (size_t)row_count * next_cols;
            uint32_t kept = 0;

            for (uint32_t row_idx = 0; row_idx < row_count; row_idx++) {
                const Pattern *pat = &space->patterns[rows[row_idx * col_count]];
                if (!pat->wild && pat->which != column.which[ctor_idx]) {
                    continue;
                }
                uint32_t *dst_row = next_rows + (size_t)kept++ * next_cols;
                for (uint32_t sub_idx = 0; sub_idx < arity; sub_idx++) {
                    dst_row[sub_idx] = (pat->wild || pat->nsub == 0)
                        ? 0
                        : space->subs[pat->sub + sub_idx];
                }
                memcpy(
                    dst_row + arity,
                    rows + (size_t)row_idx * col_count + 1,
                    (col_count - 1) * sizeof *rows
                );
            }
            for (uint32_t sub_idx = 0; sub_idx < arity; sub_idx++) {
                next_query[sub_idx] = 0;
            }
            memcpy(
                next_query + arity,
                query + 1,
                (col_count - 1) * sizeof *query
            );
            covered = matrix_covers_pattern(space, next_rows, kept, next_query, next_cols, false);
        }
    }

    free(next_rows);
    return covered;
}


/* ============================================================================
 * SWITCH STATEMENT INSPECTION AND PASS ENTRY
 * ============================================================================ */

static bool case_has_attribute_word(
    const Bind *bind,
    const MsfParserNode *case_node,
    MsfSemaList words
) {
    for (uint32_t idx = 0; words.n != 0 && idx < case_node->nkids; idx++) {
        const MsfParserNode *child = node(bind, kid(bind, case_node, idx));
        for (uint32_t sub_idx = 0;
             child->kind != MSF_PARSER_LEAF && sub_idx < child->nkids;
             sub_idx++) {
            const MsfParserNode *word_node = node(bind, kid(bind, child, sub_idx));
            if (word_node->kind == MSF_PARSER_LEAF &&
                spelled_as(bind, &bind->tokens[word_node->first], words)) {
                return true;
            }
        }
    }
    return false;
}

typedef struct {
    uint32_t *rows;
    uint32_t nrows;
    bool has_unknown_default;
    bool has_plain_default;
} SwitchCases;

static bool read_case_label(
    Bind *bind,
    PatternSpace *space,
    SwitchCases *cases,
    const MsfParserNode *label_node,
    const MsfSemaTy *subject_ty
) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    for (uint32_t idx = 0; idx < label_node->nkids; idx++) {
        uint32_t item_id = kid(bind, label_node, idx);
        if (word_leaf(bind, item_id) || node(bind, item_id)->kind == rule->guard) {
            continue;
        }
        uint32_t pat_idx = lower_pattern(bind, space, item_id, subject_ty, 0);
        if (pat_idx == UINT32_MAX || cases->nrows == MAX_ROWS) {
            return false;
        }
        if (rule->redundant_diag >= 0 && cases->nrows > 0 && !space->oom) {
            space->work = 0;
            space->give_up = false;
            bool redundant = matrix_covers_pattern(space, cases->rows, cases->nrows, &pat_idx, 1, true);
            if (space->oom) {
                bind->out->out_of_memory = true;
                return false;
            }
            if (redundant && !space->give_up) {
                PUSH(
                    bind->out,
                    bind->out->diags,
                    bind->out->ndiags,
                    bind->out->diags_cap,
                    (MsfSemaDiag) {
                        (uint32_t)rule->redundant_diag,
                        node(bind, item_id)->first,
                        MSF_SEMA_NO_NAME,
                        MSF_SEMA_NO_NAME,
                        MSF_SEMA_NO_NAME,
                    }
                );
                if (bind->out->out_of_memory) {
                    return false;
                }
                continue;
            }
        }
        cases->rows[cases->nrows++] = pat_idx;
    }
    return true;
}

static bool subtree_holds_own_case(
    const Bind *bind,
    uint32_t node_id,
    const MsfSemaExhaustive *rule,
    bool is_top
) {
    const MsfParserNode *cur_node = node(bind, node_id);
    if (!is_top && (cur_node->kind == rule->case_ || cur_node->kind == rule->node)) {
        return cur_node->kind == rule->case_;
    }
    for (uint32_t idx = 0; cur_node->kind != MSF_PARSER_LEAF && idx < cur_node->nkids; idx++) {
        if (subtree_holds_own_case(bind, kid(bind, cur_node, idx), rule, false)) {
            return true;
        }
    }
    return false;
}

static bool read_switch_cases(
    Bind *bind,
    PatternSpace *space,
    const MsfParserNode *switch_node,
    const MsfSemaTy *subject_ty,
    SwitchCases *cases
) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    for (uint32_t idx = 0; idx < switch_node->nkids && !cases->has_plain_default; idx++) {
        uint32_t child_id = kid(bind, switch_node, idx);
        const MsfParserNode *case_node = node(bind, child_id);
        if (case_node->kind != rule->case_) {
            if (idx > 0 && !word_leaf(bind, child_id)) {
                return false;
            }
            continue;
        }

        if (has_kid(bind, case_node, rule->defaults, (MsfSemaList) { 0, 0 })) {
            if (case_has_attribute_word(bind, case_node, rule->unknown)) {
                cases->has_unknown_default = true;
            } else {
                cases->has_plain_default = true;
            }
            continue;
        }

        if (subtree_holds_own_case(bind, child_id, rule, true)) {
            return false;
        }

        for (uint32_t sub_idx = 0; sub_idx < case_node->nkids; sub_idx++) {
            const MsfParserNode *label_node = node(bind, kid(bind, case_node, sub_idx));
            if (label_node->kind == rule->label &&
                !read_case_label(bind, space, cases, label_node, subject_ty)) {
                return false;
            }
        }
    }
    return true;
}

static void check_single_switch(
    Bind *bind,
    PatternSpace *space,
    SwitchCases *cases,
    uint32_t switch_id
) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    const MsfParserNode *switch_node = node(bind, switch_id);

    space->npatterns = 0;
    space->nsubs = 0;
    space->work = 0;
    space->give_up = false;
    add_pattern(space, (Pattern) { .wild = true });
    *cases = (SwitchCases) { .rows = cases->rows };

    MsfSemaTy subject_ty =
        (switch_node->nkids != 0 && node(bind, kid(bind, switch_node, 0))->kind != rule->case_)
        ? solved_ty(bind, kid(bind, switch_node, 0))
        : ty_none();
    if (!read_switch_cases(bind, space, switch_node, &subject_ty, cases) ||
        cases->has_plain_default ||
        cases->nrows == 0) {
        return;
    }

    int16_t diag = cases->has_unknown_default ? rule->unknown_diag : rule->diag;
    space->work = 0;
    space->give_up = false;
    if (!space->oom &&
        !matrix_covers(space, cases->rows, cases->nrows, 1) &&
        !space->give_up &&
        diag >= 0) {
        PUSH(
            bind->out,
            bind->out->diags,
            bind->out->ndiags,
            bind->out->diags_cap,
            (MsfSemaDiag) {
                (uint32_t)diag,
                switch_node->first,
                MSF_SEMA_NO_NAME,
                MSF_SEMA_NO_NAME,
                MSF_SEMA_NO_NAME,
            }
        );
    }
}

bool check_exhaustive(Bind *bind) {
    const MsfSemaExhaustive *rule = &bind->rules->exhaustive;
    if (rule->node < 0 || rule->diag < 0) {
        return true;
    }

    PatternSpace space = {
        .patterns = malloc(MAX_PATTERNS * sizeof(Pattern)),
        .subs = malloc(MAX_PATTERNS * sizeof(uint32_t)),
    };
    SwitchCases cases = {
        .rows = malloc(MAX_ROWS * sizeof(uint32_t)),
    };

    bool ok = space.patterns != NULL && space.subs != NULL && cases.rows != NULL;
    if (!ok) {
        bind->out->out_of_memory = true;
    }
    for (uint32_t node_id = 0; ok && node_id < bind->tree->nnodes; node_id++) {
        if (!node_is_dropped(bind, node_id) && node(bind, node_id)->kind == rule->node) {
            check_single_switch(bind, &space, &cases, node_id);
            if (space.oom || bind->out->out_of_memory) {
                bind->out->out_of_memory = true;
                ok = false;
            }
        }
    }

    free(space.patterns);
    free(space.subs);
    free(cases.rows);
    return ok;
}
