/*
 * cursor.c
 *
 * The cursor and the line count.
 *
 * Every token records the line and the column where it begins, so the cursor counts the line
 * breaks it passes. Lines are what the spec's `lines` pattern matches.
 *
 * Each line break is counted once. The next place where a line break may begin is found ahead
 * of time, using the bytes a line break can begin with (decoder_scan_until). The cursor only
 * looks there.
 *
 * Every line break counted is kept: its end, a line start, goes into the result
 * (MsfLexerResult.line_starts). So a position is located later (msf_lexer_locate) without
 * counting again, by the same rule as a token's line.
 *
 * This file owns run->cursor, run->line_break_first_bytes, run->line_break and the result's
 * line starts.
 */

#include "internal.h"


void cursor_start(Run *run) {
    const MsfLexerTables *tables = run->tables;

    decoder_byteset_init_mask(
        &run->line_break_first_bytes,
        tables->lines_first,
        tables->lines_first_high
    );

    run->line_break = &tables->dfas[tables->lines_dfa];

    run->cursor = (Cursor) {
        .pos = 0,
        .line = 1,
        .line_start = 0,
        .next_break = find_line_break(run, 0, run->source_length)
    };
}


uint32_t find_line_break(const Run *run, uint32_t from, uint32_t limit) {
    return (uint32_t)decoder_scan_until(
        run->source,
        limit,
        from,
        &run->line_break_first_bytes
    );
}


/*
 * Counts every line break that ends at or before `to`, from where the count stands, and keeps
 * each one's end in the result (MsfLexerResult.line_starts).
 *
 * A line break that `to` cuts in two (between the CR and the LF of a CRLF) is counted only once
 * the count has passed all of it. So a CRLF is one line, however a mode steps over it, and a
 * shorter line break that begins inside a longer one is not counted.
 */
static void count_line_breaks(Run *run, uint32_t to) {
    Cursor *cursor = &run->cursor;
    MsfLexerResult *result = run->result;

    while (cursor->next_break < to && !run->out_of_memory) {
        uint32_t break_start = cursor->next_break;

        uint32_t break_length = dfa_longest_match(
            run->line_break,
            run->source,
            break_start,
            run->source_length
        );

        /* A byte a line break may begin with, but no line break begins here. */
        if (break_length == 0) {
            cursor->next_break = find_line_break(run, break_start + 1, run->source_length);
            continue;
        }

        /* `to` cuts this line break in two: count it later. */
        bool cut_in_two = break_length > to - break_start;

        if (cut_in_two) {
            break;
        }

        cursor->line++;
        cursor->line_start = break_start + break_length;
        cursor->next_break = find_line_break(run, cursor->line_start, run->source_length);

        PUSH(run, result->line_starts, result->nline_starts, result->line_starts_cap,
             cursor->line_start);
    }
}


void advance_cursor(Run *run, uint32_t to) {
    count_line_breaks(run, to);
    run->cursor.pos = to;
}


void count_remaining_line_breaks(Run *run) {
    count_line_breaks(run, run->source_length);
}
