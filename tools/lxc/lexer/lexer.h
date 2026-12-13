/*
 * lexer.h
 *
 * The .lx compiler (its files: lexer/): a spec file to its tables (src/internal/msf/lexer_tables.h),
 * in memory or as C (build/gen/NAME.gen.c and NAME.gen.h).
 *
 *   lxc_load       read, compiled and lowered: the tables (spec.h's three steps)
 *   lxc_lower      a compiled Spec as tables
 *   lxc_emit       the tables as C
 *   lxc_report     `lxc -s`: what the spec compiled to
 *
 * Every function here exits on an error in the spec (a host program; die, common/util.h).
 */

#ifndef LX_LEXER_H
#define LX_LEXER_H

#include <stdio.h>

#include "msf/lexer_tables.h"
#include "spec.h"



/* Reads (lxc_read_text: a file, or a folder of files, each entry a file), compiles and lowers a
   .lx spec. *spec, if not NULL, gets the compiled spec, for reports. */
const MsfLexerTables *lxc_load(const char *path, Spec **spec);

/* The compiled spec as tables (heap; they live as long as the process). */
const MsfLexerTables *lxc_lower(const Spec *spec);

/* The tables as C: `header` declares `extern const MsfLexerTables msf_lexer_tables_NAME;` and
   the ids of the token kinds, keywords and diagnostics (PREFIX K_, KW_, D_); `code` defines
   the tables. `source` names the spec in the files' first comment. */
void lxc_emit(const MsfLexerTables *tables, const char *name, const char *prefix,
              const char *source, FILE *code, FILE *header);

/* `-s`: modes, rules, DFA states, the derived stop sets, the declarations not run yet. */
void lxc_report(const Spec *spec, const MsfLexerTables *tables, FILE *out);

#endif
