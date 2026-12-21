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
 * A DLL without DWARF call frame information (on x86_64 with .pdata only),
 * whose frames DbgHelp unwinds, for test_mgwhelp_unwind.cpp.
 */

#include <stdlib.h>


typedef void (*unwind_fn)(void);

__declspec(dllexport) void unwind_dll_call(unwind_fn callback, int depth);

void unwind_dll_recurse(unwind_fn callback, int depth);


int unwind_dll_sink;


__attribute__((noinline)) void
unwind_dll_recurse(unwind_fn callback, int depth)
{
    if (depth > 0) {
        unwind_dll_recurse(callback, depth - 1);
    } else {
        callback();
    }
    unwind_dll_sink += rand();
}

void
unwind_dll_call(unwind_fn callback, int depth)
{
    unwind_dll_recurse(callback, depth);
    unwind_dll_sink += rand();
}
