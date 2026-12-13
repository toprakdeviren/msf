# A spec is text: a NUL byte in a .lx, a folder's file, a .syntax or a .scope is refused at its
# line. (The readers take the text's length as strlen's: what follows the NUL was ignored, and
# a spec compiled from its first part.)
cd "$TMP" || exit 1
mkdir out dir
lexer='lines nl\ntoken word\ntoken newline\n'
rules='pattern nl = U+000A\nmode code\n  '"'a'"' -> emit word\n  nl -> emit newline\n  eof -> emit eof\n'
printf "$lexer"'token eof\n'"$rules"'\000this is not a spec at all ((((\n' > nul.lx
printf "$lexer"'\000token eof\n' > dir/1.lx
printf "$rules" > dir/2.lx
syntax='leaves identifier int_lit\nstart file\nrule file -> node File = identifier* eof\n'
printf "$syntax" > ok.syntax
printf "$syntax"'\000garbage ((((\n' > nul.syntax
printf 'names identifier\n\000garbage ((((\n' > nul.scope
run() {
    "$@" 2> err; status=$?
    sed "s|$TMP/||; s|$ROOT/||" err; echo "exit $status"
}
run "$LXC" nul.lx nul NUL out
run "$LXC" dir dir DIR out
run "$LXC" -p nul.syntax "$ROOT/spec/swift/lexer" s S out
run "$LXC" -n nul.scope ok.syntax "$ROOT/spec/swift/lexer" s out
ls out
