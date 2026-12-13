# A .syntax's node kinds and fields become C names (PREFIXN_KIND, PREFIXF_FIELD): a dotted one,
# or the generated header's own _COUNT and _NONE, is refused at its line. (They compiled, and
# the generated header did not: two enumerators of one name, or a '.' in one.)
cd "$TMP" || exit 1
mkdir out
head='leaves identifier int_lit\nstart file\n'
printf "$head"'rule file -> node _COUNT = identifier* eof\n' > node_count.syntax
printf "$head"'rule file -> node File = _NONE:identifier* eof\n' > field_none.syntax
printf "$head"'rule file -> node File = a.b:identifier* eof\n' > field_dotted.syntax
printf "$head"'rule file -> node A.B = identifier* eof\n' > node_dotted.syntax
printf "$head"'rule file -> node File = identifier* eof\nprecedence\n  group G left X.Y\n  group D none else\n' > group_dotted.syntax
for syntax in node_count field_none field_dotted node_dotted group_dotted; do
    "$LXC" -p $syntax.syntax "$ROOT/spec/swift/lexer" s S out 2> err; status=$?
    cat err; echo "exit $status"
done
ls out
