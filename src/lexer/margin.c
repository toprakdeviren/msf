/*
 * margin.c
 *
 * `check M`: the lines of a frame's text against its closing line.
 *
 * The frame's text runs from where the rule that pushed it ended to the closing match. The
 * margin is the closing line up to the closing match: it must be one match of M's pattern.
 * Every checked line before it, unless it is empty, must begin with the margin byte for byte.
 *
 * What differs is reported as the running rule's diagnostics (action.c add_pending_diagnostic).
 *
 * Line starts are visited as needed and are not copied into a second array.
 */

#include "internal.h"


/* ============================================================
 * LINES
 * ============================================================ */

/*
 * The next line of the frame, or close + 1. Begin at the pushing match so a line
 * break it ended with can start the frame's first checked line.
 */
static uint32_t next_frame_line(
    const Run *run, const MsfLexerDfa *dfa, uint32_t *from, uint32_t close
) {
    uint32_t text_start = top_frame(run)->text_start;

    while (*from < close) {
        uint32_t position = *from;
        if (dfa == run->line_break) {
            position = find_line_break(run, position, close);
            if (position >= close) {
                break;
            }
        }

        uint32_t length = dfa_longest_match(dfa, run->source, position, close);
        *from = position + (length > 0 ? length : 1);
        if (length > 0 && *from >= text_start) {
            return *from;
        }
    }

    *from = close;
    return close + 1;
}


/* ============================================================
 * DIAGNOSTICS
 * ============================================================ */

/* The row of the first pattern that matches at the differing byte; the last row when none does. */
static const MsfLexerMarginRow *margin_row(
    const Run *run,
    const MsfLexerMargin *margin,
    uint32_t position,
    uint32_t limit
) {
    const MsfLexerMarginRow *rows = &run->tables->margin_rows[margin->rows];

    for (uint32_t index = 0; index + 1 < margin->nrows; index++) {
        const MsfLexerDfa *row_dfa = &run->tables->dfas[rows[index].dfa];

        if (dfa_matches_at(row_dfa, run->source, position, limit)) {
            return &rows[index];
        }
    }

    return &rows[margin->nrows - 1];
}


/* A group of lines that differ: the row's diagnostic, with their count when more than one. */
static void report_differing_lines(
    Run *run,
    const MsfLexerMarginRow *row,
    uint32_t position,
    uint32_t line_count
) {
    MsfLexerDiag diagnostic = {
        .pos = position,
        .diag = row->diag,
        .arg = 0,
        .arg_kind = ARG_NONE
    };

    if (line_count > 1) {
        diagnostic = (MsfLexerDiag) {
            .pos = position,
            .diag = row->diag_lines,
            .arg = line_count,
            .arg_kind = ARG_COUNT
        };
    }

    add_pending_diagnostic(run, diagnostic);
}


/* ============================================================
 * CHECKS
 * ============================================================ */

/*
 * Whether the margin, [margin_start, close), is one match of M's pattern. If it is not, the
 * `closer` diagnostic goes after its last byte that is no part of a match.
 */
static bool margin_line_fits(
    Run *run,
    const MsfLexerMargin *margin,
    uint32_t margin_start,
    uint32_t close
) {
    const MsfLexerDfa *allowed = &run->tables->dfas[margin->dfa];

    if (dfa_matches_whole(allowed, run->source, margin_start, close)) {
        return true;
    }

    /* After the last byte that is no part of a match: scan backwards once with the reversed DFA. */
    const MsfLexerDfa *reversed = &run->tables->dfas[margin->rev_dfa];
    uint32_t state = reversed->start;
    uint32_t position = close;
    uint32_t last_accept = close;

    while (position > margin_start) {
        state = msf_lexer_dfa_step(reversed, state, run->source[position - 1]);

        if (state == 0) {
            break;
        }

        position--;
        if (dfa_accepts(reversed, state)) {
            last_accept = position;
        }
    }

    MsfLexerDiag diagnostic = {
        .pos = last_accept,
        .diag = margin->closer,
        .arg = 0,
        .arg_kind = ARG_NONE
    };

    add_pending_diagnostic(run, diagnostic);

    return false;
}


/*
 * Every checked line before the margin's line, unless it is empty, must begin with the margin
 * byte for byte. The first byte that differs gets the diagnostic of its `differ` row.
 *
 * Consecutive lines that differ at the same column are one diagnostic, at the first of them,
 * with their count when more than one. An empty line does not end the group; a line that
 * matches does.
 */
static void check_lines(Run *run, const MsfLexerMargin *margin, uint32_t margin_start, uint32_t close) {
    const uint8_t *source = run->source;
    uint32_t width = close - margin_start;

    /* The group of differing lines being collected. */
    uint32_t group_lines = 0;
    uint32_t group_column = 0;
    uint32_t group_position = 0;
    const MsfLexerMarginRow *group_row = NULL;

    const MsfLexerDfa *after = margin->after_dfa < 0
        ? run->line_break : &run->tables->dfas[margin->after_dfa];
    uint32_t position = top_frame(run)->pushed_from;

    for (uint32_t line = next_frame_line(run, after, &position, close);
         line < margin_start && !run->out_of_memory;
         line = next_frame_line(run, after, &position, close)) {

        bool empty_line = dfa_matches_at(run->line_break, source, line, close);

        if (empty_line) {
            continue;
        }

        uint32_t same = 0;

        while (same < width &&
               line + same < margin_start &&
               source[line + same] == source[margin_start + same]) {
            same++;
        }

        bool matches = same == width;
        bool ends_the_group = group_lines > 0 && (matches || same != group_column);

        if (ends_the_group) {
            report_differing_lines(run, group_row, group_position, group_lines);
            if (run->out_of_memory) {
                return;
            }
            group_lines = 0;
        }

        if (matches) {
            continue;
        }

        if (group_lines == 0) {
            group_column = same;
            group_position = line + same;
            group_row = margin_row(run, margin, group_position, margin_start);
        }

        group_lines++;
    }

    if (group_lines > 0) {
        report_differing_lines(run, group_row, group_position, group_lines);
    }
}


/*
 * `check M` at the match starting at `close`.
 *
 * The margin is close's line up to close: the line begins after a line break, or at the text's
 * start when there is none. When it is not one match of M's pattern, that is reported and
 * nothing more is checked. A checked line begins after a match of M's `after` pattern (by
 * default, a line break), the pushing match included.
 */
void check_margin(Run *run, const MsfLexerMargin *margin, uint32_t close) {
    const Frame *frame = top_frame(run);
    uint32_t margin_start = frame->text_start;
    uint32_t position = frame->pushed_from;
    for (uint32_t line = next_frame_line(run, run->line_break, &position, close);
         line <= close; line = next_frame_line(run, run->line_break, &position, close)) {
        margin_start = line;
    }

    if (margin_line_fits(run, margin, margin_start, close)) {
        check_lines(run, margin, margin_start, close);
    }
}
