/*
 * operators.c
 *
 * The operators a file sees, as the options its parse is given.
 *
 * `infix operator |>: PipeRight` and `precedencegroup PipeRight { higherThan: … }` are
 * collected over every file (an operator is used in files other than its own), then given
 * levels on the tables' scale: a group just above what it is higher than, just below what it
 * is lower than, halfway when it is both. What Swift says about them, the driver knows; the
 * parser only folds.
 *
 * The operators' pass, the first over the sources, finds what each module declares:
 *
 *   - a file that spells out `operator` or `precedencegroup` is parsed for its declarations,
 *   - a file that spells out `_exported` is lexed for what it re-exports.
 *
 * What a file imports is read when the last pass parses it (from the tokens the parse lexes
 * anyway). options_for_file then gives the options of the modules it sees: made once per set of
 * modules, and shared by the files that see the same set. The sources of one module do without
 * imports: every file sees all of their operators.
 *
 * Declarations are read by node kind (`OperatorDecl`, `PrecedenceGroup`) and field tags set in
 * the syntax spec (`name`, `infix`, `group`, `attribute`, `higher`, `lower`, `assoc_*`).
 */

#include <limits.h>

#include "internal.h"


/* No module: a file whose module the pass could not keep. */
static const int NO_MODULE = -1;


/* ============================================================
 * A SET OF FILES' OPERATORS
 * ============================================================ */

static int node_kind_named(const MsfParserTables *syntax, const char *name) {
    for (uint32_t kind = 0; kind < syntax->nnodes; kind++) {
        if (strcmp(syntax->nodes[kind], name) == 0) {
            return (int)kind;
        }
    }

    return -1;
}


Operators operators_init(const MsfParserTables *syntax) {
    Operators operators = {
        .syntax = syntax,
        .operator_declaration = node_kind_named(syntax, "OperatorDecl"),
        .precedence_group = node_kind_named(syntax, "PrecedenceGroup"),
        .name_field = msf_parser_field_named(syntax, "name"),
        .infix_field = msf_parser_field_named(syntax, "infix"),
        .group_field = msf_parser_field_named(syntax, "group"),
        .attribute_field = msf_parser_field_named(syntax, "attribute"),
        .higher_field = msf_parser_field_named(syntax, "higher"),
        .lower_field = msf_parser_field_named(syntax, "lower"),
        .assoc_left_field = msf_parser_field_named(syntax, "assoc_left"),
        .assoc_right_field = msf_parser_field_named(syntax, "assoc_right"),
        .assoc_none_field = msf_parser_field_named(syntax, "assoc_none"),
    };

    return operators;
}


static void group_free(CustomGroup *group) {
    free(group->name);
    strings_free(&group->higher);
    strings_free(&group->lower);
}


void operators_free(Operators *operators) {
    for (size_t index = 0; index < operators->groups.n; index++) {
        group_free(&operators->groups.v[index]);
    }

    for (size_t index = 0; index < operators->operators.n; index++) {
        free(operators->operators.v[index].spelling);
        free(operators->operators.v[index].group);
    }

    free(operators->groups.v);
    free(operators->operators.v);
    free(operators->extra.v);
    free(operators->precedence);
    *operators = (Operators) { 0 };
}


/* ============================================================
 * READING THE DECLARATIONS
 * ============================================================ */

/* What a node is to the reading of declarations: the parsed source. */
typedef struct {
    const uint8_t *text;
    const MsfLexerToken *tokens;
    const MsfParserResult *tree;
} ParsedSource;


static const MsfParserNode *kid_of(const ParsedSource *source, const MsfParserNode *node,
                                   uint32_t index) {
    return &source->tree->nodes[source->tree->kids[node->kids + index]];
}


typedef struct {
    const char *bytes;
    size_t length;
} TextSlice;


static TextSlice leaf_slice(const ParsedSource *source, const MsfParserNode *leaf) {
    const MsfLexerToken *token = &source->tokens[leaf->first];
    size_t length = leaf->length != 0 ? leaf->length : token->len;

    return (TextSlice) { (const char *)source->text + token->pos, length };
}


/* A leaf's text, copied. */
static char *leaf_text(Operators *operators, const ParsedSource *source, const MsfParserNode *leaf) {
    TextSlice slice = leaf_slice(source, leaf);

    return copy_text(&operators->owner, slice.bytes, slice.length);
}


/* One attribute of a precedence group into the group, read by its children's fields. */
static void read_attribute(Operators *operators, const ParsedSource *source,
                           const MsfParserNode *attribute, CustomGroup *group) {
    for (uint32_t index = 0; index < attribute->nkids; index++) {
        const MsfParserNode *kid = kid_of(source, attribute, index);

        if (kid->field == 0) {
            continue;
        }

        if (kid->field == operators->higher_field) {
            strings_take(&operators->owner, &group->higher, leaf_text(operators, source, kid));
        } else if (kid->field == operators->lower_field) {
            strings_take(&operators->owner, &group->lower, leaf_text(operators, source, kid));
        } else if (kid->field == operators->assoc_left_field) {
            group->associativity = MSF_PARSER_LEFT;
        } else if (kid->field == operators->assoc_right_field) {
            group->associativity = MSF_PARSER_RIGHT;
        } else if (kid->field == operators->assoc_none_field) {
            group->associativity = MSF_PARSER_NONE;
        }
    }
}


/* What one declaration says, read by its children's fields: its name, an operator's group and
   whether it is infix, and a group's attributes. */
typedef struct {
    char *name;
    char *group_name;
    bool infix;
    CustomGroup group;
} Declaration;


static void declaration_free(Declaration *declaration) {
    free(declaration->name);
    free(declaration->group_name);
    group_free(&declaration->group);
}


static void read_declaration(Operators *operators, const ParsedSource *source,
                             const MsfParserNode *node, Declaration *declaration) {
    for (uint32_t index = 0; index < node->nkids; index++) {
        const MsfParserNode *kid = kid_of(source, node, index);

        if (kid->field == 0) {
            continue;
        }

        if (kid->field == operators->name_field && declaration->name == NULL) {
            declaration->name = leaf_text(operators, source, kid);
        } else if (kid->field == operators->group_field && declaration->group_name == NULL) {
            declaration->group_name = leaf_text(operators, source, kid);
        } else if (kid->field == operators->infix_field) {
            declaration->infix = true;
        } else if (kid->field == operators->attribute_field) {
            read_attribute(operators, source, kid, &declaration->group);
        }
    }
}


/* An infix operator's declaration kept: ownership of its name and group moves to `operators`. */
static void keep_operator(Operators *operators, Declaration *declaration) {
    CustomOperator operator = {
        .spelling = declaration->name,
        .group = declaration->group_name,
    };

    size_t count_before = operators->operators.n;
    VPUSH(&operators->owner, operators->operators, operator);

    if (operators->operators.n > count_before) {
        declaration->name = NULL;
        declaration->group_name = NULL;
    }
}


/* A precedence group's declaration kept: ownership of its name and attributes moves to
   `operators`. */
static void keep_group(Operators *operators, Declaration *declaration) {
    CustomGroup *group = &declaration->group;
    group->name = declaration->name;

    size_t count_before = operators->groups.n;
    VPUSH(&operators->owner, operators->groups, *group);

    if (operators->groups.n > count_before) {
        declaration->name = NULL;
        *group = (CustomGroup) { 0 };
    } else {
        group->name = NULL;
    }
}


void scan_operators(Operators *operators, const uint8_t *text, const MsfLexerToken *tokens,
                    const MsfParserResult *tree) {
    ParsedSource source = { text, tokens, tree };

    for (size_t index = 0; index < tree->nnodes; index++) {
        const MsfParserNode *node = &tree->nodes[index];
        bool is_operator = node->kind == operators->operator_declaration;
        bool is_group = node->kind == operators->precedence_group;

        if (!is_operator && !is_group) {
            continue;
        }

        Declaration declaration = { .group = { .associativity = MSF_PARSER_NONE } };
        read_declaration(operators, &source, node, &declaration);

        if (is_operator && declaration.infix && declaration.name != NULL) {
            keep_operator(operators, &declaration);
        } else if (is_group && declaration.name != NULL) {
            keep_group(operators, &declaration);
        }

        declaration_free(&declaration);
    }
}


/* ============================================================
 * THE LEVELS
 * ============================================================ */

/* Built-in groups occupy [0, ngroups). Custom groups follow in declaration order. */
static uint32_t precedence_group(const Operators *operators, const char *name, size_t length) {
    const MsfParserTables *syntax = operators->syntax;

    for (uint32_t group = 0; group < syntax->ngroups; group++) {
        const char *built_in = syntax->groups[group].name;

        if (same_bytes(name, length, built_in, strlen(built_in))) {
            return group;
        }
    }
    for (size_t index = 0; index < operators->groups.n; index++) {
        const char *custom = operators->groups.v[index].name;

        if (same_bytes(name, length, custom, strlen(custom))) {
            return syntax->ngroups + (uint32_t)index;
        }
    }
    return UINT32_MAX;
}


static void add_precedence(Operators *operators, uint32_t tighter, uint32_t looser) {
    if (tighter != UINT32_MAX && looser != UINT32_MAX) {
        uint64_t *row = operators->precedence + tighter * operators->precedence_words;

        row[looser / 64] |= UINT64_C(1) << (looser % 64);
    }
}


static bool group_reaches(const Operators *operators, uint32_t from, uint32_t to) {
    if (operators->precedence == NULL || from == UINT32_MAX || to == UINT32_MAX) {
        return false;
    }
    const uint64_t *row = operators->precedence + from * operators->precedence_words;

    return (row[to / 64] & (UINT64_C(1) << (to % 64))) != 0;
}


/* Build the order once for this set of visible declarations. Bit rows keep comparison constant
   time during folding. A diagonal bit also detects a cycle for declaration diagnostics. */
static bool build_precedence(Operators *operators) {
    uint32_t built_in = operators->syntax->ngroups;

    if (operators->groups.n == 0) {
        return true;
    }
    if (operators->groups.n > UINT32_MAX - built_in) {
        return false;
    }

    uint32_t count = built_in + (uint32_t)operators->groups.n;
    size_t words = count / 64 + (count % 64 != 0);
    if (count > SIZE_MAX / sizeof(uint64_t) / words) {
        return false;
    }

    operators->precedence = new_zeroed_array(count * words, sizeof *operators->precedence);
    if (operators->precedence == NULL) {
        return false;
    }
    operators->precedence_words = words;

    for (uint32_t group = 1; group < built_in; group++) {
        add_precedence(operators, group, group - 1);
    }
    for (uint32_t index = built_in; index < count; index++) {
        const CustomGroup *group = &operators->groups.v[index - built_in];

        for (size_t higher = 0; higher < group->higher.n; higher++) {
            const char *name = group->higher.v[higher];
            add_precedence(operators, index, precedence_group(operators, name, strlen(name)));
        }
        for (size_t lower = 0; lower < group->lower.n; lower++) {
            const char *name = group->lower.v[lower];
            add_precedence(operators, precedence_group(operators, name, strlen(name)), index);
        }
    }
    for (uint32_t middle = 0; middle < count; middle++) {
        const uint64_t *through = operators->precedence + middle * words;

        for (uint32_t from = 0; from < count; from++) {
            if (from == middle || !group_reaches(operators, from, middle)) {
                continue;
            }
            uint64_t *row = operators->precedence + from * words;

            for (size_t word = 0; word < words; word++) {
                row[word] |= through[word];
            }
        }
    }
    return true;
}


static MsfParserPrecedence compare_precedence(const void *context, uint32_t left, uint32_t right) {
    const Operators *operators = context;

    if (left == right) {
        return MSF_PARSER_SAME_GROUP;
    }
    if (left < operators->syntax->ngroups && right < operators->syntax->ngroups) {
        return left < right ? MSF_PARSER_LOOSER : MSF_PARSER_TIGHTER;
    }
    bool tighter = group_reaches(operators, left, right);
    bool looser = group_reaches(operators, right, left);

    if (tighter == looser) {
        return MSF_PARSER_UNRELATED;
    }
    return tighter ? MSF_PARSER_TIGHTER : MSF_PARSER_LOOSER;
}


const MsfParserOptions *operators_options(Operators *operators, int max_depth) {
    const MsfParserTables *syntax = operators->syntax;

    if (!build_precedence(operators)) {
        operators->owner.out_of_memory = true;
        return NULL;
    }
    operators->extra.n = 0;

    for (size_t index = 0; index < operators->operators.n; index++) {
        const CustomOperator *operator = &operators->operators.v[index];
        uint32_t group = operator->group != NULL
                         ? precedence_group(operators, operator->group, strlen(operator->group))
                         : (uint32_t)syntax->default_group;

        if (syntax->default_group < 0) {
            continue;
        }
        uint32_t fallback = group < syntax->ngroups ? group : (uint32_t)syntax->default_group;
        uint8_t assoc = group != UINT32_MAX && group >= syntax->ngroups
                        ? (uint8_t)operators->groups.v[group - syntax->ngroups].associativity
                        : syntax->groups[fallback].assoc;
        MsfParserExtraOperator extra = {
            .text = operator->spelling,
            .len = (uint32_t)strlen(operator->spelling),
            .level = MSF_PARSER_LEVEL_STEP * (int32_t)fallback,
            .assoc = assoc,
            .precedence_group = group
        };

        VPUSH(&operators->owner, operators->extra, extra);
    }

    operators->options = (MsfParserOptions) {
        .operators = operators->extra.v,
        .noperators = operators->extra.n,
        .compare_precedence = compare_precedence,
        .precedence_context = operators,
        .max_depth = max_depth,
    };

    return operators->owner.out_of_memory ? NULL : &operators->options;
}


/* ============================================================
 * THE OPERATORS' PASS: WHAT EACH MODULE DECLARES
 * ============================================================ */

/* What the pass found in one file. */
typedef struct {
    Operators operators;
    FileImports imports;
    MsfStatus status;
} Collected;


/* Does the text have the bytes of the word somewhere (memmem's: not C11's)? */
static bool has_bytes_n(const char *text, size_t length, const char *word, size_t word_length) {
    if (word == NULL || word_length == 0) {
        return true;
    }

    for (size_t at = 0; word_length <= length && at <= length - word_length; at++) {
        if (text[at] == word[0] && memcmp(text + at, word, word_length) == 0) {
            return true;
        }
    }

    return false;
}


static bool is_ident_byte(uint8_t byte) {
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= '0' && byte <= '9') || byte == '_' || byte >= 0x80;
}


static bool has_word_bytes_n(const char *text, size_t length, const char *word,
                             size_t word_length) {
    if (word == NULL || word_length == 0) {
        return true;
    }

    for (size_t at = 0; word_length <= length && at <= length - word_length; at++) {
        if (text[at] != word[0] || memcmp(text + at, word, word_length) != 0) {
            continue;
        }
        bool before_ok = at == 0 || !is_ident_byte((uint8_t)text[at - 1]);
        size_t after = at + word_length;
        bool after_ok = after == length || !is_ident_byte((uint8_t)text[after]);
        if (before_ok && after_ok) {
            return true;
        }
    }

    return false;
}


/* Literal token spelling of a parser token test, or NULL if the test has no fixed spelling. */
static const char *test_spelling(const MsfParserTables *syntax, const MsfLexerTables *lexer,
                                 int32_t test_id, size_t *length) {
    if (syntax == NULL || test_id < 0 || (uint32_t)test_id >= syntax->ntests) {
        return NULL;
    }

    const MsfParserTest *test = &syntax->tests[test_id];

    if (test->ntext > 0) {
        *length = test->ntext;
        return syntax->text + test->text;
    }

    if (lexer == NULL || test->aux < 0) {
        return NULL;
    }

    if (test->aux_table == MSF_LEXER_TABLE_KEYWORDS && (uint32_t)test->aux < lexer->nkeywords) {
        const char *kw = lexer->keywords[test->aux];
        *length = strlen(kw);
        return kw;
    }

    if (test->aux_table >= 0 && (uint32_t)test->aux_table < lexer->ntables) {
        const MsfLexerTable *table = &lexer->tables[test->aux_table];
        if ((uint32_t)test->aux < table->n) {
            const MsfLexerEntry *entry = &lexer->entries[table->entries + (uint32_t)test->aux];
            *length = entry->len;
            return entry->spelling;
        }
    }

    return NULL;
}


/* First direct X_TOKEN literal in the rule that constructs `node_kind` (e.g. 'operator'). */
static const char *rule_keyword_spelling(const MsfParserTables *syntax,
                                         const MsfLexerTables *lexer, int node_kind,
                                         size_t *length) {
    if (syntax == NULL || node_kind < 0) {
        return NULL;
    }

    for (uint32_t r = 0; r < syntax->nrules; r++) {
        if (syntax->rules[r].node != node_kind) {
            continue;
        }
        int32_t expr_id = syntax->rules[r].expr;
        if (expr_id < 0 || (uint32_t)expr_id >= syntax->nexprs) {
            continue;
        }
        const MsfParserExpr *expr = &syntax->exprs[expr_id];
        if (expr->kind == X_TOKEN) {
            return test_spelling(syntax, lexer, expr->arg, length);
        }
        if (expr->kind == X_SEQ) {
            for (uint32_t k = 0; k < expr->nkids; k++) {
                const MsfParserExpr *kid = &syntax->exprs[syntax->kids[expr->kids + k]];
                if (kid->kind == X_TOKEN) {
                    const char *word = test_spelling(syntax, lexer, kid->arg, length);
                    if (word != NULL && *length > 0) {
                        return word;
                    }
                }
            }
        }
    }

    return NULL;
}


/* First X_TOKEN literal inside an expression tagged with `field_id` (e.g. infix:infix_modifier). */
static const char *expr_first_token_spelling(const MsfParserTables *syntax,
                                             const MsfLexerTables *lexer, int32_t expr_id,
                                             unsigned depth, size_t *length) {
    if (depth > 8 || expr_id < 0 || (uint32_t)expr_id >= syntax->nexprs) {
        return NULL;
    }

    const MsfParserExpr *expr = &syntax->exprs[expr_id];

    if (expr->kind == X_TOKEN) {
        return test_spelling(syntax, lexer, expr->arg, length);
    }

    if (expr->kind == X_RULE && expr->arg >= 0 && (uint32_t)expr->arg < syntax->nrules) {
        return expr_first_token_spelling(syntax, lexer, syntax->rules[expr->arg].expr,
                                         depth + 1, length);
    }

    if ((expr->kind == X_SEQ || expr->kind == X_FIELD || expr->kind == X_OPT ||
         expr->kind == X_SAMELINE || expr->kind == X_GLUED) && expr->nkids > 0) {
        return expr_first_token_spelling(syntax, lexer, (int32_t)syntax->kids[expr->kids],
                                         depth + 1, length);
    }

    return NULL;
}


static const char *field_keyword_spelling(const MsfParserTables *syntax,
                                          const MsfLexerTables *lexer, uint16_t field_id,
                                          size_t *length) {
    if (syntax == NULL || field_id == 0) {
        return NULL;
    }

    for (uint32_t e = 0; e < syntax->nexprs; e++) {
        if (syntax->exprs[e].kind == X_FIELD && syntax->exprs[e].arg == (int32_t)field_id) {
            const char *word = expr_first_token_spelling(syntax, lexer, (int32_t)e, 0, length);
            if (word != NULL && *length > 0) {
                return word;
            }
        }
    }

    return NULL;
}


/* Concatenated leading X_TOKEN literals of the rule that constructs `node_kind` (e.g. "#if"). */
static char *rule_prefix_spelling(Owner *owner, const MsfParserTables *syntax,
                                  const MsfLexerTables *lexer, int node_kind, size_t *length) {
    *length = 0;

    if (syntax == NULL || node_kind < 0) {
        return NULL;
    }

    for (uint32_t r = 0; r < syntax->nrules; r++) {
        if (syntax->rules[r].node != node_kind) {
            continue;
        }
        int32_t expr_id = syntax->rules[r].expr;
        if (expr_id < 0 || (uint32_t)expr_id >= syntax->nexprs) {
            continue;
        }
        const MsfParserExpr *expr = &syntax->exprs[expr_id];
        if (expr->kind != X_SEQ) {
            continue;
        }

        size_t total = 0;
        uint32_t leading = 0;
        for (uint32_t k = 0; k < expr->nkids; k++) {
            const MsfParserExpr *kid = &syntax->exprs[syntax->kids[expr->kids + k]];
            if (kid->kind != X_TOKEN) {
                break;
            }
            size_t part_len = 0;
            if (test_spelling(syntax, lexer, kid->arg, &part_len) == NULL || part_len == 0) {
                break;
            }
            total += part_len;
            leading++;
        }

        if (total == 0) {
            continue;
        }

        char *joined = malloc(total + 1);
        if (joined == NULL) {
            owner->out_of_memory = true;
            return NULL;
        }

        size_t at = 0;
        for (uint32_t k = 0; k < leading; k++) {
            const MsfParserExpr *kid = &syntax->exprs[syntax->kids[expr->kids + k]];
            size_t part_len = 0;
            const char *part = test_spelling(syntax, lexer, kid->arg, &part_len);
            memcpy(joined + at, part, part_len);
            at += part_len;
        }
        joined[total] = '\0';
        *length = total;
        return joined;
    }

    return NULL;
}


static void init_prefilter_words(OperatorPass *pass) {
    const MsfParserTables *syntax = pass->session->options.parser;
    const MsfLexerTables *lexer = pass->session->options.lexer;
    const MsfSemaTables *sema = pass->session->options.sema;
    Operators sample = operators_init(syntax);

    pass->operator_word = rule_keyword_spelling(syntax, lexer, sample.operator_declaration,
                                                &pass->operator_word_len);
    pass->group_word = rule_keyword_spelling(syntax, lexer, sample.precedence_group,
                                             &pass->group_word_len);
    pass->infix_word = field_keyword_spelling(syntax, lexer, sample.infix_field,
                                              &pass->infix_word_len);

    if (sema != NULL && sema->conditional.node >= 0) {
        pass->cond_word = rule_prefix_spelling(&pass->owner, syntax, lexer, sema->conditional.node,
                                               &pass->cond_word_len);
    }
}


/* Skips whitespace and Swift comments (line and nested block) starting at `at`. */
static size_t skip_trivia_bytes(const char *text, size_t length, size_t at) {
    while (at < length) {
        char ch = text[at];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f') {
            at++;
        } else if (ch == '/' && at + 1 < length && text[at + 1] == '/') {
            at += 2;
            while (at < length && text[at] != '\n' && text[at] != '\r') {
                at++;
            }
        } else if (ch == '/' && at + 1 < length && text[at + 1] == '*') {
            at += 2;
            size_t depth = 1;
            while (at < length && depth > 0) {
                if (text[at] == '/' && at + 1 < length && text[at + 1] == '*') {
                    depth++;
                    at += 2;
                } else if (text[at] == '*' && at + 1 < length && text[at + 1] == '/') {
                    depth--;
                    at += 2;
                } else {
                    at++;
                }
            }
        } else {
            break;
        }
    }
    return at;
}


/*
 * Whether the source text contains a standalone infix-modifier word followed by trivia and a
 * standalone operator-declaration word. `scan_operators` only keeps infix operator and precedence
 * group declarations, so files mentioning the operator keyword only inside strings, comments, or
 * prefix/postfix declarations do not need an extra full parse in the operator pass.
 */
static bool has_infix_operator_hint(const char *text, size_t length, const char *infix_word,
                                    size_t infix_len, const char *op_word, size_t op_len) {
    if (op_word == NULL || op_len == 0) {
        return true;
    }

    if (infix_word == NULL || infix_len == 0) {
        return has_word_bytes_n(text, length, op_word, op_len);
    }

    for (size_t at = 0; infix_len <= length && at <= length - infix_len; at++) {
        if (text[at] != infix_word[0] || memcmp(text + at, infix_word, infix_len) != 0) {
            continue;
        }
        if (at > 0 && is_ident_byte((uint8_t)text[at - 1])) {
            continue;
        }
        size_t after_infix = at + infix_len;
        if (after_infix >= length || is_ident_byte((uint8_t)text[after_infix])) {
            continue;
        }
        size_t next = skip_trivia_bytes(text, length, after_infix);
        if (next + op_len <= length &&
            memcmp(text + next, op_word, op_len) == 0 &&
            (next + op_len == length || !is_ident_byte((uint8_t)text[next + op_len]))) {
            return true;
        }
    }

    return false;
}


/* The pass's work on a file: its declarations parsed, what it re-exports lexed. */
static void *collect_work(void *context, size_t index) {
    OperatorPass *pass = context;
    struct MsfSession *session = pass->session;
    Collected *found = calloc(1, sizeof *found);

    if (found == NULL || stopping(session)) {
        return found;
    }

    found->operators = operators_init(session->options.parser);

    FileJob job = { 0 };

    if (!read_source_text(session, index, &job)) {
        found->status = job.status;
        return found;
    }

    const uint8_t *text = (const uint8_t *)job.text;
    const MsfLexerTables *lexer = session->options.lexer;
    bool reexports = pass->by_imports && text_may_reexport(job.text, job.length);

    /* A declaration spells its word out: a file without it is not parsed for this pass. */
    bool has_op_decl = found->operators.operator_declaration >= 0 &&
                       has_infix_operator_hint(job.text, job.length, pass->infix_word,
                                               pass->infix_word_len, pass->operator_word,
                                               pass->operator_word_len);
    bool has_group_decl = found->operators.precedence_group >= 0 &&
                          has_word_bytes_n(job.text, job.length, pass->group_word,
                                           pass->group_word_len);
    bool declares = has_op_decl || has_group_decl;
    bool needs_conditions = declares ||
                            (reexports && has_bytes_n(job.text, job.length, pass->cond_word,
                                                      pass->cond_word_len));

    if (needs_conditions) {
        parse_without_operators(session, session->sources.v[index].path,
                                session->signatures_flag, &job);
        compile_conditions(session, &job);

        if (declares) {
            scan_operators(&found->operators, text, job.lexed.toks, &job.parsed);
        }

        if (reexports) {
            found->imports.skipped = job.dropped_tokens.v;
            found->imports.skipped_count = job.dropped_tokens.n;
            scan_file_imports(lexer, text, &job.lexed, &found->imports);
            found->imports.skipped = NULL;
            found->imports.skipped_count = 0;
        }
    } else if (reexports) {
        msf_lexer_run(lexer, text, (uint32_t)job.length, &job.lexed);
        msf_lexer_significant(lexer, text, &job.lexed);
        scan_file_imports(lexer, text, &job.lexed, &found->imports);
    }

    if (job.owner.out_of_memory || job.lexed.out_of_memory || job.parsed.out_of_memory) {
        found->operators.owner.out_of_memory = true;
    }

    file_job_free(&job);
    return found;
}


/* The module of the name, added when the pass has none yet: its index. NO_MODULE when memory
   ran out. */
static int module_named(OperatorPass *pass, const char *name) {
    for (size_t module = pass->modules.n; module-- > 0;) { /* the sources come module by module */
        if (strcmp(pass->modules.v[module].name, name) == 0) {
            return (int)module;
        }
    }

    OperatorModule module = {
        .name = name,
        .operators = operators_init(pass->session->options.parser),
    };

    size_t count_before = pass->modules.n;
    VPUSH(&pass->owner, pass->modules, module);

    return pass->modules.n > count_before ? (int)pass->modules.n - 1 : NO_MODULE;
}


/* What a file declares and re-exports, moved into its module's. */
static void move_into_module(OperatorPass *pass, Collected *found, OperatorModule *module) {
    Operators *into = &module->operators;

    for (size_t index = 0; index < found->operators.operators.n; index++) {
        size_t before = into->operators.n;
        VPUSH(&pass->owner, into->operators, found->operators.operators.v[index]);
        if (into->operators.n > before) {
            found->operators.operators.v[index] = (CustomOperator) { 0 };
        }
    }

    for (size_t index = 0; index < found->operators.groups.n; index++) {
        size_t before = into->groups.n;
        VPUSH(&pass->owner, into->groups, found->operators.groups.v[index]);
        if (into->groups.n > before) {
            found->operators.groups.v[index] = (CustomGroup) { 0 };
        }
    }

    for (size_t index = 0; index < found->imports.names.n; index++) {
        if (found->imports.exported.v[index]) {
            size_t before = module->exports.n;
            VPUSH(&pass->owner, module->exports, found->imports.names.v[index]);
            if (module->exports.n > before) {
                found->imports.names.v[index] = NULL;
            }
        }
    }
}


/* The pass's take of a file, in the sources' order. */
static void collect_take(void *context, size_t index, void *result) {
    OperatorPass *pass = context;
    struct MsfSession *session = pass->session;
    const char *path = session->sources.v[index].path;
    Collected *found = result;

    if (found == NULL) {
        pass->owner.out_of_memory = true;
        VPUSH(&pass->owner, pass->module_of_file, NO_MODULE);
        return;
    }

    if (found->status != MSF_OK) {
        session_fail(session, found->status, path);
    }

    session_check_memory(session, &found->operators.owner, path);
    session_check_memory(session, &found->imports.owner, path);

    int module = module_named(pass, session->sources.v[index].module);

    if (module != NO_MODULE) {
        move_into_module(pass, found, &pass->modules.v[module]);
    }

    VPUSH(&pass->owner, pass->module_of_file, module);

    file_imports_free(&found->imports);
    operators_free(&found->operators);
    free(found);
}


/* ============================================================
 * THE OPTIONS OF THE MODULES A FILE SEES
 * ============================================================ */

/* FNV-1a, 64 bits: the hash of a set's key. */
static const uint64_t FNV_OFFSET_BASIS = FNV1A_OFFSET;
static const uint64_t FNV_PRIME = 1099511628211ull;


/* A module's index by its name; NO_MODULE when the session has no such module. */
static int find_module(const OperatorPass *pass, const char *name) {
    size_t low = 0;
    size_t high = pass->modules.n;

    while (low < high) {
        size_t middle = (low + high) / 2;
        int module = pass->modules_by_name[middle];
        int order = strcmp(pass->modules.v[module].name, name);

        if (order == 0) {
            return module;
        }

        if (order < 0) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }

    return NO_MODULE;
}


/* Marks every module reachable from the file's own module and its imports through re-exports,
   using the shared ModuleClosure walk. False when memory ran out. */
static bool mark_visible_modules(const OperatorPass *pass, size_t file, const Strings *imports,
                                 bool *seen) {
    ModuleClosure closure = { 0 };
    int own = pass->module_of_file.v[file];

    if (own != NO_MODULE) {
        module_closure_push(&closure, pass->modules.v[own].name);
    }

    for (size_t index = 0; index < imports->n; index++) {
        module_closure_push(&closure, imports->v[index]);
    }

    const char *name;
    while ((name = module_closure_next(&closure)) != NULL) {
        int module = find_module(pass, name);
        if (module == NO_MODULE || seen[module]) {
            continue;
        }

        seen[module] = true;

        const Strings *exports = &pass->modules.v[module].exports;
        for (size_t index = 0; index < exports->n; index++) {
            module_closure_push(&closure, exports->v[index]);
        }
    }

    bool ok = !closure.owner.out_of_memory;
    module_closure_free(&closure);
    return ok;
}


static void copy_names(Owner *owner, Strings *to, const Strings *from) {
    for (size_t index = 0; index < from->n; index++) {
        strings_push_copy(owner, to, from->v[index], strlen(from->v[index]));
    }
}


static bool copy_group(Owner *owner, CustomGroup *to, const CustomGroup *from) {
    *to = (CustomGroup) {
        .associativity = from->associativity,
        .name = copy_text(owner, from->name, strlen(from->name)),
    };

    copy_names(owner, &to->higher, &from->higher);
    copy_names(owner, &to->lower, &from->lower);
    return !owner->out_of_memory;
}


static char *copy_or_null(Owner *owner, const char *text) {
    return text != NULL ? copy_text(owner, text, strlen(text)) : NULL;
}


/* The operators of a set of modules together, the groups' levels found anew. NULL: memory ran
   out. */
static Operators *operators_of_set(const OperatorPass *pass, const bool *seen) {
    Operators *operators = calloc(1, sizeof *operators);

    if (operators == NULL) {
        return NULL;
    }

    *operators = operators_init(pass->session->options.parser);

    for (size_t module = 0; module < pass->modules.n; module++) {
        if (!seen[module]) {
            continue;
        }

        const Operators *from = &pass->modules.v[module].operators;

        for (size_t index = 0; index < from->operators.n; index++) {
            const CustomOperator *operator = &from->operators.v[index];
            CustomOperator copy = {
                copy_or_null(&operators->owner, operator->spelling),
                copy_or_null(&operators->owner, operator->group),
            };

            size_t before = operators->operators.n;
            VPUSH(&operators->owner, operators->operators, copy);

            if (operators->operators.n == before) {
                free(copy.spelling);
                free(copy.group);
            }
        }

        for (size_t index = 0; index < from->groups.n; index++) {
            CustomGroup group;

            if (copy_group(&operators->owner, &group, &from->groups.v[index])) {
                size_t before = operators->groups.n;
                VPUSH(&operators->owner, operators->groups, group);

                if (operators->groups.n == before) {
                    group_free(&group);
                }
            } else {
                group_free(&group);
            }
        }
    }

    if (!operators->owner.out_of_memory) {
        operators_options(operators, pass->session->options.max_depth);
    }

    if (operators->owner.out_of_memory) {
        operators_free(operators);
        free(operators);
        return NULL;
    }

    return operators;
}


/* The set's key, one '0' or '1' per module, and its hash. */
static uint64_t set_key(const bool *seen, size_t count, char *key) {
    uint64_t hash = FNV_OFFSET_BASIS;

    for (size_t module = 0; module < count; module++) {
        key[module] = seen[module] ? '1' : '0';
        hash = (hash ^ (uint64_t)key[module]) * FNV_PRIME;
    }

    return hash;
}


/* The index of the set made before with the key; set_keys.n when none. */
static size_t set_made_before(const OperatorPass *pass, const char *key, uint64_t hash) {
    size_t set = 0;

    while (set < pass->set_keys.n &&
           (pass->set_hashes.v[set] != hash || strcmp(pass->set_keys.v[set], key) != 0)) {
        set++;
    }

    return set;
}


/*
 * A set's operators made and kept with its key (which the pass owns then): their options. NULL
 * when memory ran out: then nothing is kept (the three lists stay together).
 */
static const MsfParserOptions *make_set(OperatorPass *pass, const bool *seen, char *key,
                                        uint64_t hash) {
    Operators *made = operators_of_set(pass, seen);

    if (made == NULL) {
        return NULL;
    }

    Owner owner = { 0 };

    VPUSH(&owner, pass->set_operators, made);

    if (!owner.out_of_memory) {
        VPUSH(&owner, pass->set_hashes, hash);
    }

    if (!owner.out_of_memory) {
        VPUSH(&owner, pass->set_keys, key);
    }

    if (owner.out_of_memory) {
        pass->set_operators.n = pass->set_keys.n;
        pass->set_hashes.n = pass->set_keys.n;
        operators_free(made);
        free(made);
        return NULL;
    }

    return &made->options;
}


const MsfParserOptions *options_for_file(OperatorPass *pass, size_t file, const Strings *imports) {
    size_t count = pass->modules.n;
    bool *seen = calloc(count != 0 ? count : 1, sizeof *seen);
    char *key = calloc(count + 1, 1);

    if (seen == NULL || key == NULL) {
        free(seen);
        free(key);
        return NULL;
    }

    if (!mark_visible_modules(pass, file, imports, seen)) {
        free(seen);
        free(key);
        return NULL;
    }

    uint64_t hash = set_key(seen, count, key);
    const MsfParserOptions *options = NULL;

    pthread_mutex_lock(&pass->lock);

    size_t set = set_made_before(pass, key, hash);

    if (set < pass->set_keys.n) {
        options = &pass->set_operators.v[set]->options;
    } else {
        options = make_set(pass, seen, key, hash);

        if (options != NULL) {
            key = NULL; /* (the pass's now) */
        }
    }

    pthread_mutex_unlock(&pass->lock);

    free(key);
    free(seen);
    return options;
}


/* ============================================================
 * THE PASS
 * ============================================================ */

/* The modules' indices, sorted by name (an insertion: a session has tens of modules, not
   thousands). */
static bool sort_modules_by_name(OperatorPass *pass) {
    size_t count = pass->modules.n;
    pass->modules_by_name = calloc(count != 0 ? count : 1, sizeof *pass->modules_by_name);

    if (pass->modules_by_name == NULL) {
        return false;
    }

    for (size_t module = 0; module < count; module++) {
        const char *name = pass->modules.v[module].name;
        size_t at = module;

        while (at > 0 && strcmp(pass->modules.v[pass->modules_by_name[at - 1]].name, name) > 0) {
            pass->modules_by_name[at] = pass->modules_by_name[at - 1];
            at--;
        }

        pass->modules_by_name[at] = (int)module;
    }

    return true;
}


/* Without imports: every module seen, one set of options for every file. */
static void make_every_file_options(OperatorPass *pass) {
    size_t count = pass->modules.n;
    bool *seen = calloc(count != 0 ? count : 1, sizeof *seen);

    for (size_t module = 0; seen != NULL && module < count; module++) {
        seen[module] = true;
    }

    pass->every_operator = seen != NULL ? operators_of_set(pass, seen) : NULL;
    pass->every_file_options = pass->every_operator != NULL ? &pass->every_operator->options : NULL;

    if (pass->every_file_options == NULL) {
        pass->owner.out_of_memory = true;
    }

    free(seen);
}


/* Do the sources belong to more than one module? */
static bool several_modules(const struct MsfSession *session) {
    for (size_t index = 1; index < session->sources.n; index++) {
        if (strcmp(session->sources.v[index].module, session->sources.v[0].module) != 0) {
            return true;
        }
    }

    return false;
}


OperatorPass *operator_pass_run(struct MsfSession *session) {
    OperatorPass *pass = calloc(1, sizeof *pass);

    if (pass == NULL) {
        session_fail(session, MSF_ERROR_MEMORY, "the operators' pass");
        return NULL;
    }

    pass->session = session;

    if (pthread_mutex_init(&pass->lock, NULL) != 0) {
        free(pass);
        session_fail(session, MSF_ERROR_THREAD, "");
        return NULL;
    }

    pass->by_imports = several_modules(session);
    init_prefilter_words(pass);

    if (pass->owner.out_of_memory) {
        session_check_memory(session, &pass->owner, "the operators' pass");
        return pass;
    }

    MsfStatus job_status = jobs_run_status(session->options.jobs, session->sources.n,
                                           session->long_files.v, session->long_files.n,
                                           collect_work, collect_take, pass);

    if (job_status != MSF_OK) {
        session_fail(session, job_status, "");
    }

    if (!sort_modules_by_name(pass)) {
        pass->owner.out_of_memory = true;
    }

    if (!pass->by_imports && !pass->owner.out_of_memory) {
        make_every_file_options(pass);
    }

    session_check_memory(session, &pass->owner, "the operators' pass");
    return pass;
}


static const Operators *operators_for_options(const OperatorPass *pass,
                                              const MsfParserOptions *options) {
    if (pass == NULL || options == NULL) {
        return NULL;
    }

    if (pass->every_operator != NULL && options == &pass->every_operator->options) {
        return pass->every_operator;
    }

    const Operators *found = NULL;
    pthread_mutex_lock((pthread_mutex_t *)&pass->lock);

    for (size_t index = 0; index < pass->set_operators.n; index++) {
        if (options == &pass->set_operators.v[index]->options) {
            found = pass->set_operators.v[index];
            break;
        }
    }

    pthread_mutex_unlock((pthread_mutex_t *)&pass->lock);
    return found;
}


bool check_file_operators(const struct MsfSession *session, const FileJob *job,
                          OperatorDiagFn report, void *context) {
    const OperatorPass *pass = session->operators;
    if (pass == NULL) {
        return true;
    }

    if (!has_bytes_n(job->text, job->length, pass->operator_word, pass->operator_word_len) &&
        !has_bytes_n(job->text, job->length, pass->group_word, pass->group_word_len)) {
        return true;
    }

    const Operators *visible = operators_for_options(pass, job->options);

    if (visible == NULL) {
        return true;
    }

    ParsedSource source = { (const uint8_t *)job->text, job->lexed.toks, &job->parsed };

    for (size_t index = 0; index < job->parsed.nnodes; index++) {
        const MsfParserNode *node = &job->parsed.nodes[index];
        bool is_operator = node->kind == visible->operator_declaration;
        bool is_group = node->kind == visible->precedence_group;

        if (!is_operator && !is_group) {
            continue;
        }

        TextSlice name = { 0 };
        TextSlice group_name = { 0 };
        bool has_name = false;
        bool has_group = false;
        bool infix = false;

        for (uint32_t child = 0; child < node->nkids; child++) {
            const MsfParserNode *kid = kid_of(&source, node, child);
            if (kid->field == 0) {
                continue;
            }
            if (kid->field == visible->name_field && !has_name) {
                name = leaf_slice(&source, kid);
                has_name = true;
            } else if (kid->field == visible->group_field && !has_group) {
                group_name = leaf_slice(&source, kid);
                has_group = true;
            } else if (kid->field == visible->infix_field) {
                infix = true;
            }
        }

        if (is_operator && infix && has_group) {
            if (precedence_group(visible, group_name.bytes, group_name.length) == UINT32_MAX) {
                char inline_message[256];
                char *heap_message = NULL;
                char *message = inline_message;
                size_t room = sizeof inline_message;

                if (group_name.length > sizeof inline_message - 32) {
                    room = group_name.length + 32;
                    heap_message = malloc(room);
                    if (heap_message == NULL) {
                        return false;
                    }
                    message = heap_message;
                }

                snprintf(message, room, "unknown precedence group '%.*s'",
                         (int)group_name.length, group_name.bytes);
                report(context, node->first, message);
                free(heap_message);
            }
        } else if (is_group && has_name) {
            uint32_t group = precedence_group(visible, name.bytes, name.length);
            if (group_reaches(visible, group, group)) {
                report(context, node->first, "cycle in 'higherThan' relation");
            }
        }
    }

    return true;
}


void operator_pass_free(OperatorPass *pass) {
    if (pass == NULL) {
        return;
    }

    for (size_t module = 0; module < pass->modules.n; module++) {
        operators_free(&pass->modules.v[module].operators);
        strings_free(&pass->modules.v[module].exports);
    }

    free(pass->modules.v);
    free(pass->module_of_file.v);
    free(pass->modules_by_name);

    if (pass->every_operator != NULL) {
        operators_free(pass->every_operator);
    }

    free(pass->every_operator);

    for (size_t set = 0; set < pass->set_operators.n; set++) {
        operators_free(pass->set_operators.v[set]);
        free(pass->set_operators.v[set]);
    }

    free(pass->set_operators.v);
    strings_free(&pass->set_keys);
    free(pass->set_hashes.v);
    free(pass->cond_word);
    pthread_mutex_destroy(&pass->lock);
    free(pass);
}
