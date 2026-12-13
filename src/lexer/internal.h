/*
 * internal.h
 *
 * The lexer engine's state, and the functions its files share.
 *
 * Only the files in src/lexer/ include this header. Code that uses the engine includes
 * msf/lexer.h instead.
 *
 * The engine is one loop over the source. Its files are:
 *
 *   lexer.c        msf_lexer_run: the loop, and nothing but the loop
 *   dfa.c          the automata run over the source
 *   cursor.c       the cursor and the line count
 *   fastpath.c     plain runs skipped at once, and the test switches
 *   select.c       which rule wins at a position, and the caller's marks
 *   guard.c        the values and guards a rule asks, and whether a rule applies
 *   match.c        the backtracking matcher
 *   action.c       what a rule does: tokens, diagnostics, the mode stack
 *   margin.c       `check`: the lines of a frame's text against its closing line
 *   significant.c  msf_lexer_significant: a finished result without trivia
 *   messages.c     what a diagnostic says, and where a byte is (the line starts the cursor kept)
 *
 * Each file owns the part of Run its section describes. The other files only read it.
 *
 * The .lx format is defined in spec/formats/lx.lx. Nothing here knows a
 * language.
 */

#ifndef MSF_LEXER_INTERNAL_H
#define MSF_LEXER_INTERNAL_H

#include <encoding.h>
#include <scan.h>
#include <stdlib.h>
#include <string.h>

#include "common.h" /* PUSH, MAKE_ROOM, same_bytes, bit_is_set, positions_* */
#include "msf/lexer.h"


/* ============================================================
 * STATE
 * ============================================================ */

/* The diagnostic the engine reports itself when no rule matches (MsfLexerDiag.diag). */
enum { ENGINE_DIAGNOSTIC = -1 };


/* What an `emit` (or a region) makes: a kind, its form and flags, a table entry. */
typedef struct {
    int16_t kind;
    int16_t form;
    uint32_t flags;
    int8_t aux_kind;
    int16_t aux_table;
    int32_t aux;
} TokenSpec;


/*
 * One mode on the mode stack.
 *
 * The bottom frame is the file's own mode. It is never popped.
 */
typedef struct {
    int mode;

    /* The "opening" position the mode's diagnostics point at. */
    uint32_t open;

    /* Where the match of the rule that pushed this frame began. */
    uint32_t pushed_from;

    /* Where that match ended: the frame's own text starts here. */
    uint32_t text_start;

    /*
     * A region: everything read until this frame pops becomes one token
     * beginning at pushed_from. Its opening action supplies the token specification.
     */
    const MsfLexerAct *region_action;
    uint32_t region_line;
    uint32_t region_column;

    /* The mode's parameters, in the order the mode declares them. */
    int32_t params[MSF_LEXER_MAX_PARAMS];

    /* The marks set in this frame: a position + 1, 0 while unset. */
    uint32_t marks[MSF_LEXER_MAX_MARKS];

    /*
     * Diagnostics kept for this frame while a `hold diagnostics` mode is above it. They are
     * released when the frame pops, or dropped by `drop held`.
     */
    MsfLexerDiag *held;
    size_t held_count;
    size_t held_cap;
} Frame;


/*
 * The cursor and the line count (cursor.c).
 *
 * Lines are what the spec's `lines` pattern matches.
 */
typedef struct {
    uint32_t pos;

    /* The 1-based line of pos. */
    uint32_t line;

    /* Where pos's line begins: the column is pos - line_start + 1. */
    uint32_t line_start;

    /*
     * Where the next line break not yet counted may begin, or the source's length when
     * there is none. It is behind pos only while pos is inside a line break (between the
     * CR and the LF of a CRLF).
     */
    uint32_t next_break;
} Cursor;


/*
 * The captures of the rule matched last (match.c sets them).
 *
 * Capture slot i spans [start[i], end[i]).
 */
typedef struct {
    uint32_t start[MSF_LEXER_MAX_CAPS];
    uint32_t end[MSF_LEXER_MAX_CAPS];
} Captures;


/*
 * The matcher's stacks (match.c): what comes after a pattern, where the match could go
 * another way, the captures it wrote over, and the widths of the units its repeats may give
 * back. Their elements are match.c's own. They are empty between matches, and kept for the
 * next one until the run ends.
 */
typedef struct {
    struct MatcherContinuation *continuations;
    size_t continuation_count;
    size_t continuation_cap;

    struct MatcherChoice *choices;
    size_t choice_count;
    size_t choice_cap;

    struct MatcherUndo *undo;
    size_t undo_count;
    size_t undo_cap;

    uint8_t *widths;
    size_t width_count;
    size_t width_cap;
} MatcherStacks;


/* A length at which the mode's DFA accepts, and the state it accepts in (select.c). */
typedef struct {
    uint32_t length;
    uint32_t state;
} Candidate;


/* ============================================================
 * DFA MEMOIZATION (dfa.c)
 * ============================================================ */

enum {
    DFA_MEMO_EMPTY = 0,
    DFA_MEMO_DEAD = 1,
    DFA_MEMO_ALIVE = 2,
    DFA_MEMO_THRESHOLD = 64
};

typedef struct {
    uint32_t position;
    uint32_t state;
    uint32_t tag;
    uint8_t verdict;
} DfaMemoEntry;

typedef struct {
    DfaMemoEntry *entries;
    size_t count;
    size_t cap;
    bool insert_disabled;
} DfaMemo;


typedef struct {
    /* The input (lexer.c). */
    const MsfLexerTables *tables;
    const uint8_t *source;
    uint32_t source_length;

    /* The cursor (cursor.c). */
    Cursor cursor;
    decoder_byteset_t line_break_first_bytes;
    const MsfLexerDfa *line_break;

    /*
     * The fast path (fastpath.c).
     *
     * stop_sets has the set selected for this run for each plain mode.
     * NULL when the fast path is disabled.
     */
    bool assume_valid_utf8;
    decoder_byteset_t *stop_sets;

    /* The mode stack and the output (action.c). */
    Frame *stack;
    size_t depth;
    size_t stack_cap;
    int open_regions;
    uint32_t same_pos_at;
    uint32_t same_pos_pushes;
    bool same_pos_parameterized;
    MsfLexerResult *result;

    /* The token emitted last, which `merge` may grow; -1 none. */
    long last_token;

    /* On-the-fly trivia dropping (msf_lexer_run_significant). */
    bool drop_trivia;
    bool newline_before;
    bool has_pending_trivia;
    MsfLexerToken pending_trivia;

    /* The last significant token, which `prev is` tests. */
    bool has_previous_token;
    MsfLexerToken previous_token;

    /* The running rule's diagnostics, reported when its actions are done (action.c). */
    MsfLexerDiag *pending;
    size_t pending_count;
    size_t pending_cap;

    /* The diagnostics the frames the running rule popped had held (action.c). */
    MsfLexerDiag *released;
    size_t released_count;
    size_t released_cap;

    /* The matcher (match.c). See MATCHER_MIN_STEPS. */
    Captures captures;
    MatcherStacks matcher;
    int64_t matcher_steps_left;

    /*
     * A match ran out of steps: whether its pattern matches is not known. Once set, it stays
     * set, and the run stops (lexer.c, MSF_LEXER_STOPPED_UNDECIDED).
     */
    bool matcher_out_of_steps;

    /* Selection (select.c): the lengths the DFA accepts at. */
    Candidate *candidates;
    size_t candidate_count;
    size_t candidate_cap;

    /* Lazy (tag, state, position) memoization for long DFA scans (dfa.c, select.c, guard.c). */
    DfaMemo dfa_memo;

    /*
     * The caller's marks (select.c, msf_lexer_run_hinted): ascending positions. cuts: the
     * marks a token was cut at, ascending and unique; a token should start at each.
     */
    const uint32_t *hints;
    size_t hint_count;
    struct HintProbe *hint_probes;
    size_t hint_probe_cap;
    uint32_t *cuts;
    size_t cut_count;
    size_t cut_cap;

    bool out_of_memory;
} Run;


static inline Frame *top_frame(const Run *run) {
    return &run->stack[run->depth - 1];
}

static inline const MsfLexerMode *top_mode(const Run *run) {
    return &run->tables->modes[top_frame(run)->mode];
}


/* ============================================================
 * AUTOMATA (dfa.c)
 * ============================================================ */

static inline bool dfa_accepts(const MsfLexerDfa *dfa, uint32_t state) {
    return dfa->acc_off[state] != dfa->acc_off[state + 1];
}

/* The length of the longest match at `start`, reading no byte at or past `limit`; 0 none. */
uint32_t dfa_longest_match(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t start, uint32_t limit);
bool dfa_matches_at(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t start, uint32_t limit);

/*
 * The first position in [from, to) where a nonempty match begins, reading no byte at or past
 * `limit`. Returns `to` when there is none.
 */
uint32_t dfa_first_match_start(
    const MsfLexerDfa *dfa,
    const uint8_t *source,
    uint32_t from,
    uint32_t to,
    uint32_t limit
);

/* Like dfa_first_match_start with limit == run->source_length, memoizing long scans in run->dfa_memo. */
uint32_t dfa_first_match_start_cached(
    Run *run,
    int32_t dfa_index,
    uint32_t from,
    uint32_t to
);

uint8_t dfa_memo_lookup(const DfaMemo *memo, uint32_t tag, uint32_t state, uint32_t position);
void dfa_memo_insert(DfaMemo *memo, uint32_t tag, uint32_t state, uint32_t position, uint8_t verdict);

/* Whether [from, to) is exactly one match. */
bool dfa_matches_whole(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t from, uint32_t to);

/*
 * Runs a reversed DFA backwards from `start`. When anchored, whether all of [0, start)
 * matches; otherwise, whether some suffix of it does.
 */
bool dfa_matches_before(const MsfLexerDfa *dfa, const uint8_t *source, uint32_t start, bool anchored);


/* ============================================================
 * CURSOR (cursor.c)
 * ============================================================ */

/* Sets the cursor at the start of the source, on line 1. */
void cursor_start(Run *run);

/* The first byte in [from, limit) where a line break may begin; `limit` when there is none. */
uint32_t find_line_break(const Run *run, uint32_t from, uint32_t limit);

/* Moves the cursor to `to`, counting the line breaks it passes (MsfLexerResult.line_starts). */
void advance_cursor(Run *run, uint32_t to);

/*
 * Counts the line breaks the cursor has not passed: a run that stopped early leaves some, and
 * msf_lexer_locate must find every position. The cursor's position stays where it is.
 */
void count_remaining_line_breaks(Run *run);

/* The cursor's 1-based column, in bytes. */
static inline uint32_t cursor_column(const Run *run) {
    return run->cursor.pos - run->cursor.line_start + 1;
}


/* ============================================================
 * FAST PATH (fastpath.c)
 * ============================================================ */

/* The test switches (msf_lexer_set_options). */
void fastpath_set_options(bool fast, bool trust_valid);

/*
 * Validates the source (MsfLexerResult.valid_utf8) and builds every mode's stop sets. Sets
 * out_of_memory when it cannot.
 */
void fastpath_start(Run *run);

void fastpath_end(Run *run);

/*
 * When the cursor is in the top mode's plain run, runs the plain rule's actions over all of
 * it at once, up to the next byte of the mode's stop set.
 *
 * Returns true if it did.
 */
bool skip_plain_run(Run *run);


/* ============================================================
 * SELECTION (select.c)
 * ============================================================ */

/* The rule that wins at a position, and where its match ends. */
typedef struct {
    const MsfLexerRule *rule; /* NULL when no rule matches */
    uint32_t end;

    /* The caller's mark the match was cut at; the source's length when none was. */
    uint32_t cut;
} Choice;

/* The rule that wins at `start` in the mode, the caller's marks considered. */
Choice choose_rule(Run *run, const MsfLexerMode *mode, uint32_t start);

/* The mode's first eof rule that applies at `position`, or NULL. */
const MsfLexerRule *find_eof_rule(Run *run, const MsfLexerMode *mode, uint32_t position);

/* Keeps the mark a choice was cut at (Choice.cut), once. */
void remember_cut(Run *run, uint32_t cut);

/* MsfLexerResult.hints_unmet: the marks a token was cut at where then no token starts. */
void count_unmet_hints(Run *run);


/* ============================================================
 * GUARDS (guard.c)
 * ============================================================ */

/*
 * How many bytes the capture in `slot` last matched.
 *
 * While the matcher is still inside the capture, its end is not set yet and this is zero or
 * negative.
 */
static inline int64_t capture_length(const Run *run, int32_t slot) {
    return (int64_t)run->captures.end[slot] - run->captures.start[slot];
}

/* The top frame's value of a mode parameter. */
int32_t mode_parameter(const Run *run, int32_t parameter);

/* The scalar at `position`, or U+FFFD where the source is ill-formed or ends. */
uint32_t scalar_at(const Run *run, uint32_t position);

/* A position an action names (`at`, `open`, …), for the match [start, end). */
uint32_t resolve_position(Run *run, const MsfLexerPos *where, uint32_t start, uint32_t end);

/* The number the expression stands for. */
int64_t evaluate_number(Run *run, int32_t expression);

/* Whether the expression holds for the match [start, end), in the top frame. */
bool guard_holds(Run *run, int32_t expression, uint32_t start, uint32_t end);

/*
 * Whether the rule applies to the candidate match [start, end): its exact pattern matches
 * there, every guard holds, and no `cut at` start is crossed.
 *
 * Sets the captures when the rule has any.
 */
bool rule_applies(Run *run, const MsfLexerRule *rule, uint32_t start, uint32_t end);


/* ============================================================
 * MATCHER (match.c)
 * ============================================================ */

/*
 * Whether the pattern matches exactly [start, end). If it does, the captures are set.
 *
 * False too when the matcher could not decide: then run->matcher_out_of_steps (or
 * run->out_of_memory) is set, and nothing chosen with this answer may be acted on.
 */
bool match_exactly(Run *run, int32_t pattern, uint32_t start, uint32_t end);

/*
 * Whether a match of the pattern begins at `position`, ending anywhere before the end of the
 * source: a lookahead whose pattern counts with a capture or a parameter.
 *
 * False too when the matcher could not decide, as match_exactly.
 */
bool match_prefix(Run *run, int32_t pattern, uint32_t position);

/*
 * Whether the matcher has given up: its steps ran out, or memory did. Then its last answer
 * decided nothing, it answers nothing more, and the run stops (lexer.c).
 */
static inline bool matcher_gave_up(const Run *run) {
    return run->matcher_out_of_steps || run->out_of_memory || run->result->internal_error != 0;
}

/* Frees the matcher's stacks. */
void matcher_end(Run *run);


/* ============================================================
 * ACTIONS (action.c)
 * ============================================================ */

/* Releases the diagnostics held by the file's own frame at EOF. */
void release_file_diagnostics(Run *run);

/* Adds a diagnostic of the running rule, reported when its actions are done. */
void add_pending_diagnostic(Run *run, MsfLexerDiag diagnostic);

/* No rule matched at the cursor: reports the engine's own diagnostic there. */
void report_unmatched_byte(Run *run);

/*
 * Runs a rule's actions over its match [start, end), then moves the cursor past the match (or
 * back to its start, for `rescan`).
 */
void run_actions(Run *run, const MsfLexerRule *rule, uint32_t start, uint32_t end);


/* ============================================================
 * MARGINS (margin.c)
 * ============================================================ */

/* `check M` at the match that starts at `close`. */
void check_margin(Run *run, const MsfLexerMargin *margin, uint32_t close);


/* ============================================================
 * SIGNIFICANT TOKENS (significant.c)
 * ============================================================ */

bool lexer_trivia_breaks_line(const MsfLexerTables *tables, const uint8_t *source, const MsfLexerToken *trivia);
void lexer_shrink_tokens(MsfLexerResult *result);

#endif
