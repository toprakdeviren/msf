# The argument schema is checked when lxc reads the lexer definition.
cd "$TMP" || exit 1
cat > duplicate.lx <<'LX'
lines U+000A
token eof
diag trouble error "{arg} or {arg}"
mode code
  eof -> emit eof
LX
"$LXC" -s duplicate.lx > /dev/null
echo "exit $?"
cat > missing.lx <<'LX'
lines U+000A
token letter
token eof
diag trouble error "bad letter"
mode code
  'x' -> emit letter, diag trouble arg scalar(start)
  eof -> emit eof
LX
"$LXC" -s missing.lx > /dev/null
echo "exit $?"
cat > margin.lx <<'LX'
lines U+000A
token eof
diag single error "indentation differs"
diag several error "lines differ"
margin layout = ' '*
  closer diag single
  differ any diag single lines several
mode code
  eof -> emit eof
LX
"$LXC" -s margin.lx > /dev/null
echo "exit $?"
