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
 * Crash in a DLL with DWARF that the loader relocated, to check that mgwhelp
 * maps its addresses to the DWARF's, which are relative to the preferred base.
 *
 * Two copies of the same DLL, with the same preferred base (see
 * CMakeLists.txt), are loaded, so that the second can't be loaded at it.
 */

#include <stdio.h>

#include <windows.h>

#include "macros.h"


#define DLL_RELOCATED_DLL_BASE 0x10000000


typedef void (*DLL_CRASH)(int which);


int
main(int argc, char **argv)
{
    HMODULE hModule1 = LoadLibraryA("dll_relocated_dll.dll");
    HMODULE hModule2 = LoadLibraryA("dll_relocated_dll2.dll");
    if (!hModule1 || !hModule2) {
        fprintf(stderr, "dll_relocated: LoadLibrary failed (%lu)\n", GetLastError());
        return 1;
    }

    if (hModule2 == (HMODULE)(UINT_PTR)DLL_RELOCATED_DLL_BASE) {
        fprintf(stderr, "dll_relocated: dll_relocated_dll2.dll wasn't relocated\n");
        return EXIT_SKIP;
    }

    DLL_CRASH pfnDllCrash = (DLL_CRASH)(void *)GetProcAddress(hModule2, "dll_crash");
    if (!pfnDllCrash) {
        fprintf(stderr, "dll_relocated: GetProcAddress failed (%lu)\n", GetLastError());
        return 1;
    }

    pfnDllCrash(1); LINE_BARRIER // @call

    return 0;
}

// CHECK_FRAME: dll_relocated_dll2.dll!dll_crash dll_relocated_dll.c@dll_crash
// CHECK_FRAME: main dll_relocated.c@call
// CHECK_EXIT_CODE: 0xc0000005
