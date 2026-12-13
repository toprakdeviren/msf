# Each entry of a spec folder (hidden ones left out) is a file: a folder in it, or a FIFO, is
# refused by its name, and a FIFO is never opened, so lxc does not wait for a writer; a single
# FIFO path too. (A subfolder said `cannot read sub/zz`; a FIFO blocked lxc in fopen.)
cd "$TMP" || exit 1
mkdir sub fifo
for folder in sub fifo; do
    printf 'lines nl\ntoken word\ntoken eof\npattern nl = U+000A\n' > $folder/1.lx
    printf "mode code\n  'a' -> emit word\n  nl -> emit word\n  eof -> emit eof\n" > $folder/2.lx
done
mkdir sub/zz
mkfifo fifo/3.lx
run() {
    perl -e 'alarm 10; exec @ARGV' "$@" > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}
run "$LXC" -s sub
run "$LXC" -s fifo
run "$LXC" -s fifo/3.lx
rmdir sub/zz
run "$LXC" -s sub
