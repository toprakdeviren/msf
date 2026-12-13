# A range is written from low to high, wherever it is: a class item, a code point or byte range
# in a pattern, a repeat's `{n..m}`. A U+XXXX is a Unicode scalar: at most U+10FFFF, not a
# surrogate. Each is refused where it is written. (Only the class item was: `0x7A..0x61` matched
# nothing, `'a'{3..1}` was exactly 3, `U+005A..U+0041` and `U+110000` died in the Decoder at the
# rule's line without a file, `U+D800` was an empty class, `U+100000061` was 'a'.)
cd "$TMP" || exit 1
lx() {
    printf "$1" > spec.lx
    "$LXC" -s spec.lx > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
lx "mode code\n  0x7A..0x61 -> emit x\n"
lx "mode code\n  U+005A..U+0041 -> emit x\n"
lx "mode code\n  'a'{3..1} -> emit x\n"
lx "class c = 'z'..'a'\n"
lx "class c = U+D800\n"
lx "mode code\n  U+D7FF..U+DFFF -> emit x\n"
lx "class c = U+110000\n"
lx "mode code\n  U+100000061 -> emit x\n"
