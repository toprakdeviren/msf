# lxc writes DIR/NAME.gen.c and DIR/NAME.gen.h, nothing else; a folder that is not there is an
# error, not a file of that name. (Run from the checkout: the files' first line names the spec.)
cd "$ROOT" || exit 1
"$LXC" spec/formats/lx.lx lx LX "$TMP/missing" > "$TMP/err" 2>&1; status=$?
sed -E "s|$TMP/||; s/\.[0-9]+\.(tmp|old)/.PID.\1/g" "$TMP/err"; echo "exit $status"
mkdir "$TMP/out" && "$LXC" spec/formats/lx.lx lx LX "$TMP/out"; echo "exit $?"
ls "$TMP/out"
cmp -s "$TMP/out/lx.gen.c" tools/lxc/boot/lx.gen.c && echo "lx.gen.c is boot's"
cmp -s "$TMP/out/lx.gen.h" tools/lxc/boot/lx.gen.h && echo "lx.gen.h is boot's"
