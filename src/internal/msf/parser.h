/* parser.h — the parser: a syntax table set (parser_tables.h) run over a lexer's significant
 * tokens (lexer.h). Knows no language. */
#ifndef MSF_PARSER_H
#define MSF_PARSER_H

#include "lexer.h"
#include "parser_tables.h"

/* A node of the tree. A leaf (kind MSF_PARSER_LEAF) is one token; any other node is a rule's
   match, its children in `kids`. Tokens are indices into the token array given. */
#define MSF_PARSER_LEAF MSF_NODE_LEAF
typedef MsfNode MsfParserNode;

/* A diagnostic of the parse (`report`): which (MsfParserTables.diags), at which token. */
typedef struct {
  uint32_t diag;
  uint32_t token; /* ntokens: past the last */
} MsfParserDiag;

/* Largest token and node counts, and largest total number of child IDs in a parse. */
#define MSF_PARSER_MAX_TOKENS INT32_MAX
#define MSF_PARSER_MAX_NODES INT32_MAX
#define MSF_PARSER_MAX_KIDS UINT32_MAX

/* The report keeps the first distinct expectations at the selected position, in traversal order.
   Equivalent generated descriptions share a slot. Further expectations are omitted. */
#define MSF_PARSER_MAX_EXPECTED 8

typedef struct {
  MsfParserNode *nodes;
  size_t nnodes, nodes_cap;
  uint32_t *kids;
  size_t nkids, kids_cap;
  size_t ntokens;                    /* tokens passed to msf_parser_parse (bounds msf_parser_span) */
  int32_t root;                      /* the start rule's node, or -1 if absent or pruned */
  bool ok;                           /* every token up to eof was read */
  uint32_t error_token, error_offset; /* farthest failure or execution stop, as token and byte
                                        offset within it; ntokens: past the last token */
  int32_t expected[MSF_PARSER_MAX_EXPECTED]; /* the tests that failed there (MsfParserTables.tests), -1 unused */
  uint32_t *hints;                   /* `hint`: byte positions to lex again (ascending, unique) */
  size_t nhints, hints_cap;
  MsfParserDiag *diags;                     /* `report`: in the order the parse made them */
  size_t ndiags, diags_cap;
  bool out_of_memory; /* the result is incomplete (msf_parser_run: or a relex it could not do; ok may
                        still be true, the tree that of the last lex) */
  bool too_deep; /* rule, fold or expression nesting limit hit */
  bool expression_too_deep; /* the expression nesting limit hit */
  bool out_of_steps; /* step budget (MsfParserOptions.max_steps) ran out: given up, no report */
  bool diagnostic_incomplete; /* the diagnostic rerun reached a resource limit after a normal rejection */
  bool relex_limit; /* msf_parser_run stopped at MSF_PARSER_MAX_RELEXES with new hints still pending */
  uint8_t relexes; /* number of relexes requested by the combined lexer/parser entry point */
  bool lexer_error; /* msf_parser_run saw a lexer internal error and did not parse */
  bool too_large; /* a token, node or child count exceeded the supported range */
  bool invalid_grammar; /* no single start root, or a fold had no operand or default group */
} MsfParserResult;

/* An operator the tables do not have: a source's own (`infix operator |>: …`). Its level is
   on the scale of the tables' groups: group g is at MSF_PARSER_LEVEL_STEP * g, a level between two
   groups' is between theirs, one below 0 is looser than every group; higher binds tighter. */
#define MSF_PARSER_LEVEL_STEP 4

typedef struct {
  const char *text;
  uint32_t len;
  int32_t level;
  uint8_t assoc; /* MSF_PARSER_LEFT, MSF_PARSER_RIGHT, MSF_PARSER_NONE; other values act as LEFT */
  uint32_t precedence_group; /* used with compare_precedence; UINT32_MAX means unknown */
} MsfParserExtraOperator;

typedef enum {
  MSF_PARSER_LOOSER, MSF_PARSER_SAME_GROUP, MSF_PARSER_TIGHTER, MSF_PARSER_UNRELATED
} MsfParserPrecedence;

typedef struct {
  uint32_t flags;                   /* flags set at the start: bit i is MsfParserTables.flags[i] */
  const MsfParserExtraOperator *operators; /* operators to fold besides the tables' */
  size_t noperators;
  /* Optional partial order for known groups. Table groups use their table index; extra group
     IDs are supplied in operators[]. When omitted, the parser compares numeric levels. */
  MsfParserPrecedence (*compare_precedence)(const void *context, uint32_t left, uint32_t right);
  const void *precedence_context;
  int max_depth; /* how deep rules may nest (and right operands fold) before the parse is
                    given up (MsfParserResult.too_deep); <= 0: MSF_PARSER_DEFAULT_DEPTH. Stack cost
                    per rule level depends on the grammar, compiler, and ABI (~620 B/level on
                    macOS arm64 -O2 for nested Swift blocks). */
  long max_steps; /* PEG match calls per run, including FIRST rejections, before out_of_steps.
                     A diagnostic run or relex starts a fresh budget. Lexing, folding and
                     partner discovery are outside it. <= 0: MSF_PARSER_DEFAULT_STEPS. */
} MsfParserOptions;

/* Default rule nesting limit: chosen to fit a 512 KB secondary thread stack on macOS arm64 -O2
   even for deeply nested statement blocks (~620 B/level). Callers with larger stacks (e.g. 8 MB)
   may pass a higher MsfParserOptions.max_depth. */
#define MSF_PARSER_DEFAULT_DEPTH 500

/* Maximum number of simultaneously active PEG expressions with the default rule limit.
   A larger caller-supplied rule limit also raises the expression limit. */
#define MSF_PARSER_DEFAULT_EXPRESSION_DEPTH 1536

/* Default step budget per run: guards against runaway backtracking. */
#define MSF_PARSER_DEFAULT_STEPS 400000000L

/* Parses tokens[0 .. ntokens) (msf_lexer_significant's stream). Supply an EOF token when the
   grammar consumes one. With ntokens == 0 the start rule runs at the end of the empty stream.
   src is the source the tokens point into. options may be NULL. */
MSF_API void msf_parser_parse(const MsfParserTables *syntax, const MsfLexerTables *lexer, const uint8_t *src,
              const MsfLexerToken *tokens, size_t ntokens, const MsfParserOptions *options, MsfParserResult *out);
MSF_API void msf_parser_free(MsfParserResult *result);

/* A field's number by its name in the .syntax (`name:x`); 0 when there is no such field. */
MSF_API uint16_t msf_parser_field_named(const MsfParserTables *syntax, const char *name);

/* The node's first child in a field, or -1. The fields of a table set are its generated header's
   PREFIXF_* (swift_syntax.gen.h: SWIFTF_value), or msf_parser_field_named's. */
MSF_API int32_t msf_parser_field(const MsfParserResult *result, uint32_t node, uint16_t field);

/* Each node's parent into parents[0 .. nnodes) (the caller's array); UINT32_MAX for the root and
   for a node no other holds. */
MSF_API void msf_parser_parents(const MsfParserResult *result, uint32_t *parents);

/* The tree without the nodes dropped[id] marks, and every node under them. The others keep their
   order and are numbered again: new_ids[id] (the caller's array, nnodes long) is a node's new
   number, UINT32_MAX for one removed. Remap any saved node IDs before reuse. The tokens and
   ok stay as they are. If pruning removes the root, root becomes -1. */
MSF_API void msf_parser_prune(MsfParserResult *result, const bool *dropped, uint32_t *new_ids);

/* Where a node is: its tokens and its bytes in the source. */
typedef struct {
  uint32_t first_token, end_token; /* [first, end) of the tokens the parse read */
  uint32_t start, end;             /* its bytes: [start, end); a token split between two nodes
                                      (`>>` closing two generic lists) counts whole, but a leaf's
                                      own `length` */
  uint32_t line, column;           /* where it starts (1-based) */
} MsfParserSpan;

/* The node's span; tokens: the stream it was parsed from (MsfFile.lexed->toks). An empty node
   spans zero bytes, at the next token's start or the current byte offset inside a split token.
   For a split token the column is relative to the token's start. */
MSF_API MsfParserSpan msf_parser_span(const MsfParserResult *result, const MsfLexerToken *tokens,
                                      uint32_t node);

/* msf_parser_run lexes a source again at most this often: a parse that keeps hinting at new places
   stops there. */
#define MSF_PARSER_MAX_RELEXES 8

/* Lexes and parses a source, marking new hints on up to MSF_PARSER_MAX_RELEXES relexes.
   Returns the last parse's ok. Check relex_limit and out_of_memory for completion.
   If allocating merged hints fails, both previous results remain paired. Once those hints
   are ready, the previous results are freed before the next lex. A lexer stop then leaves
   its raw token prefix and an empty parser result. A parser stop leaves the newest significant
   token stream and its stopped parser result. The caller owns both results on every return. */
MSF_API bool msf_parser_run(const MsfParserTables *syntax, const MsfLexerTables *lexer, const uint8_t *src, uint32_t len,
            const MsfParserOptions *options, MsfLexerResult *lexed, MsfParserResult *parsed);

/* Like msf_parser_run, starting with an unhinted significant token stream supplied by the caller.
   Relex can free and replace this stream. The caller frees only the final result. */
MSF_API bool msf_parser_run_lexed(const MsfParserTables *syntax, const MsfLexerTables *lexer, const uint8_t *src,
                  uint32_t len, const MsfParserOptions *options, MsfLexerResult *lexed, MsfParserResult *parsed);

/* ── What a diagnostic says (messages.c) ── */

typedef struct {
  uint32_t pos, length;  /* byte range; insertion points have length 0 */
  uint32_t line, column; /* 1-based */
} MsfParserLocation;

/* The diagnostic's byte range and line/column together. EOF and the position after EOF are
   valid. An invalid token index or empty stream returns {0, 0, 1, 1}. Without a line table,
   computing a token's end assumes the token fits on one line. */
MSF_API MsfParserLocation msf_parser_diag_location(const MsfParserTables *syntax,
    const MsfLexerResult *lexed, const MsfParserDiag *diag);
MSF_API MsfParserLocation msf_parser_failure_location(const MsfLexerResult *lexed,
    const MsfParserResult *parsed);

/* Where a diagnostic of the parse (`report`) is written: its token's line and column, or just
   after the token before (its place `after`; `expected` at a line's start). */
MSF_API void msf_parser_diag_place(const MsfParserTables *syntax, const MsfLexerResult *lexed,
                                   const MsfParserDiag *diag, uint32_t *line, uint32_t *column);
/* Its message, {token} the token's text and {next} the next one's. Invalid UTF-8 and control
   bytes in source substitutions are shown as hex escapes, with tab and line breaks preserved.
   As with snprintf, returns the required byte count, and a short buffer can cut a UTF-8 scalar. */
MSF_API size_t msf_parser_diag_message(const MsfParserTables *syntax, const uint8_t *src,
                                       const MsfLexerResult *lexed, const MsfParserDiag *diag,
                                       char *out, size_t room);
/* Why a parse failed or could not complete relex, written as snprintf does. max_depth is the
   parse's rule depth limit (<= 0: MSF_PARSER_DEFAULT_DEPTH). */
MSF_API size_t msf_parser_failure_message(const MsfParserTables *syntax, const MsfLexerTables *lexer,
                                          const uint8_t *src, const MsfLexerResult *lexed,
                                          const MsfParserResult *parsed, int max_depth, char *out,
                                          size_t room);
/* Where it stopped: the line and column of the token it could not take. */
MSF_API void msf_parser_failure_place(const MsfLexerResult *lexed, const MsfParserResult *parsed,
                                      uint32_t *line, uint32_t *column);

#endif
