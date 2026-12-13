# A file that cannot be written whole (the file size limit, its signal ignored: write fails with
# EFBIG) leaves the old pair and no temporary file. The limit (ulimit -f 40: 20 or 40 KB, by the
# shell's block) is under lx.lx's code (89 KB) and over its header (2 KB).
cd "$TMP" || exit 1
mkdir out
printf 'OLD C\n' > out/lx.gen.c; printf 'OLD H\n' > out/lx.gen.h
(trap '' XFSZ; ulimit -f 40; "$LXC" "$ROOT/spec/formats/lx.lx" lx LX out) 2> err; status=$?
sed -E "s|$TMP/||; s/\.[0-9]+\.(tmp|old)/.PID.\1/g" err; echo "exit $status"
ls out; cat out/lx.gen.c out/lx.gen.h
