/*
 * internal.h
 *
 * The parser engine's state, and the functions its files share.
 *
 * Only the files in src/parser/ include this header. Code that uses the engine includes
 * msf/parser.h instead.
 *
 * The parser runs a syntax table set over a lexer's significant tokens. Its files are:
 *
 *   parser.c   msf_parser_parse: the runs of the start rule, and nothing but them
 *   match.c    PEG matching: the expressions, the token tests, the rules
 *   pairs.c    `matched`: each opener's partner, found once
 *   fold.c     `fold`: operands and operators in a row made a tree by precedence
 *   tree.c     making nodes, and the queries on a finished tree (field, parents, span)
 *   failure.c  the farthest failure (the error report), and the hints to lex again
 *   relex.c    msf_parser_run: lex, parse, and lex again where the parse hints
 *   messages.c what a diagnostic or a failure says, and where
 *
 * The .syntax format is defined in spec/formats/syntax.syntax. Nothing here knows a
 * language.
 */

#ifndef MSF_PARSER_INTERNAL_H
#define MSF_PARSER_INTERNAL_H

#include <stdlib.h>
#include <string.h>

#include "common.h" /* PUSH, MAKE_ROOM, new_array, bit_is_set, positions_* */
#include "msf/parser.h"


/* ============================================================
 * STATE
 * ============================================================ */

/* Where the parser is: a token, and inside it after a split (the `>` of `>>`). */
typedef struct {
    uint32_t token;
    uint32_t offset;
} Position;


/* What a failed match puts back: the position, and how much of every output there was. */
typedef struct {
    Position position;
    size_t node_count;
    size_t kid_count;
    size_t waiting_count;
    size_t diag_count;
    size_t unsettled;
} Checkpoint;


typedef struct {
    /* The input (parser.c). */
    const MsfParserTables *syntax;
    const MsfLexerTables *lexer;
    const uint8_t *source;
    const MsfLexerToken *tokens;
    size_t token_count;
    const MsfParserOptions *options; /* NULL: none */

    /* Where the parser is, and the context flags `with` sets (match.c). */
    Position position;
    uint32_t flags;

    /* The nodes made so far that wait for their parent (tree.c). */
    uint32_t *waiting;
    size_t waiting_count;
    size_t waiting_cap;

    /*
     * Per token: an opener's partner (`pairs`), -1 none (pairs.c). Found when `matched` first
     * asks; NULL until then.
     */
    int32_t *partners;

    /* A guard against a grammar that backtracks without end (match.c). */
    long steps_left;

    /*
     * Rules nested (and right operands folded) now, and the limit. When the limit is reached,
     * too_deep is set and the run is given up (go_deeper).
     */
    int depth;
    int max_depth;
    int64_t expression_depth;
    int64_t max_expression_depth;
    bool too_deep;

    /*
     * The diagnostics reported in the node being made since its last `settle`, its kids' that
     * did not settle with them included (match.c).
     */
    size_t unsettled;

    /*
     * The error report (failure.c). Kept only when `report` is set: in a second run, after a
     * failed one. farthest: the farthest failed position; its tests are in out->expected.
     */
    bool report;
    bool collect_hints;
    Position farthest;
    int expected_count;
    bool recorded_stop;

    MsfParserResult *out;
    bool out_of_memory;
} Parse;


static inline Checkpoint save(const Parse *parse) {
    return (Checkpoint) {
        .position = parse->position,
        .node_count = parse->out->nnodes,
        .kid_count = parse->out->nkids,
        .waiting_count = parse->waiting_count,
        .diag_count = parse->out->ndiags,
        .unsettled = parse->unsettled
    };
}

static inline void restore(Parse *parse, Checkpoint checkpoint) {
    parse->position = checkpoint.position;
    parse->out->nnodes = checkpoint.node_count;
    parse->out->nkids = checkpoint.kid_count;
    parse->waiting_count = checkpoint.waiting_count;
    parse->out->ndiags = checkpoint.diag_count;
    parse->unsettled = checkpoint.unsettled;
}


static inline bool parse_stopped(const Parse *parse) {
    return parse->out_of_memory || parse->too_deep || parse->steps_left < 0 ||
           parse->out->too_large || parse->out->invalid_grammar;
}


/*
 * One level deeper; the caller steps back up (depth--). Past the limit the run is given up, as
 * when its steps run out, before the stack runs out.
 */
static inline bool go_deeper(Parse *parse) {
    if (parse->depth == parse->max_depth) {
        parse->too_deep = true;
        return false;
    }

    parse->depth++;
    return true;
}


/* ============================================================
 * TOKENS
 * ============================================================ */

static inline const MsfLexerToken *current(const Parse *parse) {
    return &parse->tokens[parse->position.token];
}

/* At the start of a token: not inside one after a split, not past the last. */
static inline bool at_token_start(const Parse *parse) {
    return parse->position.offset == 0 && parse->position.token < parse->token_count;
}

/*
 * A line break before the position. Never inside a token after a split, nor past the last
 * token (a `^any` takes eof too).
 */
static inline bool line_break_before(const Parse *parse) {
    return at_token_start(parse) && current(parse)->nl;
}

/* The token's bytes from `offset` begin with text[0 .. length) (`whole`: are exactly it). */
static inline bool spelled(
    const Parse *parse,
    const MsfLexerToken *token,
    uint32_t offset,
    const char *text,
    uint32_t length,
    bool whole
) {
    uint32_t bytes_left = token->len - offset;

    if (bytes_left < length || (whole && bytes_left != length)) {
        return false;
    }

    return memcmp(parse->source + token->pos + offset, text, length) == 0;
}

/*
 * The token passes the test, its spelling read from byte `offset`. `whole`: the bytes left are
 * exactly the test's spelling; else they begin with it (a split).
 */
static inline bool passes_from(
    const Parse *parse,
    const MsfLexerToken *token,
    uint32_t offset,
    const MsfParserTest *test,
    bool whole
) {
    bool kind_passes = msf_lexer_token_is(
        token,
        test->kind,
        test->form,
        test->flags,
        test->aux_table,
        test->aux
    );

    if (!kind_passes) {
        return false;
    }

    if (test->ntext == 0) {
        return true;
    }

    return spelled(parse, token, offset, parse->syntax->text + test->text, test->ntext, whole);
}

/* The whole token passes the test. */
static inline bool passes(const Parse *parse, const MsfLexerToken *token, const MsfParserTest *test) {
    return passes_from(parse, token, 0, test, true);
}


/* ============================================================
 * MATCHING (match.c)
 * ============================================================ */

/* The expression at the position. When it does not match, everything is as before. */
bool match(Parse *parse, int32_t expression);

/* The rule at the position; its node, if it has one, waits for its parent. */
bool call_rule(Parse *parse, int32_t rule);

/* `report D`: appends a diagnostic at the current token and increments unsettled. */
bool parser_add_report(Parse *parse, uint32_t diagnostic);


/* ============================================================
 * PAIRS (pairs.c)
 * ============================================================ */

/* Fills parse->partners. Returns false (out_of_memory set) when memory runs out. */
bool find_partners(Parse *parse);


/* ============================================================
 * FOLDING (fold.c)
 * ============================================================ */

/* The children waiting since `base`, folded into one tree of `kind` nodes. */
void fold(Parse *parse, int32_t kind, size_t base);


/* ============================================================
 * THE TREE (tree.c)
 * ============================================================ */

/*
 * A node over the tokens [first, end) whose children are `count` node ids. The caller makes it
 * wait for its parent, or makes it a child itself.
 *
 * Returns UINT32_MAX on allocation failure without publishing a node or child array entries.
 */
uint32_t make_node(
    Parse *parse,
    int32_t kind,
    uint32_t first,
    uint32_t end,
    const uint32_t *children,
    size_t count
);

/* A node over its children: from the first child's first token to the last child's end. */
uint32_t make_node_over(Parse *parse, int32_t kind, const uint32_t *children, size_t count);

/* Slow path for wait_for_parent when parse->waiting needs to grow (tree.c). */
void parser_push_waiting_slow(Parse *parse, uint32_t node);

static inline void wait_for_parent(Parse *parse, uint32_t node) {
    if (node != UINT32_MAX && !parse_stopped(parse)) {
        if (parse->waiting_count < parse->waiting_cap) {
            parse->waiting[parse->waiting_count++] = node;
        } else {
            parser_push_waiting_slow(parse, node);
        }
    }
}

/* The nodes waiting since `base` are in field `field` of their parent (0: in none). */
static inline void set_waiting_field(Parse *parse, size_t base, uint16_t field) {
    for (size_t index = base; index < parse->waiting_count; index++) {
        parse->out->nodes[parse->waiting[index]].field = field;
    }
}

/* Slow path for make_leaf when capacity is full or parse is stopped (tree.c). */
void make_leaf_slow(Parse *parse, uint32_t token, uint32_t length, bool word);

/*
 * A leaf, waiting for its parent: the token, or its first `length` bytes (0: the whole token).
 * `word`: taken by its spelling or as any token, not by its kind.
 */
static inline void make_leaf(Parse *parse, uint32_t token, uint32_t length, bool word) {
    MsfParserResult *out = parse->out;

    if (!parse_stopped(parse) && out->nnodes < out->nodes_cap &&
        parse->waiting_count < parse->waiting_cap && out->nnodes < MSF_PARSER_MAX_NODES) {
        uint32_t leaf = (uint32_t)out->nnodes++;

        out->nodes[leaf] = (MsfParserNode) {
            .kind = MSF_PARSER_LEAF,
            .first = token,
            .end = token + 1,
            .kids = (uint32_t)out->nkids,
            .nkids = 0,
            .length = length,
            .word = word
        };
        parse->waiting[parse->waiting_count++] = leaf;
        return;
    }

    make_leaf_slow(parse, token, length, word);
}


/* ============================================================
 * FAILURES AND HINTS (failure.c)
 * ============================================================ */

/* Keeps the test as one that failed at the position, if the position is the farthest yet. */
void remember_failure(Parse *parse, int32_t test);
void remember_stop(Parse *parse);

/* A test failed at the position: kept for the error report, in a run that keeps one. */
static inline void failed_at(Parse *parse, int32_t test) {
    if (parse->report) {
        remember_failure(parse, test);
    }
}

/* Initializes an empty result, including sentinel values. */
void clear_parser_result(MsfParserResult *result);
void clear_expected(MsfParserResult *result);

/* Forgets every failure: no token reached, no test expected. */
void forget_failures(Parse *parse);

/* A byte position the caller should lex again (`hint`). Kept ascending and unique. */
void add_hint(Parse *parse, uint32_t position);

#endif
