# Unmatched outer closers `}` over many open `(` must stay linear in find_partners.
awk -v n="$1" 'BEGIN { for (i = 0; i < n; i++) print "( ;"; for (i = 0; i < n; i++) print "}" }'
