/*
 * Copyright 2009-2018 Jose Fonseca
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
 * Simple catchsegv like utility.
 */


#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include <io.h>
#include <fcntl.h>

#include <windows.h>
#include <dbghelp.h>
#include <mmsystem.h>

#include <string>

#include "log.h"
#include "debugger.h"
#include "symbols.h"
#include "getoptW.h"


// Characters of the status line shown on the console, if any
static size_t g_cchStatus = 0;
static bool g_bAtLineStart = true;


static void
clearStatus(void)
{
    if (g_cchStatus) {
        fwprintf(stderr, L"\r%*ls\r", (int)g_cchStatus, L"");
        g_cchStatus = 0;
    }
}


static void
outputCallback(const wchar_t *s)
{
    clearStatus();
    fputws(s, stderr);
    size_t len = wcslen(s);
    if (len) {
        g_bAtLineStart = s[len - 1] == L'\n';
    }
    fflush(stderr);
}


// Show progress on a single line, which the next output replaces.  A finished
// status (100%) just clears it, as is the output that follows.
static void
statusCallback(const wchar_t *szText, int nPercent, BOOL bError)
{
    if (!g_bAtLineStart) {
        return;
    }

    clearStatus();
    if (!szText || nPercent >= 100) {
        fflush(stderr);
        return;
    }

    size_t cchMax = 79;
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_ERROR_HANDLE), &csbi) &&
        csbi.dwSize.X > 1) {
        cchMax = csbi.dwSize.X - 1;
    }
    std::wstring text(szText);
    if (text.size() > cchMax) {
        text.resize(cchMax);
    }

    fputws(text.c_str(), stderr);
    fflush(stderr);
    g_cchStatus = text.size();
}


static bool
isConsole(HANDLE hHandle)
{
    DWORD dwMode;
    return GetFileType(hHandle) == FILE_TYPE_CHAR && GetConsoleMode(hHandle, &dwMode);
}


static ULONG g_TimeOut = 0;
static HANDLE g_hTimer = NULL;
static HANDLE g_hTimerQueue = NULL;
static HANDLE g_hJob = NULL;
static ULONGLONG g_StartTime = 0;
static BOOL g_TimerIgnore = FALSE;
static DWORD g_Period = 1000;
static BOOL g_ModalDialogIgnore = FALSE;


// Terminate the debuggee, along with any processes it spawned, as these are
// debugged too, and the debugger would otherwise wait for them to exit.
static void
TerminateProcessById(DWORD dwProcessId)
{
    BOOL bTerminated = FALSE;
    if (g_hJob) {
        bTerminated = TerminateJobObject(g_hJob, 3);
    }
    if (!bTerminated) {
        HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, dwProcessId);
        if (hProcess) {
            bTerminated = TerminateProcess(hProcess, 3);
            CloseHandle(hProcess);
        }
    }
    if (!bTerminated) {
        fwprintf(stderr, L"catchsegv: error: failed to interrupt target (0x%08lx)\n", GetLastError());
        exit(EXIT_FAILURE);
    }
}


// A process spawned by a debuggee is debugged too, but the debugger only
// learns of it once it starts running, which can be after its parent exited.
// So tell whether any process in the job is still being debugged.
static BOOL
HasPendingProcesses(void)
{
    union {
        JOBOBJECT_BASIC_PROCESS_ID_LIST List;
        BYTE Buffer[sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + 255 * sizeof(ULONG_PTR)];
    } u;
    // When there are more processes than fit, the list is still filled.
    if (!QueryInformationJobObject(g_hJob, JobObjectBasicProcessIdList, &u, sizeof u, NULL) &&
        GetLastError() != ERROR_MORE_DATA) {
        return FALSE;
    }

    for (DWORD i = 0; i < u.List.NumberOfProcessIdsInList; ++i) {
        DWORD dwProcessId = (DWORD)u.List.ProcessIdList[i];
        HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, dwProcessId);
        if (!hProcess) {
            continue;
        }
        BOOL bDebugged = FALSE;
        if (WaitForSingleObject(hProcess, 0) == WAIT_TIMEOUT &&
            !CheckRemoteDebuggerPresent(hProcess, &bDebugged)) {
            bDebugged = FALSE;
        }
        CloseHandle(hProcess);
        if (bDebugged) {
            return TRUE;
        }
    }

    return FALSE;
}


/*
 * Periodically scans the desktop for modal dialog windows.
 *
 * See also http://msdn.microsoft.com/en-us/library/ms940840.aspx
 */
static BOOL CALLBACK
EnumWindowCallback(HWND hWnd, LPARAM lParam)
{
    DWORD dwProcessId = 0;
    DWORD dwThreadId;

    dwThreadId = GetWindowThreadProcessId(hWnd, &dwProcessId);
    if (dwProcessId == (DWORD)lParam) {
        if (GetWindowLong(hWnd, GWL_STYLE) & DS_MODALFRAME) {
            wchar_t szWindowText[256];
            if (GetWindowTextW(hWnd, szWindowText, _countof(szWindowText)) <= 0) {
                szWindowText[0] = 0;
            }

            fwprintf(stderr, L"catchsegv: error: message dialog detected (%ls)\n", szWindowText);

            // Report it only once
            g_ModalDialogIgnore = TRUE;

            assert(dwThreadId != 0);

            TrapThread(dwProcessId, dwThreadId);

            return FALSE;
        }
    }

    return TRUE;
}


static VOID CALLBACK
TimeOutCallback(PVOID lpParam, BOOLEAN TimerOrWaitFired)
{
    DWORD dwProcessId = (DWORD)(UINT_PTR)lpParam;

    if (g_TimerIgnore) {
        return;
    }

    // Don't time out while dumping stacks or writing minidumps, which can
    // take a long time for big processes; terminating the process meanwhile
    // would truncate the output and make the minidump fail.
    if (DebuggerIsBusy()) {
        return;
    }

    if (!g_ModalDialogIgnore) {
        EnumWindows(EnumWindowCallback, (LPARAM)dwProcessId);
        if (g_ModalDialogIgnore) {
            // Dialog detected
            return;
        }
    }

    if (!g_TimeOut) {
        return;
    }

    // Discount the time the debugger spent busy (e.g., resolving symbols),
    // as the debuggee was suspended meanwhile.
    ULONGLONG ullElapsed = GetTickCount64() - g_StartTime - DebuggerBusyTime();
    if (ullElapsed < (ULONGLONG)g_TimeOut * 1000) {
        return;
    }

    fwprintf(stderr, L"catchsegv: time out (%lu sec) exceeded\n", g_TimeOut);

    g_TimerIgnore = TRUE;

    TerminateProcessById(dwProcessId);
}


static void
Usage(void)
{
    fputws(L"usage: catchsegv [options] -- <command-line>\n"
           L"\n"
           L"options:\n"
           L"  -?|-h, --help    displays command line help text\n"
           L"  -v, --verbose    enables verbose output from the debugger (repeat for more)\n"
           L"  -q, --quiet      no progress, nor messages from OutputDebugString\n"
           L"  -d, --debug      enables debugging output (for debugging catchsegv itself)\n"
           L"  -t SECONDS       specifies a timeout in seconds\n"
           L"  -1               dump stack on first chance exceptions\n"
           L"  -m               ignore modal dialogs\n"
           L"  -z               write minidumps\n"
           L"  -Z DIRECTORY     write minidumps to specified directory\n"
           L"  -H               use debug heap\n",
           stderr);
}


/*
 * Ignore Ctrl-C / Ctrl-Break events, so this process stays alive long enough
 * to dump the stack backtraces of the debuggee.  But honour the second event.
 */
static BOOL WINAPI
consoleCtrlHandler(DWORD fdwCtrlType)
{
    static int cCtrlC = 0;
    static int cCtrlBreak = 0;

    switch (fdwCtrlType) {
    case CTRL_C_EVENT:
        fwprintf(stderr, L"catchsegv: warning: caught Ctrl-C event\n");
        return cCtrlC++ ? FALSE : TRUE;
    case CTRL_BREAK_EVENT:
        fwprintf(stderr, L"catchsegv: warning: caught Ctrl-Break event\n");
        return cCtrlBreak++ ? FALSE : TRUE;
    default:
        return FALSE;
    }
}


/**
 * Determine whether an argument should be quoted.
 */
static bool
needsQuote(const wchar_t *arg)
{
    wchar_t c;
    while (true) {
        c = *arg++;
        if (c == L'\0') {
            break;
        }
        if (c == L' ' || c == L'\t' || c == L'\"') {
            return true;
        }
        if (c == L'\\') {
            c = *arg++;
            if (c == L'\0') {
                break;
            }
            if (c == L'"') {
                return true;
            }
        }
    }
    return false;
}


static void
quoteArg(std::wstring &s, const wchar_t *arg)
{
    wchar_t c;
    unsigned backslashes = 0;

    s.push_back(L'"');
    while (true) {
        c = *arg++;
        if (c == L'\0') {
            break;
        } else if (c == L'"') {
            while (backslashes) {
                s.push_back(L'\\');
                --backslashes;
            }
            s.push_back(L'\\');
        } else {
            if (c == L'\\') {
                ++backslashes;
            } else {
                backslashes = 0;
            }
        }
        s.push_back(c);
    }
    s.push_back(L'"');
}


int
wmain(int argc, wchar_t **argv)
{
    /*
     * Disable error message boxes.
     */

#ifdef NDEBUG
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    // Disable assertion failure message box
    // http://msdn.microsoft.com/en-us/library/sas1dkb2.aspx
    _set_error_mode(_OUT_TO_STDERR);
#ifdef _MSC_VER
    // Disable abort message box
    // http://msdn.microsoft.com/en-us/library/e631wekh.aspx
    _set_abort_behavior(0, _WRITE_ABORT_MSG);
#endif
#endif

    // Wine 10.0's UCRT writes wide characters to stderr one byte at a time
    // unless it is explicitly unbuffered, which fails in Unicode mode
    setvbuf(stderr, nullptr, _IONBF, 0);
    _setmode(_fileno(stderr), _O_U8TEXT);

    /*
     * Parse command line arguments
     */

    bool debugHeap = false;
    while (1) {
        static const struct option long_options[] = {{L"help", 0, NULL, 'h'},
                                                     {L"verbose", 0, NULL, 'v'},
                                                     {L"quiet", 0, NULL, 'q'},
                                                     {L"debug", 0, NULL, 'd'},
                                                     {NULL, 0, NULL, 0}};
        int opt = getoptW_long(argc, argv, L"?1dhHmt:zZ:vq", long_options, NULL);

        switch (opt) {
        case L'h':
            Usage();
            return 0;
        case L'v':
            ++debugOptions.verbosity;
            break;
        case L'd':
            debugOptions.debug_flag = true;
            break;
        case L'1':
            debugOptions.first_chance = true;
            break;
        case L'm':
            g_ModalDialogIgnore = TRUE;
            break;
        case L't':
            g_TimeOut = wcstoul(optarg, NULL, 0);
            break;
        case L'H':
            debugHeap = true;
            break;
        case L'z':
            debugOptions.minidump = true;
            break;
        case L'Z':
            debugOptions.minidump = true;
            debugOptions.minidumpDir = optarg;
            break;
        case L'q':
            debugOptions.verbosity = -1;
            break;
        case L'?':
            if (optopt == L'?') {
                Usage();
                return 0;
            }
            [[fallthrough]];
        default:
            opt = -1;
            break;
        }

        if (opt == -1) {
            break;
        }
    }

    /*
     * Concatenate remaining arguments into a command line
     */

    std::wstring commandLine;

    char sep = 0;
    while (optind < argc) {
        const wchar_t *arg = argv[optind];

        if (sep) {
            commandLine.push_back(sep);
        }

        if (needsQuote(arg)) {
            quoteArg(commandLine, arg);
        } else {
            commandLine.append(arg);
        }

        sep = ' ';

        ++optind;
    }

    if (commandLine.empty()) {
        fwprintf(stderr, L"catchsegv: error: no command line given\n\n");
        Usage();
        return EXIT_FAILURE;
    }

    setDumpCallback(&outputCallback);
    if (debugOptions.verbosity >= 0 && isConsole(GetStdHandle(STD_ERROR_HANDLE))) {
        setStatusCallback(&statusCallback);
    }

    SetConsoleCtrlHandler(&consoleCtrlHandler, TRUE);

    // Disable debug heap
    // https://msdn.microsoft.com/en-us/library/windows/desktop/aa366705.aspx
    if (!debugHeap) {
        SetEnvironmentVariableW(L"_NO_DEBUG_HEAP", L"1");
    }

    STARTUPINFOW StartupInfo;
    ZeroMemory(&StartupInfo, sizeof StartupInfo);
    StartupInfo.cb = sizeof StartupInfo;
    StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
    StartupInfo.wShowWindow = SW_SHOWNORMAL;

    PROCESS_INFORMATION ProcessInformation;
    ZeroMemory(&ProcessInformation, sizeof ProcessInformation);

    if (!CreateProcessW(NULL, // lpApplicationName
                        const_cast<wchar_t *>(commandLine.c_str()),
                        NULL, // lpProcessAttributes
                        NULL, // lpThreadAttributes
                        TRUE, // bInheritHandles
                        DEBUG_PROCESS | CREATE_SUSPENDED,
                        NULL, // lpEnvironment
                        NULL, // lpCurrentDirectory
                        &StartupInfo, &ProcessInformation)) {
        fwprintf(stderr, L"catchsegv: error: failed to create the process (0x%08lx)\n",
                 GetLastError());
        exit(EXIT_FAILURE);
    }

    // Put the debuggee in a job, which its descendants will inherit, so they
    // can all be terminated together on time out.  Do so before resuming it,
    // so it can't spawn any process meanwhile.  This is not essential, so
    // carry on if it fails (e.g., if nested jobs are not supported.)
    g_hJob = CreateJobObjectW(NULL, NULL);
    if (g_hJob && !AssignProcessToJobObject(g_hJob, ProcessInformation.hProcess)) {
        if (debugOptions.verbosity >= 1) {
            fwprintf(stderr, L"catchsegv: warning: failed to assign process to job (0x%08lx)\n",
                     GetLastError());
        }
        CloseHandle(g_hJob);
        g_hJob = NULL;
    }
    if (g_hJob) {
        DebugSetPendingProcessesCallback(HasPendingProcesses);
    }

    ResumeThread(ProcessInformation.hThread);

    DWORD dwProcessId = GetProcessId(ProcessInformation.hProcess);

    g_hTimerQueue = CreateTimerQueue();
    if (g_hTimerQueue == NULL) {
        fwprintf(stderr, L"catchsegv: error: failed to create a timer queue (0x%08lx)\n",
                 GetLastError());
        return EXIT_FAILURE;
    }

    TIMECAPS tc;
    MMRESULT mmRes = timeGetDevCaps(&tc, sizeof tc);
    if (mmRes == MMSYSERR_NOERROR && tc.wPeriodMax < g_Period) {
        g_Period = tc.wPeriodMax;
    }

    g_StartTime = GetTickCount64();

    if (!CreateTimerQueueTimer(&g_hTimer, g_hTimerQueue, (WAITORTIMERCALLBACK)TimeOutCallback,
                               (PVOID)(UINT_PTR)dwProcessId, g_Period, g_Period, 0)) {
        fwprintf(stderr, L"catchsegv: error: failed to CreateTimerQueueTimer failed (0x%08lx)\n",
                 GetLastError());
        return EXIT_FAILURE;
    }

    /*
     * Set DbgHelp options
     */

    SetSymOptions(debugOptions.debug_flag);

    /*
     * Main event loop.
     */

    DebugMainLoop();

    DWORD dwExitCode = STILL_ACTIVE;
    GetExitCodeProcess(ProcessInformation.hProcess, &dwExitCode);

    CloseHandle(ProcessInformation.hProcess);
    CloseHandle(ProcessInformation.hThread);

    return dwExitCode;
}
