/*
 * Copyright 2026 Jose Fonseca
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */


/*
 * Debuggee for tests/test_drmingw.cpp:
 *
 *   test_drmingw_child.exe <path/to/drmingw.exe>
 *
 * crashes, and from its unhandled exception filter spawns
 * `drmingw.exe -p <pid> -e <event>` the same way the system does when drmingw
 * is registered as the AeDebug debugger.
 *
 *   test_drmingw_child.exe --jdinfo <path/to/drmingw.exe>
 *
 * does the same, but also passes `-j <address>` of a JIT_DEBUG_INFO with the
 * exception record and context, as the system does since Vista, and, rather
 * than re-executing the faulting instruction, waits for drmingw to terminate
 * it.
 *
 *   test_drmingw_child.exe --tid <path/to/drmingw.exe>
 *
 * spawns `drmingw.exe -p <pid> -e <event> -t <tid>` with a suspended thread,
 * which crashes only once drmingw resumes it, as is done for WinRT apps.
 *
 *   test_drmingw_child.exe --wait
 *
 * merely waits, for drmingw to attach to it by name.
 *
 *   test_drmingw_child.exe --crash
 *
 * merely crashes, for the system to launch the registered AeDebug debugger.
 *
 * It's built both by the main project, and by this one, so that drmingw's
 * JIT attachment is tested against every toolchain and architecture the test
 * apps are built with.
 */


#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include <windows.h>
#include <shellapi.h>

#include "macros.h"


#define TIMEOUT_MS 60000


static int *volatile g_pNull = nullptr;

static const wchar_t *g_szDrMingw = nullptr;

static bool g_bJitDebugInfo = false;
static EXCEPTION_RECORD g_ExceptionRecord;
static CONTEXT g_Context;
static JIT_DEBUG_INFO g_JitDebugInfo;


static NO_INLINE void
FaultingFunction(void)
{
    *g_pNull = 0;
}


static LONG WINAPI
jitFilter(PEXCEPTION_POINTERS pExceptionInfo)
{
    // Mimic what the system does with the AeDebug "Debugger" command line:
    // create an inheritable event, launch the debugger with our process ID and
    // the event handle, and wait for the debugger to signal it once attached.
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE hEvent = CreateEventW(&sa, TRUE, FALSE, NULL);
    if (!hEvent) {
        fprintf(stderr, "child: CreateEvent failed (%lu)\n", GetLastError());
        ExitProcess(EXIT_FAILURE);
    }

    wchar_t szCommand[MAX_PATH + 96];
    int len = _snwprintf(szCommand, _countof(szCommand), L"\"%ls\" -p %lu -e %Iu", g_szDrMingw,
                         GetCurrentProcessId(), (UINT_PTR)hEvent);
    if (g_bJitDebugInfo && len > 0 && len < (int)_countof(szCommand)) {
        g_ExceptionRecord = *pExceptionInfo->ExceptionRecord;
        g_Context = *pExceptionInfo->ContextRecord;
        g_JitDebugInfo.dwSize = sizeof g_JitDebugInfo;
#if defined(_M_X64) || defined(__x86_64__)
        g_JitDebugInfo.dwProcessorArchitecture = PROCESSOR_ARCHITECTURE_AMD64;
#elif defined(_M_ARM64) || defined(__aarch64__)
        g_JitDebugInfo.dwProcessorArchitecture = PROCESSOR_ARCHITECTURE_ARM64;
#else
        g_JitDebugInfo.dwProcessorArchitecture = PROCESSOR_ARCHITECTURE_INTEL;
#endif
        g_JitDebugInfo.dwThreadID = GetCurrentThreadId();
        g_JitDebugInfo.lpExceptionAddress =
            (ULONG64)(UINT_PTR)pExceptionInfo->ExceptionRecord->ExceptionAddress;
        g_JitDebugInfo.lpExceptionRecord = (ULONG64)(UINT_PTR)&g_ExceptionRecord;
        g_JitDebugInfo.lpContextRecord = (ULONG64)(UINT_PTR)&g_Context;
        _snwprintf(szCommand + len, _countof(szCommand) - len, L" -j %p", (void *)&g_JitDebugInfo);
    }
    szCommand[_countof(szCommand) - 1] = L'\0';

    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(NULL, szCommand, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "child: CreateProcess(\"%ls\") failed (%lu)\n", szCommand,
                GetLastError());
        ExitProcess(EXIT_FAILURE);
    }
    CloseHandle(pi.hThread);

    HANDLE handles[2] = {hEvent, pi.hProcess};
    DWORD dwRet = WaitForMultipleObjects(2, handles, FALSE, TIMEOUT_MS);
    if (dwRet != WAIT_OBJECT_0) {
        fprintf(stderr, "child: drmingw failed to attach (%lu)\n", dwRet);
        ExitProcess(EXIT_FAILURE);
    }
    if (g_bJitDebugInfo) {
        // drmingw reports the exception from the JIT debug info, and holds
        // this process until it exits, then terminates it, before letting it
        // run again.
        WaitForSingleObject(pi.hProcess, TIMEOUT_MS);
        fprintf(stderr, "child: drmingw didn't terminate this process\n");
        ExitProcess(EXIT_FAILURE);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(hEvent);

    // The real JIT returns EXCEPTION_CONTINUE_SEARCH here, but from a
    // user-installed top-level filter that would make UnhandledExceptionFilter
    // proceed to launch the registered AeDebug debugger (or winedbg on Wine).
    // Instead re-execute the faulting instruction: now that a debugger is
    // attached, the exception goes to drmingw as first chance, and, since
    // UnhandledExceptionFilter returns EXCEPTION_CONTINUE_SEARCH when it
    // detects a debugger, as second chance too, whereupon drmingw holds this
    // process until it exits, then terminates it.
    return EXCEPTION_CONTINUE_EXECUTION;
}


static DWORD WINAPI
faultingThread(LPVOID lpParameter)
{
    (void)lpParameter;
    FaultingFunction();
    return 0;
}


// Spawn drmingw to attach and resume a suspended thread, which then crashes.
static int
resumeThread(void)
{
    HANDLE hThread = CreateThread(NULL, 0, faultingThread, NULL, CREATE_SUSPENDED, NULL);
    if (!hThread) {
        fprintf(stderr, "child: CreateThread failed (%lu)\n", GetLastError());
        return EXIT_FAILURE;
    }

    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE hEvent = CreateEventW(&sa, TRUE, FALSE, NULL);
    if (!hEvent) {
        fprintf(stderr, "child: CreateEvent failed (%lu)\n", GetLastError());
        return EXIT_FAILURE;
    }

    wchar_t szCommand[MAX_PATH + 96];
    _snwprintf(szCommand, _countof(szCommand), L"\"%ls\" -p %lu -e %Iu -t %lu", g_szDrMingw,
               GetCurrentProcessId(), (UINT_PTR)hEvent, GetThreadId(hThread));
    szCommand[_countof(szCommand) - 1] = L'\0';

    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(NULL, szCommand, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "child: CreateProcess(\"%ls\") failed (%lu)\n", szCommand, GetLastError());
        return EXIT_FAILURE;
    }
    CloseHandle(pi.hThread);

    HANDLE handles[2] = {hEvent, pi.hProcess};
    DWORD dwRet = WaitForMultipleObjects(2, handles, FALSE, TIMEOUT_MS);
    if (dwRet != WAIT_OBJECT_0) {
        fprintf(stderr, "child: drmingw failed to attach (%lu)\n", dwRet);
        return EXIT_FAILURE;
    }

    // drmingw terminates this process, once it exits, after the thread crashes
    WaitForSingleObject(hThread, TIMEOUT_MS);
    fprintf(stderr, "child: thread was not resumed, or survived the fault\n");
    return EXIT_FAILURE;
}


int
main(void)
{
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc == 2 && wcscmp(argv[1], L"--wait") == 0) {
        Sleep(TIMEOUT_MS);
        return EXIT_SUCCESS;
    }
    if (argv && argc == 2 && wcscmp(argv[1], L"--crash") == 0) {
        // Unlike below, don't pass SEM_NOGPFAULTERRORBOX, which stops the
        // system from launching the AeDebug debugger.
        SetErrorMode(SEM_FAILCRITICALERRORS);
        FaultingFunction();
        fprintf(stderr, "child: unexpectedly survived the fault\n");
        return EXIT_FAILURE;
    }
    bool bTid = argv && argc == 3 && wcscmp(argv[1], L"--tid") == 0;
    g_bJitDebugInfo = argv && argc == 3 && wcscmp(argv[1], L"--jdinfo") == 0;
    if (!argv || (argc != 2 && !bTid && !g_bJitDebugInfo)) {
        fprintf(stderr, "usage: test_drmingw_child.exe [--tid|--jdinfo] <path/to/drmingw.exe>\n"
                        "       test_drmingw_child.exe --wait\n"
                        "       test_drmingw_child.exe --crash\n");
        return EXIT_FAILURE;
    }
    g_szDrMingw = argv[argc - 1];

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);

    if (bTid) {
        return resumeThread();
    }

    SetUnhandledExceptionFilter(jitFilter);

    FaultingFunction();

    fprintf(stderr, "child: unexpectedly survived the fault\n");
    return EXIT_FAILURE;
}
