# A rule that asks for `hinted` cannot test `prev is` (speculative selection at a hint sees
# pre-cut state).
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
head='lines nl\npattern nl = U+000A\ntoken xs\ntoken hit\ntoken eof\n'

lx "$head"'mode code\n  '"'"'x'"'"'+ -> emit xs\n  '"'"'x'"'"'+ eager when hinted and prev is xs -> emit hit\n  eof -> emit eof\n'
lx "$head"'predicate after_xs = prev is xs\nmode code\n  '"'"'x'"'"'+ -> emit xs\n  '"'"'x'"'"'+ eager when hinted and after_xs -> emit hit\n  eof -> emit eof\n'
