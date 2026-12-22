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
 * Checks that exchndl reports crashes on threads other than the one that
 * set it up, whether they were started before or after.  DYNAMIC loads
 * exchndl.dll with LoadLibrary, whose DllMain installs the filter; otherwise
 * it's linked to the program, and ExcHndlInit installs the filter.
 */


#include <stdio.h>
#include <string.h>

#include <windows.h>
#include <process.h>

#include "exchndl.h"
#include "tap.h"


static const DWORD EXIT_CODE_FILTERED = 0xC0DE;


static LONG WINAPI
testExceptionFilter(PEXCEPTION_POINTERS pExceptionInfo)
{
    (void)pExceptionInfo;
    ExitThread(EXIT_CODE_FILTERED);
}


static int *volatile g_pNull = NULL;

#define DEFINE_CRASH(N) \
    __attribute__((noinline)) static void crashThread##N(void) { *g_pNull = 0; }

DEFINE_CRASH(0)
DEFINE_CRASH(1)
DEFINE_CRASH(2)
DEFINE_CRASH(3)
DEFINE_CRASH(4)
DEFINE_CRASH(5)


typedef void (*PFN_CRASH)(void);

static const PFN_CRASH g_pfnCrash[] = {
    crashThread0,
    crashThread1,
    crashThread2,
    crashThread3,
    crashThread4,
    crashThread5,
};

static const unsigned NUM_THREADS = _countof(g_pfnCrash);

static HANDLE g_hEvents[NUM_THREADS];
static HANDLE g_hThreads[NUM_THREADS];


static DWORD WINAPI
threadProc(LPVOID lpParameter)
{
    unsigned i = (unsigned)(UINT_PTR)lpParameter;
    WaitForSingleObject(g_hEvents[i], INFINITE);
    g_pfnCrash[i]();
    return 0;
}


static unsigned __stdcall
crtThreadProc(void *arg)
{
    return threadProc(arg);
}


// Starts threads i (CreateThread) and i + 1 (_beginthreadex)
static void
startThreads(unsigned i, const char *szPhase)
{
    for (unsigned j = i; j < i + 2; ++j) {
        g_hEvents[j] = CreateEventA(NULL, TRUE, FALSE, NULL);
        if (j == i) {
            g_hThreads[j] = CreateThread(NULL, 0, threadProc, (LPVOID)(UINT_PTR)j, 0, NULL);
        } else {
            g_hThreads[j] =
                (HANDLE)_beginthreadex(NULL, 0, crtThreadProc, (void *)(UINT_PTR)j, 0, NULL);
        }
        bool ok = g_hEvents[j] != NULL && g_hThreads[j] != NULL;
        test_line(ok, "start thread %u (%s, %s)", j, j == i ? "CreateThread" : "_beginthreadex",
                  szPhase);
        if (!ok) {
            test_diagnostic_last_error();
            test_exit();
        }
    }
}


int
main(int argc, char **argv)
{
    bool ok;

    const char *szReport = PROG_NAME ".RPT";
    DeleteFileA(szReport);

    // exchndl chains to this filter, which ends the crashing thread
    SetUnhandledExceptionFilter(testExceptionFilter);

#if DYNAMIC
    startThreads(0, "before LoadLibrary");

    HMODULE hModule = LoadLibraryA("exchndl.dll");
    ok = hModule != NULL;
    test_line(ok, "LoadLibraryA(\"exchndl.dll\")");
    if (!ok) {
        test_diagnostic_last_error();
        test_exit();
    }

    typedef VOID(APIENTRY * PFN_EXCHNDLINIT)(void);
    PFN_EXCHNDLINIT pfnExcHndlInit = (PFN_EXCHNDLINIT)GetProcAddress(hModule, "ExcHndlInit");
    typedef BOOL(APIENTRY * PFN_SETLOGFILENAMEA)(const char *pszLogFileName);
    PFN_SETLOGFILENAMEA pfnSetLogFileNameA =
        (PFN_SETLOGFILENAMEA)GetProcAddress(hModule, "ExcHndlSetLogFileNameA");
    ok = pfnExcHndlInit != NULL && pfnSetLogFileNameA != NULL;
    test_line(ok, "GetProcAddress(\"ExcHndlInit\", \"ExcHndlSetLogFileNameA\")");
    if (!ok) {
        test_diagnostic_last_error();
        test_exit();
    }

    startThreads(2, "after LoadLibrary");

    pfnExcHndlInit();

    ok = pfnSetLogFileNameA(szReport);
    test_line(ok, "ExcHndlSetLogFileNameA(\"%s\")", szReport);

    startThreads(4, "after ExcHndlInit");
#else
    startThreads(0, "before ExcHndlInit");
    startThreads(2, "before ExcHndlInit");

    ExcHndlInit();

    ok = ExcHndlSetLogFileNameA(szReport);
    test_line(ok, "ExcHndlSetLogFileNameA(\"%s\")", szReport);

    startThreads(4, "after ExcHndlInit");
#endif

    // One at a time, as exchndl reports only the first of simultaneous crashes
    for (unsigned i = 0; i < NUM_THREADS; ++i) {
        SetEvent(g_hEvents[i]);
        DWORD dwWait = WaitForSingleObject(g_hThreads[i], 30000);
        DWORD dwExitCode = 0;
        ok = dwWait == WAIT_OBJECT_0 && GetExitCodeThread(g_hThreads[i], &dwExitCode) &&
             dwExitCode == EXIT_CODE_FILTERED;
        test_line(ok, "thread %u exit code 0x%lX", i, dwExitCode);
        CloseHandle(g_hThreads[i]);
        CloseHandle(g_hEvents[i]);
    }

    FILE *fp = fopen(szReport, "rt");
    ok = fp != NULL;
    test_line(ok, "fopen(\"%s\")", szReport);
    if (ok) {
        char szPatterns[NUM_THREADS][128];
        bool found[NUM_THREADS] = {};
        for (unsigned i = 0; i < NUM_THREADS; ++i) {
            _snprintf(szPatterns[i], sizeof szPatterns[i], " %s!crashThread%u+0x",
                      PROG_NAME ".exe", i);
        }

        const char *szCrashPattern = " caused an Access Violation ";
        unsigned nCrashes = 0;

        char szLine[512];
        while (fgets(szLine, sizeof szLine, fp)) {
            if (strstr(szLine, szCrashPattern)) {
                ++nCrashes;
            }
            for (unsigned i = 0; i < NUM_THREADS; ++i) {
                if (strstr(szLine, szPatterns[i])) {
                    found[i] = true;
                }
            }
        }

        ok = nCrashes == NUM_THREADS;
        test_line(ok, "%u crashes reported, expected %u", nCrashes, NUM_THREADS);
        for (unsigned i = 0; i < NUM_THREADS; ++i) {
            test_line(found[i], "strstr(\"%s\")", szPatterns[i]);
            ok = ok && found[i];
        }

        if (!ok) {
            fseek(fp, 0, SEEK_SET);
            while (fgets(szLine, sizeof szLine, fp)) {
                fprintf(stderr, "%s", szLine);
            }
        }

        fclose(fp);
    }

    test_exit();
}
