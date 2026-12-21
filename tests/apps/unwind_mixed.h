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
 * The code of each module of unwind_mixed (see unwind_mixed.c).
 */

#pragma once

#include <stdlib.h>

#include "macros.h"


struct mixed_table;

typedef void (*mixed_step_fn)(const struct mixed_table *table, const char *path);
typedef NO_RETURN void (*mixed_step_noreturn_fn)(const struct mixed_table *table, const char *path);

// The modules' mixed_step, by the letter that names them in paths
struct mixed_table {
    mixed_step_fn steps[128];
};

extern int *volatile mixed_null;

static int mixed_sink;

static void
mixed_step(const struct mixed_table *table, const char *path);


NO_INLINE NO_RETURN static void
mixed_crash(void)
{
    *mixed_null = rand();
    abort();
}


// Calls the module that the path's first letter names, without returning, so
// that the call ends the function
NO_INLINE NO_RETURN static void
mixed_tail(const struct mixed_table *table, const char *path)
{
    mixed_step_noreturn_fn step = (mixed_step_noreturn_fn)table->steps[(unsigned char)path[0]];
    step(table, path + 1);
}


// Calls the module that the path's first letter names, through mixed_tail
// when a ! comes before it, or crashes at its end.  The locals and calls to
// rand() take stack space and callee-saved registers, and the stores after the
// calls stop them from being tail calls.
NO_INLINE static void
mixed_inner(const struct mixed_table *table, const char *path)
{
    int a[16];
    for (int i = 0; i < 16; ++i) {
        a[i] = rand();
    }
    if (*path == '!') {
        mixed_tail(table, path + 1);
    }
    if (!*path) {
        mixed_crash();
    }
    table->steps[(unsigned char)path[0]](table, path + 1);
    mixed_sink += a[rand() & 15];
}


NO_INLINE static void
mixed_step(const struct mixed_table *table, const char *path)
{
    int a[4];
    for (int i = 0; i < 4; ++i) {
        a[i] = rand();
    }
    mixed_inner(table, path);
    mixed_sink += a[rand() & 3];
}
