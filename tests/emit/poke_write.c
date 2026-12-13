/*
 * poke_write.c
 *
 * `make check-emit`, the poke's first half: the poke's tables (poke.c) written as C by lxc's own
 * writers, lxc_emit, syntax_emit and scope_emit, into DIR: poke.gen.{c,h},
 * poke_syntax.gen.{c,h}, poke_scope.gen.{c,h}. Linked like msfdump (lxc's objects, libmsf.a).
 *
 *   poke_write DIR
 */

#include <stdio.h>
#include <stdlib.h>

#include "poke.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"


/* A generated pair being written: NAME.gen.c and NAME.gen.h of a folder. */
typedef struct {
    char *code_path, *header_path;
    FILE *code, *header;
} Pair;


/* DIR/POKE_NAMESUFFIX.gen.c and .gen.h opened for writing; exits when one cannot be. */
static Pair open_pair(const char *dir, const char *suffix) {
    Pair pair = {
        .code_path = xformat("%s/%s%s.gen.c", dir, POKE_NAME, suffix),
        .header_path = xformat("%s/%s%s.gen.h", dir, POKE_NAME, suffix),
    };

    pair.code = fopen(pair.code_path, "w");
    pair.header = fopen(pair.header_path, "w");

    if (!pair.code || !pair.header) {
        die("cannot write %s", pair.code ? pair.header_path : pair.code_path);
    }

    return pair;
}


/* Closes both files; exits when what was written did not all reach one of them. */
static void close_pair(Pair *pair) {
    bool code_written = !ferror(pair->code);
    bool header_written = !ferror(pair->header);

    code_written = fclose(pair->code) == 0 && code_written;
    header_written = fclose(pair->header) == 0 && header_written;

    if (!code_written || !header_written) {
        die("cannot write %s", code_written ? pair->header_path : pair->code_path);
    }

    free(pair->code_path);
    free(pair->header_path);
}


int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: poke_write DIR\n");
        return 2;
    }

    MsfLexerTables lexer;
    MsfParserTables parser;
    MsfSemaTables sema;

    poke_tables(&lexer, &parser, &sema);

    Pair pair = open_pair(argv[1], "");

    lxc_emit(&lexer, POKE_NAME, POKE_PREFIX, "the poke", pair.code, pair.header);
    close_pair(&pair);

    pair = open_pair(argv[1], "_syntax");
    syntax_emit(&parser, POKE_NAME, POKE_PREFIX, "the poke", pair.code, pair.header);
    close_pair(&pair);

    pair = open_pair(argv[1], "_scope");
    scope_emit(&sema, POKE_NAME, "the poke", pair.code, pair.header);
    close_pair(&pair);
    return 0;
}
