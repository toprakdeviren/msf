/*
 * roundtrip.c
 *
 * `make check-emit`, the round trip: the tables lxc makes in memory (lxc_load, syntax_load,
 * scope_load) against the same tables compiled from what it wrote (lxc_emit, syntax_emit,
 * scope_emit), field by field (compare.c). Six pairs: Swift's lexer, parser and sema tables
 * (build/gen, in libmsf.a) and lxc's own (tools/lxc/boot). Linked like msfdump: lxc's objects,
 * the boot tables, libmsf.a.
 *
 *   roundtrip LEXER PARSER SEMA
 *
 * LEXER, PARSER, SEMA: the paths the Makefile gives lxc for Swift's spec, from the checkout's
 * root (the sema tables keep it as their `name`). The boot specs are spec/formats/'s, as `make
 * boot` gives them. Exits 1 when a pair differs.
 */


#include "check.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"

#include "lx.gen.h"
#include "scope_syntax.gen.h"
#include "swift.gen.h"
#include "swift_scope.gen.h"
#include "swift_syntax.gen.h"
#include "syntax_syntax.gen.h"


int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: roundtrip LEXER PARSER SEMA\n");
        return 2;
    }


    const MsfLexerTables *swift_lexer = lxc_load(argv[1], NULL);
    const MsfParserTables *swift_parser = syntax_load(argv[2], swift_lexer);
    const MsfSemaTables *swift_sema = scope_load(argv[3], swift_parser, swift_lexer);
    const MsfLexerTables *lx = lxc_load("spec/formats/lx.lx", NULL);
    bool same = true;

    same &= same_lexer_tables("swift lexer", swift_lexer, &msf_lexer_tables_swift);
    same &= same_parser_tables("swift parser", swift_parser, &msf_parser_tables_swift);
    same &= same_sema_tables("swift sema", swift_sema, &msf_sema_tables_swift);
    same &= same_lexer_tables("boot lx", lx, &msf_lexer_tables_lx);
    same &= same_parser_tables("boot syntax", syntax_load("spec/formats/syntax.syntax", lx),
                               &msf_parser_tables_syntax);
    same &= same_parser_tables("boot scope", syntax_load("spec/formats/sema.syntax", lx),
                               &msf_parser_tables_scope);
    return same ? 0 : 1;
}
