/*
 * fold.c
 *
 * `fold`: a rule whose children are operands and operators in a row. The precedence table
 * makes them a tree (precedence climbing).
 *
 * An operator is one of:
 *
 *   - the tables': a node of an operator kind, or a leaf spelled as one;
 *   - the options': a leaf spelled as one of the source's own operators (MsfParserOptions);
 *   - else, the default group's.
 *
 * Groups bind tighter the later they are written. A closed operator (a postfix one) takes no
 * right operand.
 */

#include "internal.h"


/*
 * What folding needs of an operator: how tight it binds (its level), which way (its assoc),
 * whether it takes a right operand (closed: it does not).
 */
typedef struct {
    int32_t level;
    uint32_t group;
    uint32_t token;
    int assoc;
    bool closed;
    bool known;
} OperatorInfo;


/* An operator in the tables' group `group`: the group's level on the MSF_PARSER_LEVEL_STEP scale. */
static OperatorInfo operator_in_group(
    const MsfParserTables *syntax,
    int group,
    bool closed,
    bool known
) {
    return (OperatorInfo) {
        .level = MSF_PARSER_LEVEL_STEP * group,
        .group = (uint32_t)group,
        .assoc = syntax->groups[group].assoc,
        .closed = closed,
        .known = known
    };
}


/* Whether a leaf node spells `text[0 .. length)`, honoring a `head` leaf's own `length`. */
static bool leaf_spelled(
    const Parse *parse,
    const MsfParserNode *node,
    const MsfLexerToken *token,
    const char *text,
    uint32_t length
) {
    uint32_t leaf_len = node->length != 0 ? node->length : token->len;

    return leaf_len == length && memcmp(parse->source + token->pos, text, length) == 0;
}


/* Compare an element against a generated operator key, respecting HEAD's shorter spelling. */
static int compare_operator(
    const Parse *parse,
    const MsfParserOperator *op,
    const MsfParserNode *node,
    const MsfLexerToken *token,
    uint32_t length
) {
    if (length != op->ntext) {
        return length < op->ntext ? -1 : 1;
    }
    if (length == 0) {
        return (node->kind > op->node) - (node->kind < op->node);
    }

    return memcmp(parse->source + token->pos, parse->syntax->text + op->text, length);
}


static const MsfParserOperator *static_operator(const Parse *parse, const MsfParserNode *node,
                                               const MsfLexerToken *token) {
    const MsfParserTables *syntax = parse->syntax;
    uint32_t length = token == NULL ? 0 : node->length != 0 ? node->length : token->len;

    if (!syntax->operators_sorted) {
        for (uint32_t index = 0; index < syntax->noperators; index++) {
            if (compare_operator(parse, &syntax->operators[index], node, token, length) == 0) {
                return &syntax->operators[index];
            }
        }
        return NULL;
    }

    uint32_t low = 0;
    uint32_t high = syntax->noperators;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        const MsfParserOperator *op = &syntax->operators[middle];
        int order = compare_operator(parse, op, node, token, length);

        if (order == 0) {
            return op;
        }
        if (order < 0) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }

    return NULL;
}


static OperatorInfo operator_of(const Parse *parse, uint32_t element) {
    const MsfParserTables *syntax = parse->syntax;
    const MsfParserNode *node = &parse->out->nodes[element];
    const MsfLexerToken *token = node->kind == MSF_PARSER_LEAF ? &parse->tokens[node->first] : NULL;

    const MsfParserOperator *fixed = static_operator(parse, node, token);

    if (fixed != NULL) {
        if (!syntax->operators_sorted) {
            OperatorInfo info = operator_in_group(syntax, fixed->group, fixed->closed, true);
            info.token = node->first;
            return info;
        }
        return (OperatorInfo) { .level = fixed->level, .assoc = fixed->assoc,
                                .group = (uint32_t)fixed->group, .token = node->first,
                                .closed = fixed->closed, .known = true };
    }

    bool options_may_have_it = node->kind == MSF_PARSER_LEAF && parse->options != NULL;

    if (options_may_have_it) {
        for (size_t index = 0; index < parse->options->noperators; index++) {
            const MsfParserExtraOperator *op = &parse->options->operators[index];

            if (leaf_spelled(parse, node, token, op->text, op->len)) {
                return (OperatorInfo) {
                    .level = op->level,
                    .group = op->precedence_group,
                    .token = node->first,
                    .assoc = op->assoc,
                    .closed = false,
                    .known = parse->options->compare_precedence == NULL || op->precedence_group != UINT32_MAX
                };
            }
        }
    }

    return operator_in_group(syntax, syntax->default_group, false, false);
}


static MsfParserPrecedence compare_precedence(const Parse *parse, OperatorInfo left, OperatorInfo right) {
    const MsfParserOptions *options = parse->options;

    if (options != NULL && options->compare_precedence != NULL && left.known && right.known) {
        return options->compare_precedence(options->precedence_context, left.group, right.group);
    }
    if (left.level == right.level) {
        return MSF_PARSER_SAME_GROUP;
    }
    return left.level < right.level ? MSF_PARSER_LOOSER : MSF_PARSER_TIGHTER;
}


typedef struct {
    size_t index;
    OperatorInfo operator;
    bool unordered;
    uint32_t conflict;
} PendingOperator;


/*
 * Precedence climbing over elements[*at .. count): an operand, then operators, each with a right
 * operand unless closed. A right operand takes tighter operators (and those in the same group
 * if right-associative). An unrelated operator is left for the caller and marked for diagnosis.
 */
static uint32_t climb(
    Parse *parse,
    int32_t kind,
    const uint32_t *elements,
    size_t *at,
    size_t count,
    const OperatorInfo *bound,
    PendingOperator *pending
) {
    uint32_t left = elements[(*at)++];
    OperatorInfo previous = { 0 };

    while (*at < count) {
        uint32_t operator_node = elements[*at];
        if (pending->index != *at) {
            *pending = (PendingOperator) { .index = *at, .operator = operator_of(parse, operator_node) };
        }
        OperatorInfo op = pending->operator;

        if (bound != NULL) {
            MsfParserPrecedence order = compare_precedence(parse, op, *bound);

            if (order == MSF_PARSER_UNRELATED) {
                if (!pending->unordered) {
                    pending->unordered = true;
                    pending->conflict = bound->token;
                }
                break;
            }
            if (order == MSF_PARSER_LOOSER || (order == MSF_PARSER_SAME_GROUP && bound->assoc != MSF_PARSER_RIGHT)) {
                break;
            }
        }

        (*at)++;

        bool unordered = pending->unordered;
        uint32_t conflict = pending->conflict;
        bool non_assoc = op.known && previous.known && op.assoc == MSF_PARSER_NONE &&
                         previous.assoc == MSF_PARSER_NONE &&
                         compare_precedence(parse, op, previous) == MSF_PARSER_SAME_GROUP;

        uint32_t children[3] = { left, operator_node, 0 };
        size_t child_count = 2;

        /* Keep an open operator missing its final operand in the recovered tree. */
        if (!op.closed && *at < count) {
            if (!go_deeper(parse)) {
                return UINT32_MAX;
            }
            uint32_t right = climb(parse, kind, elements, at, count, &op, pending);

            parse->depth--;
            if (right == UINT32_MAX) {
                return UINT32_MAX;
            }
            children[child_count++] = right;
        }

        left = make_node_over(parse, kind, children, child_count);
        if (left == UINT32_MAX) {
            return UINT32_MAX;
        }
        parse->out->nodes[left].non_assoc = non_assoc;
        if (unordered) {
            parse->out->nodes[left].unordered_precedence = true;
            parse->out->nodes[left].precedence_conflict = conflict;
        }
        previous = op;
    }

    return left;
}


/*
 * Climbing makes nodes but puts nothing on `waiting`, so the row is read where it is (as
 * call_rule does).
 */
void fold(Parse *parse, int32_t kind, size_t base) {
    size_t count = parse->waiting_count - base;

    if (count == 0) {
        parse->out->invalid_grammar = true;
        return;
    }
    /* One operand: it is the expression. */
    if (count == 1) {
        return;
    }

    /* An operand is in no field of the operator's node. */
    set_waiting_field(parse, base, 0);

    const uint32_t *elements = parse->waiting + base;

    parse->waiting_count = base;

    size_t at = 0;

    PendingOperator pending = { .index = SIZE_MAX };
    uint32_t tree = climb(parse, kind, elements, &at, count, NULL, &pending);

    /* waiting[base] is written over only now, after climbing. */
    wait_for_parent(parse, tree);
}
