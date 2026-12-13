# NAME and PREFIX on the command line begin C names (msf_lexer_tables_NAME, PREFIXK_KIND, the
# header guards): each must be a C identifier, checked before anything is read. (lxc exited 0,
# and the generated files did not compile.)
cd "$TMP" || exit 1
mkdir out
printf 'leaves identifier int_lit\nstart file\nrule file -> node File = identifier* eof\n' > ok.syntax
printf 'names identifier\n' > ok.scope
lx="$ROOT/spec/formats/lx.lx"
lexer="$ROOT/spec/swift/lexer"
run() {
    "$@" 2> err; status=$?
    cat err; echo "exit $status"
}
run "$LXC" "$lx" my-lang T out
run "$LXC" "$lx" t 1X out
run "$LXC" "$lx" t '' out
run "$LXC" -p ok.syntax "$lexer" my-s S out
run "$LXC" -p ok.syntax "$lexer" s S.N out
run "$LXC" -n ok.scope ok.syntax "$lexer" my-s out
ls out
