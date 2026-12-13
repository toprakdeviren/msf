# Generated strings are trigraph-safe: ISO C (-std=c11) replaces a `?` pair and one of
# `=(/)'<!>-` before anything else, so a diagnostic's message must be written so that the
# compiled table holds the spec's bytes. A program prints each message of the compiled tables.
cd "$TMP" || exit 1
mkdir out
cat > tri.lx <<'SPEC'
lines nl
token word
token newline
token eof
pattern nl = U+000A
diag d1 error "what??!"
diag d2 error "who??/"
diag d3 error "a???!"
diag d4 error "x??=y"
diag d5 error "q??"
mode code
  'a'+ -> emit word, diag d1 at start
  nl -> emit newline
  eof -> emit eof
SPEC
cat > main.c <<'PROGRAM'
#include <stdio.h>

#include "tri.gen.h"

int main(void) {
    for (uint32_t index = 0; index < msf_lexer_tables_tri.ndiags; index++) {
        puts(msf_lexer_tables_tri.diags[index].msg);
    }

    return 0;
}
PROGRAM
"$LXC" tri.lx tri TRI out || exit 1
$CC -std=c11 -Wall -Werror -I"$ROOT/src/internal" -Iout -o tri main.c out/tri.gen.c 2>&1 | head -3
./tri
