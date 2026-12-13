# Long `#` prefix scanned and rejected at every position.
awk -v n="$1" 'BEGIN { printf "let x = "; for (i = 0; i < n * 2; i++) printf "#"; printf "\n" }'
