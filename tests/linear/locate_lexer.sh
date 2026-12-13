# A lexer diagnostic on every line (a control byte), through msfdump's lexer mode: each
# diagnostic's place once cost a count from byte 0.
awk -v n="$1" 'BEGIN { for (i = 0; i < n; i++) printf "let a = 1\001\n" }'
