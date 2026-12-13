# Shared DFA where another mode (`other`) keeps `'a'+` alive while `code` only accepts `'a'`
#. A unit is 8 `'a'` characters on one line.
awk -v n="$1" 'BEGIN { for (i = 0; i < n; i++) printf "aaaaaaaa"; printf "\n" }'
