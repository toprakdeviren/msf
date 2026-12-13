/*
 * poke_check.c
 *
 * `make check-emit`, the poke's second half: built with the C poke_write wrote (DIR/poke*.gen.c),
 * it makes the poke's tables again (poke.c, the same values) and compares each set with the one
 * compiled from what lxc's writers wrote, field by field (compare.c). Exits 1 when a set
 * differs.
 */

#include "poke.h"

#include "poke.gen.h"
#include "poke_scope.gen.h"
#include "poke_syntax.gen.h"


int main(void) {
    MsfLexerTables lexer;
    MsfParserTables parser;
    MsfSemaTables sema;
    bool same = true;

    poke_tables(&lexer, &parser, &sema);
    same &= same_lexer_tables("poke lexer", &lexer, &msf_lexer_tables_poke);
    same &= same_parser_tables("poke parser", &parser, &msf_parser_tables_poke);
    same &= same_sema_tables("poke sema", &sema, &msf_sema_tables_poke);
    return same ? 0 : 1;
}
