# Generated C from all three emitters compiles cleanly under strict ISO C11 (-std=c11 -pedantic
# -Wall -Wextra -Werror): minimal specs (empty arrays, nsucceeds == 0, ntext == 0), a .scope
# whose text pool exceeds 4095 bytes, boot/, and build/gen/swift*.gen.c.
cd "$TMP" || exit 1
check_c11() {
    "$CC" -std=c11 -pedantic -Wall -Wextra -Werror -I"$ROOT/src/internal" -I"$1" -fsyntax-only "$2" || exit 1
}

# 1. Minimal .lx (no tokens, no keywords, no diags)
mkdir -p out_lx
printf 'lines nl\npattern nl = U+000A\nmode code\n  eof -> pop\n' > empty.lx
"$LXC" empty.lx empty EMPTY out_lx || exit 1
check_c11 out_lx out_lx/empty.gen.c
echo "minimal lx ok"

# 2. Minimal .syntax (empty flags, fields, pairs, diags, groups, operators, first_tests)
mkdir -p out_syn
printf 'lines nl\npattern nl = U+000A\ntoken ident forms quoted\ntoken newline\ntoken eof\nmode code\n  '"'a'+"' -> emit ident\n  nl -> emit newline\n  eof -> emit eof\n' > mini.lx
printf 'leaves ident\nstart file\nrule file -> node File = ident* eof\n' > mini.syntax
"$LXC" -p mini.syntax mini.lx mini MINI out_syn || exit 1
check_c11 out_syn out_syn/mini_syntax.gen.c
echo "minimal syntax ok"

# 3. Minimal .scope (empty arrays, nsucceeds == 0, ntext == 0)
mkdir -p out_sc
printf 'names ident quoted\n' > mini.scope
"$LXC" -n mini.scope mini.syntax mini.lx mini out_sc || exit 1
check_c11 out_sc out_sc/mini_scope.gen.c
echo "minimal scope ok"

# 4. .scope whose text pool exceeds 4095 bytes (ISO C11 string literal limit)
mkdir -p out_big
{
    printf 'names ident quoted\n'
    i=0
    while [ "$i" -lt 120 ]; do
        printf 'diag d%d "this is a long diagnostic message number %03d to push text past 4095 bytes"\n' "$i" "$i"
        i=$((i + 1))
    done
} > big.scope
"$LXC" -n big.scope mini.syntax mini.lx big out_big || exit 1
check_c11 out_big out_big/big_scope.gen.c
echo "overlength text pool ok"

# 5. boot/ and build/gen/swift*.gen.c
for f in "$ROOT"/tools/lxc/boot/*.gen.c; do
    check_c11 "$ROOT/tools/lxc/boot" "$f"
done
echo "boot ok"

for f in "$ROOT"/build/gen/swift*.gen.c; do
    case "$f" in
        *_fast.gen.c)
            "$CC" -std=c11 -pedantic -Wall -Wextra -Werror -I"$ROOT/src/internal" -I"$ROOT/src" -I"$ROOT/build/gen" -fsyntax-only "$f" || exit 1
            ;;
        *)
            check_c11 "$ROOT/build/gen" "$f"
            ;;
    esac
done
echo "swift ok"
