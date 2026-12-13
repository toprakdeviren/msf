# Captures belong in the rule's pattern, not in `after is` or `before is`.
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
head='lines nl\npattern nl = U+000A\ntoken two\ntoken other\ntoken eof\n'

lx "$head"'mode code\n  x:'"'"'a'"'"'+ when after is (y:'"'"'b'"'"'+) and #x == 2 -> emit two\n  '"'"'a'"'"'+ -> emit other\n  eof -> emit eof\n'
lx "$head"'mode code\n  '"'"'a'"'"'+ when before is (y:'"'"'b'"'"'+) -> emit two\n  eof -> emit eof\n'
