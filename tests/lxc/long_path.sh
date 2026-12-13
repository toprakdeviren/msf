# A long output folder (./ repeated, a valid path) is written in full or refused: never cut. Two
# lengths: the pair's paths over macOS's PATH_MAX (1024) but under Linux's (4096), and over
# both. Either the run fails (exit 2) and the old pair stays, or it succeeds and the pair is
# what a short folder gets; nothing else is written. Which one depends on the system, so `ok`
# is printed for both, and the details otherwise.
cd "$TMP" || exit 1
mkdir out reference
"$LXC" "$ROOT/spec/formats/lx.lx" lx LX reference || exit 1
for repeat in 505 2100; do
    printf 'OLD C\n' > out/lx.gen.c
    printf 'OLD H\n' > out/lx.gen.h
    dir=$(awk -v n=$repeat 'BEGIN { for (i = 0; i < n; i++) printf "./"; print "out" }')
    "$LXC" "$ROOT/spec/formats/lx.lx" lx LX "$dir" 2> err; status=$?
    files=$(ls out | tr '\n' ' ')
    if [ $status = 2 ] && [ "$(cat out/lx.gen.c)" = "OLD C" ] && [ "$(cat out/lx.gen.h)" = "OLD H" ] &&
       [ "$files" = "lx.gen.c lx.gen.h " ]; then
        echo "ok   ${#dir} characters"
    elif [ $status = 0 ] && cmp -s out/lx.gen.c reference/lx.gen.c &&
         cmp -s out/lx.gen.h reference/lx.gen.h && [ "$files" = "lx.gen.c lx.gen.h " ]; then
        echo "ok   ${#dir} characters"
    else
        echo "FAIL ${#dir} characters: exit $status, files: $files"
    fi
done
