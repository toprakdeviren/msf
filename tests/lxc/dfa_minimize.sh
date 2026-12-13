# Hopcroft DFA minimization (tools/lxc/lexer/automaton.c): equivalent states merge, distinct
# accepted rule sets stay separate, dead states collapse to 0, empty languages collapse cleanly,
# and minimization is idempotent.
cd "$TMP" || exit 1
lxc="$ROOT/tools/lxc"
utf8="$ROOT/third_party/decoder/utf8"
$CC -std=c11 -Wall -Wextra -Wno-unused-parameter -I"$ROOT/src/internal" -I"$lxc" -I"$utf8" -o dfa_minimize \
    "$ROOT/tests/lxc/dfa_minimize.c" "$lxc/lexer/automaton.c" "$lxc/common/util.c" \
    "$utf8"/*.c || exit 1
./dfa_minimize; echo "exit $?"
