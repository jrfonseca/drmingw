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
 * Raise an exception which a vectored handler handles, so the debugger only
 * ever sees it as first chance, and check that catchsegv -1 dumps its stack.
 */

#include <stdio.h>

#include <windows.h>

#include "macros.h"


#define EXCEPTION_CODE 0xE0000001UL


static LONG CALLBACK
vectoredHandler(PEXCEPTION_POINTERS pExceptionInfo)
{
    if (pExceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_CODE) {
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}


static NO_INLINE void
RaiseFirstChanceException(void)
{
    RaiseException(EXCEPTION_CODE, 0, 0, NULL); LINE_BARRIER
}


int
main(int argc, char *argv[])
{
    AddVectoredExceptionHandler(1, vectoredHandler);
    RaiseFirstChanceException();
    printf("survived first chance exception\n");
    fflush(stdout);
    return 0;
}

// CATCHSEGV_OPTIONS: -1
// CHECK_STDERR: /^first_chance\.exe caused an Unknown \[0xE0000001\] Exception/
// CHECK_STDERR: /  first_chance\.exe\!RaiseFirstChanceException\+0x[0-9a-f]+  \[.*\bfirst_chance\.c:56\]/
// CHECK_STDOUT: /^survived first chance exception$/
// CHECK_EXIT_CODE: 0
