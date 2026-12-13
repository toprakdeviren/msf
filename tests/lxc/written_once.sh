# A declaration or a field is written once. A name is declared once in its
# namespace (a class and a pattern are one; a kind's forms, flags and table entries are one), an
# item of a list declaration once, a field of a rule, an action or a margin once. The second is
# refused where it is written. (Each was taken: the last or the first won silently, `x.one.two`
# emitted x.two, `eof | eof` left a rule of no alternative, a margin's lookup took the last.)
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
kinds='token x forms a b flags f value n\ntoken punct\npunct\n  p '"'+'"'\n  q '"'-'"'\n'
diags='diag d error "d"\n'

# declarations, in their namespaces
lx "lines nl\nlines nl\n"
lx "class c = 'a'\nclass c = 'b'\n"
lx "class c = 'a'\npattern c = 'b'\n"
lx "token x\ntoken x\n"
lx "diag d error \"one\"\ndiag d warning \"two\"\n"
lx "mode code\nmode code\n"
lx "mode m\nrules m\n"
lx "predicate p = hinted\npredicate p = hinted\n"
lx "table t\n  else -> a\ntable t\n  else -> b\n"
lx "$diags""margin m = ' '*\n  closer diag d\n  differ any diag d lines d\nmargin m = ' '*\n"
lx "operators\n  a '+'\noperators\n  b '-'\n"
lx "mode m(h, h)\n"

# a kind's forms, flags and table entries: one namespace, whichever comes first
lx "token z forms special flags special\n"
lx "token z forms a a\n"
lx "token punct forms p\npunct\n  p '+'\n"
lx "punct\n  p '+'\ntoken punct flags p\n"
lx "punct\n  p '+'\n  p '-'\n"
lx "token x value n value m\n"

# the items of list declarations, in any of their lines
lx "keywords a a\n"
lx "keywords a\nkeywords b = a\nkeywords b\n"
lx "keywords a\ncontextual a\ncontextual a\n"
lx "token w\ntrivia w\ntrivia w\n"
lx "token w\nleading_newline after w, w\n"

# a dotted token name: one form, one entry, each flag once
lx "$kinds""mode code\n  'a' -> emit x.a.b\n"
lx "$kinds""mode code\n  'a' -> emit x.f.f\n"
lx "$kinds""mode code\n  'a' -> emit punct.p.q\n"
lx "$kinds""predicate p = prev is x.b.a\n"

# the fields of an action
lx "$kinds""mode code\n  'a' -> emit punct.p op=lookup(punct)\n"
lx "$kinds""mode code\n  'a' -> emit x form=t form=t\n"
lx "$kinds""mode code\n  'a' -> emit x n=1 n=2\n"
lx "$kinds""mode code\n  'a' -> emit x merge merge\n"
lx "$kinds""mode code\n  'a' -> emit x empty empty\n"
lx "$kinds""mode code\n  'a' -> push m open=start open=end\n"
lx "$kinds""mode code\n  'a' -> push m region x region x\n"
lx "$kinds""mode code\n  'a' -> end region as x as x\n"
lx "$kinds""mode code\n  'a' -> end region unterminated unterminated\n"
lx "$kinds$diags""mode code\n  'a' -> diag d at start at end\n"
lx "$kinds$diags""mode code\n  'a' -> diag d arg scalar(start) arg scalar(end)\n"

# the fields of a rule, a mode, a table, a margin
lx "$kinds""mode code\n  'a' eager eager -> emit x\n"
lx "$kinds""mode code\n  'a' fallback fallback -> emit x\n"
lx "$kinds""mode code\n  'a'+ cut_at 'b' cut_at 'c' -> emit x\n"
lx "$kinds""mode code\n  eof | eof -> emit x\n"
lx "$kinds""mode code\n  hold diagnostics\n  hold diagnostics\n"
lx "table t\n  hinted -> a\n  else -> b\n  else -> c\n"
lx "table t\n  else -> a\n  hinted -> b\n"
lx "$diags""margin m = ' '*\n  closer diag d\n  closer diag d\n"
lx "$diags""margin m = ' '*\n  after ' '\n  after ' '\n"

# `.form` with `form=TABLE` is no second form: the table's form when no row holds
lx "lines nl\npattern nl = U+000A\ntoken x forms a b\ntoken eof\n""table t\n  hinted -> b\n""mode code\n  'a' -> emit x.a form=t\n  nl -> emit x\n  eof -> emit eof\n"
