# A spec may declare no token kind (a mode that only pops): its generated tables have no kinds
# and no trivia, NULL as in memory, and compile under ISO C (no zero-length array, no undeclared
# `trivia`).
cd "$TMP" || exit 1
mkdir out
printf 'lines nl\npattern nl = U+000A\nmode code\n  eof -> pop\n' > none.lx
"$LXC" none.lx t T out; echo "exit $?"
grep -n '\.kinds = ' out/t.gen.c
if $CC -std=c11 -pedantic -Wall -Wextra -Werror -fsyntax-only -I"$ROOT/src/internal" -Iout out/t.gen.c 2> err
then echo "compiles"; else head -3 err; fi
