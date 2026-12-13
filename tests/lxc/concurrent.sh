# Two lxc runs to the same NAME and DIR at once (Swift's lexer, ~0.1 s, and lx.lx, a few ms,
# started 0 to 0.15 s later): each writes its own temporary files and the pair is published
# under a lock on DIR, so the folder ends with one run's pair, whole, and nothing else.
cd "$TMP" || exit 1
mkdir swift lx
"$LXC" "$ROOT/spec/swift/lexer" x X swift || exit 1
"$LXC" "$ROOT/spec/formats/lx.lx" x X lx || exit 1
good=0
for delay in 0 0.01 0.02 0.03 0.04 0.05 0.06 0.07 0.08 0.09 0.10 0.11 0.12 0.13 0.14 0.15; do
    mkdir r$delay
    "$LXC" "$ROOT/spec/swift/lexer" x X r$delay & first=$!
    sleep $delay
    "$LXC" "$ROOT/spec/formats/lx.lx" x X r$delay
    wait $first
    files=$(ls r$delay | tr '\n' ' ')
    if [ "$files" = "x.gen.c x.gen.h " ] &&
       { { cmp -s r$delay/x.gen.c swift/x.gen.c && cmp -s r$delay/x.gen.h swift/x.gen.h; } ||
         { cmp -s r$delay/x.gen.c lx/x.gen.c && cmp -s r$delay/x.gen.h lx/x.gen.h; }; }; then
        good=$((good + 1))
    else
        echo "FAIL a delay of $delay s: $files"
    fi
done
echo "$good of 16 runs: one run's pair"
