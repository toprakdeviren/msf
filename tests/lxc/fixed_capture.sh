# A capture with proved offsets stays in the DFA; ambiguous boundaries need the matcher.
set -e
cd "$TMP"
"$LXC" "$ROOT/tests/lx/fixed_capture.lx" fixed FIXED .

rules=$(grep -F '.ncaps = 1' fixed.gen.c)
test "$(printf '%s\n' "$rules" | grep -cF '.pat = -1')" -eq 3
printf '%s\n' "$rules" | grep -F '.capture_base = 1' | grep -qF '.capture_end = 2u'
printf '%s\n' "$rules" | grep -F '.capture_base = 2' | grep -qF '.capture_begin = 2u'
printf '%s\n' "$rules" | grep -qF '.capture_begin = 1u, .capture_end = 1u'
test "$(printf '%s\n' "$rules" | grep -cF '.needs_match = 1')" -eq 1
echo 'ok fixed capture offsets and matcher fallback'
