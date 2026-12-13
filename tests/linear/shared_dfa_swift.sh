# Swift's `interp_line` shares a DFA with `code`: `curly_code` allows `'` while `curly_interp`
# excludes it (`curly_text_interp = curly_text without ('"' | "'")`). Without per-mode live
# state bitmaps, each `“'x` in an interpolation scanned to the end of the line.
awk -v n="$1" 'BEGIN {
  printf "let x = \"\\("
  for (i = 0; i < n; i++) printf "\342\200\234\x27x\342\200\234\x27x\342\200\234\x27x\342\200\234\x27x"
  printf ")\"\n"
}'
