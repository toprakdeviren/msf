# Declared names in .lx may not contain '.': dots separate `kind.form.flag` in references.
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
head='lines nl\npattern nl = U+000A\ntoken eof\n'

# form and flag
lx "$head"'token word forms a.b\nmode code\n  eof -> emit eof\n'
lx "$head"'token word flags x.y\nmode code\n  eof -> emit eof\n'
# value
lx "$head"'token word value v.w\nmode code\n  eof -> emit eof\n'
# class and pattern
lx "$head"'class a.b = '"'"'a'"'"'\nmode code\n  eof -> emit eof\n'
lx "$head"'pattern p.q = '"'"'a'"'"'+\nmode code\n  eof -> emit eof\n'
# mode, rules, mode parameter
lx "$head"'mode m.n\n  eof -> emit eof\n'
lx "$head"'rules r.s\n  eof -> emit eof\nmode code\n  eof -> emit eof\n'
lx "$head"'mode code(p.q)\n  eof -> emit eof\n'
# predicate, decision table, margin
lx "$head"'predicate p.q = bof\nmode code\n  eof -> emit eof\n'
lx "$head"'table t.u\n  else -> x\nmode code\n  eof -> emit eof\n'
lx "$head"'diag d error "d"\nmargin m.n = '"'"' '"'"'*\n  closer diag d\nmode code\n  eof -> emit eof\n'
# table entry, capture, mark, each keyword variable
lx "$head"'token punct\npunct\n  a.b '"'"'+'"'"'\nmode code\n  eof -> emit eof\n'
lx "$head"'token x\nmode code\n  a.b:'"'"'a'"'"'+ -> emit x\n  eof -> emit eof\n'
lx "$head"'token x\nmode code\n  '"'"'a'"'"' -> mark a.b, emit x\n  eof -> emit eof\n'
lx "$head"'keywords\n  foo\ntoken x\nmode code\n  each keyword k.v -> emit x\n  eof -> emit eof\n'
