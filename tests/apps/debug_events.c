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
 * Generate the debug events catchsegv -v reports, i.e., thread creation and
 * exit, DLL loading and unloading, debug strings, and RIP events, then crash.
 */

#include <windows.h>

#ifndef DBG_RIPEXCEPTION
#define DBG_RIPEXCEPTION 0x40010007
#endif

static DWORD WINAPI
threadProc(LPVOID lpParameter)
{
    (void)lpParameter;
    return 0;
}

int
main(int argc, char *argv[])
{
    HANDLE hThread = CreateThread(NULL, 0, threadProc, NULL, 0, NULL);
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);

    // A DLL nothing else loads, so that it gets unloaded too
    HMODULE hModule = LoadLibraryA("msimg32.dll");
    FreeLibrary(hModule);

    OutputDebugStringA("debug_events: OutputDebugString\n");

    // ntdll turns DBG_RIPEXCEPTION exceptions into RIP events for the
    // debugger, much like it turns DBG_PRINTEXCEPTION_C ones into debug
    // strings.  Without a debugger, they'd be unhandled.
    if (IsDebuggerPresent()) {
        ULONG_PTR Arguments[2] = {ERROR_INVALID_HANDLE, SLE_WARNING};
        RaiseException(DBG_RIPEXCEPTION, 0, 2, Arguments);
    }

    *((volatile int *)0) = 0;
    return 0;
}

// CATCHSEGV_OPTIONS: -v
// CHECK_STDERR: /^CREATE_PROCESS PID=\d+ TID=\d+ /
// CHECK_STDERR: /^CREATE_THREAD PID=\d+ TID=\d+$/
// CHECK_STDERR: /^EXIT_THREAD PID=\d+ TID=\d+ dwExitCode=0x0$/
// CHECK_STDERR: /(?i)^LOAD_DLL PID=\d+ TID=\d+ .*\bmsimg32\.dll$/
// CHECK_STDERR: /^UNLOAD_DLL PID=\d+ TID=\d+ /
// CHECK_STDERR: /^OUTPUT_DEBUG_STRING PID=\d+ TID=\d+$/
// CHECK_STDERR: /^debug_events: OutputDebugString$/
// CHECK_STDERR: /^RIP PID=\d+ TID=\d+ dwError=0x6 dwType=3$/
// CHECK_STDERR: /^EXCEPTION PID=\d+ TID=\d+ ExceptionCode=0xc0000005 dwFirstChance=0$/
// CHECK_STDERR: /^EXIT_PROCESS PID=\d+ TID=\d+ /
// CHECK_STDERR: /  debug_events\.exe\!main\+0x[0-9a-f]+  \[.*\bdebug_events\.c:67\]/
// CHECK_EXIT_CODE: 0xc0000005
