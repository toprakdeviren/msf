/*
 * parser/first.c
 *
 * First sets: the tokens a match of each rule and each expression can start with, over the lexer's
 * keys (kinds, keywords, table entries) and the tests that need a spelling.
 *
 *   FIRST SETS  the tokens a match can start with
 */

#include "internal.h"


/* Whether an expression can succeed at its starting position. Rule values grow until stable. */
static bool may_stay(const Grammar *grammar, const Expression *expression) {
    switch (expression->kind) {
    case X_RULE:
        return grammar->rules.v[expression->arg].may_stay;

    case X_SEQ:
        for (size_t index = 0; index < expression->kids.n; index++) {
            if (!may_stay(grammar, expression->kids.v[index])) {
                return false;
            }
        }
        return true;

    case X_CHOICE:
        for (size_t index = 0; index < expression->kids.n; index++) {
            if (may_stay(grammar, expression->kids.v[index])) {
                return true;
            }
        }
        return false;

    case X_PLUS:
    case X_SAMELINE:
    case X_GLUED:
    case X_WITH:
    case X_WITHOUT:
    case X_FIELD:
        return may_stay(grammar, expression->kids.v[0]);

    case X_TOKEN:
    case X_MATCHED:
    case X_SPLIT:
    case X_HEAD:
    case X_HINT:
        return false;

    default:
        return true;
    }
}


/* Walk every child because even a failed or rewound match can publish hints. */
static bool collect_hints(const Grammar *grammar, Expression *expression, bool *changed) {
    bool may_hint = expression->kind == X_HINT;

    if (expression->kind == X_RULE) {
        may_hint = grammar->rules.v[expression->arg].body->may_hint;
    }

    for (size_t index = 0; index < expression->kids.n; index++) {
        may_hint |= collect_hints(grammar, expression->kids.v[index], changed);
    }

    if (may_hint && !expression->may_hint) {
        expression->may_hint = true;
        *changed = true;
    }
    return expression->may_hint;
}


static void check_leading_rule(Grammar *grammar, GrammarRule *rule);


static void check_leading_expression(Grammar *grammar, const Expression *expression) {
    if (expression->kind == X_RULE) {
        check_leading_rule(grammar, &grammar->rules.v[expression->arg]);
        return;
    }

    for (size_t index = 0; index < expression->kids.n; index++) {
        const Expression *kid = expression->kids.v[index];

        check_leading_expression(grammar, kid);
        if (expression->kind == X_SEQ && !may_stay(grammar, kid)) {
            break;
        }
    }
}


static void check_leading_rule(Grammar *grammar, GrammarRule *rule) {
    if (rule->leading_state == FIRST_COMPUTED) {
        return;
    }
    if (rule->leading_state == FIRST_COMPUTING) {
        fail_at_line(grammar, rule->line,
                     "rule %s reaches itself before a token (left recursion)", rule->name);
    }

    rule->leading_state = FIRST_COMPUTING;
    check_leading_expression(grammar, rule->body);
    rule->leading_state = FIRST_COMPUTED;
}


void check_leading_calls(Grammar *grammar) {
    bool changed;
    do {
        changed = false;
        for (size_t index = 0; index < grammar->rules.n; index++) {
            GrammarRule *rule = &grammar->rules.v[index];

            if (!rule->may_stay && may_stay(grammar, rule->body)) {
                rule->may_stay = true;
                changed = true;
            }
            collect_hints(grammar, rule->body, &changed);
        }
    } while (changed);

    for (size_t index = 0; index < grammar->rules.n; index++) {
        check_leading_rule(grammar, &grammar->rules.v[index]);
    }
}


/* ============================================================
 * FIRST SETS
 * ============================================================ */

/* An empty first set. */
static FirstSet *new_first_set(const Grammar *grammar) {
    FirstSet *first = xcalloc(1, sizeof *first);

    first->bits = xcalloc(grammar->first_words, sizeof *first->bits);
    return first;
}


/* Sets the key's bit. */
static void set_key(FirstSet *first, uint32_t key) {
    first->bits[key / 32] |= 1u << (key % 32);
}


/* Adds the test to the set's tests, once. */
static void add_first_test(FirstSet *first, int32_t test) {
    for (size_t index = 0; index < first->tests.n; index++) {
        if (first->tests.v[index] == test) {
            return;
        }
    }

    VPUSH(first->tests, test);
}


/* What test `index` adds: its kind, keyword or entry as a key; a test that needs a spelling
   or a whole table as itself; a test of any token makes the set unknown. */
static void add_test_first(const Grammar *grammar, FirstSet *first, int32_t index) {
    const MsfParserTest *test = &grammar->tests.v[index];
    const MsfLexerTables *lexer = grammar->lexer;

    if (test->kind >= 0) {
        set_key(first, (uint32_t)test->kind);
    } else if (test->aux_table == MSF_LEXER_TABLE_KEYWORDS && test->aux >= 0) {
        set_key(first, lexer->nkinds + (uint32_t)test->aux);
    } else if (test->aux_table >= 0 && test->aux >= 0) {
        set_key(first, lexer->nkinds + lexer->nkeywords
                           + lexer->tables[test->aux_table].entries + (uint32_t)test->aux);
    } else if (test->ntext || test->aux_table != -1) {
        add_first_test(first, index);
    } else {
        first->unknown = true;
    }
}


/* Adds `from`'s keys and tests to `into`, and whether it is unknown; not whether it is
   nullable. */
static void merge_first(const Grammar *grammar, FirstSet *into, const FirstSet *from) {
    into->unknown |= from->unknown;
    into->starts_partial |= from->starts_partial;

    for (uint32_t word = 0; word < grammar->first_words; word++) {
        into->bits[word] |= from->bits[word];
    }

    for (size_t index = 0; index < from->tests.n; index++) {
        add_first_test(into, from->tests.v[index]);
    }
}


static FirstSet *first_of(Grammar *grammar, Expression *expression);


/* A consuming cycle can revisit a rule while its FIRST set is incomplete. */
FirstSet *rule_first(Grammar *grammar, int rule_index) {
    GrammarRule *rule = &grammar->rules.v[rule_index];

    if (rule->first_state == FIRST_COMPUTED) {
        return rule->first;
    }

    if (rule->first_state == FIRST_COMPUTING) {
        FirstSet *not_known = new_first_set(grammar);

        not_known->unknown = true;
        return not_known;
    }

    rule->first_state = FIRST_COMPUTING;
    rule->first = first_of(grammar, rule->body);
    rule->first_state = FIRST_COMPUTED;
    return rule->first;
}


/* A sequence: its kids' sets up to the first kid that cannot be empty; nullable when every
   kid is. */
static void sequence_first(Grammar *grammar, const Expression *expression, FirstSet *first) {
    first->nullable = true;

    for (size_t index = 0; index < expression->kids.n && first->nullable; index++) {
        FirstSet *kid = first_of(grammar, expression->kids.v[index]);

        merge_first(grammar, first, kid);
        first->nullable = kid->nullable;
    }
}


/* A choice: every kid's set; nullable when one kid is. */
static void choice_first(Grammar *grammar, const Expression *expression, FirstSet *first) {
    for (size_t index = 0; index < expression->kids.n; index++) {
        FirstSet *kid = first_of(grammar, expression->kids.v[index]);

        merge_first(grammar, first, kid);
        first->nullable |= kid->nullable;
    }
}


/* The expression's first set, computed once. Every kid's is computed too, also a kid's a
   match cannot start with (zero width, after a kid that cannot be empty): lowering gives
   each expression its own. */
static FirstSet *first_of(Grammar *grammar, Expression *expression) {
    if (expression->first) {
        return expression->first;
    }

    FirstSet *first = new_first_set(grammar);

    switch (expression->kind) {

        case X_TOKEN:
        case X_MATCHED:
            add_test_first(grammar, first, expression->arg);
            break;

        case X_SPLIT:
        case X_HEAD:
            first->starts_partial = true;
            break;

        case X_RULE: {
            FirstSet *rule = rule_first(grammar, expression->arg);

            merge_first(grammar, first, rule);
            first->nullable = rule->nullable;
            break;
        }

        case X_SEQ:
            sequence_first(grammar, expression, first);
            break;

        case X_CHOICE:
            choice_first(grammar, expression, first);
            break;

        case X_STAR:
        case X_OPT:
            merge_first(grammar, first, first_of(grammar, expression->kids.v[0]));
            first->nullable = true;
            expression->advances = expression->kind == X_STAR && !may_stay(grammar, expression->kids.v[0]);
            break;

        case X_PLUS:
        case X_SAMELINE:
        case X_GLUED:
        case X_WITH:
        case X_WITHOUT:
        case X_FIELD: {
            FirstSet *kid = first_of(grammar, expression->kids.v[0]);

            merge_first(grammar, first, kid);
            first->nullable = kid->nullable;
            expression->advances = expression->kind == X_PLUS && !may_stay(grammar, expression->kids.v[0]);
            break;
        }

        case X_AND:
        case X_NOT: {
            Expression *child = expression->kids.v[0];
            FirstSet *child_first = first_of(grammar, child);

            if (child->may_hint) {
                merge_first(grammar, first, child_first);
            }
            first->nullable = true;
            break;
        }

        case X_HINT: {
            FirstSet *child = first_of(grammar, expression->kids.v[0]);

            merge_first(grammar, first, child);
            first->unknown |= child->nullable;
            break;
        }

        case X_REPORT:
        case X_PREV:
        case X_NEWLINE:
        case X_CLEAN:
        case X_SETTLE:
        case X_WHEN:
        case X_UNLESS:
            first->nullable = true; /* zero width */
            break;
    }

    for (size_t index = 0; index < expression->kids.n; index++) {
        first_of(grammar, expression->kids.v[index]);
    }

    expression->first = first;
    return first;
}


static int by_choice_key(const void *left, const void *right) {
    uint32_t left_key = ((const MsfParserChoiceEntry *)left)->key;
    uint32_t right_key = ((const MsfParserChoiceEntry *)right)->key;

    return (left_key > right_key) - (left_key < right_key);
}


/* A kind key can coexist with an aux key on the same token. Only use a single domain for
   dispatch. Within either domain require disjoint, complete, nonnullable FIRST sets. */
int32_t lower_choice_dispatch(Grammar *grammar, const Expression *expression) {
    enum { MIN_DISPATCH_ALTERNATIVES = 4 };
    if (expression->kids.n < MIN_DISPATCH_ALTERNATIVES) {
        return -1;
    }

    VEC(MsfParserChoiceEntry) entries = { 0 };
    uint32_t kind_count = grammar->lexer->nkinds;
    int32_t lowered = -1;
    bool by_kind = false;

    for (size_t index = 0; index < expression->kids.n; index++) {
        const FirstSet *first = expression->kids.v[index]->first;

        if (first->nullable || first->unknown || first->starts_partial || first->tests.n != 0) {
            goto done;
        }
        for (uint32_t word = 0; word < grammar->first_words; word++) {
            uint32_t bits = first->bits[word];

            for (uint32_t bit = 0; bits != 0; bit++, bits >>= 1) {
                if ((bits & 1u) == 0) {
                    continue;
                }
                uint32_t key = word * 32 + bit;
                bool kind_key = key < kind_count;

                if (entries.n == 0) {
                    by_kind = kind_key;
                } else if (by_kind != kind_key) {
                    goto done;
                }
                VPUSH(entries, ((MsfParserChoiceEntry) { key, (uint32_t)index }));
            }
        }
    }

    if (entries.n < MIN_DISPATCH_ALTERNATIVES) {
        goto done;
    }
    qsort(entries.v, entries.n, sizeof *entries.v, by_choice_key);
    for (size_t index = 1; index < entries.n; index++) {
        if (entries.v[index - 1].key == entries.v[index].key) {
            goto done;
        }
    }

    if (grammar->choices.n >= INT32_MAX || entries.n > UINT32_MAX - grammar->choice_entries.n) {
        fail_at_line(grammar, expression->line, "choice dispatch tables exceed their index range");
    }
    lowered = (int32_t)grammar->choices.n;
    VPUSH(grammar->choices, ((MsfParserChoice) {
        .entries = (uint32_t)grammar->choice_entries.n, .nentries = (uint32_t)entries.n, .by_kind = by_kind
    }));
    for (size_t index = 0; index < entries.n; index++) {
        VPUSH(grammar->choice_entries, entries.v[index]);
    }

done:
    free(entries.v);
    return lowered;
}
