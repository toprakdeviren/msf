/* Public tree contracts for rootless, empty, and folded matches. */
#include <stdio.h>

#include "msf/parser.h"

static const MsfLexerTables lexer = { 0 };

static bool accepts_empty_input(void) {
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = 0 } },
        .exprs = (const MsfParserExpr[]) { { .kind = X_SEQ, .first = -1 } }
    };
    MsfLexerResult lexed = { 0 };
    MsfParserResult result;
    bool accepted = msf_parser_run_lexed(&syntax, &lexer, (const uint8_t *)"", 0, NULL, &lexed, &result);

    if (accepted) {
        MsfParserSpan span = msf_parser_span(&result, NULL, (uint32_t)result.root);
        accepted = span.start == 0 && span.end == 0 && span.line == 1 && span.column == 1;
    }
    msf_parser_free(&result);
    return accepted;
}

static bool rejects_rootless_match(void) {
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = -1 } },
        .exprs = (const MsfParserExpr[]) { { .kind = X_TOKEN, .first = -1 } },
        .tests = (const MsfParserTest[]) { { .kind = 0, .form = -1, .aux = -1, .aux_table = -1 } }
    };
    const MsfLexerToken eof = { 0 };
    MsfParserResult result;

    msf_parser_parse(&syntax, &lexer, (const uint8_t *)"", &eof, 1, NULL, &result);
    bool rejected = result.invalid_grammar && !result.ok && result.root == -1;
    msf_parser_free(&result);
    return rejected;
}

static bool spans_empty_rule_inside_token(void) {
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = 0 }, { .expr = 3, .node = 1 } },
        .exprs = (const MsfParserExpr[]) {
            { .kind = X_SEQ, .first = -1, .nkids = 4 },
            { .kind = X_SPLIT, .first = -1 },
            { .kind = X_RULE, .first = -1, .arg = 1 },
            { .kind = X_SEQ, .first = -1 },
            { .kind = X_TOKEN, .first = -1, .arg = 1 }
        },
        .kids = (const uint32_t[]) { 1, 2, 1, 4 },
        .tests = (const MsfParserTest[]) {
            { .kind = -1, .form = -1, .aux = -1, .aux_table = -1, .ntext = 1 },
            { .kind = 1, .form = -1, .aux = -1, .aux_table = -1 }
        },
        .text = ">"
    };
    const MsfLexerToken tokens[] = { { .len = 2, .line = 1, .col = 1 }, { .pos = 2, .kind = 1 } };
    MsfParserResult result;

    msf_parser_parse(&syntax, &lexer, (const uint8_t *)">>", tokens, 2, NULL, &result);
    bool valid = false;
    if (result.ok && result.nnodes == 2) {
        MsfParserSpan span = msf_parser_span(&result, tokens, 0);
        valid = span.first_token == 0 && span.end_token == 0 &&
                span.start == 1 && span.end == 1 && span.line == 1 && span.column == 2;
    }
    msf_parser_free(&result);
    return valid;
}

static bool folds_highest_precedence_left(void) {
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) {
            { .node = 0 }, { .expr = 3, .node = 1, .fold = 1 }
        },
        .exprs = (const MsfParserExpr[]) {
            { .kind = X_SEQ, .first = -1, .nkids = 2 },
            { .kind = X_RULE, .first = -1, .arg = 1 },
            { .kind = X_TOKEN, .first = -1, .arg = 1 },
            { .kind = X_SEQ, .first = -1, .kids = 2, .nkids = 5 },
            { .kind = X_TOKEN, .first = -1 }
        },
        .kids = (const uint32_t[]) { 1, 2, 4, 4, 4, 4, 4 },
        .tests = (const MsfParserTest[]) {
            { .kind = 0, .form = -1, .aux = -1, .aux_table = -1, .leaf = 1 },
            { .kind = 1, .form = -1, .aux = -1, .aux_table = -1 }
        },
        .groups = (const MsfParserGroup[]) { { .assoc = MSF_PARSER_LEFT } },
        .ngroups = 1
    };
    const MsfParserExtraOperator op = {
        .text = "+", .len = 1, .level = INT32_MAX, .assoc = MSF_PARSER_LEFT
    };
    const MsfParserOptions options = { .operators = &op, .noperators = 1 };
    const MsfLexerToken tokens[] = {
        { .len = 1 }, { .pos = 1, .len = 1 }, { .pos = 2, .len = 1 },
        { .pos = 3, .len = 1 }, { .pos = 4, .len = 1 }, { .pos = 5, .kind = 1 }
    };
    MsfParserResult result;

    msf_parser_parse(&syntax, &lexer, (const uint8_t *)"a+b+c", tokens, 6, &options, &result);
    bool left = false;
    if (result.ok && result.nnodes == 8) {
        const MsfParserNode *folded = &result.nodes[6];
        left = result.kids[folded->kids] == 5 && result.kids[folded->kids + 2] == 4;
    }
    msf_parser_free(&result);
    return left;
}

static bool rejects_empty_fold(void) {
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = 0, .fold = true } },
        .exprs = (const MsfParserExpr[]) { { .kind = X_SEQ, .first = -1 } },
        .groups = (const MsfParserGroup[]) { { 0 } },
        .ngroups = 1
    };
    MsfParserResult result;

    msf_parser_parse(&syntax, &lexer, (const uint8_t *)"", NULL, 0, NULL, &result);
    bool rejected = result.invalid_grammar && !result.ok && result.root == -1;
    msf_parser_free(&result);
    return rejected;
}

int main(void) {
    bool no_tokens = accepts_empty_input();
    bool rootless = rejects_rootless_match();
    bool empty = spans_empty_rule_inside_token();
    bool fold = folds_highest_precedence_left();
    bool empty_fold = rejects_empty_fold();
    printf("%s parser runs a nullable start rule over an empty stream\n", no_tokens ? "ok  " : "FAIL");
    printf("%s parser classifies a rootless match as a grammar error\n", rootless ? "ok  " : "FAIL");
    printf("%s parser retains an empty node's offset inside a split token\n", empty ? "ok  " : "FAIL");
    printf("%s parser folds at the largest dynamic precedence without changing associativity\n",
           fold ? "ok  " : "FAIL");
    printf("%s parser rejects a fold with no operand\n", empty_fold ? "ok  " : "FAIL");
    return no_tokens && rootless && empty && fold && empty_fold ? 0 : 1;
}
