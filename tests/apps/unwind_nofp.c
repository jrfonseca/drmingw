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
 * Crashes in optimized code without frame pointers or debug information,
 * whose callers' frames only call frame information (.eh_frame on i686,
 * .pdata on x86_64) can find.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "macros.h"


int *volatile nofp_null;
int nofp_sink;

void nofp_crash(int n);
void nofp_middle(int n);
void nofp_outer(int n);
int nofp_compare(const void *a, const void *b);
void nofp_sort(int n);


// Locals and calls to rand() keep values in callee-saved registers, and the
// stores after the calls stop them from being tail calls
NO_INLINE void
nofp_crash(int n)
{
    int a[16];
    for (int i = 0; i < 16; ++i) {
        a[i] = rand() * n;
    }
    *nofp_null = a[n & 15];
}

NO_INLINE void
nofp_middle(int n)
{
    int a[32];
    for (int i = 0; i < 32; ++i) {
        a[i] = rand() + n;
    }
    nofp_crash(a[n & 31]);
    nofp_sink += a[3];
}

NO_INLINE void
nofp_outer(int n)
{
    int a[8];
    for (int i = 0; i < 8; ++i) {
        a[i] = rand() ^ n;
    }
    nofp_middle(a[n & 7]);
    nofp_sink += a[1];
}

int
nofp_compare(const void *a, const void *b)
{
    nofp_crash(*(const int *)a);
    return *(const int *)a - *(const int *)b;
}

NO_INLINE void
nofp_sort(int n)
{
    int a[4] = {3, 1, n, 0};
    qsort(a, 4, sizeof a[0], nofp_compare);
    nofp_sink += a[0];
}


int
main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "";

    if (strcmp(name, "plain") == 0) {
        nofp_outer(argc);
    } else if (strcmp(name, "system") == 0) {
        nofp_sort(argc);
    } else {
        fprintf(stderr, "unwind_nofp: unknown case \"%s\"\n", name);
        return 2;
    }

    return nofp_sink;
}

// CHECK_EXIT_CODE: 0xc0000005

// CASE: plain
// CHECK_FRAME: nofp_crash
// CHECK_FRAME: nofp_middle
// CHECK_FRAME: nofp_outer
// CHECK_FRAME: main

// A callback from the C runtime's DLL
// CASE: system
// CHECK_FRAME: nofp_crash
// CHECK_FRAME: nofp_compare
// CHECK_FRAME: ...
// CHECK_FRAME: nofp_sort
// CHECK_FRAME: main
