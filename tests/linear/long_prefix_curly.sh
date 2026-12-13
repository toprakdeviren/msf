# Repeated curly-quote and straight-quote pairs on one line.
awk -v n="$1" 'BEGIN { printf "let s = "; for (i = 0; i < n; i++) printf "\342\200\234\""; printf "\n" }'
