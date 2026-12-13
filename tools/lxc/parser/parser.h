/*
 * parser.h
 *
 * A .syntax file (the files: parser/) read, resolved against a lexer's
 * tables, and lowered to parser tables (src/internal/msf/parser_tables.h); the tables as C.
 *
 *   syntax_load   a .syntax file to its tables
 *   syntax_emit   the tables as C
 *
 * syntax_load exits on an error in the file (a host program; die, common/util.h).
 */

#ifndef LX_PARSER_H
#define LX_PARSER_H

#include <stdio.h>

#include "msf/lexer_tables.h"
#include "msf/parser_tables.h"


/* Reads and compiles a .syntax file whose tokens are the lexer's (its kinds, forms, table
   entries and keywords). The tables live as long as the process. Exits on an error in the
   file. */
const MsfParserTables *syntax_load(const char *path, const MsfLexerTables *lexer);

/* The tables as C: `header` declares `extern const MsfParserTables msf_parser_tables_NAME;`,
   the node kinds (PREFIX N_) and the fields (PREFIX F_); `code` defines the tables. `source`
   names the .syntax file in the files' first comment. */
void syntax_emit(const MsfParserTables *tables, const char *name, const char *prefix,
                 const char *source, FILE *code, FILE *header);

/* Same as syntax_emit, optionally wiring `.fast_run = msf_parser_fast_NAME`. */
void syntax_emit_with_fast(const MsfParserTables *tables, const char *name, const char *prefix,
                           const char *source, FILE *code, FILE *header, bool with_fast);

/* Emits a companion C translation unit (`msf_parser_fast_NAME`) specializing `tables`. */
void syntax_emit_fast(const MsfParserTables *tables, const MsfLexerTables *lexer,
                      const char *name, const char *source, FILE *code);

#endif
