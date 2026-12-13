/*
 * parser.c
 *
 * msf_parser_parse: a syntax table set run over a lexer's significant tokens.
 *
 * This file only orchestrates. Each step belongs to another file (see internal.h).
 *
 * A parse is one run of the start rule (match.c). When it does not match, it runs a second
 * time with the error report on: the report costs at every failed test, so the first run does
 * without it (failure.c).
 *
 * A run is given up when:
 *
 *   - memory runs out (MsfParserResult.out_of_memory),
 *   - rules nest past the limit (MsfParserResult.too_deep; no second run then), or
 *   - its steps run out: the grammar backtracks without end.
 */

#include "internal.h"


/* The step budget the options allow, or MSF_PARSER_DEFAULT_STEPS. */
static long max_steps_of(const MsfParserOptions *options) {
    if (options != NULL && options->max_steps > 0) {
        return options->max_steps;
    }

    return MSF_PARSER_DEFAULT_STEPS;
}


/* A result with nothing in it (root -1: no tree). */
void clear_parser_result(MsfParserResult *result) {
    memset(result, 0, sizeof *result);
    result->root = -1;
    clear_expected(result);
}


/* The nesting the options allow, or MSF_PARSER_DEFAULT_DEPTH. */
static int max_depth_of(const MsfParserOptions *options) {
    if (options != NULL && options->max_depth > 0) {
        return options->max_depth;
    }

    return MSF_PARSER_DEFAULT_DEPTH;
}


/* One run of the start rule. `report`: keep the farthest failure as it goes. */
static bool run(Parse *parse, bool report) {
    /* Nothing made yet, at the first token. */
    restore(parse, (Checkpoint) { 0 });

    parse->flags = parse->options != NULL ? parse->options->flags : 0;
    parse->steps_left = max_steps_of(parse->options);
    parse->depth = 0;
    parse->max_depth = max_depth_of(parse->options);
    parse->max_expression_depth = MSF_PARSER_DEFAULT_EXPRESSION_DEPTH;
    if (parse->max_depth > MSF_PARSER_DEFAULT_DEPTH) {
        /* A caller raising the rule limit provides stack for its expression frames too. */
        parse->max_expression_depth += 6 * (int64_t)(parse->max_depth - MSF_PARSER_DEFAULT_DEPTH);
    }
    parse->too_deep = false;
    parse->report = report;
    parse->collect_hints = !report;

    forget_failures(parse);

    bool use_fast = !report && parse->syntax->fast_run != NULL &&
                    (parse->options == NULL || parse->options->max_steps == 0);
    bool matched = use_fast ? parse->syntax->fast_run(parse)
                            : call_rule(parse, (int32_t)parse->syntax->start);
    bool consumed_all = parse->position.token == parse->token_count && parse->position.offset == 0;

    if (parse_stopped(parse)) {
        remember_stop(parse);
        restore(parse, (Checkpoint) { 0 });
        return false;
    }

    if (matched && !consumed_all) {
        failed_at(parse, -1);
    }

    return matched && consumed_all;
}


void msf_parser_parse(
    const MsfParserTables *syntax,
    const MsfLexerTables *lexer,
    const uint8_t *source,
    const MsfLexerToken *tokens,
    size_t token_count,
    const MsfParserOptions *options,
    MsfParserResult *out
) {
    clear_parser_result(out);
    if (token_count > MSF_PARSER_MAX_TOKENS) {
        out->too_large = true;
        return;
    }
    out->ntokens = token_count;

    Parse parse = {
        .syntax = syntax,
        .lexer = lexer,
        .source = source,
        .tokens = tokens,
        .token_count = token_count,
        .options = options,
        .out = out
    };

    out->ok = run(&parse, false);

    if (out->ok && parse.waiting_count == 1) {
        out->root = (int32_t)parse.waiting[0];
    } else if (out->ok) {
        out->invalid_grammar = true;
        out->ok = false;
        remember_stop(&parse);
    }

    out->out_of_steps = parse.steps_left < 0;

    bool worth_a_report = !out->ok && !parse_stopped(&parse);

    if (worth_a_report) {
        run(&parse, true);
        out->diagnostic_incomplete = parse_stopped(&parse);
        if (!parse.recorded_stop) {
            out->error_token = parse.farthest.token;
            out->error_offset = parse.farthest.offset;
        }
        out->out_of_steps = parse.steps_left < 0;
    }

    out->out_of_memory = parse.out_of_memory;
    out->too_deep = parse.too_deep;

    free(parse.waiting);
    free(parse.partners);

    if (out->nodes != NULL && out->nnodes < out->nodes_cap) {
        size_t shrunk_cap = out->nnodes > 0 ? out->nnodes : 1;
        MsfParserNode *shrunk = realloc(out->nodes, shrunk_cap * sizeof *shrunk);
        if (shrunk != NULL) {
            out->nodes = shrunk;
            out->nodes_cap = shrunk_cap;
        }
    }
    if (out->kids != NULL && out->nkids < out->kids_cap) {
        size_t shrunk_cap = out->nkids > 0 ? out->nkids : 1;
        uint32_t *shrunk = realloc(out->kids, shrunk_cap * sizeof *shrunk);
        if (shrunk != NULL) {
            out->kids = shrunk;
            out->kids_cap = shrunk_cap;
        }
    }
}


void msf_parser_free(MsfParserResult *result) {
    free(result->diags);
    free_large(result->nodes, result->nodes_cap * sizeof *result->nodes);
    free_large(result->kids, result->kids_cap * sizeof *result->kids);
    free(result->hints);

    clear_parser_result(result);
}
