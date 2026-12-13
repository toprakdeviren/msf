# `rescan` is a rule-level cursor policy and cannot have a condition.
cd "$TMP" || exit 1
cat > spec.lx << 'EOF'
lines nl
pattern nl = U+000A
token x
token y
token newline
token eof
mode code
  'a' -> emit x, rescan if after is 'z'
  'b' -> emit y
  nl -> emit newline
  eof -> emit eof
EOF
"$LXC" -s spec.lx > /dev/null 2> err; status=$?
cat err; echo "exit $status"
