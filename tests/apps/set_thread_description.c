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
 * Name a thread with SetThreadDescription, rather than with the Thread Name
 * Exception, then crash in it, and check the debugger still uses the name to
 * describe the crashing thread, as it falls back to GetThreadDescription.
 */

#include <windows.h>

#include "macros.h"


typedef HRESULT (WINAPI *PFN_SETTHREADDESCRIPTION)(HANDLE, PCWSTR);


static NO_INLINE void
Crash(void)
{
    *((volatile int *)0) = 0; LINE_BARRIER
}


static DWORD WINAPI
threadProc(LPVOID lpParameter)
{
    (void)lpParameter;
    Crash();
    return 0;
}


int
main(int argc, char *argv[])
{
    // Only available on Windows 10 1607 and newer
    PFN_SETTHREADDESCRIPTION pfnSetThreadDescription =
        (PFN_SETTHREADDESCRIPTION)GetProcAddress(GetModuleHandleA("kernel32"),
                                                 "SetThreadDescription");
    if (!pfnSetThreadDescription) {
        return EXIT_SKIP;
    }

    HANDLE hThread = CreateThread(NULL, 0, threadProc, NULL, CREATE_SUSPENDED, NULL);
    if (FAILED(pfnSetThreadDescription(hThread, L"worker"))) {
        return EXIT_SKIP;
    }
    ResumeThread(hThread);
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);

    return 0;
}


// CHECK_STDERR: /^set_thread_description\.exe caused an Access Violation/
// CHECK_STDERR: /^Thread \d+ "worker":$/
// CHECK_STDERR: /  set_thread_description\.exe\!Crash\+0x[0-9a-f]+  \[.*\bset_thread_description\.c:45\]/
// CHECK_EXIT_CODE: 0xc0000005
