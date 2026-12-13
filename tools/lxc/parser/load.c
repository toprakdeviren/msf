/*
 * parser/load.c
 *
 * syntax_load: the file read, checked, resolved, its first sets computed, then lowered to
 * MsfParserTables: expressions, first sets, rules, precedence groups.
 *
 *   LOWERING    expressions, first sets, rules and precedence groups as tables
 *   THE TABLES  syntax_load: the checks and steps in their order, the arrays handed over
 */

#include "internal.h"


/* ============================================================
 * LOWERING
 * ============================================================ */

/* A first set in the tables; -1 when it cannot filter (an empty match is possible, or it is
   not known). */
static int32_t lower_first(Grammar *grammar, const FirstSet *first, int line) {
    if (!first || first->unknown || first->nullable || first->starts_partial) {
        return -1;
    }

    size_t bit_bytes = (size_t)grammar->first_words * sizeof *first->bits;
    size_t test_bytes = first->tests.n * sizeof *first->tests.v;

    for (size_t index = 0; index < grammar->firsts.n; index++) {
        const MsfParserFirst *candidate = &grammar->firsts.v[index];

        if (candidate->ntests == first->tests.n &&
            (bit_bytes == 0 || memcmp(grammar->first_bits.v + candidate->bits, first->bits, bit_bytes) == 0) &&
            (test_bytes == 0 || memcmp(grammar->first_tests.v + candidate->tests, first->tests.v, test_bytes) == 0)) {
            return (int32_t)index;
        }
    }

    if (grammar->firsts.n >= INT32_MAX || grammar->first_words > UINT32_MAX - grammar->first_bits.n ||
        first->tests.n > UINT32_MAX - grammar->first_tests.n) {
        fail_at_line(grammar, line, "FIRST tables exceed their index range");
    }

    MsfParserFirst lowered = { .bits = (uint32_t)grammar->first_bits.n,
                               .tests = (uint32_t)grammar->first_tests.n,
                               .ntests = (uint32_t)first->tests.n };

    for (uint32_t word = 0; word < grammar->first_words; word++) {
        VPUSH(grammar->first_bits, first->bits[word]);
    }

    for (size_t index = 0; index < first->tests.n; index++) {
        VPUSH(grammar->first_tests, first->tests.v[index]);
    }

    VPUSH(grammar->firsts, lowered);
    return (int32_t)grammar->firsts.n - 1;
}


/* Children restore their own failed evaluations. Wrappers known to unwind their own state can
   skip the outer snapshot too. Sequences and repeats may already have accepted earlier children. */
static bool no_checkpoint(const Grammar *grammar, const Expression *expression) {
    switch (expression->kind) {
    case X_SEQ:
        return expression->kids.n <= 1;

    case X_RULE:
        return grammar->rules.v[expression->arg].node == NULL;

    case X_TOKEN:
    case X_HEAD:
        return expression->leaf_policy == MSF_PARSER_LEAF_NONE;

    case X_STAR:
    case X_PLUS:
        return false;

    case X_CHOICE:
    case X_OPT:
    case X_SPLIT:
    case X_AND:
    case X_NOT:
    case X_SAMELINE:
    case X_GLUED:
    case X_NEWLINE:
    case X_WITH:
    case X_WITHOUT:
    case X_WHEN:
    case X_UNLESS:
    case X_HINT:
    case X_FIELD:
    case X_MATCHED:
    case X_REPORT:
    case X_PREV:
    case X_CLEAN:
    case X_SETTLE:
        return true;
    }
    return false;
}


/* The expression's index in the tables, lowered once: its kids first, then its first set (a
   token's own test is its filter), then its slice of kids and itself. */
static int32_t lower_expression(Grammar *grammar, Expression *expression) {
    if (expression->lowered >= 0) {
        return expression->lowered;
    }

    bool prev = expression->kind == X_PREV;
    size_t kid_count = prev ? 0 : expression->kids.n;
    int32_t *kid_index = xcalloc(kid_count ? kid_count : 1, sizeof *kid_index);

    for (size_t index = 0; index < kid_count; index++) {
        kid_index[index] = lower_expression(grammar, expression->kids.v[index]);
    }

    if (grammar->exprs.n >= INT32_MAX || kid_count > UINT32_MAX - grammar->kids.n) {
        fail_at_line(grammar, expression->line, "expression tables exceed their index range");
    }
    int32_t first = expression->kind == X_TOKEN ? -1 : lower_first(grammar, expression->first,
                                                                  expression->line);
    int32_t arg = prev ? expression->kids.v[0]->arg : expression->arg;
    if (expression->kind == X_CHOICE) {
        arg = lower_choice_dispatch(grammar, expression);
    }
    MsfParserExpr lowered = { .kind = (uint8_t)expression->kind, .arg = arg,
                              .advances = expression->advances,
                              .leaf_policy = expression->leaf_policy,
                              .no_checkpoint = no_checkpoint(grammar, expression),
                              .kids = (uint32_t)grammar->kids.n, .nkids = (uint32_t)kid_count,
                              .first = first };

    for (size_t index = 0; index < kid_count; index++) {
        VPUSH(grammar->kids, (uint32_t)kid_index[index]);
    }

    free(kid_index);

    VPUSH(grammar->exprs, lowered);
    expression->lowered = (int32_t)grammar->exprs.n - 1;
    return expression->lowered;
}


/* Every rule in the order written: its name, its body's expression, its node kind (-1: none),
   fold and lift. */
static void lower_rules(Grammar *grammar, MsfParserTables *tables) {
    MsfParserRule *rules = xcalloc(grammar->rules.n ? grammar->rules.n : 1, sizeof *rules);

    for (size_t index = 0; index < grammar->rules.n; index++) {
        const GrammarRule *rule = &grammar->rules.v[index];
        int16_t node = (int16_t)(rule->node ? find_node_kind(grammar, rule->node) : -1);

        rules[index] = (MsfParserRule) { .name = rule->name,
                                         .expr = lower_expression(grammar, rule->body),
                                         .node = node, .fold = rule->fold, .lift = rule->lift };
    }

    tables->rules = rules;
    tables->nrules = (uint32_t)grammar->rules.n;
}


/* The index of the `start` rule. Exits when there is no rule of that name. */
static uint32_t start_rule(const Grammar *grammar) {
    int start = find_rule(grammar, grammar->start);

    if (start < 0) {
        fail_at_line(grammar, grammar->start_line, "start: no rule %s", grammar->start);
    }

    if (grammar->rules.v[start].node == NULL) {
        fail_at_line(grammar, grammar->start_line, "start: rule %s must build a node (-> node)",
                     grammar->start);
    }

    return (uint32_t)start;
}


/* An operator of group `group`: its spelling's place in the text pool, or its node kind. */
static MsfParserOperator lower_operator(Grammar *grammar, const GrammarOperator *written,
                                        size_t group) {
    MsfParserOperator lowered = { .node = -1, .group = (int16_t)group,
                                 .closed = written->closed,
                                 .assoc = (uint8_t)grammar->groups.v[group].assoc,
                                 .level = MSF_PARSER_LEVEL_STEP * (int32_t)group };

    if (written->spelling) {
        lowered.text = text_offset(grammar, written->spelling, strlen(written->spelling));
        lowered.ntext = (uint32_t)strlen(written->spelling);
    } else {
        lowered.node = (int16_t)find_node_kind(grammar, written->node);
    }

    return lowered;
}


static int compare_operators(const Grammar *grammar, const MsfParserOperator *left,
                             const MsfParserOperator *right) {
    if (left->ntext != right->ntext) {
        return left->ntext < right->ntext ? -1 : 1;
    }
    if (left->ntext == 0) {
        return left->node - right->node;
    }
    return memcmp(grammar->text.v + left->text, grammar->text.v + right->text, left->ntext);
}


/* The precedence groups, loosest first, and their operators; the default group is the one
   that takes the rest (`else`; the last one, when several do). Exits when there are groups
   and none takes the rest. */
static void lower_precedence(Grammar *grammar, MsfParserTables *tables) {
    MsfParserGroup *groups = xcalloc(grammar->groups.n ? grammar->groups.n : 1, sizeof *groups);
    VEC(MsfParserOperator) operators = { 0 };

    tables->default_group = -1;

    for (size_t index = 0; index < grammar->groups.n; index++) {
        const GrammarGroup *group = &grammar->groups.v[index];

        for (size_t prior = 0; prior < index; prior++) {
            if (strcmp(grammar->groups.v[prior].name, group->name) == 0) {
                die("%s: precedence: group %s is written twice", grammar->file, group->name);
            }
        }

        groups[index] = (MsfParserGroup) { .name = group->name, .assoc = (uint8_t)group->assoc };

        if (group->takes_the_rest) {
            if (tables->default_group >= 0) {
                die("%s: precedence: more than one group has `else`", grammar->file);
            }
            tables->default_group = (int16_t)index;
        }

        for (size_t number = 0; number < group->operators.n; number++) {
            const GrammarOperator *written = &group->operators.v[number];
            MsfParserOperator lowered = lower_operator(grammar, written, index);

            if (operators.n == UINT32_MAX) {
                die("%s: precedence: too many operators", grammar->file);
            }
            size_t at = operators.n;
            VPUSH(operators, lowered);
            while (at != 0) {
                const MsfParserOperator *previous = &operators.v[at - 1];
                int order = compare_operators(grammar, previous, &lowered);

                if (order == 0) {
                    die("%s: precedence: operator '%s' is listed twice", grammar->file,
                        written->spelling ? written->spelling : written->node);
                }
                if (order < 0) {
                    break;
                }
                operators.v[at--] = *previous;
            }
            operators.v[at] = lowered;
        }
    }

    if (grammar->groups.n && tables->default_group < 0) {
        die("%s: precedence: one group takes the operators no group names (else)",
            grammar->file);
    }

    tables->groups = groups;
    tables->ngroups = (uint32_t)grammar->groups.n;
    tables->operators = operators.v;
    tables->noperators = (uint32_t)operators.n;
    tables->operators_sorted = operators.n != 0;
}


/* ============================================================
 * THE TABLES
 * ============================================================ */

/* The declarations as read: a `start` is required, `leaves` names token kinds of the lexer,
   no rule is written twice. */
static void check_declarations(const Grammar *grammar) {
    if (!grammar->start) {
        die("%s: a `start` declaration is required (the rule of a whole file)", grammar->file);
    }

    if (grammar->rules.n > INT32_MAX || grammar->diags.n > INT32_MAX) {
        die("%s: too many rules or diagnostics", grammar->file);
    }
    if (grammar->groups.n > (size_t)INT16_MAX + 1) {
        die("%s: too many precedence groups", grammar->file);
    }
    if (grammar->pair_spellings.n > UINT32_MAX) {
        die("%s: too many pair delimiters", grammar->file);
    }
    const MsfLexerTables *lexer = grammar->lexer;
    if (lexer->nkinds > (uint32_t)INT16_MAX + 1 || lexer->ntables > (uint32_t)INT16_MAX + 1 ||
        lexer->nkeywords > INT32_MAX) {
        die("%s: lexer kinds, tables or keywords exceed the parser test range", grammar->file);
    }
    for (uint32_t index = 0; index < lexer->nkinds; index++) {
        if (lexer->kinds[index].nforms > (uint32_t)INT16_MAX + 1 || lexer->kinds[index].nflags > 32) {
            die("%s: lexer kind '%s' exceeds the parser test range", grammar->file,
                lexer->kinds[index].name);
        }
    }
    for (uint32_t index = 0; index < lexer->ntables; index++) {
        if (lexer->tables[index].n > INT32_MAX) {
            die("%s: lexer table '%s' exceeds the parser test range", grammar->file,
                lexer->tables[index].name);
        }
    }

    for (size_t index = 0; index < grammar->leaves.n; index++) {
        const char *leaf = grammar->leaves.v[index];

        if (find_lexer_kind(grammar->lexer, leaf, strlen(leaf)) < 0) {
            die("%s: leaves: '%s' is no token kind of the lexer", grammar->file, leaf);
        }
    }

    for (size_t index = 0; index < grammar->rules.n; index++) {
        const GrammarRule *rule = &grammar->rules.v[index];

        if (find_rule(grammar, rule->name) != (int)index) {
            fail_at_line(grammar, rule->line, "rule %s is written twice", rule->name);
        }

        if (rule->fold && grammar->groups.n == 0) {
            fail_at_line(grammar, rule->line, "fold requires a default precedence group (else)");
        }

        if (find_lexer_kind(grammar->lexer, rule->name, strlen(rule->name)) >= 0) {
            fail_at_line(grammar, rule->line, "rule %s has the name of a token kind of the lexer",
                         rule->name);
        }
    }
}


/* The pairs' spellings made tests, then every rule's names and spellings resolved (`matched`
   needs the pairs). */
static void resolve_grammar(Grammar *grammar) {
    for (size_t index = 0; index < grammar->pair_spellings.n; index++) {
        int32_t test = spelling_test(grammar, grammar->pair_spellings.v[index],
                                     grammar->pair_lines.v[index], false);

        /* An opener cannot appear twice or also be a closer: find_partners resolves openers
           first in written order, so a duplicate or conflicting delimiter is unreachable. */
        if ((index & 1) == 0) {
            for (size_t prior = 0; prior < index; prior++) {
                if (grammar->pairs.v[prior] == test) {
                    fail_at_line(grammar, grammar->pair_lines.v[index],
                                 "pairs: conflicting delimiter '%s'",
                                 grammar->pair_spellings.v[index]);
                }
            }
        } else {
            for (size_t prior = 0; prior < index; prior++) {
                if (grammar->pairs.v[prior] != test) {
                    continue;
                }
                if ((prior & 1) == 0) {
                    fail_at_line(grammar, grammar->pair_lines.v[index],
                                 "pairs: '%s' is both opener and closer",
                                 grammar->pair_spellings.v[index]);
                }
                fail_at_line(grammar, grammar->pair_lines.v[index],
                             "pairs: closer '%s' is written twice",
                             grammar->pair_spellings.v[index]);
            }
        }

        VPUSH(grammar->pairs, test);
    }

    for (size_t index = 0; index < grammar->rules.n; index++) {
        resolve(grammar, grammar->rules.v[index].body);
    }
}


/* Every rule's first set, over the keys: the lexer's kinds, then its keywords, then the
   entries of all its tables. */
static void compute_first_sets(Grammar *grammar) {
    const MsfLexerTables *lexer = grammar->lexer;
    uint64_t key_count = (uint64_t)lexer->nkinds + lexer->nkeywords;

    for (uint32_t table = 0; table < lexer->ntables; table++) {
        key_count += lexer->tables[table].n;
    }

    if (key_count > UINT32_MAX) {
        die("%s: too many FIRST keys", grammar->file);
    }
    grammar->first_words = (uint32_t)((key_count + 31) / 32);

    for (size_t index = 0; index < grammar->rules.n; index++) {
        rule_first(grammar, (int)index);
    }
}


/* Only unconditional entries of one lexer table can replace the ordered tests. */
static void lower_pairs(const Grammar *grammar, MsfParserTables *tables) {
    if (grammar->pairs.n == 0) {
        return;
    }

    int16_t table = grammar->tests.v[grammar->pairs.v[0]].aux_table;
    if (table < 0) {
        return;
    }

    uint32_t size = 0;
    bool exact = true;

    for (size_t index = 0; index < grammar->pairs.n; index++) {
        const MsfParserTest *test = &grammar->tests.v[grammar->pairs.v[index]];

        if (test->aux_table != table) {
            return;
        }
        if (test->aux < 0 || test->ntext != 0 || test->flags != 0 || test->kind >= 0 || test->form >= 0) {
            exact = false;
        } else if ((uint32_t)test->aux >= size) {
            size = (uint32_t)test->aux + 1;
        }
    }

    tables->pair_table_key = (uint16_t)table + 1;
    if (!exact || size > grammar->pairs.n * UINT64_C(4)) {
        return;
    }

    int32_t *codes = xcalloc(size, sizeof *codes);

    for (size_t index = 0; index < grammar->pairs.n; index++) {
        const MsfParserTest *test = &grammar->tests.v[grammar->pairs.v[index]];
        int32_t code = (int32_t)(index / 2) + 1;

        codes[test->aux] = index % 2 == 0 ? code : -code;
    }
    tables->pair_codes = codes;
    tables->npair_codes = size;
}


/* Split generated messages into literal slices and known substitutions. */
static void lower_messages(Grammar *grammar, MsfParserTables *tables) {
    for (size_t index = 0; index < grammar->diags.n; index++) {
        MsfParserDiagDef *diag = &grammar->diags.v[index];
        const char *message = diag->message;
        const char *literal = message;

        diag->parts = (uint32_t)grammar->message_parts.n;
        for (const char *cursor = message;; cursor++) {
            bool ends = *cursor == '\0';
            bool token = !ends && strncmp(cursor, "{token}", 7) == 0;
            bool next = !ends && !token && strncmp(cursor, "{next}", 6) == 0;

            if (!ends && !token && !next) {
                continue;
            }
            if (cursor != literal) {
                VPUSH(grammar->message_parts, ((MsfParserMessagePart) {
                    .offset = (uint32_t)(literal - message), .length = (uint32_t)(cursor - literal)
                }));
            }
            if (ends) {
                break;
            }

            VPUSH(grammar->message_parts, ((MsfParserMessagePart) {
                .kind = token ? MSF_PARSER_MESSAGE_TOKEN : MSF_PARSER_MESSAGE_NEXT
            }));
            cursor += token ? 6 : 5;
            literal = cursor + 1;
        }
        if (grammar->message_parts.n > UINT32_MAX) {
            die("%s: parser diagnostic parts exceed their index range", grammar->file);
        }
        diag->nparts = (uint32_t)(grammar->message_parts.n - diag->parts);
        if (diag->nparts == 0) {
            diag->parts = 0;
        }
    }

    tables->message_parts = grammar->message_parts.v;
    tables->nmessage_parts = (uint32_t)grammar->message_parts.n;
}


typedef VEC(char) Text;


static void append_description(Text *description, const char *text, size_t length) {
    for (size_t index = 0; index < length; index++) {
        VPUSH(*description, text[index]);
    }
}


static void describe_test(const Grammar *grammar, const MsfParserTest *test, Text *description) {
    const MsfLexerTables *lexer = grammar->lexer;
    const char *spelling = NULL;
    size_t spelling_length = 0;

    if (test->ntext != 0) {
        spelling = grammar->text.v + test->text;
        spelling_length = test->ntext;
    } else if (test->aux_table == MSF_LEXER_TABLE_KEYWORDS && test->aux >= 0) {
        spelling = lexer->keywords[test->aux];
        spelling_length = strlen(spelling);
    } else if (test->aux_table >= 0 && test->aux >= 0) {
        uint32_t entry = lexer->tables[test->aux_table].entries + (uint32_t)test->aux;

        spelling = lexer->entries[entry].spelling;
        spelling_length = strlen(spelling);
    }

    if (spelling != NULL) {
        VPUSH(*description, '\'');
        append_description(description, spelling, spelling_length);
        VPUSH(*description, '\'');
    } else if (test->kind >= 0) {
        const MsfLexerKind *kind = &lexer->kinds[test->kind];

        append_description(description, kind->name, strlen(kind->name));
        if (test->form >= 0) {
            const char *form = kind->forms[test->form];

            VPUSH(*description, '.');
            append_description(description, form, strlen(form));
        }
        for (uint32_t bit = 0; bit < kind->nflags; bit++) {
            if ((test->flags & (1u << bit)) != 0) {
                VPUSH(*description, '.');
                append_description(description, kind->flags[bit], strlen(kind->flags[bit]));
            }
        }
    } else {
        append_description(description, "any token", sizeof "any token" - 1);
    }
    VPUSH(*description, '\0');
}


static const uint32_t *lower_test_descriptions(Grammar *grammar) {
    if (grammar->tests.n == 0) {
        return NULL;
    }

    uint32_t *offsets = xcalloc(grammar->tests.n, sizeof *offsets);
    Text description = { 0 };

    for (size_t index = 0; index < grammar->tests.n; index++) {
        description.n = 0;
        describe_test(grammar, &grammar->tests.v[index], &description);
        offsets[index] = text_offset(grammar, description.v, description.n);
    }
    free(description.v);
    return offsets;
}


/* The arrays built along the way, and their lengths; the keys' bases. */
static void hand_over(Grammar *grammar, MsfParserTables *tables) {
    const MsfLexerTables *lexer = grammar->lexer;

    tables->nodes = (const char *const *)grammar->nodes.v;
    tables->nnodes = (uint32_t)grammar->nodes.n;

    tables->exprs = grammar->exprs.v;
    tables->nexprs = (uint32_t)grammar->exprs.n;
    tables->kids = grammar->kids.v;
    tables->nkids = (uint32_t)grammar->kids.n;
    tables->tests = grammar->tests.v;
    tables->ntests = (uint32_t)grammar->tests.n;
    tables->test_descriptions = lower_test_descriptions(grammar);

    VPUSH(grammar->text, '\0'); /* so that the pool is a C string for emit; not part of any
                                   spelling */
    tables->text = grammar->text.v;
    tables->ntext = (uint32_t)grammar->text.n - 1;

    tables->flags = (const char *const *)grammar->flags.v;
    tables->nflags = (uint32_t)grammar->flags.n;
    tables->fields = (const char *const *)grammar->fields.v;
    tables->nfields = (uint32_t)grammar->fields.n;
    tables->pairs = grammar->pairs.v;
    tables->npairs = (uint32_t)grammar->pairs.n / 2;
    lower_pairs(grammar, tables);
    tables->diags = grammar->diags.v;
    tables->ndiags = (uint32_t)grammar->diags.n;
    lower_messages(grammar, tables);

    tables->firsts = grammar->firsts.v;
    tables->nfirsts = (uint32_t)grammar->firsts.n;
    tables->first_bits = grammar->first_bits.v;
    tables->nfirst_bits = (uint32_t)grammar->first_bits.n;
    tables->first_words = grammar->first_words;
    tables->first_tests = grammar->first_tests.v;
    tables->nfirst_tests = (uint32_t)grammar->first_tests.n;
    tables->choices = grammar->choices.v;
    tables->nchoices = (uint32_t)grammar->choices.n;
    tables->choice_entries = grammar->choice_entries.v;
    tables->nchoice_entries = (uint32_t)grammar->choice_entries.n;
    tables->keyword_key = lexer->nkinds;
    tables->entry_key = lexer->nkinds + lexer->nkeywords;
}


const MsfParserTables *syntax_load(const char *path, const MsfLexerTables *lexer) {
    Grammar *grammar = xcalloc(1, sizeof *grammar);

    grammar->lexer = lexer;
    read_grammar(grammar, path, lxc_read_text(path));
    check_declarations(grammar);
    resolve_grammar(grammar);
    check_leading_calls(grammar);
    compute_first_sets(grammar);

    MsfParserTables *tables = xcalloc(1, sizeof *tables);

    tables->name = path;

    /* In this order: the expressions and first sets are numbered as the rules are lowered;
       the operators' spellings join the text pool after the tests'. */
    lower_rules(grammar, tables);
    tables->start = start_rule(grammar);
    lower_precedence(grammar, tables);
    check_fold_inputs(grammar, tables);

    hand_over(grammar, tables);
    return tables;
}
