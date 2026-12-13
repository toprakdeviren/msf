# A number of a spec is read in the domain its tables keep: a decimal (a count, an offset, a
# guard's number, a mode's argument) is at most 2147483647, a byte at most 0xFF, the version of
# a .scope's `newer`/`reached` one to three numbers of at most 4294967295 and nothing else. (The
# readers wrapped them: `'a'{1..4294967295}` became unbounded, `'a'{4294967298}` exactly 2,
# `start-2147483648` negated INT_MIN, `0x100000061` passed the byte check as 'a', `newer "6abc"`
# was 6 and `newer "99999999999"` 1215752191.)
cd "$TMP" || exit 1
mkdir out
run() {
    "$@" > /dev/null 2> err; status=$?
    sed "s|$TMP/||; s|$ROOT/||" err; echo "exit $status"
}
lx() {
    printf "$1" > spec.lx
    run "$LXC" -s spec.lx
}
lx "mode code\n  'a'{4294967298} -> emit x\n"
lx "mode code\n  'a'{1..4294967295} -> emit x\n"
lx "mode code\n  'a'{2147483648} -> emit x\n"
lx "mode code\n  'a' -> emit x, diag d at start-2147483648\n"
lx "mode code\n  0x100000061 -> emit x\n"
printf 'leaves identifier int_lit\nstart file\nrule file -> node File = identifier* eof\n' > ok.syntax
version() {
    printf 'fact f newer "%s"\nnames identifier\n' "$1" > version.scope
    run "$LXC" -n version.scope ok.syntax "$ROOT/spec/swift/lexer" s out
}
version 99999999999
version 6abc
version 4294967297.1
version 1.2.3.4
version 5.
version 4294967295.2.3
grep -o 'against_version = {[^}]*}' out/s_scope.gen.c
