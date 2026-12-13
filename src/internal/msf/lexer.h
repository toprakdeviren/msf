/* lexer.h — the engine: a table set (lexer_tables.h) run over a source. Knows no language. */
#ifndef MSF_LEXER_H
#define MSF_LEXER_H

#include <stddef.h>

#include "lexer_tables.h"
#include "records.h"

typedef MsfToken MsfLexerToken;
_Static_assert(sizeof(MsfLexerToken) == 36, "MsfLexerToken stays 36 bytes");

/* Whether the token has the kind and form asked (-1: any) and at least the flags, and is an
   entry of the table asked: aux_table -1 is any (no test), else a lexer table or
   MSF_LEXER_TABLE_KEYWORDS, with aux the entry (-1: any). A parser test (MsfParserTest) and a `prev is`
   (MsfLexerTokMatch) ask this. */
static inline bool msf_lexer_token_is(const MsfLexerToken *token, int16_t kind, int16_t form, uint32_t flags,
                               int16_t aux_table, int32_t aux) {
  if (kind >= 0 && token->kind != kind)
    return false;
  if (form >= 0 && token->form != form)
    return false;
  if ((token->flags & flags) != flags)
    return false;
  return aux_table == -1 || (token->aux_table == aux_table && (aux < 0 || token->aux == aux));
}

typedef struct {
  uint32_t pos;
  int32_t diag;     /* index into MsfLexerTables.diags; -1: the engine's own (no rule matched): held
                       like any other, never dropped (`drop held`) */
  uint32_t arg;     /* ARG_SCALAR: a scalar; ARG_COUNT: a count */
  uint8_t arg_kind; /* ARG_* */
} MsfLexerDiag;

/* The largest source length msf_lexer_run accepts: marks store position + 1 (0 is unset) and
   line numbers start at 1, both in uint32_t. A longer input stops immediately with
   MSF_LEXER_STOPPED_TOO_LARGE. */
#define MSF_LEXER_MAX_SOURCE 0xFFFFFFFEu

/* Why the engine stopped before the end of the source (MsfLexerResult.internal_error). */
typedef enum {
  MSF_LEXER_NOT_STOPPED = 0,
  MSF_LEXER_STOPPED_NO_PROGRESS,     /* a rule neither moved the cursor nor closed a mode */
  MSF_LEXER_STOPPED_MODE_NOT_CLOSED, /* at the end of the input, a pushed mode did not close */
  MSF_LEXER_STOPPED_UNDECIDED,       /* the matcher ran out of steps: whether a pattern (a
                                        rule's, or an `after is` it answers) matches is not
                                        known */
  MSF_LEXER_STOPPED_TOO_LARGE,       /* length exceeded MSF_LEXER_MAX_SOURCE */
  MSF_LEXER_STOPPED_INVALID_VALUE,   /* an action or guard could not use its value */
  MSF_LEXER_STOPPED_NO_REGION        /* an action tried to close a region that was not open */
} MsfLexerStop;

typedef struct {
  MsfLexerToken *toks;
  size_t ntoks, toks_cap;
  MsfLexerDiag *diags;
  size_t ndiags, diags_cap;
  bool valid_utf8;        /* the whole source is well-formed UTF-8 (Decoder) */
  bool significant;       /* msf_lexer_significant has already run on this result */
  uint8_t internal_error; /* an MsfLexerStop: nonzero when the engine stopped early; the tokens
                             and diagnostics are those made before it stopped */
  bool out_of_memory;     /* the result is incomplete */
  uint64_t fast_bytes; /* bytes the plain runs skipped with decoder_scan_until */
  uint32_t hints_unmet; /* msf_lexer_run_hinted: marks a token was cut at where then no token starts
                           (swallowed by a region; lexer.c, count_unmet) */
  uint32_t *line_starts; /* where lines 2, 3, ... begin, ascending: the end of each line break
                            (`lines`) the run counted, past where an early stop left the cursor
                            too; msf_lexer_locate searches them */
  size_t nline_starts, line_starts_cap;
} MsfLexerResult;

/* Every token, trivia included. `len` must be at most MSF_LEXER_MAX_SOURCE (a larger length
   stops immediately with MSF_LEXER_STOPPED_TOO_LARGE). */
MSF_API void msf_lexer_run(const MsfLexerTables *t, const uint8_t *src, uint32_t len, MsfLexerResult *out);
/* The same, with positions the caller marks (ascending; a repeat counts once, an unordered
   list may lose marks but ends): a `hinted` guard holds at each. A token that would cross marks is cut at the first of them when a rule that asks for
   the mark wins there, unless the token is itself a mark's (`hinted`); a later
   mark inside it cuts nothing. The parser marks where a rule of its asks for another reading
   (a regex where an expression starts: msf_parser_run). */
MSF_API void msf_lexer_run_hinted(const MsfLexerTables *t, const uint8_t *src, uint32_t len, const uint32_t *hints,
                   size_t hint_count, MsfLexerResult *out);
/* Keeps the significant tokens in place: trivia is dropped, remaining tokens are renumbered
   from 0 (pointers and indices taken before are invalidated), and `nl` is set
   (MsfLexerTables.trivia, .leading_dfas). Idempotent: calling it again on the same result does
   nothing (`result->significant`). */
MSF_API void msf_lexer_significant(const MsfLexerTables *t, const uint8_t *src, MsfLexerResult *r);
/* Like msf_lexer_run followed by msf_lexer_significant, but drops trivia tokens on the fly
   without storing them in out->toks. Equivalent to msf_lexer_run + msf_lexer_significant. */
MSF_API void msf_lexer_run_significant(const MsfLexerTables *t, const uint8_t *src, uint32_t len, MsfLexerResult *out);
/* Like msf_lexer_run_hinted followed by msf_lexer_significant, dropping trivia on the fly. */
MSF_API void msf_lexer_run_hinted_significant(const MsfLexerTables *t, const uint8_t *src, uint32_t len,
                                              const uint32_t *hints, size_t hint_count, MsfLexerResult *out);
MSF_API void msf_lexer_free(MsfLexerResult *r);

/* Process-wide test switches for checking the fast path: `fast` false skips no plain run;
   `trust_valid` false never uses the well-formed stop sets. Both true by default; the tokens
   must not change. Call at startup before running lexers; each run snapshots both flags
   atomically when it starts. */
MSF_API void msf_lexer_set_options(bool fast, bool trust_valid);

/* ── What a diagnostic says (messages.c) ── */

/* The diagnostic's message, its {arg} filled in (a scalar in UTF-8, or a count; an engine's own,
   diag < 0: "internal: no rule matched"), into out[0 .. room) as snprintf does: the whole
   message's length (more than room - 1: cut). */
MSF_API size_t msf_lexer_diag_message(const MsfLexerTables *tables, const MsfLexerDiag *diag,
                                      char *out, size_t room);
/* The line and column (from 1; a column counts bytes) of a byte position of the source the
   result was lexed from (0 ..= its length): a binary search in the line starts the run kept
   (MsfLexerResult.line_starts), so a diagnostic's place is a token's at the same position. A
   position inside a line break (between the CR and the LF of a CRLF) is on the line before it.
   A result whose memory ran out may lack line starts. msf_lexer_significant keeps them. */
MSF_API void msf_lexer_locate(const MsfLexerResult *result, uint32_t pos, uint32_t *line,
                              uint32_t *column);

#endif
