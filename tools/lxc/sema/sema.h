/*
 * sema.h
 *
 * A .scope file (the files: sema/) read, resolved against a .syntax's
 * tables (node kinds, fields) and a lexer's (token kinds, forms), and lowered to name tables
 * (src/internal/msf/sema_tables.h); the tables as C.
 *
 *   scope_load   a .scope file to its tables
 *   scope_emit   the tables as C
 *
 * scope_load exits on an error in the file (a host program; die, common/util.h).
 */

#ifndef LX_SEMA_H
#define LX_SEMA_H

#include <stdio.h>

#include "msf/lexer_tables.h"
#include "msf/parser_tables.h"
#include "msf/sema_tables.h"


/* Reads and compiles a .scope file over the parser's and the lexer's tables. The tables live
   as long as the process. Exits on an error in the file. */
const MsfSemaTables *scope_load(const char *path, const MsfParserTables *syntax,
                                const MsfLexerTables *lexer);

/* The tables as C: `header` declares `extern const MsfSemaTables msf_sema_tables_NAME;`, `code`
   defines the tables. `source` names the .scope file in the files' first comment. */
void scope_emit(const MsfSemaTables *tables, const char *name, const char *source, FILE *code,
                FILE *header);

#endif
