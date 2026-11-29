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
 * Fault inside an inlined function in a DWARF 4 compilation unit described by
 * DW_AT_ranges.
 *
 * When built by GCC with `-O2 -gdwarf-4 -freorder-blocks-and-partition` (see
 * CMakeLists.txt), main() lands in .text.startup, its cold paths in
 * .text.unlikely, and dummy() in .text, so the compilation unit gets
 * `DW_AT_low_pc 0` plus DW_AT_ranges, and both main() and the inlined sum()
 * are described by DW_AT_ranges too.  DWARF 4 range lists are relative to the
 * compilation unit's base address (its DW_AT_low_pc), which dwarfstack once
 * confused with the lowest address of the compilation unit's ranges, failing
 * to match any address in main().
 *
 * The file name must not contain backslashes, to ensure the line information
 * comes from mgwhelp's DWARF lookup rather than from the DbgHelp fallback,
 * which on Wine reads DWARF too, reporting the file as `Z:\...`.
 */

#include <stdlib.h>

#include "macros.h"


#if defined(__GNUC__)
#  define UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#  define UNLIKELY(x) (x)
#endif


static NO_INLINE int
dummy(int n)
{
    return n + 1;
}


static FORCE_INLINE int
sum(volatile int *p, int n)
{
    int s = 0;
    for (int i = 0; i < n; ++i) {
        if (UNLIKELY(n > 1000)) {
            abort();
        }
        s += p[i];
    }
    return s;
}


int
main(int argc, char **argv)
{
#if !defined(__GNUC__) || defined(__clang__)
    // Only GCC is known to emit the DWARF this test relies on
    return EXIT_SKIP;
#endif

    // NULL, but opaque to the compiler
    volatile int *p = argc > 1000 ? (volatile int *)argv : NULL;

    return sum(p, dummy(argc));
}

// CHECK_STDERR: /  inline_ranges\.exe\!main\+0x[0-9a-f]+  \[[^\\\]]*\binline_ranges\.c:88\]/
// CHECK_EXIT_CODE: 0xC0000005
