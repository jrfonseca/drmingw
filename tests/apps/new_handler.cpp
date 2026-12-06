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
 * Crash in a new handler, which the C++ runtime calls back from operator new
 * when an allocation fails, and check that the runtime's frame is named,
 * even when, as usual, the runtime is a DLL without debug info.
 */

#include <stdint.h>

#include <new>

#include "macros.h"


static void
NewHandler()
{
    *(volatile int *)0 = 0; LINE_BARRIER
}


int
main()
{
    std::set_new_handler(NewHandler);

    // Ask for more than half the address space, which can never succeed
    volatile size_t size = SIZE_MAX / 2 + 1;
    void *p = ::operator new(size);
    ::operator delete(p);

    return 0;
}

// CHECK_STDERR: /^new_handler\.exe caused an Access Violation/
// CHECK_STDERR: /  new_handler\.exe\!NewHandler\+0x[0-9a-f]+  \[.*\bnew_handler\.cpp:44\]/
// operator new is in the C++ runtime (e.g., libstdc++-6.dll or libc++.dll),
// whereas MSVC's statically linked operator new calls _callnewh in the CRT DLL.
// Without debug info, it's named from the PE symbol table, if any, or else
// from the DLL's exports.
// CHECK_STDERR: /(!|\()(operator new|_callnewh)\+0x[0-9a-f]+(  |\)|$)/
// CHECK_EXIT_CODE: 0xc0000005
