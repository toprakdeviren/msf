/*
 * load.c
 *
 * A .lx file (or a folder of them) read (lxc_read_text, common/util.h), compiled and lowered
 * (lexer.h), and the `-s` report.
 *
 *   LOADING     spec_parse, spec_compile, lxc_lower
 *   THE REPORT  what the spec compiled to: modes, DFAs, stop sets, margins
 */
#include <stdlib.h>
#include <string.h>

#include "lexer.h"


/* ============================================================
 * LOADING
 * ============================================================ */

const MsfLexerTables *lxc_load(const char *path, Spec **spec_out) {
    Spec *spec = xcalloc(1, sizeof *spec);

    spec_parse(spec, path, lxc_read_text(path)); /* the text lives as long as the process */
    spec_compile(spec);

    if (spec_out != NULL) {
        *spec_out = spec;
    }

    return lxc_lower(spec);
}


/* ============================================================
 * THE REPORT
 * ============================================================ */

/* The ASCII bytes of a stop set, a control byte by name or in hex, then ` non-ASCII` when
   the bytes from 0x80 on stop. */
static void report_stop_set(FILE *out, const ByteSet *stop) {
    for (unsigned byte = 0; byte < 0x80; byte++) {
        if (!byte_set_has(stop, byte)) {
            continue;
        }

        if (byte == '\n') {
            fputs(" LF", out);
        } else if (byte == '\r') {
            fputs(" CR", out);
        } else if (byte == '\t') {
            fputs(" TAB", out);
        } else if (byte < 0x20 || byte == 0x7F) {
            fprintf(out, " %02X", byte);
        } else {
            fprintf(out, " %c", byte);
        }
    }

    if (byte_set_has(stop, 0x80)) {
        fputs(" non-ASCII", out);
    }
}


/* A mode's line: its rules, its DFA's size, whether it holds diagnostics; its plain run and
   the run's two stop sets, if it has one. */
static void report_mode(FILE *out, const Spec *spec, const MsfLexerTables *tables, size_t index) {
    const Mode *mode = &spec->modes.v[index];
    const MsfLexerDfa *dfa = &tables->dfas[tables->modes[index].dfa];

    fprintf(out, "mode %-16s %4zu rules, %4u states (%u rows) × %3u classes%s", mode->name,
            mode->rules.n, dfa->nstates, dfa->nrows, dfa->ncls,
            mode->holds ? ", holds diagnostics" : "");

    if (mode->plain < 0) {
        fprintf(out, ", no plain run\n");
        return;
    }

    fprintf(out, ", plain run (line %d)\n    stop, any input:  ",
            mode->rules.v[mode->plain]->line);
    report_stop_set(out, &mode->stop_bytes[0]);
    fprintf(out, "\n    stop, valid UTF-8:");
    report_stop_set(out, &mode->stop_bytes[1]);
    fputc('\n', out);
}


void lxc_report(const Spec *spec, const MsfLexerTables *tables, FILE *out) {
    fprintf(out, "spec %s: %zu classes, %zu patterns, %zu token kinds, %zu keywords, %zu diagnostics\n",
            spec->file, spec->classes.n, spec->patterns.n, spec->kinds.n, spec->keywords.n,
            spec->diags.n);

    /* A DFA's cells: rows shared by states, counted once. */
    size_t cells = 0;

    for (uint32_t index = 0; index < tables->ndfas; index++) {
        cells += (size_t)tables->dfas[index].nrows * tables->dfas[index].ncls;
    }

    fprintf(out, "tables: %u DFAs (%zu cells), %u rules, %u actions, %u expressions, %u patterns\n",
            tables->ndfas, cells, tables->nrules, tables->nacts, tables->nexprs, tables->npats);

    for (size_t index = 0; index < spec->modes.n; index++) {
        if (!spec->modes.v[index].fragment) {
            report_mode(out, spec, tables, index);
        }
    }

    for (size_t index = 0; index < spec->margins.n; index++) {
        const MarginDef *margin = &spec->margins.v[index];

        fprintf(out, "margin %-14s %zu rows (line %d)\n", margin->name, margin->rows.n,
                margin->line);
    }
}
