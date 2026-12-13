/* A fatal stop inside a negative lookahead must propagate without emitting a node. */
#include <stdio.h>
#include <string.h>

#include "msf/parser.h"

enum { NEGATED_RULE, RULE_REFERENCE, TOKEN_TEST };

static const MsfParserTables grammar = {
    .rules = (const MsfParserRule[]) {
        { .expr = NEGATED_RULE, .node = 0 },
        { .expr = TOKEN_TEST, .node = 1 }
    },
    .nrules = 2,
    .exprs = (const MsfParserExpr[]) {
        { .kind = X_NOT, .first = -1, .nkids = 1 },
        { .kind = X_RULE, .first = -1, .arg = 1 },
        { .kind = X_TOKEN, .first = -1 }
    },
    .nexprs = 3,
    .kids = (const uint32_t[]) { RULE_REFERENCE },
    .nkids = 1,
    .tests = (const MsfParserTest[]) {
        { .kind = 0, .form = -1, .aux_table = -1, .aux = -1, .leaf = 1 }
    },
    .ntests = 1
};

static bool stops(MsfParserOptions options, bool depth) {
    const MsfLexerTables lexer = { 0 };
    const MsfLexerToken eof = { 0 };
    MsfParserResult result;
    msf_parser_parse(&grammar, &lexer, (const uint8_t *)"", &eof, 1, &options, &result);
    bool right_stop = result.too_deep == depth && result.out_of_steps != depth;
    bool unmodified = !result.ok && !result.out_of_memory && result.root == -1 &&
                      result.nnodes == 0 && result.nkids == 0 && result.nhints == 0;
    msf_parser_free(&result);
    return right_stop && unmodified;
}

static bool formats_empty_oom(void) {
    const MsfLexerTables lexer = { 0 };
    MsfLexerResult lexed = { .out_of_memory = true };
    MsfParserResult result;
    char message[128];

    bool ok = !msf_parser_run_lexed(&grammar, &lexer, (const uint8_t *)"", 0,
                                   NULL, &lexed, &result);
    for (size_t index = 0; index < MSF_PARSER_MAX_EXPECTED; index++) {
        ok &= result.expected[index] == -1;
    }
    msf_parser_failure_message(&grammar, &lexer, (const uint8_t *)"", &lexed,
                               &result, 0, message, sizeof message);
    ok &= strcmp(message, "cannot parse: out of memory") == 0;
    msf_parser_free(&result);
    return ok;
}

static bool limits_oversized_input(void) {
    MsfParserResult result;
    msf_parser_parse(&grammar, NULL, NULL, NULL, (size_t)MSF_PARSER_MAX_TOKENS + 1,
                     NULL, &result);
    bool rejected = result.too_large && !result.ok && !result.out_of_memory && result.root == -1;
    msf_parser_free(&result);
    return rejected;
}

static bool checks_failure_positions(void) {
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = 0 } },
        .exprs = (const MsfParserExpr[]) {
            { .kind = X_CHOICE, .first = -1, .nkids = 2 },
            { .kind = X_TOKEN, .first = -1, .arg = 0 },
            { .kind = X_SEQ, .first = -1, .kids = 2, .nkids = 2 },
            { .kind = X_SPLIT, .first = -1, .arg = 1 },
            { .kind = X_SPLIT, .first = -1, .arg = 2 }
        },
        .kids = (const uint32_t[]) { 1, 2, 3, 4 },
        .tests = (const MsfParserTest[]) {
            { .kind = 1, .form = -1, .aux_table = -1, .aux = -1 },
            { .kind = -1, .form = -1, .aux_table = -1, .aux = -1, .ntext = 1 },
            { .kind = -1, .form = -1, .aux_table = -1, .aux = -1, .text = 1, .ntext = 1 }
        },
        .text = ">!"
    };
    MsfLexerToken tokens[] = { { .len = 2, .line = 1, .col = 1 }, { .pos = 2 } };
    const MsfLexerResult lexed = { .toks = tokens, .ntoks = 2 };
    const MsfLexerTables lexer = { 0 };
    const uint8_t *source = (const uint8_t *)">>";
    MsfParserResult result;

    msf_parser_parse(&syntax, &lexer, source, tokens, 2, NULL, &result);
    uint32_t line, column;
    msf_parser_failure_place(&lexed, &result, &line, &column);
    bool partial = !result.ok && result.error_token == 0 && result.error_offset == 1 &&
                   result.expected[0] == 2 && result.expected[1] == -1 && line == 1 && column == 2;
    msf_parser_free(&result);

    const MsfParserOptions steps = { .max_steps = 4 };
    msf_parser_parse(&syntax, &lexer, source, tokens, 2, &steps, &result);
    bool stopped = result.out_of_steps && result.error_token == 0 && result.error_offset == 1 &&
                   result.expected[0] == -1;
    msf_parser_free(&result);

    tokens[0].kind = 1;
    msf_parser_parse(&syntax, &lexer, source, tokens, 2, NULL, &result);
    bool trailing = !result.ok && result.error_token == 1 && result.error_offset == 0 &&
                    result.expected[0] == -1;
    msf_parser_free(&result);
    return partial && stopped && trailing;
}

static bool keeps_hints_on_diagnostic_stop(void) {
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = 0 } },
        .exprs = (const MsfParserExpr[]) {
            { .kind = X_CHOICE, .first = -1, .nkids = 2 },
            { .kind = X_HINT, .first = -1, .kids = 2, .nkids = 1 },
            { .kind = X_AND, .first = -1, .kids = 3, .nkids = 1 },
            { .kind = X_TOKEN, .first = -1 },
            { .kind = X_SEQ, .first = 0, .kids = 4, .nkids = 1 }
        },
        .kids = (const uint32_t[]) { 1, 4, 2, 3, 3 },
        .tests = (const MsfParserTest[]) { { .kind = 0, .form = -1, .aux_table = -1, .aux = -1 } },
        .firsts = (const MsfParserFirst[]) { { 0 } },
        .first_bits = (const uint32_t[]) { 0 }
    };
    const MsfLexerToken tokens[] = { { .aux_table = -1, .aux = -1, .len = 1 }, { .pos = 1 } };
    const MsfLexerTables lexer = { 0 };
    const MsfParserOptions options = { .max_steps = 5 };
    MsfParserResult result;

    msf_parser_parse(&syntax, &lexer, (const uint8_t *)"x", tokens, 2, &options, &result);
    bool kept = !result.ok && result.diagnostic_incomplete && result.out_of_steps &&
                result.nhints == 1 && result.hints[0] == 0;
    msf_parser_free(&result);
    return kept;
}

static bool limits_expression_depth(void) {
    MsfParserExpr exprs[MSF_PARSER_DEFAULT_EXPRESSION_DEPTH + 1];
    uint32_t kids[MSF_PARSER_DEFAULT_EXPRESSION_DEPTH];

    for (uint32_t index = 0; index < MSF_PARSER_DEFAULT_EXPRESSION_DEPTH; index++) {
        exprs[index] = (MsfParserExpr) { .kind = X_OPT, .first = -1, .kids = index, .nkids = 1 };
        kids[index] = index + 1;
    }
    exprs[MSF_PARSER_DEFAULT_EXPRESSION_DEPTH] = (MsfParserExpr) { .kind = X_TOKEN, .first = -1 };
    const MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = 0 } },
        .exprs = exprs,
        .kids = kids
    };
    const MsfLexerToken eof = { 0 };
    const MsfLexerTables lexer = { 0 };
    MsfParserResult result;

    msf_parser_parse(&syntax, &lexer, (const uint8_t *)"", &eof, 1, NULL, &result);
    bool stopped = !result.ok && result.too_deep && result.expression_too_deep &&
                   !result.out_of_steps && result.nnodes == 0;
    msf_parser_free(&result);
    return stopped;
}

static bool charges_ordered_choice(void) {
    MsfParserTables syntax = {
        .rules = (const MsfParserRule[]) { { .node = 0 } },
        .exprs = (const MsfParserExpr[]) {
            { .kind = X_SEQ, .first = -1, .nkids = 2 },
            { .kind = X_CHOICE, .first = -1, .kids = 2, .nkids = 4 },
            { .kind = X_TOKEN, .first = -1, .arg = 4 },
            { .kind = X_TOKEN, .first = -1, .arg = 0 },
            { .kind = X_TOKEN, .first = -1, .arg = 1 },
            { .kind = X_TOKEN, .first = -1, .arg = 2 },
            { .kind = X_TOKEN, .first = -1, .arg = 3 }
        },
        .kids = (const uint32_t[]) { 1, 2, 3, 4, 5, 6 },
        .tests = (const MsfParserTest[]) {
            { .kind = 0, .form = -1, .aux_table = -1, .aux = -1 },
            { .kind = 1, .form = -1, .aux_table = -1, .aux = -1 },
            { .kind = 2, .form = -1, .aux_table = -1, .aux = -1 },
            { .kind = 3, .form = -1, .aux_table = -1, .aux = -1 },
            { .kind = 4, .form = -1, .aux_table = -1, .aux = -1 }
        },
        .choices = (const MsfParserChoice[]) { { .nentries = 4, .by_kind = 1 } },
        .choice_entries = (const MsfParserChoiceEntry[]) { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 } },
    };
    const MsfLexerTables lexer = { 0 };
    const MsfLexerToken tokens[] = { { .kind = 2, .len = 1 }, { .kind = 4, .pos = 1 } };
    bool agrees = true;

    for (uint32_t dispatch = 0; dispatch <= 1; dispatch++) {
        syntax.nchoices = dispatch;
        for (long limit = 1; limit <= 6; limit++) {
            const MsfParserOptions options = { .max_steps = limit };
            MsfParserResult result;

            msf_parser_parse(&syntax, &lexer, (const uint8_t *)"x", tokens, 2, &options, &result);
            agrees &= result.ok == (limit == 6) && result.out_of_steps == (limit < 6);
            msf_parser_free(&result);
        }
    }
    return agrees;
}

int main(void) {
    bool depth = stops((MsfParserOptions) { .max_depth = 1, .max_steps = 20 }, true);
    bool steps = stops((MsfParserOptions) { .max_depth = 20, .max_steps = 1 }, false);
    bool oom = formats_empty_oom();
    printf("%s parser depth stop is distinct from the step budget\n", depth ? "ok  " : "FAIL");
    printf("%s parser step exhaustion does not publish a node\n", steps ? "ok  " : "FAIL");
    printf("%s parser lexer OOM produces an empty result and an OOM message\n", oom ? "ok  " : "FAIL");
    bool size = limits_oversized_input();
    printf("%s parser rejects an unrepresentable token count at entry\n", size ? "ok  " : "FAIL");
    bool positions = checks_failure_positions();
    printf("%s parser distinguishes partial-token failures, execution stops and trailing input\n",
           positions ? "ok  " : "FAIL");
    bool hints = keeps_hints_on_diagnostic_stop();
    printf("%s parser keeps normal-run hints when the diagnostic budget runs out\n", hints ? "ok  " : "FAIL");
    bool expressions = limits_expression_depth();
    printf("%s parser limits expression nesting within a rule\n", expressions ? "ok  " : "FAIL");
    bool dispatch = charges_ordered_choice();
    printf("%s parser charges the same step budget with ordered choice dispatch\n", dispatch ? "ok  " : "FAIL");
    return depth && steps && oom && size && positions && hints && expressions && dispatch ? 0 : 1;
}
