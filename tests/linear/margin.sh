# Non-matching closing margin line with a long valid suffix.
awk -v n="$1" 'BEGIN { printf "let s = \"\"\"\nabc\nX"; for (i = 0; i < n * 10; i++) printf " "; printf "\"\"\"\n" }'
