#!/usr/bin/env python3
"""Walk the stacks in walkprobe's minidumps with lldb, as another opinion.

See tools/probe/README.md.
"""

import argparse
import concurrent.futures
import pathlib
import re
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]


def walk(lldb, dump, folders):
    _, tid, pc = dump.stem.split('-')
    pc = int(pc, 16)
    commands = [
        'settings set target.exec-search-paths ' + ' '.join(f'"{f}"' for f in folders),
        f'target create --core "{dump}"',
        'thread list',
        'thread backtrace all',
        f'disassemble --address {pc - 1:#x}',
    ]
    args = [lldb, '--no-lldbinit', '--batch']
    for command in commands:
        args += ['-o', command]
    try:
        out = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, timeout=60, text=True,
                             errors='replace').stdout
    except subprocess.TimeoutExpired:
        return ['  lldb timed out']

    thread = re.search(rf'thread #(\d+): tid = (?:0x0*{int(tid):x}|{tid})\b', out)
    if not thread:
        return ['  no such thread']
    frames = []
    index = None
    for line in out.splitlines():
        if match := re.match(r'[\s*]*thread #(\d+)(, |$)', line):
            index = match.group(1)
        elif index == thread.group(1) and (
                match := re.search(r'frame #\d+: (0x\w+) ?(.*)', line)):
            frames.append((int(match.group(1), 16), match.group(2)))

    # From the frame in question on
    start = next((i for i, (address, _) in enumerate(frames) if address == pc), None)
    if start is None:
        lines = ['  lldb never gets to the frame; its walk:']
        start = 0
    else:
        lines = []
    for i, (address, name) in enumerate(frames[start:start + 5], start):
        lines.append(f'  {i:3}  {address:#010x}  {name}')

    code = [line for line in out.splitlines() if re.search(r'0x[0-9a-f]+ <[+-]\d+>:', line)]
    before = [line for line in code if int(re.search(r'0x[0-9a-f]+', line).group(), 16) <= pc]
    return lines + ['  code up to it:'] * bool(before) + ['    ' + line.strip() for line in before[-8:]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dumps', type=pathlib.Path, help="the folder given to walkprobe's -d")
    parser.add_argument('programs', type=pathlib.Path, nargs='+',
                        help='folders to search for the DLLs and EXEs')
    parser.add_argument('--lldb', default=str(ROOT / 'downloads/llvm-mingw/bin/lldb'))
    args = parser.parse_args()

    folders = sorted({str(path.parent.resolve()) for program in args.programs
                      for path in program.rglob('*') if path.suffix.lower() in ('.dll', '.exe')})
    dumps = sorted(args.dumps.glob('*-*-*.dmp'), key=lambda path: int(path.stem.split('-')[0]))
    with concurrent.futures.ThreadPoolExecutor(4) as executor:
        for dump, lines in zip(dumps, executor.map(lambda d: walk(args.lldb, d, folders), dumps)):
            print(f'== {dump.name}')
            print('\n'.join(lines), flush=True)


if __name__ == '__main__':
    main()
