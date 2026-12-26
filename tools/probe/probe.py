#!/usr/bin/env python3
"""Probe addr2line.exe with random addresses in binaries, against llvm-symbolizer.

See tools/probe/README.md.
"""


import argparse
import collections
import json
import os
import random
import re
import statistics
import struct
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor


ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

IMAGE_FILE_MACHINE_I386 = 0x14c
IMAGE_FILE_MACHINE_AMD64 = 0x8664
IMAGE_SCN_MEM_EXECUTE = 0x20000000

ARCHES = {IMAGE_FILE_MACHINE_AMD64: 'x86_64', IMAGE_FILE_MACHINE_I386: 'i686'}

CHUNK = 1000
TIMEOUT = 300


# PE files

def parse_pe(path):
    """Return (machine, image base, [(rva, size)] of executable sections), or None."""
    with open(path, 'rb') as f:
        data = f.read(4096)
    if len(data) < 0x40 or data[:2] != b'MZ':
        return None
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        return None
    machine, nsec, _, _, _, optsize, _ = struct.unpack_from('<HHIIIHH', data, pe + 4)
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    if magic == 0x20b:
        base = struct.unpack_from('<Q', data, opt + 24)[0]
    else:
        base = struct.unpack_from('<I', data, opt + 28)[0]
    secs = []
    s = opt + optsize
    for i in range(nsec):
        if s + 40 * (i + 1) > len(data):
            break
        _, vsize, va, _, _, _, _, _, _, chars = struct.unpack_from('<8sIIIIIIHHI', data, s + 40 * i)
        if chars & IMAGE_SCN_MEM_EXECUTE:
            secs.append((va, max(vsize, 1)))
    return machine, base, secs


def find_binaries(install):
    files, skipped = [], []
    for d, dirs, names in os.walk(install):
        dirs[:] = sorted(x for x in dirs if x != '.debug')
        for n in sorted(names):
            if not n.lower().endswith(('.exe', '.dll', '.pyd')):
                continue
            p = os.path.join(d, n)
            if os.path.islink(p):
                continue
            pe = parse_pe(p)
            if pe is None:
                skipped.append((p, 'not PE'))
            elif pe[0] not in ARCHES:
                skipped.append((p, 'machine 0x%x' % pe[0]))
            elif not pe[2]:
                skipped.append((p, 'no executable section'))
            else:
                files.append((p, os.path.getsize(p)) + pe)
    return files, skipped


# Running addr2line and llvm-symbolizer

def winpath(prefix, p):
    drive_c = os.path.join(prefix, 'drive_c') + os.sep
    if p.startswith(drive_c):
        return 'C:\\' + p[len(drive_c):].replace('/', '\\')
    # Wine maps Z: to the root of the file system by default
    return 'Z:' + p.replace('/', '\\')


def wine_env(cfg, path, sympath):
    env = dict(os.environ, WINEPREFIX=cfg['wineprefix'], WINEDEBUG='-all',
               _NT_SYMBOL_PATH=winpath(cfg['wineprefix'], os.path.dirname(path)) if sympath else '')
    if cfg['dbghelp'] == 'native':
        env['WINEDLLOVERRIDES'] = 'dbghelp,dbgcore=n'
    return env


def run_ours(cfg, path, machine, rvas, sympath):
    env = wine_env(cfg, path, sympath)
    out, runs = [], []
    for i in range(0, len(rvas), CHUNK):
        chunk = rvas[i:i + CHUNK]
        cmd = [cfg['wine'], cfg['addr2line'][ARCHES[machine]], '-f', '-C', '-e',
               winpath(cfg['wineprefix'], path)] + ['0x%x' % r for r in chunk]
        # Not pipes, as the first Wine process starts Wine's services, which
        # inherit them, and keep them open until the last Wine process exits
        with tempfile.TemporaryFile() as fo, tempfile.TemporaryFile() as fe:
            t = time.time()
            try:
                rc = subprocess.run(cmd, env=env, stdout=fo, stderr=fe, timeout=TIMEOUT).returncode
            except subprocess.TimeoutExpired:
                rc = 'timeout'
            dt = time.time() - t
            fo.seek(0)
            fe.seek(0)
            so, se = fo.read(), fe.read()
        lines = so.decode('utf-8', 'replace').splitlines()
        for j in range(len(chunk)):
            out.append([lines[2 * j], lines[2 * j + 1]] if 2 * j + 1 < len(lines) else None)
        se = se.decode('utf-8', 'replace')
        se = '\n'.join(l for l in se.splitlines() if 'symbol server not loaded' not in l)
        runs.append({'rc': rc, 'time': dt, 'n': len(chunk), 'stderr': se[-2000:]})
    return out, runs


def symbolize(cfg, path, addrs, inlines):
    """Return llvm-symbolizer's frames for each address: [function, location, ...]."""
    cmd = [cfg['symbolizer'], '--no-debuginfod', '--demangle', '-f', '--obj=' + path]
    if not inlines:
        cmd.append('--no-inlines')
    p = subprocess.run(cmd, input=''.join('0x%x\n' % a for a in addrs),
                       capture_output=True, text=True, errors='replace', timeout=1200)
    blocks = [b.split('\n') for b in p.stdout.strip('\n').split('\n\n')]
    return [blocks[j] if j < len(blocks) else [] for j in range(len(addrs))]


def run_ref(cfg, path, base, rvas):
    return [b[:2] if len(b) >= 2 else None for b in symbolize(cfg, path, [base + r for r in rvas], False)]


# Classifying

def norm_func(f):
    f = f.strip()
    if f in ('??', ''):
        return None
    f = re.sub(r'\(.*$', '', f)
    f = re.sub(r'^_+', '', f)
    f = re.sub(r'@\d+$', '', f)
    return f


def norm_loc(l, ours):
    l = l.strip()
    if ours:
        m = re.match(r'^(.*):(\d+)$', l)
    else:
        m = re.match(r'^(.*):(\d+):\d+$', l) or re.match(r'^(.*):(\d+)$', l)
    if not m or m.group(1) == '??':
        return None
    return (m.group(1).replace('\\', '/').rsplit('/', 1)[-1].lower(), int(m.group(2)))


def classify(o, r):
    if o is None:
        return 'crash'
    if r is None:
        return 'ref_failed'
    of, rf = norm_func(o[0]), norm_func(r[0])
    ol, rl = norm_loc(o[1], True), norm_loc(r[1], False)
    rl0 = rl is not None and rl[1] == 0
    if of is None and rf is not None:
        return 'func_missing'
    if of is not None and rf is None:
        fcls = 'func_extra'
    elif of != rf:
        fcls = 'func_mismatch'
    else:
        fcls = None
    if ol is None and rl is not None and not rl0:
        lcls = 'line_missing'
    elif ol is not None and rl is None:
        lcls = 'line_extra'
    elif ol is not None and rl0:
        lcls = 'line_ref0'
    elif ol is not None and rl is not None and ol != rl:
        lcls = 'line_file_mismatch' if ol[0] != rl[0] else 'line_mismatch'
    else:
        lcls = None
    if fcls and lcls:
        return fcls + '+' + lcls
    return fcls or lcls or 'ok'


def refine(a):
    """Classify an answer, naming the differences that are expected."""
    c = classify(a['ours'], a['ref'])
    o, r = a['ours'], a['ref']
    if c in ('func_extra', 'func_extra+line_extra') and r == ['??', '??:0:0'] and o and o[1] == '??:?':
        return 'expected:export_only'
    if c == 'line_ref0':
        return 'expected:ref_line0'
    return c


def strip_groups(s, o, c):
    out, depth = [], 0
    for ch in s:
        if ch == o:
            depth += 1
        elif ch == c and depth:
            depth -= 1
        elif not depth:
            out.append(ch)
    return ''.join(out)


def base_name(name):
    """The bare function name: no return type, template arguments, parameters or scope."""
    n = name.replace('(anonymous namespace)', 'anon')
    n = re.sub(r'operator\s*(<<|>>|<=|>=|<|>|\(\))',
               lambda m: 'operator' + {'<<': 'LSH', '>>': 'RSH', '<=': 'LE', '>=': 'GE',
                                       '<': 'LT', '>': 'GT', '()': 'CALL'}[m.group(1)], n)
    n = re.sub(r"`[^']*'", '', n)
    n = strip_groups(n, '<', '>')
    n = strip_groups(n, '(', ')')
    n = n.strip().split()[-1] if n.strip() else ''
    parts = [p for p in n.split('::') if p]
    return parts[-1] if parts else ''


def no_line(loc, ours):
    if ours:
        return loc.startswith('??')
    m = re.match(r'^.*:(\d+)(?::\d+)?$', loc)
    return loc.startswith('??') or (m is not None and int(m.group(1)) == 0)


def explain(a, frames):
    """Explain a mismatch by the reference's inline frames, innermost first."""
    pairs = [(frames[i], frames[i + 1]) for i in range(0, len(frames) - 1, 2)]
    nf = [(norm_func(f), norm_loc(l, False)) for f, l in pairs]
    of, ol = norm_func(a['ours'][0]), norm_loc(a['ours'][1], True)
    fi = [i for i, f in enumerate(nf) if f[0] == of]
    if not nf:
        return 'ref_empty'
    if (of, ol) == nf[-1]:
        return 'outermost_frame'
    if (of, ol) in nf:
        return 'some_frame'
    if fi and fi[-1] == len(nf) - 1 and ol is not None and ol == nf[0][1]:
        return 'outer_func_inner_line'
    if fi:
        return 'func_in_frames_line_other'
    ob = base_name(a['ours'][0])
    bases = [base_name(f) for f, _ in pairs]
    if ob and ob == bases[-1]:
        return 'outermost_frame_by_base_name'
    if ob and ob in bases:
        return 'some_frame_by_base_name'
    if no_line(a['ours'][1], True) and all(no_line(l, False) for _, l in pairs):
        return 'no_line_either'
    if a['ours'][0].startswith('_Z'):
        return 'ours_mangled'
    if any(f.startswith('_Z') for f, _ in pairs):
        return 'ref_mangled'
    if ol is not None and ol in [l for _, l in nf]:
        return 'same_line_as_a_frame'
    return 'unexplained'


# Commands

def cmd_run(args):
    cfg = config(args)
    install = os.path.abspath(args.install)
    os.makedirs(args.out, exist_ok=True)
    files, skipped = find_binaries(install)
    if args.limit:
        files = files[:args.limit]
    if not files:
        sys.exit('no x86_64 or i686 binaries in %s' % install)
    total = sum(f[1] for f in files)
    rng = random.Random(args.seed)
    plan = []
    for p, size, machine, base, secs in files:
        n = max(1, round(args.avg * len(files) * size / total))
        span = sum(s[1] for s in secs)
        rvas = []
        for _ in range(n):
            x = rng.randrange(span)
            for va, vs in secs:
                if x < vs:
                    rvas.append(va + x)
                    break
                x -= vs
        plan.append((p, size, machine, base, rvas))

    meta = dict(cfg, install=install, sympath=args.sympath, avg=args.avg, seed=args.seed)
    with open(os.path.join(args.out, 'meta.json'), 'w') as f:
        json.dump(meta, f, indent=1)
    with open(os.path.join(args.out, 'skipped.txt'), 'w') as f:
        for p, why in skipped:
            f.write('%s\t%s\n' % (p, why))

    def work(item):
        p, size, machine, base, rvas = item
        ours, runs = run_ours(cfg, p, machine, rvas, args.sympath)
        ref = run_ref(cfg, p, base, rvas)
        return p, size, machine, base, rvas, ours, ref, runs

    done = 0
    with open(os.path.join(args.out, 'results.jsonl'), 'w') as f, ThreadPoolExecutor(args.jobs) as ex:
        for p, size, machine, base, rvas, ours, ref, runs in ex.map(work, plan):
            rec = {'file': p, 'size': size, 'machine': machine, 'base': base, 'runs': runs,
                   'addrs': [{'rva': r, 'ours': o, 'ref': x} for r, o, x in zip(rvas, ours, ref)]}
            f.write(json.dumps(rec) + '\n')
            f.flush()
            done += 1
            print('%d/%d %s' % (done, len(plan), os.path.relpath(p, install)), file=sys.stderr, flush=True)


def load(out):
    with open(os.path.join(out, 'meta.json')) as f:
        meta = json.load(f)
    with open(os.path.join(out, 'results.jsonl')) as f:
        recs = [json.loads(l) for l in f]
    return meta, recs


def repro(meta, r, a):
    env = 'WINEPREFIX=%s' % meta['wineprefix']
    if meta['dbghelp'] == 'native':
        env += ' WINEDLLOVERRIDES=dbghelp,dbgcore=n'
    sp = winpath(meta['wineprefix'], os.path.dirname(r['file'])) if meta['sympath'] else ''
    return "%s _NT_SYMBOL_PATH='%s' %s %s -f -C -e '%s' 0x%x" % (
        env, sp, meta['wine'], meta['addr2line'][ARCHES[r['machine']]],
        winpath(meta['wineprefix'], r['file']), a['rva'])


def cmd_summary(args):
    meta, recs = load(args.out)
    rel = lambda p: os.path.relpath(p, meta['install'])
    cls = collections.Counter()
    ex = collections.defaultdict(list)
    perfile = collections.defaultdict(collections.Counter)
    bad_runs, times = [], []
    for r in recs:
        for run in r['runs']:
            times.append(run['time'] / run['n'])
            if run['rc'] != 0 or run['stderr'].strip():
                bad_runs.append((r['file'], run))
        for a in r['addrs']:
            c = refine(a)
            cls[c] += 1
            perfile[r['file']][c] += 1
            if len(ex[c]) < args.examples and (not ex[c] or ex[c][-1][0]['file'] != r['file']):
                ex[c].append((r, a))
    n = sum(cls.values())
    w = sys.stdout
    w.write('files: %d  addresses: %d  median time/address: %.4fs\n\n' % (len(recs), n, statistics.median(times)))
    w.write('classes:\n')
    for c, k in cls.most_common():
        w.write('  %-32s %7d  %5.1f%%\n' % (c, k, 100.0 * k / n))
    w.write('\nruns with nonzero exit or stderr: %d\n' % len(bad_runs))
    for f, run in bad_runs[:20]:
        w.write('  %s rc=%s t=%.1fs n=%d\n    %s\n' % (rel(f), run['rc'], run['time'], run['n'],
                                                  run['stderr'].strip().replace('\n', '\n    ')[:600]))
    med = statistics.median(times)
    w.write('\nslow runs (over 10 times the median per address and 3 s, or over 30 s):\n')
    for r in recs:
        for run in r['runs']:
            if run['time'] / run['n'] > 10 * med and run['time'] > 3 or run['time'] > 30:
                w.write('  %s %.1fs for %d addresses\n' % (rel(r['file']), run['time'], run['n']))

    def bad(c):
        return sum(v for k, v in c.items() if k != 'ok' and not k.startswith('expected'))
    w.write('\nworst files (share of answers neither ok nor expected):\n')
    for f, c in sorted(perfile.items(), key=lambda kv: -bad(kv[1]) / sum(kv[1].values()))[:25]:
        if bad(c):
            w.write('  %4d/%-5d %s %s\n' % (bad(c), sum(c.values()), rel(f), dict(c.most_common(4))))
    w.write('\nexamples:\n')
    for c, _ in cls.most_common():
        if c == 'ok':
            continue
        w.write('== %s\n' % c)
        for r, a in ex[c]:
            w.write('  %s 0x%x\n    ours: %s\n    ref:  %s\n    repro: %s\n' % (
                rel(r['file']), a['rva'], a['ours'], a['ref'], repro(meta, r, a)))
    w.write('\nskipped:\n')
    with open(os.path.join(args.out, 'skipped.txt')) as f:
        for l in f:
            w.write('  ' + os.path.relpath(l.split('\t')[0], meta['install']) + '\t' + l.split('\t', 1)[1])


def cmd_recheck(args):
    meta, recs = load(args.out)
    cfg = dict(meta, symbolizer=args.symbolizer or meta['symbolizer'])
    cnt = collections.Counter()
    ex = collections.defaultdict(list)
    with open(os.path.join(args.out, 'recheck.jsonl'), 'w') as w:
        for r in recs:
            bad = [a for a in r['addrs'] if a['ours'] is not None and refine(a) not in ('ok', 'func_missing')
                   and not refine(a).startswith('expected')]
            if not bad:
                continue
            frames = symbolize(cfg, r['file'], [r['base'] + a['rva'] for a in bad], True)
            for a, fr in zip(bad, frames):
                k = refine(a) + ' -> ' + explain(a, fr)
                cnt[k] += 1
                rec = {'file': r['file'], 'machine': r['machine'], 'rva': a['rva'], 'ours': a['ours'],
                       'frames': fr, 'cls': k}
                w.write(json.dumps(rec) + '\n')
                if len(ex[k]) < args.examples and (not ex[k] or ex[k][-1]['file'] != r['file']):
                    ex[k].append(rec)
    for k, v in cnt.most_common():
        print('%-70s %d' % (k, v))
    print()
    for k, _ in cnt.most_common():
        if 'outermost_frame' in k:
            continue
        print('==', k)
        for e in ex[k]:
            print('  %s 0x%x\n    ours: %s\n    ref:  %s' % (os.path.relpath(e['file'], meta['install']), e['rva'],
                                                          e['ours'], ' | '.join(e['frames'])))


def cmd_compare(args):
    _, old = load(args.old)
    meta, new = load(args.new)
    o = {(r['file'], a['rva']): a for r in old for a in r['addrs']}
    n = {(r['file'], a['rva']): a for r in new for a in r['addrs']}
    common = o.keys() & n.keys()
    if not common:
        sys.exit('no addresses in common: run both with the same install, --avg and --seed')
    ch = collections.Counter()
    ex = collections.defaultdict(list)
    for k in sorted(common):
        a, b = o[k], n[k]
        if a['ours'] == b['ours']:
            continue
        t = (refine(a), refine(b))
        ch[t] += 1
        if len(ex[t]) < args.examples:
            ex[t].append((k, a, b))
    good = lambda c: c == 'ok' or c.startswith('expected')
    print('addresses: %d in common, %d with a different answer' % (len(common), sum(ch.values())))
    print('  %d now match, %d no longer match' % (
        sum(v for (x, y), v in ch.items() if not good(x) and good(y)),
        sum(v for (x, y), v in ch.items() if good(x) and not good(y))))
    for (x, y), v in ch.most_common():
        print('\n%7d  %s -> %s' % (v, x, y))
        for (f, rva), a, b in ex[(x, y)]:
            print('    %s 0x%x\n      old: %s\n      new: %s\n      ref: %s' % (
                os.path.relpath(f, meta['install']), rva, a['ours'], b['ours'], b['ref']))
    return 1 if any(good(x) and not good(y) for x, y in ch) else 0


def config(args):
    prefix = args.wineprefix or os.environ.get('WINEPREFIX')
    if not prefix:
        sys.exit('no Wine prefix: pass --wineprefix, or source ci/setenv.sh')
    a2l = {}
    for arch, opt in (('x86_64', args.addr2line_x86_64), ('i686', args.addr2line_i686)):
        a2l[arch] = os.path.abspath(opt or os.path.join(ROOT, 'build', arch + '-w64-mingw32-clang', 'bin', 'addr2line.exe'))
    for arch, p in a2l.items():
        if not os.path.exists(p):
            print('warning: no %s addr2line at %s' % (arch, p), file=sys.stderr)
    dbghelp = args.dbghelp
    if dbghelp == 'auto':
        found = all(os.path.exists(os.path.join(os.path.dirname(p), 'dbghelp.dll')) for p in a2l.values())
        dbghelp = 'native' if found else 'builtin'
        if not found:
            print("warning: Microsoft's dbghelp.dll isn't next to addr2line.exe, so Wine's is used, "
                  "which can't read PDBs", file=sys.stderr)
    return {
        'wineprefix': os.path.abspath(prefix),
        'wine': args.wine or os.environ.get('WINE') or 'wine',
        'addr2line': a2l,
        'symbolizer': args.symbolizer or os.path.join(ROOT, 'downloads', 'llvm-mingw', 'bin', 'llvm-symbolizer'),
        'dbghelp': dbghelp,
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest='cmd', required=True)

    p = sub.add_parser('run', help='probe the binaries under a folder')
    p.add_argument('install', help='folder to search for .exe, .dll and .pyd files')
    p.add_argument('out', help='folder for the results')
    p.add_argument('--avg', type=int, default=512, help='addresses per binary on average (default: 512)')
    p.add_argument('--seed', type=int, default=1, help='random seed (default: 1)')
    p.add_argument('--jobs', type=int, default=8, help='binaries probed in parallel (default: 8)')
    p.add_argument('--limit', type=int, default=0, help='probe only the first N binaries')
    p.add_argument('--sympath', action='store_true', help="set _NT_SYMBOL_PATH to each binary's folder")
    p.add_argument('--wineprefix', help='Wine prefix (default: $WINEPREFIX)')
    p.add_argument('--wine', help='Wine (default: $WINE, or wine)')
    p.add_argument('--addr2line-x86_64', help='default: build/x86_64-w64-mingw32-clang/bin/addr2line.exe')
    p.add_argument('--addr2line-i686', help='default: build/i686-w64-mingw32-clang/bin/addr2line.exe')
    p.add_argument('--symbolizer', help='default: downloads/llvm-mingw/bin/llvm-symbolizer')
    p.add_argument('--dbghelp', choices=('auto', 'native', 'builtin'), default='auto',
                   help="Microsoft's dbghelp.dll next to addr2line.exe, or Wine's (default: native if there)")
    p.set_defaults(func=cmd_run)

    p = sub.add_parser('summary', help='classify the results')
    p.add_argument('out')
    p.add_argument('--examples', type=int, default=10, help='examples per class (default: 10)')
    p.set_defaults(func=cmd_summary)

    p = sub.add_parser('recheck', help="explain mismatches by llvm-symbolizer's inline frames")
    p.add_argument('out')
    p.add_argument('--examples', type=int, default=6, help='examples per class (default: 6)')
    p.add_argument('--symbolizer', help='default: the one the run used')
    p.set_defaults(func=cmd_recheck)

    p = sub.add_parser('compare', help='compare two runs over the same addresses')
    p.add_argument('old')
    p.add_argument('new')
    p.add_argument('--examples', type=int, default=3, help='examples per change (default: 3)')
    p.set_defaults(func=cmd_compare)

    args = ap.parse_args()
    sys.exit(args.func(args))


if __name__ == '__main__':
    main()
