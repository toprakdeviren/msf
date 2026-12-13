/*
 * parser/read.c
 *
 * The file read into the Grammar: lexed with lx.lx's tables, parsed with syntax.syntax's, each
 * declaration of the tree it makes walked (read_grammar). Names and spellings are kept as written;
 * resolve.c resolves them.
 *
 *   READING  the tree the parser makes of the file (syntax.syntax) read into the Grammar:
 *            expressions, rules, precedence, diagnostics, pairs
 */

#include "internal.h"


/* ============================================================
 * READING
 * ============================================================ */

/* The file as the parser read it, and the lx.lx tokens its leaves are. */
typedef struct {
    Grammar *grammar;
    const char *source;
    const MsfLexerToken *tokens;
    const MsfParserResult *tree;
} Walk;


/* The tree's node `id`. */
static const MsfParserNode *node_of(const Walk *walk, uint32_t id) {
    return &walk->tree->nodes[id];
}


/* The id of the node's kid `index`. */
static uint32_t kid_of(const Walk *walk, const MsfParserNode *node, uint32_t index) {
    return walk->tree->kids[node->kids + index];
}


/* The first token of node `id`. */
static const MsfLexerToken *token_of(const Walk *walk, uint32_t id) {
    return &walk->tokens[node_of(walk, id)->first];
}


/* The line node `id` begins on. */
static int line_of(const Walk *walk, uint32_t id) {
    return (int)token_of(walk, id)->line;
}


/* Whether node `id` is a leaf, one token. */
static bool is_leaf(const Walk *walk, uint32_t id) {
    return node_of(walk, id)->kind == MSF_PARSER_LEAF;
}


/* Whether node `id` is the keyword `word` of lx.lx (LXKW_…). */
static bool is_word(const Walk *walk, uint32_t id, int word) {
    const MsfLexerToken *token = token_of(walk, id);

    return is_leaf(walk, id) && token->aux_table == MSF_LEXER_TABLE_KEYWORDS
           && token->aux == word;
}


/* Whether node `id` is a string. */
static bool is_string(const Walk *walk, uint32_t id) {
    return is_leaf(walk, id) && token_of(walk, id)->kind == LXK_string;
}


/* A leaf's text (heap); a string's without its quotes. */
static char *text_of(const Walk *walk, uint32_t id) {
    const MsfLexerToken *token = token_of(walk, id);

    if (token->kind == LXK_string) {
        return xstrndup(walk->source + token->pos + 1, token->len - 2);
    }

    return xstrndup(walk->source + token->pos, token->len);
}


/* A new expression of that kind, nothing resolved or lowered yet. */
static Expression *new_expression(MsfParserKind kind, int line) {
    Expression *expression = xcalloc(1, sizeof *expression);

    expression->kind = kind;
    expression->line = line;
    expression->height = 1;
    expression->arg = -1;
    expression->lowered = -1;
    return expression;
}


/* The expression, with `kid` added to its kids. */
static Expression *with_kid(const Walk *walk, Expression *expression, Expression *kid) {
    enum { MAX_GRAMMAR_EXPRESSION_HEIGHT = 128 };

    if (kid->height >= MAX_GRAMMAR_EXPRESSION_HEIGHT) {
        fail_at_line(walk->grammar, expression->line, "expression nested more than %d levels deep",
                     MAX_GRAMMAR_EXPRESSION_HEIGHT);
    }
    if (kid->height + 1 > expression->height) {
        expression->height = kid->height + 1;
    }
    VPUSH(expression->kids, kid);
    return expression;
}


static Expression *read_expression(const Walk *walk, uint32_t id);


/* A leaf: a spelling (a TOKEN), or a name (a RULE: a rule or a token kind, resolved later). */
static Expression *read_leaf(const Walk *walk, uint32_t id, int line) {
    bool spelled = is_string(walk, id);
    Expression *expression = new_expression(spelled ? X_TOKEN : X_RULE, line);

    if (spelled) {
        expression->spelling = text_of(walk, id);
    } else {
        expression->name = text_of(walk, id);
    }

    return expression;
}


/* A choice or a sequence: its kids in order. */
static Expression *read_list(const Walk *walk, const MsfParserNode *node, MsfParserKind kind,
                             int line) {
    Expression *expression = new_expression(kind, line);

    for (uint32_t index = 0; index < node->nkids; index++) {
        with_kid(walk, expression, read_expression(walk, kid_of(walk, node, index)));
    }

    return expression;
}


/* One kid: `&x`, `!x`, `sameline x`, `glued x`, `hint x`, `prev x`. */
static Expression *read_unary(const Walk *walk, const MsfParserNode *node, MsfParserKind kind,
                              int line) {
    return with_kid(walk, new_expression(kind, line), read_expression(walk, kid_of(walk, node, 0)));
}


/* A name and one kid: `with FLAG x`, `without FLAG x`, `NAME:x`. */
static Expression *read_named_unary(const Walk *walk, const MsfParserNode *node,
                                    MsfParserKind kind, int line) {
    Expression *expression = new_expression(kind, line);

    expression->name = text_of(walk, kid_of(walk, node, 0));
    return with_kid(walk, expression, read_expression(walk, kid_of(walk, node, 1)));
}


/* A name alone: `when FLAG`, `unless FLAG`, `report DIAG`. */
static Expression *read_named(const Walk *walk, const MsfParserNode *node, MsfParserKind kind,
                              int line) {
    Expression *expression = new_expression(kind, line);

    expression->name = text_of(walk, kid_of(walk, node, 0));
    return expression;
}


/* A spelling: `split 'x'`, `head 'x'`, `matched 'x'`. */
static Expression *read_spelled(const Walk *walk, const MsfParserNode *node, MsfParserKind kind,
                                int line) {
    Expression *expression = new_expression(kind, line);

    expression->spelling = text_of(walk, kid_of(walk, node, 0));
    return expression;
}


/* An atom and its `*`, `+`, `?` in order, each wrapping what is before it. */
static Expression *read_postfix(const Walk *walk, const MsfParserNode *node, int line) {
    Expression *expression = read_expression(walk, kid_of(walk, node, 0));

    for (uint32_t index = 1; index < node->nkids; index++) {
        char symbol = walk->source[token_of(walk, kid_of(walk, node, index))->pos];
        MsfParserKind kind = symbol == '*' ? X_STAR : symbol == '+' ? X_PLUS : X_OPT;

        expression = with_kid(walk, new_expression(kind, line), expression);
    }

    return expression;
}


/* `^x`: x, which must be a token, kept as a leaf whatever its kind. */
static Expression *read_keep(const Walk *walk, const MsfParserNode *node, int line) {
    Expression *expression = read_expression(walk, kid_of(walk, node, 0));
    MsfParserKind kind = expression->kind;

    if (kind != X_TOKEN && kind != X_RULE && kind != X_HEAD) {
        die("%s:%d: ^ keeps a token: ^'static', ^identifier, ^head '<'", walk->grammar->file,
            line);
    }

    expression->keep = true;
    return expression;
}


/* `any`: a token, any token; its test is made here. */
static Expression *read_any_token(const Walk *walk, int line) {
    Expression *expression = new_expression(X_TOKEN, line);

    expression->arg = add_test(walk->grammar, any_token());
    return expression;
}


/* The expression node `id` is, and its kids, as read: names and spellings not resolved yet. */
static Expression *read_expression(const Walk *walk, uint32_t id) {
    const MsfParserNode *node = node_of(walk, id);
    int line = line_of(walk, id);

    if (node->kind == MSF_PARSER_LEAF) {
        return read_leaf(walk, id, line);
    }

    switch (node->kind) {

        case SYNN_Choice:
            return read_list(walk, node, X_CHOICE, line);

        case SYNN_Sequence:
            return read_list(walk, node, X_SEQ, line);

        case SYNN_And:
            return read_unary(walk, node, X_AND, line);

        case SYNN_Not:
            return read_unary(walk, node, X_NOT, line);

        case SYNN_SameLine:
            return read_unary(walk, node, X_SAMELINE, line);

        case SYNN_Glued:
            return read_unary(walk, node, X_GLUED, line);

        case SYNN_Hint:
            return read_unary(walk, node, X_HINT, line);

        case SYNN_Prev: /* `prev x`: x one token (checked once names are resolved) */
            return read_unary(walk, node, X_PREV, line);

        case SYNN_With:
            return read_named_unary(walk, node, X_WITH, line);

        case SYNN_Without:
            return read_named_unary(walk, node, X_WITHOUT, line);

        case SYNN_Field:
            return read_named_unary(walk, node, X_FIELD, line);

        case SYNN_When:
            return read_named(walk, node, X_WHEN, line);

        case SYNN_Unless:
            return read_named(walk, node, X_UNLESS, line);

        case SYNN_Report:
            return read_named(walk, node, X_REPORT, line);

        case SYNN_Split:
            return read_spelled(walk, node, X_SPLIT, line);

        case SYNN_Head:
            return read_spelled(walk, node, X_HEAD, line);

        case SYNN_Matched:
            return read_spelled(walk, node, X_MATCHED, line);

        case SYNN_Newline:
            return new_expression(X_NEWLINE, line);

        case SYNN_Clean:
            return new_expression(X_CLEAN, line);

        case SYNN_Settle:
            return new_expression(X_SETTLE, line);

        case SYNN_Postfix:
            return read_postfix(walk, node, line);

        case SYNN_Keep:
            return read_keep(walk, node, line);

        case SYNN_AnyToken:
            return read_any_token(walk, line);
    }

    die("%s:%d: internal: node kind %d in an expression", walk->grammar->file, line, node->kind);
}


/* A node kind named at node `id` (a rule's result, a group's item), added to the grammar's. It
   becomes part of a C name, PREFIXN_KIND: the file's error unless it can be
   (generated_name_problem). */
static void add_node_kind(const Walk *walk, uint32_t id, const char *name) {
    const char *problem = generated_name_problem(name);

    if (problem != NULL) {
        die("%s:%d: node kind '%s' %s", walk->grammar->file, line_of(walk, id), name, problem);
    }

    int kind = add_name(&walk->grammar->nodes, name);
    if (kind > INT16_MAX) {
        fail_at_line(walk->grammar, line_of(walk, id), "too many parser node kinds");
    }
}


/* A rule's result, `-> node KIND`, `-> node? KIND` or `-> fold KIND`: its node kind, named
   among the grammar's. */
static void read_result(const Walk *walk, const MsfParserNode *result, GrammarRule *rule) {
    uint32_t kind_id = kid_of(walk, result, result->nkids - 1);

    rule->fold = is_word(walk, kid_of(walk, result, 0), LXKW_fold);
    rule->lift = result->nkids == 3; /* node ? KIND */
    rule->node = text_of(walk, kind_id);
    add_node_kind(walk, kind_id, rule->node);
}


/* `rule NAME [-> node[?] KIND | -> fold KIND] = BODY`; its node kind is named before its body
   is read. */
static void read_rule(const Walk *walk, const MsfParserNode *node) {
    uint32_t name_id = kid_of(walk, node, 0);
    uint32_t body_id = kid_of(walk, node, node->nkids - 1);
    GrammarRule rule = { .name = text_of(walk, name_id), .line = line_of(walk, name_id) };

    if (node->nkids == 3) {
        read_result(walk, node_of(walk, kid_of(walk, node, 1)), &rule);
    }

    rule.body = read_expression(walk, body_id);
    VPUSH(walk->grammar->rules, rule);
}


/* `leaves NAME…`: the token kinds whose tokens become leaves (checked against the lexer once
   the file is read). */
static void read_leaves(const Walk *walk, const MsfParserNode *node) {
    for (uint32_t index = 0; index < node->nkids; index++) {
        add_name(&walk->grammar->leaves, text_of(walk, kid_of(walk, node, index)));
    }
}


/* `start NAME`: the rule of a whole file. */
static void read_start(const Walk *walk, const MsfParserNode *node, uint32_t id) {
    if (walk->grammar->start != NULL) {
        fail_at_line(walk->grammar, line_of(walk, id), "duplicate `start` declaration");
    }

    walk->grammar->start = text_of(walk, kid_of(walk, node, 0));
    walk->grammar->start_line = line_of(walk, id);
}


/* One item of a group: `else`; `closed`, after an operator: that operator takes no right
   operand; an operator's spelling; else a node kind, named among the grammar's. */
static void read_group_item(const Walk *walk, GrammarGroup *group, uint32_t item) {
    if (is_word(walk, item, LXKW_else)) {
        group->takes_the_rest = true;
    } else if (is_word(walk, item, LXKW_closed)) {
        if (!group->operators.n) {
            fail_at_line(walk->grammar, line_of(walk, item), "`closed` must follow an operator");
        }
        group->operators.v[group->operators.n - 1].closed = true;
    } else if (is_string(walk, item)) {
        char *text = text_of(walk, item);
        if (*text == '\0') {
            free(text);
            fail_at_line(walk->grammar, line_of(walk, item), "an empty operator spelling");
        }
        GrammarOperator spelled = { .spelling = text };

        VPUSH(group->operators, spelled);
    } else {
        GrammarOperator node_operator = { .node = text_of(walk, item) };

        add_node_kind(walk, item, node_operator.node);
        VPUSH(group->operators, node_operator);
    }
}


/* A group's associativity: `left`, `right`, else `none`. */
static int read_assoc(const Walk *walk, uint32_t assoc) {
    if (is_word(walk, assoc, LXKW_left)) {
        return MSF_PARSER_LEFT;
    }

    if (is_word(walk, assoc, LXKW_right)) {
        return MSF_PARSER_RIGHT;
    }

    return MSF_PARSER_NONE;
}


/* `group NAME (left|right|none) item…` */
static GrammarGroup read_group(const Walk *walk, uint32_t id) {
    const MsfParserNode *node = node_of(walk, id);
    GrammarGroup group = { .name = text_of(walk, kid_of(walk, node, 0)),
                           .assoc = read_assoc(walk, kid_of(walk, node, 1)) };

    for (uint32_t index = 2; index < node->nkids; index++) {
        read_group_item(walk, &group, kid_of(walk, node, index));
    }

    return group;
}


/* `precedence`, then its groups, loosest first. */
static void read_precedence(const Walk *walk, const MsfParserNode *node) {
    for (uint32_t index = 0; index < node->nkids; index++) {
        GrammarGroup group = read_group(walk, kid_of(walk, node, index));

        VPUSH(walk->grammar->groups, group);
    }
}


/* `diag NAME [expected | after] [warning] "MESSAGE"`. Exits when the name is written twice. */
static void read_diag(const Walk *walk, const MsfParserNode *node, uint32_t id) {
    Grammar *grammar = walk->grammar;
    MsfParserDiagDef diag = { .name = text_of(walk, kid_of(walk, node, 0)),
                              .message = text_of(walk, kid_of(walk, node, node->nkids - 1)),
                              .place = MSF_PARSER_AT_TOKEN };

    for (uint32_t index = 1; index + 1 < node->nkids; index++) {
        char *word = text_of(walk, kid_of(walk, node, index));

        if (strcmp(word, "warning") == 0) {
            diag.warning = 1;
        } else {
            diag.place = strcmp(word, "after") == 0 ? MSF_PARSER_AT_AFTER : MSF_PARSER_AT_EXPECTED;
        }

        free(word);
    }

    if (find_diag(grammar, diag.name) >= 0) {
        die("%s:%d: diag %s is written twice", grammar->file, line_of(walk, id), diag.name);
    }

    VPUSH(grammar->diags, diag);
}


/* `pairs OPENER CLOSER …`: the spellings as read, and their lines (made tests once the file
   is read). */
static void read_pairs(const Walk *walk, const MsfParserNode *node) {
    for (uint32_t index = 0; index < node->nkids; index++) {
        uint32_t spelling = kid_of(walk, node, index);

        VPUSH(walk->grammar->pair_spellings, text_of(walk, spelling));
        VPUSH(walk->grammar->pair_lines, line_of(walk, spelling));
    }
}


/* One declaration at the top of the file. */
static void read_declaration(const Walk *walk, uint32_t id) {
    const MsfParserNode *node = node_of(walk, id);

    switch (node->kind) {

        case SYNN_Rule:
            read_rule(walk, node);
            return;

        case SYNN_Leaves:
            read_leaves(walk, node);
            return;

        case SYNN_Start:
            read_start(walk, node, id);
            return;

        case SYNN_Precedence:
            read_precedence(walk, node);
            return;

        case SYNN_DiagDecl:
            read_diag(walk, node, id);
            return;

        case SYNN_Pairs:
            read_pairs(walk, node);
            return;

        default:
            die("%s:%d: internal: node kind %d at the top", walk->grammar->file,
                line_of(walk, id), node->kind);
    }
}


/* The text cut into lx.lx's tokens by the engine, the trivia left out. Exits when the engine
   stops or a token is bad. */
static void lex_text(const char *file, const char *text, MsfLexerResult *lexed) {
    const uint8_t *source = (const uint8_t *)text;

    msf_lexer_run(&msf_lexer_tables_lx, source, (uint32_t)strlen(text), lexed);

    if (lexed->internal_error || lexed->out_of_memory) {
        die("%s: the engine stopped while lexing it (lx.lx)", file);
    }

    msf_lexer_significant(&msf_lexer_tables_lx, source, lexed);

    for (size_t index = 0; index < lexed->ntoks; index++) {
        const MsfLexerToken *token = &lexed->toks[index];

        if (token->kind == LXK_bad) {
            die("%s:%u:%u: an unterminated quote or ill-formed UTF-8", file, token->line,
                token->col);
        }
    }
}


/* The tokens parsed with syntax.syntax's tables into a tree. Exits when they cannot be read,
   saying the farthest token the parser reached. */
static void parse_tokens(const char *file, const char *text, const MsfLexerResult *lexed,
                         MsfParserResult *tree) {
    msf_parser_parse(&msf_parser_tables_syntax, &msf_lexer_tables_lx, (const uint8_t *)text,
                     lexed->toks, lexed->ntoks, NULL, tree);

    if (!tree->ok) {
        if (tree->out_of_memory) {
            die("%s: out of memory", file);
        }

        if (tree->too_deep) {
            die("%s: nested more than %d levels deep", file, MSF_PARSER_DEFAULT_DEPTH);
        }

        uint32_t error_token = tree->error_token < lexed->ntoks ? tree->error_token : 0;
        const MsfLexerToken *at = &lexed->toks[error_token];

        die("%s:%u:%u: cannot read this (syntax.syntax) at '%.*s'", file, at->line, at->col,
            (int)(at->len > 40 ? 40 : at->len), text + at->pos);
    }
}


/* The file through lx.lx's tables (the engine) and syntax.syntax's (the parser), each of its
   declarations read into the grammar. */
void read_grammar(Grammar *grammar, const char *file, const char *text) {
    grammar->file = file;

    MsfLexerResult lexed;
    MsfParserResult tree;

    lex_text(file, text, &lexed);
    parse_tokens(file, text, &lexed, &tree);

    Walk walk = { grammar, text, lexed.toks, &tree };
    const MsfParserNode *root = node_of(&walk, (uint32_t)tree.root);

    for (uint32_t index = 0; index < root->nkids; index++) {
        read_declaration(&walk, kid_of(&walk, root, index));
    }

    /* the leaves' text lives in the grammar; the tree and the tokens are done */
    msf_parser_free(&tree);
    msf_lexer_free(&lexed);
}
