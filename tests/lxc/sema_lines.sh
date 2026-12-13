# Lines of the sema spec a reader once misread or let pass (sema 1, 2, 3): each appended to a
# copy of Swift's spec (try_s), or put for one of its lines (try_r FILE OLD NEW), compiled; its
# error or 0, and what the tables say where that matters.
cd "$TMP" || exit 1

try_s() {
    rm -rf sema out; cp -R "$ROOT/spec/swift/sema" sema; mkdir out
    printf '%s\n' "$@" > sema/99-probe.scope
    "$LXC" -n sema "$ROOT/spec/swift/parser" "$ROOT/spec/swift/lexer" swift out > /dev/null 2> err
    status=$?
    sed "s|$TMP/||g; s|$ROOT/||g" err; echo "exit $status"
}

try_r() {
    rm -rf sema out; cp -R "$ROOT/spec/swift/sema" sema; mkdir out
    OLD="$2" NEW="$3" perl -0pi -e 's/\Q$ENV{OLD}\E/$ENV{NEW}/' "sema/$1"
    "$LXC" -n sema "$ROOT/spec/swift/parser" "$ROOT/spec/swift/lexer" swift out > /dev/null 2> err
    status=$?
    sed "s|$TMP/||g; s|$ROOT/||g" err; echo "exit $status"
}

# a string is no word: `except "diag"`, `typed K "self"`, `when 'of'`
try_s 'unfound any diag cannot_find except "diag"'
try_s 'unfound any diag cannot_find except "except" "Foo"'
try_s 'typed Guard "self"'
try_s 'typed Guard "optional"'
# levels end at `around`; expects' clauses at its end
try_r 16-access-signature.scope '  but setter_only
  outermost private_decl fileprivate_decl "private or fileprivate"
' ''
try_s 'expects Guard operands differs opaque_differs'
try_s 'expects Guard value outer in Block'
grep -c '\.with = 2,' out/swift_scope.gen.c
# every `unless` of a fact line
try_s 'fact probe conforms "Sendable" unless a_closure lacks "Copyable" unless a_closure'
# writes: each of its kinds
try_s 'writes assigned first Infix, Ternary with Assign'
grep -c '{.how = 0, .flag = [0-9]*, .node = 7[0-9]' out/swift_scope.gen.c
# conditional: a kind word takes the name after it; a word left without one
try_r 19-conditional.scope 'conditional node IfConfig test' 'conditional node test'
# a rule written once, a second time (sema 3); a clause said twice on a line
try_s 'names keyword'
try_s "$(sed -n '/^memberwise/,/^  diag no_exact_init/p' "$ROOT/spec/swift/sema/15-warnings.scope")"
try_s 'builder result_builder expression "buildX"'
try_r 16-access-signature.scope 'levels private_decl' 'levels default private_decl'
try_s 'conditional node Call'
try_s 'conditional and '"'"'&&'"'"''
# nothing written passed over (sema 4): a measure twice, a witness twice, words after a result,
# a `single` short of as's, an operator spelling past the room
try_s 'rank by plain'
try_r 06-conformance.scope 'witness parameter alias' 'witness parameter parameter alias'
try_s 'when convert alike -> yes cheapest whatever words'
try_r 02-types.scope 'single grapheme scalar' 'single grapheme'
try_r 02-types.scope "'--' decrement_unfound" "'--' decrement_unfound '~~' increment_unfound '^^' increment_unfound '%%' increment_unfound"
try_r 02-types.scope "'--' decrement_unfound" "'--' decrement_unfound '~~' no_such_diag"
# capacities and identities (sema 5): relation name twice, >256 relations, radix pairs/base/prefix
try_s 'relation contains value_type through stored in members by type'
try_s "$(awk 'BEGIN { for (i = 0; i < 255; i++) printf "relation rel_%d value_type through stored in members by type\n", i }')"
try_r 02-types.scope 'radix "0x" "16" "0o" "8" "0b" "2"' 'radix "0x" "16" "0o"'
try_r 02-types.scope 'radix "0x" "16" "0o" "8" "0b" "2"' 'radix "0x" "16" "0o" "eight" "0b" "2"'
try_r 02-types.scope 'radix "0x" "16" "0o" "8" "0b" "2"' 'radix "0x" "16" "0o" "99" "0b" "2"'
try_r 02-types.scope 'radix "0x" "16" "0o" "8" "0b" "2"' 'radix "0x" "16" "0x" "8" "0b" "2"'
