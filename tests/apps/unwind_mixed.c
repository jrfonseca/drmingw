/*
 * Copyright 2026 Jose Fonseca
 * All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sub license, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. NO EVENT SHALL
 * THE COPYRIGHT HOLDERS, AUTHORS AND/OR ITS SUPPLIERS BE LIABLE FOR ANY CLAIM,
 * DAMAGES OR OTHER LIABILITY, WHETHER AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OF OR CONNECTION WITH THE SOFTWARE OR THE
 * USE OR OTHER DEALINGS THE SOFTWARE.
 *
 * The above copyright notice and this permission notice (including the
 * next paragraph) shall be included in all copies or substantial portions
 * of the Software.
 */

/*
 * Stack walks through modules with DWARF and modules with PDBs (see
 * add_unwind_mixed in CMakeLists.txt), without frame pointers, in the order
 * that each case's name gives, from the outermost: a and b for the DLLs with
 * DWARF, A and B for those with PDBs, N for one whose PDB is missing, and x for
 * this executable, with a ! for a noreturn call to the next.
 */

#include <stdio.h>
#include <string.h>

#include <windows.h>

#include "unwind_mixed.h"


int *volatile mixed_null;


static const struct {
    char letter;
    const char *name;
} mixed_dlls[] = {
    {'a', "unwind_mixed_dwarf_a.dll"},
    {'b', "unwind_mixed_dwarf_b.dll"},
    {'A', "unwind_mixed_pdb_a.dll"},
    {'B', "unwind_mixed_pdb_b.dll"},
    {'N', "unwind_mixed_nopdb.dll"},
};


int
main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "";

    struct mixed_table table;
    memset(&table, 0, sizeof table);
    table.steps['x'] = mixed_step;
    for (size_t i = 0; i < sizeof mixed_dlls / sizeof mixed_dlls[0]; ++i) {
        HMODULE hModule = LoadLibraryA(mixed_dlls[i].name);
        if (!hModule) {
            fprintf(stderr, "unwind_mixed: couldn't load %s\n", mixed_dlls[i].name);
            return 3;
        }
        table.steps[(unsigned char)mixed_dlls[i].letter] =
            (mixed_step_fn)(void (*)(void))GetProcAddress(hModule, "mixed_dll_step");
    }

    if (!*path) {
        fprintf(stderr, "unwind_mixed: no path\n");
        return 2;
    }
    for (const char *p = path; *p; ++p) {
        if (*p != '!' && ((unsigned char)*p >= 128 || !table.steps[(unsigned char)*p])) {
            fprintf(stderr, "unwind_mixed: unknown module '%c'\n", *p);
            return 2;
        }
    }

    table.steps[(unsigned char)path[0]](&table, path + 1);

    return mixed_sink;
}

// CHECK_EXIT_CODE: 0xc0000005

// DWARF, then PDB twice in the same DLL, then DWARF in two modules
// CASE: aAAbx
// CHECK_FRAME: mixed_crash
// CHECK_FRAME: mixed_inner
// CHECK_FRAME: mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: main

// PDB in one DLL, then in another
// CASE: AB
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_crash
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: main

// Alternating at every module
// CASE: aAbBxa
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_crash
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: mixed_inner
// CHECK_FRAME: mixed_step
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: main

// A long run of PDB frames
// CASE: AAAA
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_crash
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: main

// DWARF only
// CASE: abx
// CHECK_FRAME: mixed_crash
// CHECK_FRAME: mixed_inner
// CHECK_FRAME: mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: main

// A PDB frame whose return address is past its end, after a noreturn call
// CASE: aA!bx
// CHECK_FRAME: mixed_crash
// CHECK_FRAME: mixed_inner
// CHECK_FRAME: mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_tail
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: main

// A DWARF frame whose return address is past its end, after a noreturn call
// CASE: ab!Ax
// CHECK_FRAME: mixed_crash
// CHECK_FRAME: mixed_inner
// CHECK_FRAME: mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_tail
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: main

// A PDB frame whose return address is past its end, which DbgHelp unwinds
// from another PDB frame
// CASE: aA!Bx
// CHECK_FRAME: mixed_crash
// CHECK_FRAME: mixed_inner
// CHECK_FRAME: mixed_step
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_tail
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: main

// A DLL whose PDB is missing, which mgwhelp unwinds itself, between DWARF and
// PDB frames
// CASE: aNAx
// CHECK_FRAME: mixed_crash
// CHECK_FRAME: mixed_inner
// CHECK_FRAME: mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_step
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_dwarf_a.dll!mixed_dll_step
// CHECK_FRAME: main

// The same, within that DLL, and from one PDB frame to another through it
// CASE: ANNB
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_crash
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_b.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_step
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_step
// CHECK_FRAME: unwind_mixed_nopdb.dll!mixed_dll_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_inner
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_step
// CHECK_FRAME: unwind_mixed_pdb_a.dll!mixed_dll_step
// CHECK_FRAME: main
