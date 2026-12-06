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
 * Debuggee for tests/test_catchsegv.py, whose behavior is selected by the
 * first argument.
 *
 * It's built both by the main project, and by this one, so that the tests
 * that reach inside the debuggee (minidumps, dialogs, child processes) run
 * against every toolchain and architecture the test apps are built with.
 */


#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "macros.h"


static int *volatile g_pNull = nullptr;


static NO_INLINE void
FaultingFunction(void)
{
    *g_pNull = 0;
}


// Crash, after printing the IDs and address that the minidump is expected to
// contain.
static int
crash(void)
{
    printf("pid=%lu\n", GetCurrentProcessId());
    printf("tid=%lu\n", GetCurrentThreadId());
    printf("func=0x%llx\n", (unsigned long long)(UINT_PTR)&FaultingFunction);
    printf("ptr_size=%u\n", (unsigned)sizeof(void *));
    fflush(stdout);

    FaultingFunction();

    return EXIT_FAILURE;
}


// Echo the arguments, to verify how catchsegv quotes them.
static int
args(int argc, char **argv)
{
    for (int i = 2; i < argc; ++i) {
        printf("arg=<%s>\n", argv[i]);
    }
    fflush(stdout);
    return EXIT_SUCCESS;
}


static int
outputDebugString(void)
{
    OutputDebugStringA("test_catchsegv_app: OutputDebugString marker\n");
    return EXIT_SUCCESS;
}


#define FIRST_CHANCE_EXCEPTION_CODE 0xE0000001


static LONG CALLBACK
vectoredHandler(PEXCEPTION_POINTERS pExceptionInfo)
{
    if (pExceptionInfo->ExceptionRecord->ExceptionCode == FIRST_CHANCE_EXCEPTION_CODE) {
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}


static NO_INLINE void
RaiseFirstChanceException(void)
{
    RaiseException(FIRST_CHANCE_EXCEPTION_CODE, 0, 0, NULL);
}


// Raise an exception which is handled, so the debugger only ever sees it as
// first chance.
static int
firstChance(void)
{
    AddVectoredExceptionHandler(1, vectoredHandler);
    RaiseFirstChanceException();
    printf("survived first chance exception\n");
    fflush(stdout);
    return EXIT_SUCCESS;
}


static int
env(void)
{
    char szValue[256];
    DWORD dwRet = GetEnvironmentVariableA("_NO_DEBUG_HEAP", szValue, sizeof szValue);
    printf("_NO_DEBUG_HEAP=%s\n", dwRet && dwRet < sizeof szValue ? szValue : "(unset)");
    fflush(stdout);
    return EXIT_SUCCESS;
}


// Called from the message box's modal loop, so once the message box is up.
static VOID CALLBACK
messageBoxShown(HWND hWnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
    KillTimer(NULL, idEvent);
    printf("message_box_shown\n");
    fflush(stdout);
}


static int
messageBox(void)
{
    SetTimer(NULL, 0, 0, messageBoxShown);
    MessageBoxA(NULL, "test_catchsegv_app", "test_catchsegv_app", MB_OK);
    return EXIT_SUCCESS;
}


// Spawn a copy of this program with the given arguments.
static bool
spawnSelf(const char *szArgs, bool bInheritHandles, DWORD *pdwProcessId)
{
    char szModule[MAX_PATH];
    GetModuleFileNameA(NULL, szModule, sizeof szModule);

    char szCommand[MAX_PATH + 64];
    snprintf(szCommand, sizeof szCommand, "\"%s\" %s", szModule, szArgs);

    STARTUPINFOA si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(NULL, szCommand, NULL, NULL, bInheritHandles, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "error: failed to spawn child (%lu)\n", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    *pdwProcessId = pi.dwProcessId;
    return true;
}


// Spawn a copy of this program which sleeps forever, then either sleep
// forever too or exit, depending on the given argument.
static int
spawnChild(const char *szThen)
{
    DWORD dwProcessId;
    if (!spawnSelf("sleep", false, &dwProcessId)) {
        return EXIT_FAILURE;
    }

    printf("child_pid=%lu\n", dwProcessId);
    fflush(stdout);

    if (strcmp(szThen, "exit") == 0) {
        return EXIT_SUCCESS;
    }

    Sleep(INFINITE);
    return EXIT_SUCCESS;
}


// Spawn a tree of copies of this program, with the given depth and width,
// where every process but the leaves exits as soon as it spawned its
// children, often before they even started running.  The leaves print their
// process IDs through the inherited standard output, then either sleep
// forever or exit, depending on the given argument.
static int
spawnTree(int depth, int width, const char *szThen)
{
    if (depth <= 0) {
        printf("leaf_pid=%lu\n", GetCurrentProcessId());
        fflush(stdout);
        if (strcmp(szThen, "exit") == 0) {
            return EXIT_SUCCESS;
        }
        Sleep(INFINITE);
        return EXIT_SUCCESS;
    }

    char szArgs[64];
    snprintf(szArgs, sizeof szArgs, "spawn_tree %d %d %s", depth - 1, width, szThen);
    for (int i = 0; i < width; ++i) {
        DWORD dwProcessId;
        if (!spawnSelf(szArgs, true, &dwProcessId)) {
            return EXIT_FAILURE;
        }
    }

    return EXIT_SUCCESS;
}


// Report whether each process with the given IDs is still running, one per
// line.
static int
checkPids(int argc, char **argv)
{
    for (int i = 0; i < argc; ++i) {
        DWORD dwProcessId = strtoul(argv[i], NULL, 0);
        bool bRunning = false;
        HANDLE hProcess = OpenProcess(SYNCHRONIZE, FALSE, dwProcessId);
        if (hProcess) {
            bRunning = WaitForSingleObject(hProcess, 0) == WAIT_TIMEOUT;
            CloseHandle(hProcess);
        }
        printf("%s\n", bRunning ? "running" : "exited");
    }
    fflush(stdout);
    return EXIT_SUCCESS;
}


// Create a window and wait to be killed.  Used to start Wine's desktop
// process (explorer.exe) outside catchsegv's debugging tree.
static int
window(void)
{
    HWND hWnd = CreateWindowA("STATIC", "test_catchsegv_app", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, NULL, NULL);
    if (!hWnd) {
        return EXIT_FAILURE;
    }
    printf("ready\n");
    fflush(stdout);
    Sleep(INFINITE);
    return EXIT_SUCCESS;
}


int
main(int argc, char **argv)
{
    if (argc >= 2) {
        const char *szMode = argv[1];
        if (strcmp(szMode, "crash") == 0) {
            return crash();
        }
        if (strcmp(szMode, "args") == 0) {
            return args(argc, argv);
        }
        if (strcmp(szMode, "output_debug_string") == 0) {
            return outputDebugString();
        }
        if (strcmp(szMode, "first_chance") == 0) {
            return firstChance();
        }
        if (strcmp(szMode, "env") == 0) {
            return env();
        }
        if (strcmp(szMode, "message_box") == 0) {
            return messageBox();
        }
        if (strcmp(szMode, "window") == 0) {
            return window();
        }
        if (strcmp(szMode, "sleep") == 0) {
            Sleep(INFINITE);
            return EXIT_SUCCESS;
        }
        if (strcmp(szMode, "spawn_child") == 0 && argc == 3) {
            return spawnChild(argv[2]);
        }
        if (strcmp(szMode, "spawn_tree") == 0 && argc == 5) {
            return spawnTree(atoi(argv[2]), atoi(argv[3]), argv[4]);
        }
        if (strcmp(szMode, "check_pid") == 0 && argc >= 3) {
            return checkPids(argc - 2, argv + 2);
        }
    }

    fprintf(stderr,
            "usage: %s crash|args|output_debug_string|first_chance|env|message_box|window|sleep\n"
            "       %s spawn_child sleep|exit\n"
            "       %s spawn_tree <depth> <width> sleep|exit\n"
            "       %s check_pid <pid>...\n",
            argv[0], argv[0], argv[0], argv[0]);
    return EXIT_FAILURE;
}
