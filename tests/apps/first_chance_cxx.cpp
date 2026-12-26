/**************************************************************************
 *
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
 *
 **************************************************************************/

/*
 * Throw a C++ exception which is caught, so the debugger only ever sees it as
 * first chance, and check that catchsegv -1 names it and dumps its stack.
 */

#include <stdio.h>

#include <exception>


int
main()
{
#if defined(__GNUC__) && !defined(__SEH__)
    // DWARF unwinding doesn't raise a Windows exception
    return 125;
#else
    try {
        throw std::exception(); // @throw
    } catch (const std::exception &) {
        printf("caught C++ exception\n");
        fflush(stdout);
    }
    return 0;
#endif
}

// CATCHSEGV_OPTIONS: -1
// CHECK_STDERR: /^first_chance_cxx\.exe caused a (GCC C\+\+ exception|C\+\+ exception handling exception) /
// CHECK_FRAME: ...
// CHECK_FRAME: main first_chance_cxx.cpp@throw
// CHECK_STDOUT: /^caught C\+\+ exception$/
// CHECK_EXIT_CODE: 0
