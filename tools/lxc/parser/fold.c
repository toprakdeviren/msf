/* Conservative validation of the AST element streams that reach a fold rule. */

#include "internal.h"

enum { NEED_FIRST, NEED_OPERATOR, NEED_RIGHT, FOLD_STATES };
enum { VALID_FOLD = 1u << NEED_OPERATOR };

/* For each entry state, a bit set of possible exit states. */
typedef struct {
    uint8_t exits[FOLD_STATES];
} Shape;

static const Shape empty = { { 1u << NEED_FIRST, 1u << NEED_OPERATOR, 1u << NEED_RIGHT } };

static Shape unite(Shape left, Shape right) {
    for (unsigned state = 0; state < FOLD_STATES; state++) {
        left.exits[state] |= right.exits[state];
    }
    return left;
}

static Shape concatenate(Shape left, Shape right) {
    Shape combined = { 0 };

    for (unsigned from = 0; from < FOLD_STATES; from++) {
        for (unsigned middle = 0; middle < FOLD_STATES; middle++) {
            if (left.exits[from] & (1u << middle)) {
                combined.exits[from] |= right.exits[middle];
            }
        }
    }
    return combined;
}

static Shape repeated(Shape body) {
    Shape all = unite(empty, body);

    /* A simple path between any two states uses at most FOLD_STATES - 1 edges. */
    return concatenate(all, all);
}

static Shape element(bool can_be_closed, bool can_be_open) {
    return (Shape) { {
        VALID_FOLD,
        (can_be_closed ? VALID_FOLD : 0) | (can_be_open ? 1u << NEED_RIGHT : 0),
        VALID_FOLD
    } };
}

static Shape named_node(const MsfParserTables *tables, int32_t kind) {
    for (uint32_t index = 0; index < tables->noperators; index++) {
        const MsfParserOperator *operator = &tables->operators[index];

        if (operator->ntext == 0 && operator->node == kind) {
            return element(operator->closed, !operator->closed);
        }
    }
    return element(false, true);
}

static Shape leaf(const Grammar *grammar, const MsfParserTables *tables, const Expression *expression) {
    const MsfParserTest *test = &grammar->tests.v[expression->arg];
    bool might_close = false;

    for (uint32_t index = 0; index < tables->noperators; index++) {
        const MsfParserOperator *operator = &tables->operators[index];

        if (operator->ntext == 0 || !operator->closed) {
            continue;
        }
        /* HEAD gives a prefix. An aux identity alone also does not pin the source spelling. */
        if (expression->kind == X_HEAD || test->ntext == 0) {
            might_close = true;
        } else if (operator->ntext == test->ntext &&
                   memcmp(grammar->text.v + operator->text, grammar->text.v + test->text, test->ntext) == 0) {
            return element(true, false);
        }
    }
    return element(might_close, true);
}

static Shape shape_of(const Grammar *grammar, const MsfParserTables *tables, const Shape *rules,
                      const Expression *expression) {
    switch (expression->kind) {
    case X_RULE:
        return rules[expression->arg];

    case X_TOKEN:
    case X_HEAD:
        return expression->leaf_policy == MSF_PARSER_LEAF_NONE ? empty : leaf(grammar, tables, expression);

    case X_SEQ:
    case X_CHOICE: {
        bool sequence = expression->kind == X_SEQ;
        Shape shape = sequence ? empty : (Shape) { 0 };

        for (size_t index = 0; index < expression->kids.n; index++) {
            Shape child = shape_of(grammar, tables, rules, expression->kids.v[index]);

            shape = sequence ? concatenate(shape, child) : unite(shape, child);
        }
        return shape;
    }

    case X_STAR:
    case X_PLUS:
    case X_OPT: {
        Shape child = shape_of(grammar, tables, rules, expression->kids.v[0]);

        if (expression->kind == X_OPT) {
            return unite(empty, child);
        }
        Shape closure = repeated(child);

        return expression->kind == X_STAR ? closure : concatenate(child, closure);
    }

    case X_WITH:
    case X_WITHOUT:
    case X_FIELD:
    case X_SAMELINE:
    case X_GLUED:
        return shape_of(grammar, tables, rules, expression->kids.v[0]);

    default:
        return empty;
    }
}

void check_fold_inputs(Grammar *grammar, const MsfParserTables *tables) {
    Shape *rules = xcalloc(grammar->rules.n, sizeof *rules);
    bool changed;
    do {
        changed = false;
        for (size_t index = 0; index < grammar->rules.n; index++) {
            const GrammarRule *rule = &grammar->rules.v[index];
            Shape shape = rule->node == NULL ? shape_of(grammar, tables, rules, rule->body)
                          : rule->fold || rule->lift ? element(true, true)
                          : named_node(tables, find_node_kind(grammar, rule->node));

            for (unsigned state = 0; state < FOLD_STATES; state++) {
                if (rules[index].exits[state] != shape.exits[state]) {
                    rules[index].exits[state] = shape.exits[state];
                    changed = true;
                }
            }
        }
    } while (changed);

    for (size_t index = 0; index < grammar->rules.n; index++) {
        const GrammarRule *rule = &grammar->rules.v[index];

        if (!rule->fold) {
            continue;
        }
        Shape body = shape_of(grammar, tables, rules, rule->body);

        if (body.exits[NEED_FIRST] == (1u << NEED_FIRST)) {
            fail_at_line(grammar, rule->line, "fold %s cannot produce an operand", rule->name);
        }
        if ((body.exits[NEED_FIRST] & VALID_FOLD) == 0) {
            fail_at_line(grammar, rule->line, "fold %s cannot produce a complete operator sequence", rule->name);
        }
    }
    free(rules);
}
