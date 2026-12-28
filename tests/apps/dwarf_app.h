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
 * Declarations shared by the sources of the dwarf apps (see dwarf.c).
 */

#pragma once

#include "macros.h"


#ifdef __cplusplus
extern "C" {
#endif


// NULL, but opaque to the compiler, which would otherwise turn the store into
// a trap at -O2.
extern int *volatile dwarf_null;

// Each crash stores a different value, so that the compiler can't merge
// otherwise identical functions (e.g., GCC's -fipa-icf with LTO) or code paths.
#define CRASH() (*dwarf_null = __LINE__)


// dwarf.c
void a_crash(int which);

// dwarf_b.c
void b_crash(int which);
void b_call_a(int which);

// dwarf_cxx.cpp
void cxx_method(int which);
void cxx_static(int which);
void cxx_template(int which);
void cxx_overload(int which);
void cxx_internal(int which);
void cxx_split(int which);


#ifdef __cplusplus
}
#endif
