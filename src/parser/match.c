/*
 * match.c
 *
 * PEG matching: an expression of the syntax tables at the position.
 *
 *   - A sequence matches its parts in order; a choice takes its first alternative that
 *     matches.
 *   - A failed match leaves nothing behind: the position, the nodes and the children waiting
 *     for their node are put back (match).
 *   - A token of a `leaves` kind (or marked ^) becomes a leaf.
 *   - A rule with a node kind turns the children made during its match into one node (`node?`:
 *     unless there is exactly one). A `fold` rule's children are folded instead (fold.c).
 *   - Context flags are set by `with`, cleared by `without`, asked by `when` and `unless`.
 *
 * This is the hot path of the parser, so its parts stay in one file: the compiler inlines the
 * token tests into match_expression. The recursion goes match -> match_expression -> match (or
 * call_rule -> match), one level per nested expression; the stack each level takes is what
 * MSF_PARSER_DEFAULT_DEPTH is measured against.
 *
 * This file owns parse->position, parse->flags, parse->steps_left and parse->unsettled.
 */

#include "internal.h"


/* ============================================================
 * TOKENS
 * ============================================================ */

/* A whole token that passes the test. */
static bool match_token(Parse *parse, int32_t test_index, uint8_t leaf_policy) {
    const MsfParserTest *test = &parse->syntax->tests[test_index];

    /*
     * `matched` makes the same test. A function shared by the two stays out of line, and that
     * call on the hottest test costs lex+parse about 2%.
     */
    if (!at_token_start(parse) || !passes(parse, current(parse), test)) {
        failed_at(parse, test_index);
        return false;
    }

    uint32_t token = parse->position.token++;

    if (leaf_policy == MSF_PARSER_LEAF_FROM_TEST) {
        bool word = test->ntext != 0 || test->aux_table != -1 || test->kind < 0;
        leaf_policy = !test->leaf ? MSF_PARSER_LEAF_NONE : word ? MSF_PARSER_LEAF_WORD : MSF_PARSER_LEAF_KIND;
    }
    if (leaf_policy != MSF_PARSER_LEAF_NONE) {
        make_leaf(parse, token, 0, leaf_policy == MSF_PARSER_LEAF_WORD);
    }

    return !parse_stopped(parse);
}


/* The first characters of a token (the `>` of `>>`). The rest of it is read next. */
static bool match_split(Parse *parse, int32_t test_index) {
    const MsfParserTest *test = &parse->syntax->tests[test_index];

    bool past_last_token = parse->position.token >= parse->token_count;

    if (past_last_token || !passes_from(parse, current(parse), parse->position.offset, test, false)) {
        failed_at(parse, test_index);
        return false;
    }

    parse->position.offset += test->ntext;

    bool token_used_up = parse->position.offset == current(parse)->len;

    if (token_used_up) {
        parse->position.token++;
        parse->position.offset = 0;
    }

    return true;
}


/* A whole token but its last characters (the `~=` of `~=<`). They are read next. */
static bool match_head(Parse *parse, int32_t test_index, uint8_t leaf_policy) {
    const MsfParserTest *test = &parse->syntax->tests[test_index];

    /* The bytes before the test's spelling; 0: no such token here. */
    uint32_t head = 0;

    if (at_token_start(parse) && current(parse)->len > test->ntext) {
        head = current(parse)->len - test->ntext;
    }

    const char *tail = parse->syntax->text + test->text;

    if (head == 0 || !spelled(parse, current(parse), head, tail, test->ntext, true)) {
        failed_at(parse, test_index);
        return false;
    }

    bool make_head_leaf = leaf_policy == MSF_PARSER_LEAF_FROM_TEST ? test->leaf
                                                                 : leaf_policy != MSF_PARSER_LEAF_NONE;
    if (make_head_leaf) {
        make_leaf(parse, parse->position.token, head, false);
    }

    if (parse_stopped(parse)) {
        return false;
    }
    parse->position.offset = head;
    return true;
}


/*
 * `matched '{'`: an opener of a pair (`pairs`), and every token up to and with its partner. The
 * partners are found when first asked (pairs.c).
 */
static bool match_matched(Parse *parse, int32_t test_index) {
    const MsfParserTest *test = &parse->syntax->tests[test_index];

    if (!at_token_start(parse) || !passes(parse, current(parse), test)) {
        failed_at(parse, test_index);
        return false;
    }

    if (parse->partners == NULL && !find_partners(parse)) {
        return false;
    }

    int32_t partner = parse->partners[parse->position.token];

    if (partner < 0) {
        return false;
    }

    parse->position.token = (uint32_t)partner + 1;
    return true;
}


/* `prev`: the token before the position, whole, passes the test. Nothing is read. */
static bool previous_token_passes(const Parse *parse, int32_t test_index) {
    uint32_t at = parse->position.token;

    if (parse->position.offset != 0 || at == 0) {
        return false;
    }

    return passes(parse, &parse->tokens[at - 1], &parse->syntax->tests[test_index]);
}


/* `glued`: no space between the token before and the position. */
static bool glued_to_previous(const Parse *parse) {
    if (parse->position.offset != 0) {
        return true; /* inside a token: glued to its own first characters */
    }

    uint32_t at = parse->position.token;

    if (at == 0 || at >= parse->token_count) {
        return false;
    }

    const MsfLexerToken *before = &parse->tokens[at - 1];

    return before->pos + before->len == current(parse)->pos;
}


/* ============================================================
 * EXPRESSIONS
 * ============================================================ */

/* Every part, in order. */
static bool match_sequence(Parse *parse, const uint32_t *parts, uint32_t count) {
    for (uint32_t index = 0; index < count; index++) {
        if (!match(parse, (int32_t)parts[index])) {
            return false;
        }
    }

    return true;
}


/* The first alternative that matches. */
static uint32_t aux_key(const Parse *parse, const MsfLexerToken *token) {
    const MsfParserTables *syntax = parse->syntax;

    if (token->aux >= 0) {
        if (token->aux_table == MSF_LEXER_TABLE_KEYWORDS) {
            return syntax->keyword_key + (uint32_t)token->aux;
        }
        if (token->aux_table >= 0) {
            return syntax->entry_key + parse->lexer->tables[token->aux_table].entries + (uint32_t)token->aux;
        }
    }
    return UINT32_MAX;
}


/* An eliminated alternative still counts as one attempted match, as with a FIRST rejection. */
static bool charge_alternatives(Parse *parse, uint32_t count) {
    if ((uint64_t)count > (uint64_t)parse->steps_left) {
        parse->steps_left = -1;
        return false;
    }
    parse->steps_left -= (long)count;
    return true;
}


static bool match_dispatched_choice(Parse *parse, const uint32_t *alternatives, uint32_t count,
                                    const MsfParserChoice *choice) {
    const MsfLexerToken *token = current(parse);
    uint32_t key = choice->by_kind ? token->kind : aux_key(parse, token);
    const MsfParserChoiceEntry *entries = parse->syntax->choice_entries + choice->entries;
    uint32_t low = 0;
    uint32_t high = choice->nentries;

    while (low < high) {
        uint32_t middle = low + (high - low) / 2;

        if (entries[middle].key < key) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    uint32_t candidate = low < choice->nentries && entries[low].key == key
                         ? entries[low].alternative : count;

    if (!charge_alternatives(parse, candidate) || candidate == count) {
        return false;
    }
    if (match(parse, (int32_t)alternatives[candidate])) {
        return true;
    }
    if (!parse_stopped(parse)) {
        charge_alternatives(parse, count - candidate - 1);
    }
    return false;
}


static bool match_choice(Parse *parse, const uint32_t *alternatives, uint32_t count, int32_t dispatch) {
    if (dispatch >= 0 && (uint32_t)dispatch < parse->syntax->nchoices && !parse->report &&
        parse->expression_depth < parse->max_expression_depth && at_token_start(parse)) {
        return match_dispatched_choice(parse, alternatives, count, &parse->syntax->choices[dispatch]);
    }

    for (uint32_t index = 0; index < count; index++) {
        if (match(parse, (int32_t)alternatives[index])) {
            return true;
        }
        if (parse_stopped(parse)) {
            return false;
        }
    }

    return false;
}


/*
 * As often as the expression matches: `*`, or `+` (at_least_once). One caller only, so that it
 * is inlined and a repeat takes no stack frame of its own.
 */
static bool match_repeatedly(Parse *parse, int32_t repeated, bool at_least_once, bool advances) {
    if (advances) {
        if (at_least_once && !match(parse, repeated)) {
            return false;
        }
        while (match(parse, repeated)) {
        }
        return !parse_stopped(parse);
    }

    if (at_least_once) {
        Position before = parse->position;

        if (!match(parse, repeated)) {
            return false;
        }

        if (parse->position.token == before.token && parse->position.offset == before.offset) {
            return true;
        }
    }

    for (;;) {
        Checkpoint saved = save(parse);

        if (!match(parse, repeated)) {
            return !parse_stopped(parse);
        }

        bool matched_nothing =
            parse->position.token == saved.position.token &&
            parse->position.offset == saved.position.offset;

        /* It matched nothing: undo its side effects (empty node, report) and stop. */
        if (matched_nothing) {
            restore(parse, saved);
            return true;
        }
    }
}


/* `&x` (wanted true) or `!x` (wanted false): whether x matches here. Nothing is read. */
static bool look_ahead(Parse *parse, int32_t expression, bool wanted) {
    Checkpoint checkpoint = save(parse);
    bool saved_report = parse->report;

    /* Failures inside `!x` are what the predicate wants, not what the grammar expects. */
    if (!wanted) {
        parse->report = false;
    }

    bool matched = match(parse, expression);

    parse->report = saved_report;
    restore(parse, checkpoint);
    return !parse_stopped(parse) && matched == wanted;
}


/* `with F x` (set) or `without F x` (cleared): x with the flag so; then the flags as before. */
static bool match_with_flag(Parse *parse, int32_t flag, bool set, int32_t expression) {
    uint32_t saved = parse->flags;

    if (set) {
        parse->flags |= 1u << flag;
    } else {
        parse->flags &= ~(1u << flag);
    }

    bool matched = match(parse, expression);

    parse->flags = saved;
    return matched;
}


static bool flag_is_set(const Parse *parse, int32_t flag) {
    return (parse->flags >> flag) & 1;
}


/* `name:x`: what x leaves waiting is in the field. */
static bool match_field(Parse *parse, uint16_t field, int32_t expression) {
    size_t base = parse->waiting_count;

    if (!match(parse, expression)) {
        return false;
    }

    set_waiting_field(parse, base, field);
    return true;
}


/* `report D`: the diagnostic, at the position. */
bool parser_add_report(Parse *parse, uint32_t diagnostic) {
    MsfParserDiag diag = {
        .diag = diagnostic,
        .token = parse->position.token
    };

    PUSH(parse, parse->out->diags, parse->out->ndiags, parse->out->diags_cap, diag);
    if (parse->out_of_memory) {
        return false;
    }

    parse->unsettled++;
    return true;
}


/*
 * `hint x`: the place where x's match ends is reported to the caller, to lex again there.
 * Nothing is read, and it never matches.
 */
static bool report_hint(Parse *parse, int32_t expression) {
    Checkpoint checkpoint = save(parse);

    /* Not past the last token: there is no place to lex again there. */
    bool matched = match(parse, expression) && parse->position.token < parse->token_count;
    uint32_t at = matched ? current(parse)->pos + parse->position.offset : 0;

    restore(parse, checkpoint);

    if (matched) {
        add_hint(parse, at);
    }

    return false;
}


static bool match_expression(Parse *parse, const MsfParserExpr *expr) {
    const uint32_t *kids = expr->nkids == 0 ? NULL : parse->syntax->kids + expr->kids;

    switch ((MsfParserKind)expr->kind) {
    case X_SEQ:
        return match_sequence(parse, kids, expr->nkids);

    case X_CHOICE:
        return match_choice(parse, kids, expr->nkids, expr->arg);

    case X_PLUS:
    case X_STAR:
        return match_repeatedly(parse, (int32_t)kids[0], expr->kind == X_PLUS, expr->advances);

    case X_OPT:
        match(parse, (int32_t)kids[0]);
        return !parse_stopped(parse);

    case X_TOKEN:
        return match_token(parse, expr->arg, expr->leaf_policy);

    case X_SPLIT:
        return match_split(parse, expr->arg);

    case X_HEAD:
        return match_head(parse, expr->arg, expr->leaf_policy);

    case X_MATCHED:
        return match_matched(parse, expr->arg);

    case X_PREV:
        return previous_token_passes(parse, expr->arg);

    case X_RULE:
        return call_rule(parse, expr->arg);

    case X_AND:
        return look_ahead(parse, (int32_t)kids[0], true);

    case X_NOT:
        return look_ahead(parse, (int32_t)kids[0], false);

    case X_SAMELINE:
        return !line_break_before(parse) && match(parse, (int32_t)kids[0]);

    case X_GLUED:
        return glued_to_previous(parse) && match(parse, (int32_t)kids[0]);

    case X_NEWLINE:
        return line_break_before(parse);

    case X_WITH:
        return match_with_flag(parse, expr->arg, true, (int32_t)kids[0]);

    case X_WITHOUT:
        return match_with_flag(parse, expr->arg, false, (int32_t)kids[0]);

    case X_WHEN:
        return flag_is_set(parse, expr->arg);

    case X_UNLESS:
        return !flag_is_set(parse, expr->arg);

    case X_FIELD:
        return match_field(parse, (uint16_t)expr->arg, (int32_t)kids[0]);

    case X_REPORT:
        return parser_add_report(parse, (uint32_t)expr->arg);

    case X_HINT:
        return report_hint(parse, (int32_t)kids[0]);

    case X_CLEAN:
        return parse->unsettled == 0;

    case X_SETTLE:
        parse->unsettled = 0;
        return true;
    }

    return false;
}


/*
 * Whether the token at the position can start a match of the expression: its first set,
 * computed from the rules like the lexer's stop sets. A token can start it by its kind, as a
 * keyword, as an entry of a lexer table, or by passing one of the set's tests.
 */
static bool can_start(const Parse *parse, const MsfParserExpr *expr) {
    /* No set, inside a token, or the failure report wants every test to be tried. */
    if (expr->first < 0 || parse->position.offset != 0 || parse->report) {
        return true;
    }

    /* Past the last token (a `^any` took eof): no token to start with. */
    if (parse->position.token >= parse->token_count) {
        return false;
    }

    const MsfParserTables *syntax = parse->syntax;
    const MsfParserFirst *first = &syntax->firsts[expr->first];
    const uint32_t *bits = &syntax->first_bits[first->bits];
    const MsfLexerToken *token = current(parse);

    if (bit_is_set(bits, token->kind)) {
        return true;
    }

    uint32_t key = aux_key(parse, token);
    if (key != UINT32_MAX && bit_is_set(bits, key)) {
        return true;
    }

    for (uint32_t index = 0; index < first->ntests; index++) {
        const MsfParserTest *test = &syntax->tests[syntax->first_tests[first->tests + index]];

        if (passes(parse, token, test)) {
            return true;
        }
    }

    return false;
}


bool match(Parse *parse, int32_t expression) {
    if (parse_stopped(parse) || --parse->steps_left < 0) {
        return false;
    }

    const MsfParserExpr *expr = &parse->syntax->exprs[expression];

    if (!can_start(parse, expr)) {
        return false;
    }

    if (parse->expression_depth == parse->max_expression_depth) {
        parse->too_deep = true;
        parse->out->expression_too_deep = true;
        remember_stop(parse);
        return false;
    }

    bool keep_checkpoint = !expr->no_checkpoint;
    Checkpoint checkpoint;
    if (keep_checkpoint) {
        checkpoint = save(parse);
    }

    parse->expression_depth++;
    bool matched = match_expression(parse, expr);
    parse->expression_depth--;

    if (matched && !parse_stopped(parse)) {
        return true;
    }

    if (parse_stopped(parse)) {
        remember_stop(parse);
    } else {
        failed_at(parse, -1);
    }
    if (keep_checkpoint) {
        restore(parse, checkpoint);
    }
    return false;
}


/* ============================================================
 * RULES
 * ============================================================ */

/*
 * The rule's node over the children waiting since `base`, which then waits for its parent in
 * their place. The node's tokens are [first, the position], a token split at the position
 * counted whole.
 */
static void make_rule_node(Parse *parse, const MsfParserRule *rule, size_t base, Position start) {
    size_t count = parse->waiting_count - base;

    /* `node?`: the one child is the match. A field it had was one of the node not made. */
    if (rule->lift && count == 1) {
        set_waiting_field(parse, base, 0);
        return;
    }

    bool empty = start.token == parse->position.token && start.offset == parse->position.offset;
    uint32_t end = parse->position.token + (!empty && parse->position.offset != 0);

    parse->waiting_count = base;

    const uint32_t *children = count == 0 ? NULL : parse->waiting + base;
    uint32_t node = make_node(parse, rule->node, start.token, end, children, count);
    if (node != UINT32_MAX && empty) {
        parse->out->nodes[node].empty_offset = start.offset;
    }

    wait_for_parent(parse, node);
}


bool call_rule(Parse *parse, int32_t rule_index) {
    const MsfParserRule *rule = &parse->syntax->rules[rule_index];
    size_t base = parse->waiting_count;
    Position start = parse->position;
    bool makes_node = rule->node >= 0;

    if (!go_deeper(parse)) {
        return false;
    }

    /* A node counts its own unsettled diagnostics; its parent's count gets them once it is made. */
    size_t parent_unsettled = parse->unsettled;

    if (makes_node) {
        parse->unsettled = 0;
    }

    bool matched = match(parse, rule->expr);

    if (makes_node) {
        parse->unsettled = parent_unsettled + (matched ? parse->unsettled : 0);
    }

    if (!matched) {
        parse->depth--;
        return false;
    }

    /* No node of its own: its children wait for the caller's. */
    if (!makes_node) {
        parse->depth--;
        return true;
    }

    if (rule->fold) {
        if (parse->syntax->default_group < 0 ||
            (uint32_t)parse->syntax->default_group >= parse->syntax->ngroups) {
            parse->out->invalid_grammar = true;
        } else {
            fold(parse, rule->node, base);
        }
    } else {
        make_rule_node(parse, rule, base, start);
    }

    parse->depth--;
    return !parse_stopped(parse);
}
