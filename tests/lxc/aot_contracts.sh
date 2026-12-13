# AOT table contract tests for lxc -n:
#   1. optional_place_unwraps respects first-match shadowing by unconditional `-> no`.
#   2. subject_lacks_modes tracks `but <lacks_fact>` clauses (not only positive facts).
#   3. selector_bits is compacted via selector_bit_row (fewer words than 3 * nselectors).
#   4. More than 64 checks succeed (MSF_SEMA_MAX_CHECKS = 256).
#   5. redeclare with > 32 words is rejected at load time.
cd "$ROOT" || exit 1

mkdir -p "$TMP/base" "$TMP/out1" "$TMP/out2" "$TMP/out3" "$TMP/out4"
cp -R spec/swift/sema "$TMP/spec1"

# 1. Shadowing `when convert` with unconditional `-> no` before `want optional -> unwrap`
python3 - "$TMP/spec1" <<'PY'
import glob, sys
root = sys.argv[1]
for p in sorted(glob.glob(root + "/*.scope")):
    txt = open(p).read()
    needle = "when convert want optional -> unwrap"
    if needle in txt:
        txt = txt.replace(needle, "when convert -> no\n" + needle, 1)
        open(p, "w").write(txt)
        break
PY
"$LXC" -n "$TMP/spec1" spec/swift/parser spec/swift/lexer t1 "$TMP/out1"
echo "shadow exit $?"
grep -E "\.optional_place_unwraps =" "$TMP/out1/t1_scope.gen.c" | tr -d ' ,'

# 2. `check decls` with `but unsendable_type` activates subject_lacks_modes[3]
cp -R spec/swift/sema "$TMP/spec2"
cat >> "$TMP/spec2/99-test.scope" <<'EOF'
check decls global_actor_attribute
  but unsendable_type -> member_unwrap
EOF
"$LXC" -n "$TMP/spec2" spec/swift/parser spec/swift/lexer t2 "$TMP/out2"
echo "but-lacks exit $?"
grep -E "\.subject_lacks_modes =" "$TMP/out2/t2_scope.gen.c" | sed 's/^ *//'

# 3. selector_bits compaction check on swift tables
python3 - "$TMP/out2/t2_scope.gen.c" <<'PY'
import re, sys
txt = open(sys.argv[1]).read()
nbits = int(re.search(r"\.nselector_bits = (\d+)", txt).group(1))
nsels = int(re.search(r"\.nselectors = (\d+)", txt).group(1))
nrows = int(re.search(r"\.nselector_bit_row = (\d+)", txt).group(1))
print("compacted:", nbits < 3 * nsels and nrows == nsels)
PY

# 4. > 64 checks (62 + 5 = 67) succeed
cp -R spec/swift/sema "$TMP/spec3"
cat >> "$TMP/spec3/99-many.scope" <<'EOF'
check decls global_actor_attribute
  -> none
check decls global_actor_attribute
  -> none
check decls global_actor_attribute
  -> none
check decls global_actor_attribute
  -> none
check decls global_actor_attribute
  -> none
EOF
"$LXC" -n "$TMP/spec3" spec/swift/parser spec/swift/lexer t3 "$TMP/out3"
echo "many-checks exit $?"

# 5. redeclare with 33 words is rejected
cp -R spec/swift/sema "$TMP/spec4"
cat >> "$TMP/spec4/99-redecl.scope" <<'EOF'
redeclare Func diag member_unwrap words 'w01' 'w02' 'w03' 'w04' 'w05' 'w06' 'w07' 'w08' 'w09' 'w10' 'w11' 'w12' 'w13' 'w14' 'w15' 'w16' 'w17' 'w18' 'w19' 'w20' 'w21' 'w22' 'w23' 'w24' 'w25' 'w26' 'w27' 'w28' 'w29' 'w30' 'w31' 'w32' 'w33'
EOF
"$LXC" -n "$TMP/spec4" spec/swift/parser spec/swift/lexer t4 "$TMP/out4" > "$TMP/err4" 2>&1; st=$?
echo "redecl-33 exit $st"
grep -o "more than 32 redeclare words" "$TMP/err4"

# 6. table_fingerprint changes when a `when convert` rule changes
mkdir -p "$TMP/out5a" "$TMP/out5b"
cp -R spec/swift/sema "$TMP/spec5"
"$LXC" -n spec/swift/sema spec/swift/parser spec/swift/lexer t5a "$TMP/out5a"
python3 - "$TMP/spec5" <<'PY'
import glob, sys
root = sys.argv[1]
for p in sorted(glob.glob(root + "/*.scope")):
    txt = open(p).read()
    needle = "when convert alike -> yes"
    if needle in txt:
        txt = txt.replace(needle, "when convert alike -> no", 1)
        open(p, "w").write(txt)
        break
PY
"$LXC" -n "$TMP/spec5" spec/swift/parser spec/swift/lexer t5b "$TMP/out5b"
fp_a=$(grep -E "\.table_fingerprint =" "$TMP/out5a/t5a_scope.gen.c" | tr -d ' ,')
fp_b=$(grep -E "\.table_fingerprint =" "$TMP/out5b/t5b_scope.gen.c" | tr -d ' ,')
test "$fp_a" != "$fp_b" && echo "fingerprint-changed: True" || echo "fingerprint-changed: False"

# 7. Two-line `again` (named + general) is accepted
mkdir -p "$TMP/out6"
cp -R spec/swift/sema "$TMP/spec6"
cat >> "$TMP/spec6/99-again.scope" <<'EOF'
again diag member_unwrap
EOF
"$LXC" -n "$TMP/spec6" spec/swift/parser spec/swift/lexer t6 "$TMP/out6"
echo "again-both exit $?"

# 8. > 32 synthesizes rules rejected
mkdir -p "$TMP/out7"
cp -R spec/swift/sema "$TMP/spec7"
python3 - "$TMP/spec7/99-synth.scope" <<'PY'
import sys
with open(sys.argv[1], "w") as f:
    for i in range(35):
        f.write(f'synthesizes "SynthP{i}" in \'struct\' members\n')
PY
"$LXC" -n "$TMP/spec7" spec/swift/parser spec/swift/lexer t7 "$TMP/out7" > "$TMP/err7" 2>&1; st=$?
echo "synth-35 exit $st"
grep -o "more than 32 synthesizes rules" "$TMP/err7"

# 9. No unreferenced non-count fields remain in MsfSemaTables
python3 - <<'PY'
import glob, re

hdr = open("src/internal/msf/sema_tables.h").read()
pos = hdr.index("} MsfSemaTables;")
start = hdr.rindex("typedef struct {", 0, pos)
body = hdr[start + len("typedef struct {"):pos]
body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
out, depth = [], 0
for ch in body:
    if ch == "{":
        depth += 1
    elif ch == "}":
        depth -= 1
    elif depth == 0:
        out.append(ch)
top = "".join(out)
fields = []
for stmt in top.split(";"):
    stmt = stmt.strip()
    if not stmt:
        continue
    for part in stmt.split(","):
        part = re.sub(r"\[.*?\]", "", part).strip()
        toks = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", part)
        if toks:
            fields.append(toks[-1])

corpus = ""
for pat in ["src/**/*.c", "src/**/*.h", "cli/**/*.c", "tools/msfdump/**/*.c"]:
    for p in glob.glob(pat, recursive=True):
        corpus += "\n" + open(p).read()

dead = [f for f in fields if not f.startswith("n") and not re.search(r"(?:->|\.)" + re.escape(f) + r"\b", corpus)]
print("dead-fields:", len(dead))
for f in dead:
    print("  dead:", f)
PY

# 10. check_needed_flags closes `reset once A for B` dependency
mkdir -p "$TMP/out8"
cp -R spec/swift/sema "$TMP/spec8"
cat >> "$TMP/spec8/99-reset-closure.scope" <<'EOF'
reset once initializing for protocol_extension
check nodes global_actor_attribute
  protocol_extension -> none
EOF
"$LXC" -n "$TMP/spec8" spec/swift/parser spec/swift/lexer t8 "$TMP/out8"
echo "b1-reset-closure exit $?"
python3 - "$TMP/out8/t8_scope.gen.c" <<'PY'
import re, sys
txt = open(sys.argv[1]).read()
m_mask = re.search(r"\.reset_once_mask = \{\{([^}]+)\}\}", txt)
mask_words = [int(x.strip().rstrip("uUlL"), 16) for x in m_mask.group(1).split(",")]
m_arr = re.search(r"static const MsfSemaFlags check_needed_flags\[\d+\] = \{(.*?)\};", txt, re.S)
entries = re.findall(r"\{\{([^}]+)\}\}", m_arr.group(1))
last_words = [int(x.strip().rstrip("uUlL"), 16) for x in entries[-1].split(",")]
overlap = any((a & b) != 0 for a, b in zip(mask_words, last_words))
print("b1-overlap:", overlap)
PY

# 11. Conditional unfound rule preserves fallthrough to `unfound any` in CSR
mkdir -p "$TMP/out9"
cp -R spec/swift/sema "$TMP/spec9"
python3 - "$TMP/spec9/05-unfound.scope" <<'PY'
import sys
p = sys.argv[1]
txt = open(p).read()
needle = "unfound any"
assert needle in txt
txt = txt.replace(needle, 'unfound Call diag member_unwrap except "foo"\n' + needle, 1)
open(p, "w").write(txt)
PY
"$LXC" -n "$TMP/spec9" spec/swift/parser spec/swift/lexer t9 "$TMP/out9"
echo "b2-unfound exit $?"
python3 - "$TMP/out9/t9_scope.gen.c" <<'PY'
import re, sys
txt = open(sys.argv[1]).read()
m_offs = re.search(r"static const uint32_t unfound_offs\[\d+\] = \{(.*?)\};", txt, re.S)
offs = [int(x) for x in re.findall(r"\d+", m_offs.group(1))]
m_rules = re.search(r"static const int32_t unfound_rules\[\d+\] = \{(.*?)\};", txt, re.S)
rules = [int(x) for x in re.findall(r"-?\d+", m_rules.group(1))]
m_unf = re.search(r"static const MsfSemaUnfound unfounds\[\d+\] = \{(.*?)\};", txt, re.S)
unf_lines = [l for l in m_unf.group(1).splitlines() if l.strip().startswith("{")]
wildcards = {i for i, l in enumerate(unf_lines) if ".node = -1" in l}
has_multi = any((offs[k + 1] - offs[k] >= 2) and (rules[offs[k + 1] - 1] in wildcards) for k in range(len(offs) - 1))
print("b2-fallthrough:", has_multi)
PY

# 12. > 64 context flags succeed with 128-bit MsfSemaFlags
mkdir -p "$TMP/out10"
cp -R spec/swift/sema "$TMP/spec10"
python3 - "$TMP/spec10/99-many-flags.scope" <<'PY'
import sys
with open(sys.argv[1], "w") as f:
    for i in range(40):
        f.write(f"context extra_flag_{i:02d} in Block\n")
    f.write("check nodes global_actor_attribute\n  extra_flag_39 -> none\n")
PY
"$LXC" -n "$TMP/spec10" spec/swift/parser spec/swift/lexer t10 "$TMP/out10"
echo "flags-over-64 exit $?"

# 13. Duplicate `step ... member` rule is rejected
mkdir -p "$TMP/out11"
cp -R spec/swift/sema "$TMP/spec11"
cat >> "$TMP/spec11/99-dup-step.scope" <<'EOF'
step Member member name itself 'self'
EOF
"$LXC" -n "$TMP/spec11" spec/swift/parser spec/swift/lexer t11 "$TMP/out11" > "$TMP/err11" 2>&1; st=$?
echo "dup-member-step exit $st"
grep -o "more than one \`step ... member\` rule" "$TMP/err11"

# 14. Duplicate `levels` fact is rejected
mkdir -p "$TMP/out12"
cp -R spec/swift/sema "$TMP/spec12"
python3 - "$TMP/spec12" <<'PY'
import glob, sys
for p in sorted(glob.glob(sys.argv[1] + "/*.scope")):
    txt = open(p).read()
    if "levels " in txt:
        txt = txt.replace('levels ', 'levels private_decl "private" "a private" ', 1)
        open(p, "w").write(txt)
        break
PY
"$LXC" -n "$TMP/spec12" spec/swift/parser spec/swift/lexer t12 "$TMP/out12" > "$TMP/err12" 2>&1; st=$?
echo "dup-level exit $st"
grep -o "levels: duplicate level fact" "$TMP/err12"
