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
 * Optimized code without frame pointers, for test_mgwhelp_unwind.cpp.
 */

#include <stdlib.h>


void unwind_callback(void);

void nofp_inner(int n);
void nofp_middle(int n);
void nofp_outer(int n);


int nofp_sink;


// The locals and calls to rand() take stack space and callee-saved
// registers, and the stores after the calls stop them from being tail calls
__attribute__((noinline)) void
nofp_inner(int n)
{
    int a[16];
    for (int i = 0; i < 16; ++i) {
        a[i] = rand() * n;
    }
    unwind_callback();
    nofp_sink += a[n & 15];
}

__attribute__((noinline)) void
nofp_middle(int n)
{
    int a[8];
    for (int i = 0; i < 8; ++i) {
        a[i] = rand() + n;
    }
    nofp_inner(a[n & 7]);
    nofp_sink += a[1];
}

__attribute__((noinline)) void
nofp_outer(int n)
{
    int a[4];
    for (int i = 0; i < 4; ++i) {
        a[i] = rand() ^ n;
    }
    nofp_middle(a[n & 3]);
    nofp_sink += a[2];
}
