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
 * Crash in code that compilers describe with different kinds of DWARF, and
 * check the function and line of each frame.
 *
 * The same sources are built several times, with different debug info and
 * optimization flags (see CMakeLists.txt).  Each case is run separately, with
 * its name as the argument (see the `// CASE:` annotations below), and its
 * frames are checked against the `// @marker` comments on the lines expected.
 *
 * Crashes in inline functions are reported at the call site in the outermost
 * function, as mgwhelp reports no inline frames.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "dwarf_app.h"
#include "dwarf_inline.h"


#if defined(__GNUC__)
#  define UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#  define UNLIKELY(x) (x)
#endif


int *volatile dwarf_null = NULL;


NO_INLINE void
a_crash(int which)
{
    if (which) {
        CRASH(); // @a_crash
    }
}


static NO_INLINE void
a_call_b(int which)
{
    b_crash(which); LINE_BARRIER // @a_call_b
}


static NO_INLINE void
static_leaf(int which)
{
    if (which) {
        CRASH(); // @static_leaf
    }
}


static FORCE_INLINE void
inline_one(int which)
{
    if (which) {
        CRASH();
    }
}

static NO_INLINE void
case_inline(int which)
{
    inline_one(which); // @inline
}


static NO_INLINE void
case_inline_header(int which)
{
    header_inline(which); // @inline_header
}


static FORCE_INLINE void
nested_outer(int which)
{
    header_middle(which);
}

static NO_INLINE void
case_inline_nested(int which)
{
    nested_outer(which); // @inline_nested
}


static FORCE_INLINE void
maybe_crash(int which, int n)
{
    if (which == n) {
        CRASH();
    }
}

// The calls in between stop -O2 from merging the two crashing stores into one.
static NO_INLINE void
case_inline_twice(int which)
{
    maybe_crash(which, 1); LINE_BARRIER // @inline_twice1
    maybe_crash(which, 2); LINE_BARRIER // @inline_twice2
}


// External, and called with a constant argument, so that GCC's IPA-CP clones
// it at -O2 (as clone_me.constprop.0)
void clone_me(int which, int k);
NO_INLINE void
clone_me(int which, int k)
{
    if (which == k) {
        CRASH(); // @clone
    }
}

static NO_INLINE void
case_clone(int which)
{
    clone_me(which, 3); LINE_BARRIER
}


// GCC splits what follows the early return at -O2, to inline only the test into
// split_caller, and then inlines it back here, as if called from this
// function's first line.
void split_me(int which);
void
split_me(int which)
{
    if (which == 0 || which == 7 || which == 12) {
        return;
    }
    a_crash(0);
    CRASH(); // @split
    a_crash(0);
    b_crash(0);
    a_crash(0);
}

static NO_INLINE void
split_caller(int which)
{
    split_me(which); LINE_BARRIER
    split_me(which - 7); LINE_BARRIER
    split_me(which - 12); LINE_BARRIER
}


#define CRASH_IN_MACRO(which) \
    do { \
        if (which) { \
            CRASH(); \
        } \
    } while (0)

static NO_INLINE void
case_macro(int which)
{
    CRASH_IN_MACRO(which); // @macro
}


static const struct {
    const char *name;
    void (*func)(int which);
    int which;
} cases[] = {
    {"plain_a", b_call_a, 1},
    {"plain_b", a_call_b, 1},
    {"static_leaf", static_leaf, 1},
    {"inline", case_inline, 1},
    {"inline_header", case_inline_header, 1},
    {"inline_nested", case_inline_nested, 1},
    {"inline_twice1", case_inline_twice, 1},
    {"inline_twice2", case_inline_twice, 2},
    {"clone", case_clone, 3},
    {"split", split_me, 1},
    {"split_caller", split_caller, 0}, // only to call split_me
    {"macro", case_macro, 1},
    {"cxx_method", cxx_method, 1},
    {"cxx_static", cxx_static, 1},
    {"cxx_template", cxx_template, 1},
    {"cxx_overload", cxx_overload, 1},
    {"cxx_internal", cxx_internal, 1},
    {"cxx_split", cxx_split, 1},
};


int
main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "";

#ifdef DWARF_IMAGE_BASE
    int relocated = (UINT_PTR)GetModuleHandleA(NULL) != DWARF_IMAGE_BASE;
    if (relocated != DWARF_RELOCATED) {
        fprintf(stderr, "dwarf: loaded at %p, %s its preferred base\n",
                (void *)GetModuleHandleA(NULL), relocated ? "not" : "at");
        return 3;
    }
#endif

    // A path which GCC moves into main.cold at -O2, as it ends in abort()
    if (UNLIKELY(strcmp(name, "cold") == 0)) {
        CRASH(); // @cold
        abort();
    }

    if (strcmp(name, "in_main") == 0) {
        CRASH(); // @in_main
    }

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        if (strcmp(name, cases[i].name) == 0) {
            cases[i].func(cases[i].which);
            return 0;
        }
    }

    fprintf(stderr, "dwarf: unknown case \"%s\"\n", name);
    return 2;
}

// CHECK_EXIT_CODE: 0xc0000005

// CASE: plain_a
// CHECK_FRAME: a_crash dwarf.c@a_crash
// CHECK_FRAME: b_call_a dwarf_b.c@b_call_a

// CASE: plain_b
// CHECK_FRAME: b_crash dwarf_b.c@b_crash
// CHECK_FRAME: a_call_b dwarf.c@a_call_b

// CASE: static_leaf
// CHECK_FRAME: static_leaf dwarf.c@static_leaf

// CASE: in_main
// CHECK_FRAME: main dwarf.c@in_main

// CASE: cold
// CHECK_FRAME: main dwarf.c@cold

// CASE: inline
// CHECK_FRAME: case_inline dwarf.c@inline

// CASE: inline_header
// CHECK_FRAME: case_inline_header dwarf.c@inline_header

// CASE: inline_nested
// CHECK_FRAME: case_inline_nested dwarf.c@inline_nested

// CASE: inline_twice1
// CHECK_FRAME: case_inline_twice dwarf.c@inline_twice1

// CASE: inline_twice2
// CHECK_FRAME: case_inline_twice dwarf.c@inline_twice2

// CASE: clone
// CHECK_FRAME: clone_me dwarf.c@clone

// CASE: split
// CHECK_FRAME: split_me dwarf.c@split

// CASE: macro
// CHECK_FRAME: case_macro dwarf.c@macro

// CASE: cxx_method
// CHECK_FRAME: dwarf_ns::Klass::method dwarf_cxx.cpp@cxx_method

// CASE: cxx_static
// CHECK_FRAME: dwarf_ns::Klass::static_method dwarf_cxx.cpp@cxx_static

// CASE: cxx_template
// CHECK_FRAME: dwarf_ns::templ<int> dwarf_cxx.cpp@cxx_template

// CASE: cxx_overload
// CHECK_FRAME: dwarf_ns::overload dwarf_cxx.cpp@cxx_overload

// CASE: cxx_internal
// CHECK_FRAME: dwarf_ns::internal dwarf_cxx.cpp@cxx_internal

// CASE: cxx_split
// CHECK_FRAME: dwarf_ns::Klass::split_method dwarf_cxx.cpp@cxx_split

// CASE: static_init
// CHECK_FRAME: _GLOBAL__sub_I_dwarf_cxx.cpp dwarf_cxx.cpp@static_init
