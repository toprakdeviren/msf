# `end region ... unterminated` resolves the `unterminated` flag at compile time and rejects a
# region token kind that declares no `unterminated` flag.
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
head='lines nl\npattern nl = U+000A\ntoken r1\ntoken r2 flags unterminated\ntoken eof\n'

# Missing flag on pushed region kind
lx "$head"'mode code\n  '"'"'<'"'"' -> push outer region r1\n  eof -> emit eof\nmode outer\n  '"'"'>'"'"' -> end region\n  any -> continue\n  eof -> end region unterminated\n'
# Missing flag on `as` override kind
lx "$head"'mode code\n  '"'"'<'"'"' -> push outer region r2\n  eof -> emit eof\nmode outer\n  '"'"'>'"'"' -> end region\n  any -> continue\n  eof -> end region as r1 unterminated\n'
# Valid when flag is declared
printf "$head"'mode code\n  '"'"'<'"'"' -> push outer region r2\n  eof -> emit eof\nmode outer\n  '"'"'>'"'"' -> end region\n  any -> continue\n  eof -> end region unterminated\n' > ok.lx
"$LXC" -s ok.lx > /dev/null && echo "valid unterminated ok"
