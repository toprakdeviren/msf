/*
 * spec.h
 *
 * A lexical specification (a .lx file), parsed and compiled. Nothing here knows a language:
 * Swift is only the data of a .lx file.
 *
 * A Spec goes through three steps:
 *
 *   1. spec_parse    (parse.c)    the text read into the declarations below, names unresolved
 *   2. spec_compile  (compile.c)  names resolved, modes flattened, guards typed, the DFAs and
 *                                 the plain runs' stop sets made; the fields marked "compiled"
 *   3. lxc_lower     (lower.c)    the Spec written as tables (src/internal/msf/lexer_tables.h)
 *
 * The parts, in the order of the .lx format:
 *
 *   classes and named patterns   ClassDef, PatternDef
 *   the output's vocabulary      TokenKind, Table, Keyword, DiagDef
 *   guards                       Guard, TokenMatch, PredicateDef, DecisionTable, RuleGuard
 *   rules and their actions      Position, TokenSpec, Action, Rule
 *   modes                        ModeItem, Mode, DfaGroup
 *   lines and margins            LeadRule, MarginRow, MarginDef
 *   the whole                    Spec
 *
 * A field that the tables also have keeps the tables' name (kind, form, flags, aux_kind,
 * aux_table, aux, ref, off, a, b, base, plain, holds, group), so the two read side by side in
 * lower.c.
 */

#ifndef LX_SPEC_H
#define LX_SPEC_H

#include "automaton.h"
#include "pattern.h"


/* How far a named definition (a class, a pattern, a predicate) is resolved: a name met again
   while RESOLVING is a cycle. */
typedef enum {
    DEF_UNRESOLVED,
    DEF_RESOLVING,
    DEF_RESOLVED,
} DefState;


/* ============================================================
 * CLASSES AND NAMED PATTERNS
 * ============================================================ */

/* `class NAME = …` */
typedef struct {
    char *name;
    ClassExpr expr;
    CpSet set;          /* compiled: the code points */
    DefState state;
    Pattern *node;      /* compiled: a P_CLASS pattern over `set`, made when a pattern names it */
} ClassDef;


/* `pattern NAME = …` */
typedef struct {
    char *name;
    Pattern *pattern;
    DefState state;
} PatternDef;


/* ============================================================
 * THE OUTPUT'S VOCABULARY
 * ============================================================ */

/* `token NAME forms … flags … value NAME` */
typedef struct {
    char *name;
    VEC(char *) forms;  /* exclusive; form 0 is the default */
    VEC(char *) flags;  /* bits */
    int table;          /* the table of the same name, or -1: `.x` may name its entry */
    char *value_name;   /* `value NAME`: the kind carries a number (`hashes`); NULL none */
} TokenKind;


/* One entry of a table (`keywords`, `operators`, `punct`): its key and its spelling. */
typedef struct {
    char *key, *spelling;
} TableEntry;


typedef struct {
    char *name;
    VEC(TableEntry) entries;
} Table;


typedef struct {
    char *spelling;
    int id;             /* index into Spec.keyword_ids */
} Keyword;


/* `diag NAME error|warning "message"` */
typedef struct {
    char *name, *message;
    bool warning;
    uint32_t arg_at; /* offset of {arg} plus one, or zero when absent */
} DiagDef;


/* ============================================================
 * GUARDS
 * ============================================================ */

/* One token description of `prev is`: a kind, and optionally a form, flags, a table entry. */
typedef struct {
    bool nothing;       /* `prev is nothing`: no significant token yet */
    int kind;
    int form;           /* -1: any */
    uint32_t flags;
    int aux_table;      /* -1: any entry */
    int aux;
} TokenMatch;


/* GKind, NK_*, PosBase, ARG_*, AUX_*, AKind: src/internal/msf/lexer_tables.h (shared with the
   engine). */

/* A guard's type, found when it is compiled: a truth or a number. */
enum { TY_BOOL, TY_INT };


/* A guard expression (`when`, `unless`, `if`, a predicate, a table row, a number). */
typedef struct Guard Guard;

struct Guard {
    GKind kind;
    int line;
    bool compiled;
    int type;           /* compiled: TY_BOOL or TY_INT */

    /* G_AFTER whose pattern counts a capture or a parameter: run by the matcher. */
    bool dynamic;

    Pattern *pattern;   /* G_BEFORE, G_AFTER, G_CAP_IS */
    uint32_t value;     /* G_INT */

    /* G_NAME (NK_*), G_LEN, G_HEX, G_CAP_IS: what the name names, once resolved. */
    int name_kind, ref;

    /*
     * Compiled G_BEFORE / G_AFTER: the alternatives split by their anchor.
     *   at_edge   G_AFTER: an `eof` alternative; G_BEFORE: a bare `bof`
     *   free      G_AFTER: forward from the end; G_BEFORE: reversed, from the start back
     *   anchored  G_BEFORE: the `bof R` alternatives, reversed, must reach position 0
     */
    bool at_edge;
    bool has_free, has_anchored;
    Dfa free;
    Dfa anchored;

    VEC(TokenMatch) prev;   /* G_PREV */
    char *name;             /* G_NAME, G_LEN, G_HEX, G_CAP_IS */
    Guard *a, *b;           /* G_NOT, G_IS_SCALAR: a; the binary kinds: a, b */
};


/* `predicate NAME = G` */
typedef struct {
    char *name;
    Guard *guard;
    int line;
    DefState state;
} PredicateDef;


/* A row of a decision table, `guard -> value`. */
typedef struct {
    Guard *guard;       /* NULL: `else` */
    char *value;
} TableRow;


/* `table NAME`: its rows; the first that holds gives the value. */
typedef struct {
    char *name;
    VEC(TableRow) rows;
    int line;
} DecisionTable;


/* A rule's `when G` or `unless G`. */
typedef struct {
    Guard *guard;
    bool negate;        /* `unless` */
} RuleGuard;


/* ============================================================
 * RULES AND THEIR ACTIONS
 * ============================================================ */

/* A position an action names: `start`, `end`, `open`, a capture, a mark, `first(P)`, with an
   offset. */
typedef struct {
    PosBase base;
    int off;
    char *name;         /* POS_CAP, POS_MARK: resolved into ref */
    int ref;
    Pattern *pattern;   /* POS_FIRST: first(P), the first position in the match where P matches */
    Dfa dfa;
} Position;


/* What an `emit` (or a region) makes: a kind, its form and flags, a table entry. */
typedef struct {
    int kind, form;
    uint32_t flags;
    int aux_kind;       /* AUX_* */
    int aux_table;      /* a table index, or MSF_LEXER_TABLE_KEYWORDS */
    int aux;            /* AUX_FIXED: the entry */
} TokenSpec;


/* One action of a rule; the fields its kind reads. */
typedef struct {
    AKind kind;

    TokenSpec token;            /* A_EMIT; A_PUSH … region; A_END_REGION … as */
    bool merge, empty;          /* A_EMIT */
    Guard *value;               /* A_EMIT NAME=n: the kind's value (TokenKind.value_name) */
    char *form_table_name;      /* A_EMIT … form=TABLE */
    int form_table;             /* -1 none */
    int *row_form;              /* the table's rows as forms of the emitted kind */

    char *mode_name;            /* A_PUSH */
    int mode;
    VEC(Guard *) args;          /* A_PUSH: the mode's parameters, numbers */
    bool region, has_open;
    uint32_t unterminated_flag; /* A_PUSH region: bit of kind's `unterminated` flag (0 none) */
    Position open;

    bool has_as, unterminated;  /* A_END_REGION */

    int diag;                   /* A_DIAG */
    Position at;
    int arg_kind;               /* A_DIAG: ARG_*; ARG_SCALAR: the scalar at arg_pos */
    Position arg_pos;

    char *mark_name;            /* A_MARK */
    int mark;

    char *margin_name;          /* A_CHECK */
    int margin;

    Guard *cond;                /* `if G` after any action; NULL: always */
} Action;


/* One rule: `pattern [eager|fallback] [when …|unless …] [cut_at P] -> actions`.
   `each keyword` rules share their actions' guards and positions in the same context (no
   captures); an `eof` alternative (`P | eof`) shares its source rule's guards and actions
   through `split_from` and is not compiled again. */
typedef struct Rule Rule;

struct Rule {
    Pattern *pattern;
    bool is_eof, eager, fallback, rescan;
    VEC(RuleGuard) guards;      /* `when` / `unless`: all must hold */

    /* `cut_at P`: the match may not cross a position where P starts. */
    Pattern *cut;
    Dfa cut_dfa;

    VEC(Action) actions;
    VEC(char *) captures;       /* the pattern's captures, by slot */
    VEC(char *) param_refs;     /* the mode parameters it uses: every mode it is in has them */
    bool needs_match;           /* captures or counted repeats: the matcher checks a candidate */
    uint8_t capture_base;
    uint32_t capture_begin, capture_end;
    int line;

    /* The eof rule of `P | eof` (parse.c): the rule it was split from, whose guards and
       actions it shares, compiled there. */
    Rule *split_from;
};


/* ============================================================
 * MODES
 * ============================================================ */

/* An item of a mode: a rule, or `include RULES(args)`. */
typedef struct {
    bool is_include;
    Rule *rule;
    char *include;
    VEC(char *) include_args;   /* the including mode's parameters, passed by name */
    int line;
} ModeItem;


/* `mode NAME(params)` or `rules NAME(params)` (a fragment, only included). */
typedef struct {
    char *name;
    bool fragment;
    VEC(ModeItem) items;
    int line;
    VEC(char *) params;         /* mode parameters (numbers), by position */
    bool holds;                 /* `hold diagnostics`: the frame below keeps what is
                                   reported here */

    /* Compiled. */
    VEC(Rule *) rules;          /* the includes flattened, in the order written */
    VEC(Rule *) eof_rules;
    int group;                  /* the DFA it shares: Spec.groups */
    bool has_eager;
    int plain;                  /* the rule of the plain run, or -1 */

    /* [0] any input, [1] well-formed UTF-8: the ASCII bits, and all of 0x80..0xFF when every
       non-ASCII byte stops. */
    ByteSet stop_bytes[2];
} Mode;


/* Modes with nearly the same rules share one DFA over the union of their rules, in an order
   that keeps each member's written order: rule i accepts as i. */
typedef struct {
    VEC(Rule *) rules;
    Dfa dfa;
} DfaGroup;


/* ============================================================
 * LINES AND MARGINS
 * ============================================================ */

/* `leading_newline KIND [containing P]`: the token after trivia of KIND starts a line. */
typedef struct {
    int kind;
    Pattern *containing;
    Dfa dfa;
} LeadRule;


/* `differ P diag D lines D2`: what a checked line that differs at P is reported as. */
typedef struct {
    Pattern *pattern;
    Dfa dfa;
    int diag, diag_lines;
} MarginRow;


/* `margin NAME = P`: what `check NAME` holds the lines of a frame's text to. */
typedef struct {
    char *name;
    Pattern *pattern;   /* what the closer's line holds before it */
    Dfa dfa;
    Dfa rev_dfa;        /* reversed pattern: scans backwards from closer on mismatch */
    Pattern *after;     /* `after P`: a checked line begins after P; NULL: after any line break */
    Dfa after_dfa;
    int closer;         /* `closer diag D` */
    VEC(MarginRow) rows;
    int line;
} MarginDef;


/* ============================================================
 * THE WHOLE
 * ============================================================ */

typedef struct Spec {
    const char *file;

    VEC(ClassDef) classes;
    VEC(PatternDef) patterns;

    VEC(TokenKind) kinds;
    VEC(Table) tables;
    VEC(Keyword) keywords;
    VEC(char *) keyword_ids;
    VEC(bool) keyword_contextual;
    VEC(DiagDef) diags;

    VEC(Mode) modes;
    VEC(DfaGroup) groups;

    VEC(int) trivia;
    bool *is_trivia;            /* compiled: by kind */
    VEC(LeadRule) leading;

    VEC(PredicateDef) predicates;
    VEC(DecisionTable) decision_tables;
    VEC(char *) marks;          /* every name a `mark` action uses, by slot */
    VEC(MarginDef) margins;

    Pattern *lines;             /* what a line break is */
    Dfa lines_dfa;
    ByteSet lines_first;        /* the bytes a line break can start with */

    Pattern *any_node;          /* `any`: a P_CLASS of every scalar, shared */
} Spec;


/* The .lx text into spec (names unresolved); exits on an error in it. Once, on a zeroed
   Spec. */
void spec_parse(Spec *spec, const char *file, const char *text);

/* Names resolved, modes flattened, guards typed, automata made; exits on an error. Once, after
   spec_parse: it appends (a mode's rules, the marks), so a second call doubles them. lxc_lower
   reads the compiled fields; only lxc_load calls the three. */
void spec_compile(Spec *spec);

/* The index of the declaration of the name; -1: none. A name is declared once in its namespace
   (spec_parse fails on a second), so there is never more than one to choose from. A class and
   a pattern are one namespace: a name is at most one of them. */
int spec_find_class(const Spec *spec, const char *name);
int spec_find_pattern(const Spec *spec, const char *name);
int spec_find_kind(const Spec *spec, const char *name);
int spec_find_mode(const Spec *spec, const char *name);
int spec_find_table(const Spec *spec, const char *name);
int spec_find_diag(const Spec *spec, const char *name);
int spec_find_predicate(const Spec *spec, const char *name);
int spec_find_decision_table(const Spec *spec, const char *name);
int spec_find_margin(const Spec *spec, const char *name);

#endif
