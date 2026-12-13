/*
 * poke.c
 *
 * `make check-emit`, the poke: three table sets no spec makes, every field of every record a
 * value of its own (fill.c), so that a field a writer forgets, or two it swaps, comes back
 * different. The round trip (roundtrip.c) sees only what Swift's spec and boot/'s set; this sees
 * every field. poke_write.c writes them with lxc's writers, poke_check.c compares them with the C
 * compiled from it; both make them here, the same way.
 *
 *   THE HOOKS    the values a writer relies on (counts.txt `hook`)
 *   THE TABLES   the three table sets
 */

#include "poke.h"


/* ============================================================
 * THE HOOKS
 * ============================================================ */

/* A DFA's accepted rules: acc_off rises by one a state from 0, so that acc has nstates items
   (lexer/emit.c sizes acc by acc_off[nstates]). */
void poke_MsfLexerDfa(Fill *fill, MsfLexerDfa *record) {
    uint32_t *offsets = fill_items(record->nstates + 1, sizeof *offsets);

    for (uint32_t state = 0; state <= record->nstates; state++) {
        offsets[state] = state;
    }

    record->acc_off = offsets;
}


/* Every slot of succeeds[]: the writer writes nsucceeds of them (sema/emit.c write_succeeds). */
void poke_MsfSemaTables(Fill *fill, MsfSemaTables *record) {
    record->nsucceeds = MSF_SEMA_MAX_SUCCEEDS;
}


/* ============================================================
 * THE TABLES
 * ============================================================ */

void poke_tables(MsfLexerTables *lexer, MsfParserTables *parser, MsfSemaTables *sema) {
    Fill fill = { 0 };

    *lexer = (MsfLexerTables){ 0 };
    *parser = (MsfParserTables){ 0 };
    *sema = (MsfSemaTables){ 0 };
    fill_MsfLexerTables(&fill, lexer);
    fill_MsfParserTables(&fill, parser);
    fill_MsfSemaTables(&fill, sema);
}
