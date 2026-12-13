/* lexer_tables.h — what a .lx spec compiles to (tools/lxc), and all the engine reads.
 *
 * Plain data: arrays and indices into them. Nothing here points into a compiler's
 * structures, and nothing knows a language: Swift is only the contents of a table set
 * (build/gen/swift.gen.c), the .lx format another one (tools/lxc/boot/lx.gen.c).
 *
 * The kinds below are shared with the compiler, which writes them; their meaning is
 * defined in spec/formats/lx.lx. */
#ifndef MSF_LEXER_TABLES_H
#define MSF_LEXER_TABLES_H

#include "api.h"
#include <stdbool.h>
#include <stddef.h> /* NULL in generated tables */
#include <stdint.h>

/* ── Kinds ────────────────────────────────────────────────────────────── */

typedef enum {
  P_LIT, P_CLASS, P_BYTES, P_SEQ, P_ALT, P_STAR, P_PLUS, P_OPT, P_REP,
  P_EOF = 10, P_BOF,
  P_CAPTURE = 13,  /* name:kid — the span kid matched */
  P_PARAMREP, /* kid{h}: as many as a mode parameter (count_kind 0) or a capture's length (1) */
  P_WITHOUT,  /* kids[0] without kids[1] */
} PKind;

typedef enum {
  G_BEFORE, G_AFTER, G_PREV, G_NOT, G_AND, G_OR,
  G_EQ, G_NE, G_LT, G_LE, G_GT, G_GE,
  G_NAME,      /* a predicate, a mode parameter, a mark (name_kind) */
  G_INT, G_LEN, G_HEX, G_IS_SCALAR, G_CAP_IS,
  G_HINTED,    /* the caller marked the match's start (msf_lexer_run_hinted) */
  G_PRED, G_MARK, G_PARAM,
  G_EQ_NUMBER, G_NE_NUMBER,
} GKind;

enum { NK_PRED, NK_PARAM, NK_MARK, NK_CAP };
typedef enum { POS_START, POS_END, POS_OPEN, POS_CAP, POS_MARK, POS_FIRST } PosBase;
enum { ARG_NONE, ARG_SCALAR, ARG_COUNT };
enum { AUX_NONE, AUX_FIXED, AUX_LOOKUP };
typedef enum {
  A_EMIT, A_PUSH, A_POP, A_RESCAN, A_END_REGION, A_CONTINUE, A_DIAG, A_MARK, A_DROP_HELD,
  A_CHECK
} AKind;

#define MSF_LEXER_TABLE_KEYWORDS (-2) /* aux_table: the spec's keywords */
#define MSF_LEXER_NO_RULE 0xFFFFFFFFu  /* mode_rules: a shared DFA's rule the mode does not have */
#define MSF_LEXER_MAX_PARAMS 4
#define MSF_LEXER_MAX_MARKS 8
#define MSF_LEXER_MAX_CAPS 16

/* ── Automata ─────────────────────────────────────────────────────────── */

/* A byte DFA over byte classes. State 0 is dead; acc[acc_off[s] .. acc_off[s+1]) are the
   rules state s accepts (a mode's own rule numbers, ascending). States whose transitions
   are the same share a row: state s's next states are next[rows[s] .. rows[s] + ncls). */
typedef struct {
  const uint8_t *cls;      /* 256: byte → class */
  const uint16_t *next;    /* nrows × ncls */
  const uint32_t *rows;    /* nstates: where a state's row starts in next */
  uint32_t nrows;
  const uint32_t *acc_off; /* nstates + 1 */
  const uint16_t *acc;
  uint32_t nstates, ncls, start;
} MsfLexerDfa;

/* The state after a byte; 0 is dead. */
static inline uint32_t msf_lexer_dfa_step(const MsfLexerDfa *dfa, uint32_t state, uint8_t byte) {
  return dfa->next[dfa->rows[state] + dfa->cls[byte]];
}

/* ── Patterns (the matcher's: captures and counted repeats) ───────────── */

typedef struct {
  uint8_t kind;       /* PKind */
  uint8_t count_kind; /* PARAMREP */
  uint8_t blo, bhi;   /* BYTES */
  int16_t unit_width; /* 0: not a unit, -1: variable UTF-8 width */
  int32_t slot;       /* CAPTURE: its slot; PARAMREP: parameter or capture; WITHOUT: exclusion DFA */
  int32_t min, max;   /* REP; max < 0: no bound */
  uint32_t kids, nkids;     /* into pat_kids */
  uint32_t bytes, nbytes;   /* LIT: into pat_bytes */
  uint32_t ranges, nranges; /* CLASS: into pat_ranges, pairs (lo, hi) */
} MsfLexerPat;

/* ── Guards and expressions ───────────────────────────────────────────── */

typedef struct {
  uint8_t nothing;
  int16_t kind, form; /* form -1: any */
  uint32_t flags;
  int16_t aux_table;  /* -1: any */
  int32_t aux;
} MsfLexerTokMatch;

typedef struct {
  uint8_t kind;      /* GKind */
  uint8_t name_kind; /* G_NAME: NK_* */
  uint8_t at_edge, has_free, has_anchored, dynamic;
  int32_t ref;       /* a predicate, mark, capture slot or parameter id */
  uint32_t val;      /* INT */
  int32_t a, b;      /* operands: expression indices, -1 */
  int32_t free_dfa, anchored_dfa; /* BEFORE/AFTER, CAP_IS (free_dfa): -1 none */
  int32_t pat;       /* a dynamic AFTER's pattern: -1 none */
  uint32_t prev, nprev; /* PREV: into tokmatches */
} MsfLexerExpr;

/* ── Rules and actions ────────────────────────────────────────────────── */

typedef struct {
  uint8_t base; /* PosBase */
  int32_t off;
  int32_t ref;  /* CAP, MARK */
  int32_t dfa;  /* FIRST */
} MsfLexerPos;

typedef struct {
  uint8_t kind; /* AKind */
  uint8_t merge, empty, region, has_open, has_as, unterminated, arg_kind;
  int16_t tok_kind, tok_form;
  uint32_t tok_flags;
  uint32_t unterminated_flag; /* PUSH region: bit of the region kind's `unterminated` flag (0 none) */
  int8_t aux_kind;
  int16_t aux_table;
  int32_t aux;
  int32_t value, cond;   /* expressions, -1 */
  int16_t mode, diag, mark, form_table;
  int16_t margin;        /* CHECK */
  uint32_t args, nargs;  /* PUSH: into ints, expressions */
  uint32_t row_forms;    /* EMIT form=TABLE: into ints, one form per row */
  MsfLexerPos open, at, arg_pos;
} MsfLexerAct;

typedef struct {
  int32_t expr;
  uint8_t negate;
} MsfLexerGuardRef;

typedef enum {
  MSF_LEXER_CAPTURE_TRIM,        /* first offset from start, second from end */
  MSF_LEXER_CAPTURE_FROM_START,  /* both offsets added to start */
  MSF_LEXER_CAPTURE_FROM_END,    /* both offsets subtracted from end */
} MsfLexerCaptureBase;

/* An `is_eof` rule has no pattern and no captures: lxc guarantees its guards and actions read
   none. If `needs_match` is false and `ncaps` is 1, offsets describe capture slot 0. */
typedef struct {
  uint8_t is_eof, eager, fallback, rescan, needs_match, ncaps, asks_hint, capture_base;
  int32_t pat;      /* needs_match: the rule's pattern for the matcher; -1 */
  int32_t cut_dfa;  /* -1 */
  uint32_t guards, nguards; /* into guards */
  uint32_t acts, nacts;     /* into acts */
  int32_t line;
  uint32_t capture_begin, capture_end;
} MsfLexerRule;

typedef struct {
  const char *name;
  uint8_t fragment, holds, longest_only; /* no rule may prefer a shorter accepting span */
  int32_t dfa;               /* -1: a fragment */
  int32_t eager_states;      /* into ints: a bitmap of the DFA's states where one of the
                                mode's eager rules accepts; -1: it has none */
  int32_t accepting_states;  /* into ints: a bitmap of the DFA's states where at least one
                                rule of this mode accepts; -1: a fragment */
  int32_t live_states;       /* into ints: a bitmap of the DFA's states from which a state
                                in accepting_states is reachable (bit 0 is never set); -1:
                                a fragment */
  uint32_t rules, nrules;    /* into mode_rules: the DFA's rule i is rules[i] (MSF_LEXER_NO_RULE:
                                not this mode's; modes with nearly the same rules share a DFA) */
  uint32_t eofs, neof;       /* into mode_rules */
  int32_t plain;             /* the plain run's global rule index, -1 if absent */
  uint64_t stop_ascii[2][2]; /* [0] any input, [1] well-formed UTF-8: decoder_byteset masks */
  uint8_t stop_high[2];
  uint32_t params, nparams;  /* into ints: parameter ids */
} MsfLexerMode;

/* ── Vocabulary ───────────────────────────────────────────────────────── */

typedef struct {
  const char *name;
  const char *const *forms;
  const char *const *flags;
  uint16_t nforms, nflags;
  const char *value_name; /* NULL: no value */
} MsfLexerKind;

typedef struct {
  const char *key, *spelling;
  uint32_t len;
} MsfLexerEntry;

typedef struct {
  const char *name;
  uint32_t entries, n; /* into entries */
} MsfLexerTable;

typedef struct {
  const char *name, *msg;
  uint8_t warning;
  uint32_t arg_at; /* offset of {arg} plus one, or zero when absent */
} MsfLexerDiagDef;

typedef struct {
  uint32_t rows, nrows; /* into ints: expressions, -1 for `else` */
} MsfLexerDecision;

/* `margin NAME = P`: checked by `check NAME`. */
typedef struct {
  int32_t dfa;         /* P: the closer's line up to it must be one match */
  int32_t rev_dfa;     /* reversed P: scans backwards from closer to locate the diagnostic */
  int32_t after_dfa;   /* a checked line begins after a match of it; -1: after a line break */
  int16_t closer;      /* the diagnostic when it is not */
  uint32_t rows, nrows; /* into margin_rows: the first row whose pattern starts at the
                           differing byte gives the diagnostic */
} MsfLexerMargin;

typedef struct {
  int32_t dfa;
  int16_t diag, diag_lines; /* one line; a group of lines, the count as its argument */
} MsfLexerMarginRow;

/* ── All of it ────────────────────────────────────────────────────────── */

typedef struct MsfLexerTables {
  const char *name; /* the generator's label, read by nothing: in memory the spec's path, in the
                       generated tables the NAME lxc was given */
  const MsfLexerKind *kinds;
  uint32_t nkinds;
  const uint8_t *trivia; /* by kind */
  const int32_t *leading_dfas; /* by kind: -2 never, -1 any token of this kind */
  const char *const *keywords; /* keyword id → name */
  uint32_t nkeywords;
  const MsfLexerTable *tables;
  uint32_t ntables;
  const MsfLexerEntry *entries;
  const MsfLexerDiagDef *diags;
  uint32_t ndiags;
  const MsfLexerDfa *dfas;
  uint32_t ndfas;
  const MsfLexerPat *pats;
  const uint32_t *pat_kids;
  const uint8_t *pat_bytes;
  const uint32_t *pat_ranges;
  const MsfLexerExpr *exprs;
  const MsfLexerTokMatch *tokmatches;
  const int32_t *preds; /* predicate → expression */
  uint32_t npreds;
  const MsfLexerDecision *decisions;
  const MsfLexerGuardRef *guards;
  const MsfLexerAct *acts;
  const MsfLexerRule *rules;
  const uint32_t *mode_rules;
  const MsfLexerMode *modes;
  uint32_t nmodes, start_mode;
  const int32_t *ints;
  int32_t lines_dfa;
  uint64_t lines_first[2];
  uint8_t lines_first_high;
  const char *const *params; /* parameter id → name */
  uint32_t nparams;
  const char *const *marks;  /* mark slot → name */
  uint32_t nmarks;
  const MsfLexerMargin *margins;
  uint32_t nmargins;
  const MsfLexerMarginRow *margin_rows;
  /* the lengths of the arrays above that the engine does not need (writers and readers of
     the tables do) */
  uint32_t nentries, npats, npat_kids, npat_bytes, npat_ranges, nexprs, ntokmatches,
      ndecisions, nguards, nacts, nrules, nmode_rules, nints, nmargin_rows;
} MsfLexerTables;

#endif
