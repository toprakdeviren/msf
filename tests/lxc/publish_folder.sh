# The pair is published as one: when either file cannot be replaced (a folder of its name),
# both stay as they were and no temporary file is left. The header goes first, so a code that
# cannot be published puts the old header back (or removes the new one when there was none).
cd "$TMP" || exit 1
spec="$ROOT/spec/formats/lx.lx"
report() {
    sed -E "s|$TMP/||; s/\.[0-9]+\.(tmp|old)/.PID.\1/g" err; echo "exit $1"
    for f in out/*; do
        if [ -d "$f" ]; then echo "$f/"; else echo "$f: $(head -c 5 "$f")"; fi
    done
}
echo "== the header is a folder"
mkdir -p out/lx.gen.h/x; printf 'OLD C\n' > out/lx.gen.c
"$LXC" "$spec" lx LX out 2> err; report $?
rm -rf out
echo "== the code is a folder, the header is a file"
mkdir -p out/lx.gen.c/x; printf 'OLD H\n' > out/lx.gen.h
"$LXC" "$spec" lx LX out 2> err; report $?
rm -rf out
echo "== the code is a folder, there is no header"
mkdir -p out/lx.gen.c/x
"$LXC" "$spec" lx LX out 2> err; report $?
