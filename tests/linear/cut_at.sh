# Repeated `cut_at` triggers on one long line.
awk -v n="$1" 'BEGIN { printf "let x = 1"; for (i = 0; i < n * 2; i++) printf " +<#"; printf "\n" }'
