# A source path is written in each generated file's first line, a comment: a `*/` in it (a folder
# named `x*`) must not end the comment, nor a `/*` open one. The three compilers' outputs compile
# (-Werror), and their first lines are printed.
cd "$TMP" || exit 1
mkdir -p 'x*/*y' gen
printf 'lines nl\ntoken word\ntoken newline\ntoken eof\npattern nl = U+000A\nmode code\n  %s -> emit word\n  nl -> emit newline\n  eof -> emit eof\n' "'a'" > 'x*/*y/a.lx'
printf 'leaves identifier int_lit\nstart file\nrule file -> node File = identifier* eof\n' > 'x*/*y/a.syntax'
printf 'names identifier\n' > 'x*/*y/a.scope'
lexer="$ROOT/spec/swift/lexer"
"$LXC" 'x*/*y/a.lx' t T gen; echo "exit $?"
"$LXC" -p 'x*/*y/a.syntax' "$lexer" t T gen; echo "exit $?"
"$LXC" -n 'x*/*y/a.scope' 'x*/*y/a.syntax' "$lexer" t gen; echo "exit $?"
for file in t.gen t_syntax.gen t_scope.gen; do
    head -1 gen/$file.h; head -1 gen/$file.c
    $CC -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$ROOT/src/internal" -Igen gen/$file.c 2>&1 | head -3
done
