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
 * Crash in a no-return function called by the last instruction of its caller,
 * so that the return address is past the caller's end, at the start of the
 * next function, which the stack walk must not report the frame as.
 *
 * On x86_64, compilers pad such calls with a nop, for the unwinder, so this
 * matters mostly for i686.
 */

#include <stdlib.h>

#include "macros.h"


// NULL, but opaque to the compiler
static int *volatile null;

void crash(int which);
void caller(int which);
void after(int which);


NO_INLINE NO_RETURN void
crash(int which)
{
    *null = which; // @crash
    abort();
}


NO_INLINE void
caller(int which)
{
    crash(which); // @caller
}


NO_INLINE void
after(int which)
{
    if (which) {
        abort();
    }
}


int
main(int argc, char **argv)
{
    after(argc > 1000);
    caller(argc);
    return 0;
}

// CHECK_FRAME: crash noreturn_end.c@crash
// CHECK_FRAME: caller noreturn_end.c@caller
// CHECK_EXIT_CODE: 0xc0000005
