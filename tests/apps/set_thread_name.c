/*
 * Name threads with the Thread Name Exception, both the calling thread and
 * another one by its ID, then crash in the latter, and check the debugger
 * logs the names, and uses them to describe the crashing thread.
 *
 * https://learn.microsoft.com/en-us/visualstudio/debugger/tips-for-debugging-threads
 */


#include <string.h>

#include <windows.h>

#include "macros.h"


static const DWORD MS_VC_EXCEPTION = 0x406D1388;


#pragma pack(push,8)
typedef struct tagTHREADNAME_INFO {
    DWORD dwType; // Must be 0x1000.
    LPCSTR szName; // Pointer to name (in user addr space).
    DWORD dwThreadID; // Thread ID (-1=caller thread).
    DWORD dwFlags; // Reserved for future use, must be zero.
} THREADNAME_INFO;
#pragma pack(pop)


static void
SetThreadName(DWORD dwThreadID,
              LPCSTR szThreadName)
{
    THREADNAME_INFO ti;
    ti.dwType = 0x1000;
    ti.szName = szThreadName;
    ti.dwThreadID = dwThreadID;
    ti.dwFlags = 0;

    // Only debuggers handle this exception, and MinGW lacks __try/__except
    // to handle it otherwise.
    if (IsDebuggerPresent()) {
        RaiseException(MS_VC_EXCEPTION, 0, sizeof ti / sizeof(ULONG_PTR), (ULONG_PTR *) &ti);
    }
}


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
    // Place the names where the debugger must read them across a page
    // boundary, and right before an inaccessible page.
    SYSTEM_INFO SystemInfo;
    GetSystemInfo(&SystemInfo);
    SIZE_T PageSize = SystemInfo.dwPageSize;
    char *pPages =
        (char *)VirtualAlloc(NULL, 3 * PageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD flOldProtect;
    VirtualProtect(pPages + 2 * PageSize, PageSize, PAGE_NOACCESS, &flOldProtect);

    char *szMain = pPages + PageSize - 2;
    memcpy(szMain, "main", sizeof "main");
    SetThreadName(-1, szMain);

    char *szWorker = pPages + 2 * PageSize - sizeof "worker";
    memcpy(szWorker, "worker", sizeof "worker");

    HANDLE hThread = CreateThread(NULL, 0, threadProc, NULL, CREATE_SUSPENDED, NULL);
    SetThreadName(GetThreadId(hThread), szWorker);
    ResumeThread(hThread);
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);

    return 0;
}


// CATCHSEGV_OPTIONS: -v
// CHECK_STDERR: /^THREAD_NAME PID=\d+ TID=\d+ dwThreadID=\d+ szName="main"$/
// CHECK_STDERR: /^THREAD_NAME PID=\d+ TID=\d+ dwThreadID=\d+ szName="worker"$/
// CHECK_STDERR: /^set_thread_name\.exe caused an Access Violation/
// CHECK_STDERR: /^Thread \d+ "worker":$/
// CHECK_STDERR: /  set_thread_name\.exe\!Crash\+0x[0-9a-f]+  \[.*\bset_thread_name\.c:51\]/
// CHECK_EXIT_CODE: 0xc0000005
