/*
 * lexer.c
 *
 * msf_lexer_run: the loop that runs a compiled spec over a source.
 *
 * This file only orchestrates. No mechanism lives here, and nothing here knows a language: each
 * step belongs to another file (see internal.h).
 *
 * At the cursor, in the mode on top of the mode stack, the loop does one of three things:
 *
 *   1. At the end of the input, the top mode's eof rule closes that mode. When the file's own
 *      mode ends, the run is over.
 *
 *   2. In a plain run, the fast path takes all of it at once (fastpath.c).
 *
 *   3. Otherwise, the rule that wins there (select.c) runs its actions (action.c), which move
 *      the cursor (cursor.c). When no rule matches, one byte is skipped.
 *
 * The run does NOT stop at the first error. A gap in the spec (no rule matches) is reported as
 * the engine's own diagnostic, and the run goes on. The run stops early only when memory runs
 * out (MsfLexerResult.out_of_memory), or the run stops early (MsfLexerResult.internal_error,
 * an MsfLexerStop): a rule would loop forever, a mode does not close at the end of the input,
 * or the matcher could not decide whether a pattern matches.
 */

#include "internal.h"


/* ============================================================
 * THE STEPS OF THE LOOP
 * ============================================================ */

/*
 * Whether the run must stop, before it acts on anything more: memory ran out, or the matcher
 * could not decide whether a pattern matches (MSF_LEXER_STOPPED_UNDECIDED). Asked between a
 * rule's choice and its actions too, since a choice the matcher gave up on is no choice.
 */
static bool must_stop(Run *run) {
    if (run->matcher_out_of_steps) {
        run->result->internal_error = MSF_LEXER_STOPPED_UNDECIDED;
        return true;
    }

    return matcher_gave_up(run);
}


/*
 * Handles the end of the input.
 *
 * The top mode's eof rule runs, if one applies.
 *
 * Returns true when the run is over:
 *
 *   - the file's own mode has ended: the diagnostics its frame held are released, or
 *   - a pushed mode did not close at the end of the input. It never would, so this is reported
 *     as an internal error, or
 *   - the matcher gave up choosing the eof rule, or in its actions.
 */
static bool end_of_input(Run *run) {
    size_t depth_before = run->depth;
    uint32_t end = run->cursor.pos;

    const MsfLexerRule *eof_rule = find_eof_rule(run, top_mode(run), end);

    if (must_stop(run)) {
        return true;
    }

    if (eof_rule != NULL) {
        run_actions(run, eof_rule, end, end);
    }

    if (must_stop(run)) {
        return true;
    }

    bool file_mode_ended = run->depth == 1 && depth_before == 1;

    if (file_mode_ended) {
        release_file_diagnostics(run);
        return true;
    }

    bool mode_did_not_close = run->depth >= depth_before;

    if (mode_did_not_close) {
        run->result->internal_error = MSF_LEXER_STOPPED_MODE_NOT_CLOSED;
        return true;
    }

    return false;
}


/*
 * Reads one step at the cursor: runs the winning rule's actions, or skips a byte when no rule
 * matches.
 *
 * Returns false when the run must stop. That happens when the rule neither moved the cursor nor
 * closed a mode: the next step would do exactly the same again, forever. It happens too when
 * the matcher gave up while the rule was chosen, or in its actions: nothing is done with a
 * choice it could not decide.
 */
/* A parameterized rescan may visit one mode many times with different parameters. */
enum { PARAMETERIZED_RESCAN_LIMIT = 4096 };

static bool read_at_cursor(Run *run) {
    size_t depth_before = run->depth;
    uint32_t start = run->cursor.pos;

    Choice choice = choose_rule(run, top_mode(run), start);

    if (must_stop(run)) {
        return false;
    }

    remember_cut(run, choice.cut);
    if (must_stop(run)) {
        return false;
    }

    /* No rule: the spec has a gap. The byte is skipped, and that is said (held like any other). */
    if (choice.rule == NULL) {
        report_unmatched_byte(run);
        if (must_stop(run)) {
            return false;
        }
        advance_cursor(run, start + 1);
        return true;
    }

    run_actions(run, choice.rule, start, choice.end);

    if (must_stop(run)) {
        return false;
    }

    if (run->cursor.pos > start) {
        run->same_pos_pushes = 0;
        return true;
    }

    if (run->depth < depth_before) {
        return true;
    }

    if (run->depth > depth_before) {
        if (run->same_pos_pushes == 0 || run->same_pos_at != start) {
            run->same_pos_at = start;
            run->same_pos_pushes = 0;
            run->same_pos_parameterized = false;
        }
        run->same_pos_parameterized |= top_mode(run)->nparams != 0;
        uint32_t limit = run->tables->nmodes;
        if (run->same_pos_parameterized && limit < PARAMETERIZED_RESCAN_LIMIT) {
            limit = PARAMETERIZED_RESCAN_LIMIT;
        }
        run->same_pos_pushes++;
        if (run->same_pos_pushes <= limit) {
            return true;
        }
    }

    run->result->internal_error = MSF_LEXER_STOPPED_NO_PROGRESS;
    return false;
}


/* ============================================================
 * THE RUN
 * ============================================================ */

/*
 * Sets the parts up, then pushes the file's own frame. When memory runs out, out_of_memory is
 * set and the rest is skipped.
 */
static void start_run(Run *run) {
    fastpath_start(run);

    if (run->out_of_memory) {
        return;
    }

    cursor_start(run);

    Frame file_frame = {
        .mode = (int)run->tables->start_mode
    };

    PUSH(run, run->stack, run->depth, run->stack_cap, file_frame);
}


/* Hands out out_of_memory, and frees what the run held. */
static void end_run(Run *run) {
    run->result->out_of_memory = run->out_of_memory;

    for (size_t index = 0; index < run->depth; index++) {
        free(run->stack[index].held);
    }

    free(run->stack);
    free(run->candidates);
    free(run->pending);
    free(run->released);
    free(run->cuts);
    free(run->hint_probes);
    free(run->dfa_memo.entries);

    matcher_end(run);
    fastpath_end(run);
}


static void run_lexer(
    const MsfLexerTables *tables,
    const uint8_t *source,
    uint32_t length,
    const uint32_t *hints,
    size_t hint_count,
    bool drop_trivia,
    MsfLexerResult *result
) {
    memset(result, 0, sizeof *result);

    if (length > MSF_LEXER_MAX_SOURCE) {
        result->internal_error = MSF_LEXER_STOPPED_TOO_LARGE;
        return;
    }

    Run run = {
        .tables = tables,
        .source = source,
        .source_length = length,
        .result = result,
        .last_token = -1,
        .drop_trivia = drop_trivia,
        .hints = hints,
        .hint_count = hint_count
    };

    start_run(&run);

    while (!must_stop(&run)) {
        bool at_end = run.cursor.pos >= length;

        if (at_end) {
            if (end_of_input(&run)) {
                break;
            }
            continue;
        }

        if (skip_plain_run(&run)) {
            continue;
        }

        if (!read_at_cursor(&run)) {
            break;
        }
    }

    /*
     * Every line break is counted, also past where an early stop left the cursor. Without
     * memory, the cursor may not have been set up.
     */
    if (!run.out_of_memory) {
        count_remaining_line_breaks(&run);
    }
    if (!run.out_of_memory) {
        count_unmet_hints(&run);
    }

    end_run(&run);

    if (drop_trivia && !result->out_of_memory && result->internal_error == 0) {
        lexer_shrink_tokens(result);
        result->significant = true;
    }
}


void msf_lexer_run(const MsfLexerTables *tables, const uint8_t *source, uint32_t length, MsfLexerResult *result) {
    run_lexer(tables, source, length, NULL, 0, false, result);
}


void msf_lexer_run_hinted(
    const MsfLexerTables *tables,
    const uint8_t *source,
    uint32_t length,
    const uint32_t *hints,
    size_t hint_count,
    MsfLexerResult *result
) {
    run_lexer(tables, source, length, hints, hint_count, false, result);
}


void msf_lexer_run_significant(
    const MsfLexerTables *tables,
    const uint8_t *source,
    uint32_t length,
    MsfLexerResult *result
) {
    run_lexer(tables, source, length, NULL, 0, true, result);
}


void msf_lexer_run_hinted_significant(
    const MsfLexerTables *tables,
    const uint8_t *source,
    uint32_t length,
    const uint32_t *hints,
    size_t hint_count,
    MsfLexerResult *result
) {
    run_lexer(tables, source, length, hints, hint_count, true, result);
}


void msf_lexer_set_options(bool fast, bool trust_valid) {
    fastpath_set_options(fast, trust_valid);
}
