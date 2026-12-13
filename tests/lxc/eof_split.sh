# `P | eof` splits into a source rule and an eof rule that share guards and actions. Nothing is
# captured at eof, so any capture read in a guard, action condition, counted lookahead or
# position is rejected (and the eof rule never re-resolves a capture position against a mark).
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
head='lines nl\npattern nl = U+000A\ntoken big\ntoken small\ntoken eof\ndiag d error "d"\n'

# capture read in when guard
lx "$head"'mode code\n  x:'"'"'a'"'"'+ | eof when #x > 2 -> emit big\n  '"'"'a'"'"'+ -> emit small\n  eof -> emit eof\n'
# capture read in action `if` condition
lx "$head"'mode code\n  x:'"'"'a'"'"'+ | eof -> emit big, diag d if #x > 2\n  eof -> emit eof\n'
# capture read in `at x` even when a mark `x` exists
lx "$head"'mode code\n  '"'"'b'"'"' -> emit small, mark x\n  '"'"'c'"'"' x:'"'"'a'"'"'+ | eof -> emit big, diag d at x\n  eof -> emit eof\n'
# capture counted in `after is`
lx "$head"'mode code\n  x:'"'"'a'"'"'+ | eof when after is ('"'"'b'"'"'{#x}) -> emit big\n  eof -> emit eof\n'

# Selection modifiers apply to the consuming alternative only.
lx "$head"'mode code\n  eof eager -> emit eof\n'
lx "$head"'mode code\n  eof fallback -> emit eof\n'
lx "$head"'mode code\n  '"'"'a'"'"' | eof fallback -> emit eof\n'
