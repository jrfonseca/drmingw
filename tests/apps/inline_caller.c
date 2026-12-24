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
 * Crash below a frame that has two nested inlined calls at its return
 * address, which the stack walk must report once, followed by main.
 *
 * That frame is the third, as on ARM64 StackWalk2 reported inline frames only
 * from the third frame on.
 */

#include "macros.h"


// NULL, but opaque to the compiler
static int *volatile null;

void crash(int which);
void middle(int which);
void caller(int which);


NO_INLINE void
crash(int which)
{
    *null = which; // @crash
}


NO_INLINE void
middle(int which)
{
    crash(which); LINE_BARRIER // @middle
}


static FORCE_INLINE void
inner(int which)
{
    middle(which); LINE_BARRIER
}


static FORCE_INLINE void
outer(int which)
{
    inner(which); LINE_BARRIER
}


NO_INLINE void
caller(int which)
{
    outer(which); LINE_BARRIER // @caller
}


int
main(int argc, char **argv)
{
    caller(argc); LINE_BARRIER // @main
    return 0;
}

// CHECK_FRAME: crash inline_caller.c@crash
// CHECK_FRAME: middle inline_caller.c@middle
// CHECK_FRAME: caller inline_caller.c@caller
// CHECK_FRAME: main inline_caller.c@main
// CHECK_EXIT_CODE: 0xc0000005
