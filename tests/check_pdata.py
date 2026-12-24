#!/usr/bin/env python3
#
# Copyright 2026 Jose Fonseca
# All Rights Reserved.
#
# Permission is hereby granted, free of charge, to any person obtaining a
# copy of this software and associated documentation files (the
# "Software"), to deal in the Software without restriction, including
# without limitation the rights to use, copy, modify, merge, publish,
# distribute, sub license, and/or sell copies of the Software, and to
# permit persons to whom the Software is furnished to do so, subject to
# the following conditions:
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. NO EVENT SHALL
# THE COPYRIGHT HOLDERS, AUTHORS AND/OR ITS SUPPLIERS BE LIABLE FOR ANY CLAIM,
# DAMAGES OR OTHER LIABILITY, WHETHER AN ACTION OF CONTRACT, TORT OR
# OTHERWISE, ARISING FROM, OF OR CONNECTION WITH THE SOFTWARE OR THE
# USE OR OTHER DEALINGS THE SOFTWARE.
#
# The above copyright notice and this permission notice (including the
# next paragraph) shall be included in all copies or substantial portions
# of the Software.
#

'''Checks that every x86_64 function that makes calls has .pdata.

mgwhelp leaves to DbgHelp the frames that a .pdata entry covers, and the
others to its own stack scan, as DbgHelp takes a function without one for a
leaf, whose return address is at the stack pointer.  So the frames of calls
are DbgHelp's only if each function that calls has an entry.  Functions that
push or allocate stack without calling, such as ___chkstk_ms, can only be at
the top of a stack, and are listed but allowed.  With --expect-missing, the
files must instead have functions that call without an entry.

Functions come from the symbol table, where there is one, and from the
targets of direct calls.
'''


import argparse
import re
import struct
import subprocess
import sys


IMAGE_FILE_MACHINE_AMD64 = 0x8664
IMAGE_DIRECTORY_ENTRY_EXCEPTION = 3
IMAGE_SCN_CNT_CODE = 0x20


def read_pe(path):
    with open(path, 'rb') as f:
        data = f.read()
    e_lfanew, = struct.unpack_from('<I', data, 0x3c)
    if data[e_lfanew:e_lfanew + 4] != b'PE\0\0':
        raise ValueError(f'{path}: not a PE file')
    machine, nsections, _, _, _, optsize, _ = struct.unpack_from('<HHIIIHH', data, e_lfanew + 4)
    opt = e_lfanew + 24
    magic, = struct.unpack_from('<H', data, opt)
    if magic != 0x20b:
        return machine, None, [], []
    image_base, = struct.unpack_from('<Q', data, opt + 24)
    ndirs, = struct.unpack_from('<I', data, opt + 108)
    dirs = [struct.unpack_from('<II', data, opt + 112 + 8 * i) for i in range(ndirs)]

    sections = []
    for i in range(nsections):
        off = opt + optsize + 40 * i
        vsize, va, rawsize, rawptr = struct.unpack_from('<IIII', data, off + 8)
        characteristics, = struct.unpack_from('<I', data, off + 36)
        sections.append((va, max(vsize, rawsize), rawptr, rawsize, characteristics))

    def rva_to_offset(rva):
        for va, size, rawptr, rawsize, _ in sections:
            if va <= rva < va + rawsize:
                return rawptr + rva - va
        return None

    functions = []
    if ndirs > IMAGE_DIRECTORY_ENTRY_EXCEPTION:
        rva, size = dirs[IMAGE_DIRECTORY_ENTRY_EXCEPTION]
        offset = rva_to_offset(rva) if rva else None
        if offset is not None:
            for i in range(size // 12):
                begin, end, _ = struct.unpack_from('<III', data, offset + 12 * i)
                if begin:
                    functions.append((begin, end))
    code = [(va, va + size) for va, size, _, _, c in sections if c & IMAGE_SCN_CNT_CODE]
    return machine, image_base, sorted(functions), code


label_re = re.compile(r'^([0-9a-f]+) <(.+)>:$')
insn_re = re.compile(r'^\s*([0-9a-f]+):\s+(\S+)\s*(.*)$')
call_re = re.compile(r'^(?:0x)?([0-9a-f]+)\b')


def disassemble(objdump, path):
    '''Yields (address, label) for labels, and (address, mnemonic, operands)
    for instructions.'''
    output = subprocess.run([objdump, '-d', '--no-show-raw-insn', path], check=True,
                            stdout=subprocess.PIPE, universal_newlines=True,
                            errors='replace').stdout
    for line in output.splitlines():
        m = label_re.match(line)
        if m:
            yield int(m.group(1), 16), m.group(2)
            continue
        m = insn_re.match(line)
        if m:
            yield int(m.group(1), 16), m.group(2), m.group(3)


def moves_stack(mnemonic, operands):
    if mnemonic.startswith('push'):
        return True
    if mnemonic.startswith('sub') and operands.replace(' ', '').endswith(',%rsp'):
        return True
    return False


def check(objdump, path, verbose, expect_missing):
    machine, image_base, pdata, code = read_pe(path)
    if machine != IMAGE_FILE_MACHINE_AMD64:
        print(f'{path}: skipped, not x86_64')
        return not expect_missing

    names = {}
    calls = set()
    insns = []
    for item in disassemble(objdump, path):
        if len(item) == 2:
            address, name = item
            # Section labels, as objdump shows them without symbols
            if not name.startswith('.'):
                names[address - image_base] = name
        else:
            address, mnemonic, operands = item
            rva = address - image_base
            insns.append((rva, mnemonic, operands))
            if mnemonic.startswith('call'):
                m = call_re.match(operands)
                if m:
                    calls.add(int(m.group(1), 16) - image_base)

    def in_code(rva):
        return any(start <= rva < end for start, end in code)

    starts = sorted({rva for rva in set(names) | calls if in_code(rva)} |
                    {begin for begin, _ in pdata})

    def covered(rva):
        return any(begin <= rva < end for begin, end in pdata)

    missing = []
    allowed = 0
    index = 0
    for i, start in enumerate(starts):
        end = starts[i + 1] if i + 1 < len(starts) else None
        while index < len(insns) and insns[index][0] < start:
            index += 1
        j = index
        call = None
        stack = None
        while j < len(insns) and (end is None or insns[j][0] < end):
            rva, mnemonic, operands = insns[j]
            # Data in code sections, e.g., GCC's constructor lists
            if mnemonic in ('(bad)', '<unknown>'):
                break
            if mnemonic.startswith('call') and not covered(rva):
                call = rva
                break
            if stack is None and moves_stack(mnemonic, operands) and not covered(rva):
                stack = rva
            j += 1
        name = names.get(start, '?')
        if call is not None:
            missing.append(start)
            print(f'{path}: 0x{image_base + start:x} {name}: no .pdata, though it calls at '
                  f'0x{image_base + call:x}')
        elif stack is not None:
            allowed += 1
            if verbose:
                print(f'{path}: 0x{image_base + start:x} {name}: no .pdata, though it moves the '
                      f'stack pointer at 0x{image_base + stack:x}, but calls nothing')

    print(f'{path}: {len(starts)} functions, {len(pdata)} .pdata entries, {len(missing)} '
          f'calling without one, {allowed} moving the stack pointer without one')
    return bool(missing) == expect_missing


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--objdump', default='objdump')
    parser.add_argument('-v', '--verbose', action='store_true')
    parser.add_argument('--expect-missing', action='store_true')
    parser.add_argument('files', nargs='+')
    args = parser.parse_args()

    ok = True
    for path in args.files:
        ok = check(args.objdump, path, args.verbose, args.expect_missing) and ok
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
