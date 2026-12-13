#!/usr/bin/env python3
"""run.py MSFDUMP DIR CASE.sh ...: each case's source at N and at 8N units through msfdump, timed.

A case is two files: tests/linear/NAME.sh prints a source of $1 units, and NAME.args holds
msfdump's arguments ({file}: the source, {list}: a list (-l) with it). Work that grows linearly
takes about 8 times as long at 8N, quadratic work about 64 times: a case whose 8N run takes
more than LIMIT times its N run is a FAIL, and so is a run that does not exit with 0. Each size
runs RUNS times and keeps its best time; a run at 8N is stopped at the limit. The sources and
lists go into DIR. Prints `ok   CASE (...)` or `FAIL CASE (...)` for each case; exits 1 when
one failed."""
import os
import subprocess
import sys
import time

N = 2000
GROWTH = 8
LIMIT = 24
RUNS = 3


def write_source(case, units, directory):
    """The case's source of `units` units, and a list with it: their paths."""
    name = os.path.basename(case)[:-len('.sh')]
    source = os.path.join(directory, f'{name}.{units}.swift')
    listing = os.path.join(directory, f'{name}.{units}.txt')
    with open(source, 'wb') as out:
        subprocess.run(['sh', case, str(units)], stdout=out, check=True)
    with open(listing, 'w') as out:
        out.write(source + '\n')
    return source, listing


def best_time(command, timeout):
    """The best of RUNS runs in seconds; None when every run passed the timeout. Raises
    RuntimeError when a run does not exit with 0."""
    best = None
    for _ in range(RUNS):
        start = time.monotonic()
        try:
            done = subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                  timeout=timeout)
        except subprocess.TimeoutExpired:
            continue
        seconds = time.monotonic() - start
        if done.returncode != 0:
            raise RuntimeError(f'exit {done.returncode}')
        best = seconds if best is None else min(best, seconds)
    return best


def run_case(msfdump, directory, case):
    """Whether the case grows linearly; prints its line."""
    with open(case[:-len('.sh')] + '.args') as args_file:
        arguments = args_file.read().split()

    def command_for(units):
        source, listing = write_source(case, units, directory)
        return [msfdump] + [word.replace('{file}', source).replace('{list}', listing)
                            for word in arguments]

    small_command = command_for(N)
    large_command = command_for(GROWTH * N)
    try:
        small = best_time(small_command, None)
        large = best_time(large_command, LIMIT * small)
    except RuntimeError as error:
        print(f'FAIL {case} (msfdump: {error})')
        return False

    if large is None:
        print(f'FAIL {case} ({N}: {small:.3f} s, {GROWTH * N}: over {LIMIT * small:.3f} s, '
              f'over {LIMIT}x)')
        return False

    ratio = large / small
    ok = ratio <= LIMIT
    print(f"{'ok  ' if ok else 'FAIL'} {case} ({N}: {small:.3f} s, {GROWTH * N}: {large:.3f} s, "
          f'{ratio:.1f}x; limit {LIMIT}x)')
    return ok


def main():
    msfdump, directory, cases = sys.argv[1], sys.argv[2], sys.argv[3:]
    os.makedirs(directory, exist_ok=True)
    failed = False
    for case in cases:
        failed |= not run_case(msfdump, directory, case)
    sys.exit(1 if failed else 0)


main()
