# A folder read as one text: single-CR line breaks, CR+LF boundary across files, more than 256
# files, and a .scope folder with CR line breaks (same generated C as with LF).
cd "$TMP" || exit 1

# 1. Single-CR folder vs LF folder (also trailing bare CR before a file starting with LF)
mkdir -p cr lf
printf 'lines nl\rpattern nl = U+000A\rtoken word\rtoken eof\r-- five\r' > cr/1.lx
printf '\nmode code\n  eof -> emit nope\n' > cr/2.lx
printf 'lines nl\npattern nl = U+000A\ntoken word\ntoken eof\n-- five\n' > lf/1.lx
printf '\nmode code\n  eof -> emit nope\n' > lf/2.lx

"$LXC" -s cr > /dev/null 2> err; status=$?
cat err; echo "exit $status"
"$LXC" -s lf > /dev/null 2> err; status=$?
cat err; echo "exit $status"

# 2. 301-file folder (past the old 256-part limit)
mkdir -p many
printf 'lines nl\npattern nl = U+000A\ntoken eof\n' > many/000.lx
i=1
while [ "$i" -lt 300 ]; do
    printf -- '-- file %03d\n' "$i" > "many/$(printf '%03d.lx' "$i")"
    i=$((i + 1))
done
printf 'mode code\n  eof -> emit nope\n' > many/300.lx

"$LXC" -s many > /dev/null 2> err; status=$?
cat err; echo "exit $status"

# 3. .scope folder with CR vs LF: where_of / line_of produce identical C
mkdir -p scope_cr scope_lf out_cr out_lf
printf 'lines nl\npattern nl = U+000A\ntoken ident forms quoted\ntoken newline\ntoken eof\nmode code\n  '"'a'+"' -> emit ident\n  nl -> emit newline\n  eof -> emit eof\n' > mini.lx
printf 'leaves ident\nstart file\nrule file -> node File = ident* eof\n' > mini.syntax
printf 'names ident quoted\rdiag d "d"\r' > scope_cr/1.scope
printf 'when convert labels -> no\r' > scope_cr/2.scope
printf 'names ident quoted\ndiag d "d"\n' > scope_lf/1.scope
printf 'when convert labels -> no\n' > scope_lf/2.scope

"$LXC" -n scope_cr mini.syntax mini.lx mini out_cr || exit 1
"$LXC" -n scope_lf mini.syntax mini.lx mini out_lf || exit 1
sed 's/scope_cr/SCOPE/g' out_cr/mini_scope.gen.c > cr.c
sed 's/scope_lf/SCOPE/g' out_lf/mini_scope.gen.c > lf.c
diff -u lf.c cr.c && echo "scope cr/lf identical"
