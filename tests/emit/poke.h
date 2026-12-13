/*
 * poke.h
 *
 * The poke's tables (poke.c), made the same way by the program that writes them
 * (poke_write.c) and by the one that reads back what it wrote (poke_check.c).
 */

#ifndef EMIT_POKE_H
#define EMIT_POKE_H

#include "check.h"

/* The name the poke's tables are written under (msf_lexer_tables_poke …), and their prefix. */
#define POKE_NAME "poke"
#define POKE_PREFIX "PK"

/* Three table sets, each field a value of its own (fill.c), the hooks' values set. */
void poke_tables(MsfLexerTables *lexer, MsfParserTables *parser, MsfSemaTables *sema);

#endif
