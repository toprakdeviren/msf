/*
 * fastpath.c
 *
 * The fast path: plain runs skipped at once.
 *
 * In a mode with a plain run (`continue`, or `emit … merge`, over single units), the slow path
 * would choose the plain rule again at every position of the run. The fast path instead runs
 * the plain rule's actions over the whole run at once, up to the next byte of the mode's stop
 * set: a byte where another rule could begin, or a byte the plain rule does not take.
 *
 * The compiler derives the stop sets, and gives them only to modes where the fast path and the
 * slow path agree. This file only uses them.
 *
 * Each mode has two stop sets:
 *
 *   [0] for any input
 *   [1] for well-formed UTF-8, where a non-ASCII byte begins a whole scalar
 *
 * The source is validated once, to choose between them.
 *
 * This file owns run->stop_sets, run->assume_valid_utf8, and the test switches
 * (msf_lexer_set_options, in lexer.c).
 */

#include <stdatomic.h>

#include "internal.h"


/* ============================================================
 * TEST SWITCHES
 * ============================================================ */

/*
 * The switches msf_lexer_set_options sets. Both are on by default; turning one off must not
 * change the output, only the time (msfdump -b compares the stream hash). Stored atomically
 * and snapshotted once into Run at fastpath_start so a run sees one consistent setting.
 */
enum { FAST_PATH = 1u, TRUST_UTF8 = 2u };
static _Atomic uint8_t options = FAST_PATH | TRUST_UTF8;


void fastpath_set_options(bool fast, bool trust_valid) {
    atomic_store_explicit(&options, (fast ? FAST_PATH : 0) | (trust_valid ? TRUST_UTF8 : 0),
                          memory_order_relaxed);
}


/* ============================================================
 * SETUP
 * ============================================================ */

void fastpath_start(Run *run) {
    const MsfLexerTables *tables = run->tables;
    uint8_t settings = atomic_load_explicit(&options, memory_order_relaxed);
    run->result->valid_utf8 = decoder_is_valid_utf8(run->source, run->source_length);
    run->assume_valid_utf8 = run->result->valid_utf8 && (settings & TRUST_UTF8) != 0;

    if ((settings & FAST_PATH) == 0) {
        return;
    }

    run->stop_sets = new_array(tables->nmodes, sizeof *run->stop_sets);

    if (run->stop_sets == NULL) {
        run->out_of_memory = true;
        return;
    }

    unsigned valid = run->assume_valid_utf8;
    for (uint32_t mode = 0; mode < tables->nmodes; mode++) {
        const MsfLexerMode *mode_tables = &tables->modes[mode];

        bool has_plain_run = mode_tables->plain >= 0;

        if (!has_plain_run) {
            continue;
        }

        decoder_byteset_init_mask(
            &run->stop_sets[mode],
            mode_tables->stop_ascii[valid],
            mode_tables->stop_high[valid]
        );
    }
}


void fastpath_end(Run *run) {
    free(run->stop_sets);
}


/* ============================================================
 * SKIPPING
 * ============================================================ */

/* Whether `byte` is in the stop set: a plain run ends before it. */
static bool stops_at(const MsfLexerMode *mode, unsigned valid, uint8_t byte) {
    if (byte >= 0x80) {
        return mode->stop_high[valid];
    }

    return (mode->stop_ascii[valid][byte >> 6] >> (byte & 63)) & 1;
}


bool skip_plain_run(Run *run) {
    const MsfLexerTables *tables = run->tables;
    const MsfLexerMode *mode = top_mode(run);
    uint32_t start = run->cursor.pos;

    if (run->stop_sets == NULL || mode->plain < 0 ||
        stops_at(mode, run->assume_valid_utf8, run->source[start])) {
        return false;
    }

    uint32_t stop = (uint32_t)decoder_scan_until(
        run->source,
        run->source_length,
        start,
        &run->stop_sets[top_frame(run)->mode]
    );

    run->result->fast_bytes += stop - start;

    run_actions(run, &tables->rules[mode->plain], start, stop);

    return true;
}
