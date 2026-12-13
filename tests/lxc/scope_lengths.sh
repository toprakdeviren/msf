# A .scope line is as long as it is written. A line of node kinds may name any number (each kind
# is a row of its own): `typed` with 70 kinds makes 70 rows. A fact keeps every string of its
# line, the 300th too. `operators … unfound` takes as many spellings as the tables hold (4), and
# refuses a fifth. (each_kind wrote the kinds into an array of 64 on lxc's stack: 70 overflowed
# it, exit 134; a fact kept the strings of its first 255 kids; the fifth spelling was dropped.)
cd "$TMP" || exit 1
mkdir out
printf 'leaves identifier int_lit\nstart file\nrule file -> node File = identifier* eof\n' > ok.syntax
run() {
    rm -f out/*
    "$LXC" -n "$1" ok.syntax "$ROOT/spec/swift/lexer" s out 2> err; status=$?
    cat err; echo "exit $status"
}
awk 'BEGIN { printf "typed File"; for (n = 2; n <= 70; n++) printf ", File"; print " itself";
             print "names identifier" }' > typed.scope
run typed.scope
grep -o 'ntypeds = [0-9]*' out/s_scope.gen.c
awk 'BEGIN { printf "fact f"; for (n = 1; n <= 300; n++) printf " '"'w%d'"'", n; print "";
             print "names identifier" }' > fact.scope
run fact.scope
grep -c 'w299w300' out/s_scope.gen.c
operators() {
    awk -v count="$1" 'BEGIN { print "diag d \"no operator\""; printf "operators operator unfound d";
        spelling = ""; for (n = 1; n <= count; n++) { spelling = spelling "+"; printf " '"'%s'"' d", spelling }
        print ""; print "names identifier" }' > operators.scope
    run operators.scope
}
operators 4
grep -o 'unfound_ops = {[^}]*}' out/s_scope.gen.c
operators 5
