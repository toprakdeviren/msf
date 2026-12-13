#!/usr/bin/env python3
"""sweep.py BIN [DIR]: every allocation of each tag (oom.c) failed in turn, per scenario. What
may follow: the output of enough memory, or a stop that says `out of memory`. A crash, a
sanitizer report or other output is bad; prints those and exits 1."""
import os, subprocess, sys, re, collections
BIN = sys.argv[1]
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))  # the repository
S = sys.argv[2] if len(sys.argv) > 2 else 'build'
op = os.path.join(S, 'op.swift')
open(op, 'w').write('precedencegroup Tight { higherThan: MultiplicationPrecedence associativity: right }\ninfix operator <+> : Tight\nlet x = 1 * 2 <+> 3 <+> 4\n')
op_bad = os.path.join(S, 'op_bad.swift')
open(op_bad, 'w').write('precedencegroup CycleA { higherThan: CycleB }\nprecedencegroup CycleB { higherThan: CycleA }\ninfix operator <?> : UnknownGroup\ninfix operator <??> : ' + ('G' * 240) + '\nlet y = 1\n')
op_bad_list = os.path.join(S, 'op_bad.txt')
open(op_bad_list, 'w').write(op_bad + '\n')
mods = os.path.join(S, 'mods.txt')
open(mods, 'w').write('tests/scope/module_a.swift\tm\ntests/scope/module_b.swift\tm\n')
small = os.path.join(S, 'small.txt')
open(small, 'w').write('tests/parse/operators.swift\ntests/scope/names.swift\n' + op + '\n')
scen = {
  'p-regex': ['-p', '--swift', '-e', 'let r = /a b/'],
  'p-regex2': ['-p', '--swift', '-e', 'let r = /a+b/'],
  'p-op': ['-p', '--swift', op],
  'nb-modules': ['-nb', '--swift', '-l', mods],
  'nb-scope': ['-nb', '--swift', '-l', 'tests/scope/list.txt'],
  'pl-small': ['-pl', '--swift', '-l', small],
  'pd-small': ['-pd', '--swift', '-l', small],
  'pd-op-bad': ['-pd', '--swift', '-l', op_bad_list],
  'pb-small': ['-pb', '--swift', '-l', small],
  'pr-small': ['-pr', '--swift', '-l', small],  # MSF_SEMA_DECISIONS: the records, the API's writers
}
env0 = dict(os.environ, LX_JOBS='1', ASAN_OPTIONS='detect_leaks=0')
def run(args, extra):
    e = dict(env0, **extra)
    p = subprocess.run([BIN] + args, env=e, capture_output=True, timeout=120)
    return p.returncode, p.stdout, p.stderr.decode(errors='replace')
def norm(out, args):  # -pb prints times
    if '-pb' in args: return re.sub(rb'[0-9.]+ ms', b'T', out)
    return out
total = collections.Counter(); bad = []
for name, args in scen.items():
    rc0, out0, err0 = run(args, {'OOM_COUNT': '1'})
    m = re.search(r'lexer=(\d+) parser=(\d+) scope=(\d+) driver=(\d+)', err0)
    counts = dict(zip(['OOM_LEXER', 'OOM_PARSER', 'OOM_SCOPE', 'OOM_DRIVER'], map(int, m.groups())))
    for tag, n in counts.items():
        for k in range(1, n + 1):
            rc, out, err = run(args, {tag: str(k)})
            if 'ERROR: AddressSanitizer' in err or 'runtime error' in err or rc < 0 or rc > 128:
                kind = 'CRASH'
            elif rc == rc0 and norm(out, args) == norm(out0, args):
                kind = 'same'
            elif rc != 0 and 'out of memory' in err:
                kind = 'oom-stop'
            else:
                kind = 'WRONG'
            total[kind] += 1
            if kind in ('CRASH', 'WRONG'):
                bad.append((name, tag, k, rc, kind, err.strip().splitlines()[-1:] if err.strip() else ''))
    print(f'{name}: counts {counts}', flush=True)
print(dict(total))
for b in bad[:40]: print('BAD', b)
print(len(bad), 'bad')
sys.exit(1 if bad else 0)
