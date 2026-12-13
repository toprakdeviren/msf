# A code point set with itself: cpset_add_set(&a, &a) and cpset_remove_set(&a, &a) (no spec
# reaches them today: a class that names itself is refused). The program (cpset.c) is built
# from lxc's own cpset.c and common/util.c.
cd "$TMP" || exit 1
lxc="$ROOT/tools/lxc"
$CC -std=c11 -Wall -Wextra -I"$lxc" -o cpset "$ROOT/tests/lxc/cpset.c" "$lxc/lexer/cpset.c" \
    "$lxc/common/util.c" || exit 1
./cpset; echo "exit $?"
