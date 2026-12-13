# `A without B`: B may not capture or count (automaton.h), and may not match the empty string
# (which would exclude everything). Sibling DFA-only sites (`cut_at`, `first`, `is`, `lines`,
# `containing`, `margin`) also reject captures and counted repeats.
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
head='lines nl\npattern nl = U+000A\ntoken x\ntoken eof\ndiag d error "d"\n'

# without: counted repeat in B
lx "$head"'mode code\n  eof -> emit eof\nmode inner(h)\n  '"'a'+ without 'a'{h}"' -> emit x\n  eof -> pop\n'
# without: capture in B
lx "$head"'mode code\n  '"'a'+ without y:'b'"' -> emit x\n  eof -> emit eof\n'
# without: nullable B inline
lx "$head"'mode code\n  '"'x' ('a'* without 'b'?) 'y'"' -> emit x\n  eof -> emit eof\n'
# without: nullable B in a named pattern
lx "$head"'pattern body = '"'"'a'"'"'* without '"'"'b'"'"'?\nmode code\n  body -> emit x\n  eof -> emit eof\n'
# sibling DFA-only sites
lx "$head"'mode code\n  '"'a'+ cut_at ('b'{zz} 'c')"' -> emit x\n  eof -> emit eof\n'
lx "$head"'mode code\n  '"'a'+ -> emit x, diag d at first('a'{zz} 'b')"'\n  eof -> emit eof\n'
lx "$head"'mode code\n  '"s:'a'+ when s is ('a'{h})"' -> emit x\n  eof -> emit eof\n'
lx 'lines x:U+000A\ntoken eof\nmode code\n  eof -> emit eof\n'
lx "$head"'margin m = s:'"' '"'*\n  closer diag d\n  differ any diag d lines d\nmode code\n  eof -> emit eof\n'
