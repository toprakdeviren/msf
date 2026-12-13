#!/bin/sh
# End-to-end Swift observable solver-rollback reproducers.
# Runs msfdump (-pd diagnostics and -pt expression types) on each valid-Swift reproducer and
# checks the expected swiftc-matching result. Exits non-zero while any reproducer still fails.
set -eu

MSFDUMP="$1"
SDK="$2"
OUT="$3"
mkdir -p "$OUT"

if [ ! -d "$SDK" ]; then
    echo "skip [B] Swift rollback reproducers (no $SDK)"
    exit 0
fi

passed=0
failed=0

run_case() {
    name="$1"
    file="$2"
    expect_line="$3"
    expect_type="$4"

    echo "$file" > "$OUT/$name.list"
    LX_SDK="$SDK" "$MSFDUMP" -pd --swift -l "$OUT/$name.list" > "$OUT/$name.diags" 2>&1
    LX_SDK="$SDK" "$MSFDUMP" -pt --swift -l "$OUT/$name.list" > "$OUT/$name.types" 2>&1

    diags=$(grep -v '^== ' "$OUT/$name.diags" || true)
    got_type=$(grep "^$expect_line" "$OUT/$name.types" | head -1 | awk '{print $2}' || true)

    if [ -z "$diags" ] && [ "$got_type" = "$expect_type" ]; then
        echo "ok   [B] $name"
        passed=$((passed + 1))
    else
        first_diag=$(printf '%s\n' "$diags" | head -1)
        echo "FAIL [B] $name: expected 0 diags & type '$expect_type' at $expect_line, got type '${got_type:-<none>}'${first_diag:+; diag: $first_diag}"
        failed=$((failed + 1))
    fi
}

run_case B1_unselected_twin_reuse \
    tests/solve/b1_unselected_twin_reuse.swift "32:25-32:27 " "Inner<Int>"

# Note: bare generic static associatedtype evaluation is covered separately in
# tests/sema/bare_generic_assoc_equate.swift.

run_case B3_wrapper_init_leak \
    tests/solve/b3_wrapper_init_leak.swift "18:33-18:33 " "Published<Int>"

# B4: Candidate evaluation order independence (double-first vs float-first)
echo tests/solve/b4_order_double_first.swift > "$OUT/b4a.list"
echo tests/solve/b4_order_float_first.swift > "$OUT/b4b.list"
LX_SDK="$SDK" "$MSFDUMP" -pd --swift -l "$OUT/b4a.list" > "$OUT/b4a.diags" 2>&1
LX_SDK="$SDK" "$MSFDUMP" -pd --swift -l "$OUT/b4b.list" > "$OUT/b4b.diags" 2>&1
LX_SDK="$SDK" "$MSFDUMP" -pt --swift -l "$OUT/b4a.list" > "$OUT/b4a.types" 2>&1
LX_SDK="$SDK" "$MSFDUMP" -pt --swift -l "$OUT/b4b.list" > "$OUT/b4b.types" 2>&1
diags_a=$(grep -v '^== ' "$OUT/b4a.diags" || true)
diags_b=$(grep -v '^== ' "$OUT/b4b.diags" || true)
ty_a=$(grep '^19:17-19:17 ' "$OUT/b4a.types" | head -1 | awk '{print $2}' || true)
ty_b=$(grep '^19:17-19:17 ' "$OUT/b4b.types" | head -1 | awk '{print $2}' || true)
if [ -z "$diags_a" ] && [ -z "$diags_b" ] && [ "$ty_a" = "Published<Int>" ] && [ "$ty_b" = "Published<Int>" ]; then
    echo "ok   [B] B4_candidate_order_independence"
    passed=$((passed + 1))
else
    echo "FAIL [B] B4_candidate_order_independence: expected 0 diags & both 'Published<Int>', got double-first='${ty_a:-<none>}' vs float-first='${ty_b:-<none>}'"
    failed=$((failed + 1))
fi

echo "Layer B summary: $passed ok, $failed FAIL"
[ "$failed" -eq 0 ]
