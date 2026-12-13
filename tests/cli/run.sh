#!/bin/sh
# run.sh MSF OUT: each case of tests/cli/cases.txt (`name<TAB>arguments`) run with the msf at
# MSF, its stdout, its stderr and its exit status into OUT/NAME; a case named sdk-… only when
# build/sdk/macos is there (else `skip NAME`).
msf=$1 out=$2
mkdir -p "$out"
tab=$(printf '\t')
while IFS="$tab" read -r name args; do
  case $name in sdk-*) [ -d build/sdk/macos ] || { echo "skip $name"; continue; } ;; esac
  # shellcheck disable=SC2086 (the arguments are words)
  "$msf" $args > "$out/$name.stdout" 2> "$out/$name.stderr"
  status=$?
  { echo "== stdout"; cat "$out/$name.stdout"; echo "== stderr"; cat "$out/$name.stderr";
    echo "== exit $status"; } > "$out/$name"
  echo "ran $name"
done < tests/cli/cases.txt
