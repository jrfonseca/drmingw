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
 * Crash in DLLs, one next to this executable and one in a subdirectory, with
 * the PDBs of all three next to them, but no longer at the paths recorded in
 * them, as they were moved after linking (see CMakeLists.txt), so that DbgHelp
 * must find them in each module's directory.
 * https://github.com/jrfonseca/drmingw/issues/91
 *
 * The exchndl case reports the crash with exchndl.dll, in process, given as
 * the second argument, rather than with catchsegv.
 */

#include <stdio.h>
#include <string.h>

#include <windows.h>

#include "macros.h"


typedef void (*PFN_CRASH)(void);

__declspec(dllimport) void
pdb_moved_dll_call(PFN_CRASH pfnCrash);

typedef BOOL (APIENTRY *PFN_SETLOGFILENAMEA)(const char *pszLogFileName);


static HMODULE
loadLibrary(char *szPath)
{
    for (char *p = szPath; *p; ++p) {
        if (*p == '/') {
            *p = '\\';
        }
    }
    HMODULE hModule = LoadLibraryExA(szPath, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!hModule) {
        fprintf(stderr, "pdb_moved: LoadLibraryEx(\"%s\") failed (%lu)\n", szPath, GetLastError());
        exit(1);
    }
    return hModule;
}


int
main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "exchndl") == 0) {
        if (argc < 3) {
            fprintf(stderr, "usage: pdb_moved exchndl <exchndl.dll>\n");
            return 1;
        }
        HMODULE hExcHndl = loadLibrary(argv[2]);
        PFN_SETLOGFILENAMEA pfnSetLogFileNameA =
            (PFN_SETLOGFILENAMEA)(void *)GetProcAddress(hExcHndl, "ExcHndlSetLogFileNameA");
        if (!pfnSetLogFileNameA || !pfnSetLogFileNameA("-")) {
            fprintf(stderr, "pdb_moved: ExcHndlSetLogFileNameA failed\n");
            return 1;
        }
    }

    char szPath[MAX_PATH];
    DWORD dwLen = GetModuleFileNameA(NULL, szPath, _countof(szPath));
    char *szName = strrchr(szPath, '\\');
    const char szSub[] = "pdb_moved_sub\\pdb_moved_sub.dll";
    if (!dwLen || dwLen >= _countof(szPath) || !szName ||
        (size_t)(szName + 1 - szPath) + sizeof szSub > sizeof szPath) {
        fprintf(stderr, "pdb_moved: GetModuleFileName failed\n");
        return 1;
    }
    strcpy(szName + 1, szSub);
    HMODULE hSub = loadLibrary(szPath);
    PFN_CRASH pfnCrash = (PFN_CRASH)(void *)GetProcAddress(hSub, "pdb_moved_sub_crash");
    if (!pfnCrash) {
        fprintf(stderr, "pdb_moved: GetProcAddress failed (%lu)\n", GetLastError());
        return 1;
    }

    pdb_moved_dll_call(pfnCrash); LINE_BARRIER // @call

    return 0;
}

// CHECK_FRAME: pdb_moved_sub.dll!pdb_moved_sub_crash pdb_moved_sub.c@sub_crash
// CHECK_FRAME: pdb_moved_dll.dll!pdb_moved_dll_call pdb_moved_dll.c@dll_call
// CHECK_FRAME: main pdb_moved.c@call
// CHECK_EXIT_CODE: 0xc0000005

// CASE: catchsegv

// CASE: exchndl
// RUN_WITH: exchndl
