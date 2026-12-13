#!/bin/sh
# tests/emit/run.sh: `make check-emit`, run from the checkout's root. lxc's writers (lxc_emit,
# syntax_emit, scope_emit) write each field by hand; this checks that the C they write compiles
# to the tables they were given, field by field, in two ways:
#
#   the round trip  the tables lxc makes in memory of Swift's spec and of boot/'s, against the
#                   ones compiled from what it wrote (roundtrip.c): what those specs set
#   the poke        tables whose every field holds a value of its own, written by the writers,
#                   compiled and compared again (poke.c): a field they forget or two they swap
#
# The fields are read from the three table headers by clang (its JSON AST of headers.c), so a
# field added to a header is checked without a list to keep: tables.py generates the comparator
# and the filler (build/emit/compare.c, fill.c). Without clang the check is skipped, said with a
# `skip` line.
#
# The Makefile sets: CC, CFLAGS, CPPFLAGS (the tools' include paths), LXC_OBJECTS (lxc's objects
# and its boot tables, built with CC), LIBS (libmsf.a and what it links), LEXER, PARSER, SEMA
# (Swift's spec, as the Makefile gives lxc). Prints `ok`/`FAIL` lines; exits 1 on a FAIL.

out=build/emit

if ! command -v clang > /dev/null 2>&1; then
    echo "skip check-emit (needs clang: the tables' fields are read from its AST)"
    exit 0
fi

rm -rf "$out" && mkdir -p "$out" || exit 1

if ! clang -std=c11 -Isrc/internal -Xclang -ast-dump=json -fsyntax-only tests/emit/headers.c \
        > "$out/ast.json" 2> "$out/ast.log"; then
    echo "FAIL check-emit (clang could not read the table headers: $out/ast.log)"
    exit 1
fi

if ! python3 -I tests/emit/tables.py "$out/ast.json" tests/emit/counts.txt "$out"; then
    echo "FAIL check-emit (tests/emit/tables.py: the comparator could not be generated)"
    exit 1
fi

# shellcheck disable=SC2086 # the flags and object lists are words
if ! $CC $CFLAGS $CPPFLAGS -Itests/emit -o "$out/roundtrip" tests/emit/roundtrip.c \
        tests/emit/check.c "$out/compare.c" $LXC_OBJECTS $LIBS > "$out/build.log" 2>&1; then
    echo "FAIL check-emit (the round trip does not build: $out/build.log)"
    exit 1
fi

status=0
"./$out/roundtrip" "$LEXER" "$PARSER" "$SEMA" || status=1

# The poke: written by lxc's writers into $out/poke, then the C they wrote compiled into the
# program that compares it with the same tables made again.
poke="tests/emit/poke.c tests/emit/check.c $out/compare.c $out/fill.c"

# shellcheck disable=SC2086
if ! mkdir -p "$out/poke" || ! $CC $CFLAGS $CPPFLAGS -Itests/emit -o "$out/poke_write" \
        tests/emit/poke_write.c $poke $LXC_OBJECTS $LIBS > "$out/poke_write.log" 2>&1; then
    echo "FAIL check-emit (the poke's writer does not build: $out/poke_write.log)"
    exit 1
fi

if ! "./$out/poke_write" "$out/poke" > "$out/poke_write.log" 2>&1; then
    echo "FAIL check-emit (the poke's tables could not be written: $out/poke_write.log)"
    exit 1
fi

# shellcheck disable=SC2086
if ! $CC $CFLAGS -Isrc/internal -Itests/emit -I"$out/poke" -o "$out/poke_check" tests/emit/poke_check.c \
        $poke "$out/poke/poke.gen.c" "$out/poke/poke_syntax.gen.c" "$out/poke/poke_scope.gen.c" \
        > "$out/poke_check.log" 2>&1; then
    echo "FAIL check-emit (the C the writers wrote of the poke does not build: $out/poke_check.log)"
    exit 1
fi

"./$out/poke_check" || status=1
exit $status
