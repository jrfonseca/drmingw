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
 * Unit tests of the debugger library (src/debugger), for code which the end-to-end
 * tests can't easily reach:
 *
 *   test_debugger.exe
 *
 * It runs itself as the debuggee, with:
 *
 *   test_debugger.exe --child
 */


#include "tap.h"

#include <string.h>
#include <wchar.h>

#include <windows.h>
#include <shellapi.h>

#include "debugger.h"
#include "symbols.h"
#include "apps/wine.h"


/*
 * GetFileNameFromMapping
 */

static HANDLE
createTempFile(const char *data, wchar_t *szFileName)
{
    wchar_t szTempPath[MAX_PATH];
    GetTempPathW(_countof(szTempPath), szTempPath);
    if (!GetTempFileNameW(szTempPath, L"tst", 0, szFileName)) {
        return INVALID_HANDLE_VALUE;
    }

    HANDLE hFile =
        CreateFileW(szFileName, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD cbWritten = 0;
        DWORD cbData = (DWORD)strlen(data);
        if (cbData) {
            WriteFile(hFile, data, cbData, &cbWritten, NULL);
        }
    }
    return hFile;
}


// Strip the `\\?\` prefix, if any
static const wchar_t *
stripPrefix(const wchar_t *szPath)
{
    if (wcsncmp(szPath, L"\\\\?\\", 4) == 0) {
        return szPath + 4;
    }
    return szPath;
}


static void
testGetFileNameFromMapping(void)
{
    wchar_t szFileName[MAX_PATH];
    HANDLE hFile = createTempFile("drmingw", szFileName);
    test_line(hFile != INVALID_HANDLE_VALUE, "create temporary file");
    if (hFile != INVALID_HANDLE_VALUE) {
        wchar_t szExpected[MAX_PATH] = L"";
        DWORD dwRet =
            GetFinalPathNameByHandleW(hFile, szExpected, _countof(szExpected), FILE_NAME_OPENED);
        if (!dwRet || dwRet >= _countof(szExpected)) {
            wcsncpy(szExpected, szFileName, _countof(szExpected));
        }

        wchar_t szPath[MAX_PATH] = L"";
        bool ok = GetFileNameFromMapping(hFile, szPath, _countof(szPath)) != FALSE;
        test_line(ok, "GetFileNameFromMapping");
        if (ok) {
            ok = _wcsicmp(stripPrefix(szPath), stripPrefix(szExpected)) == 0;
            test_line(ok, "GetFileNameFromMapping \"%ls\"", szPath);
            if (!ok) {
                test_diagnostic("expected \"%ls\"", szExpected);
            }
        }

        CloseHandle(hFile);
    }

    // Files of zero length can't be mapped
    hFile = createTempFile("", szFileName);
    if (hFile != INVALID_HANDLE_VALUE) {
        wchar_t szPath[MAX_PATH] = L"";
        bool ok = GetFileNameFromMapping(hFile, szPath, _countof(szPath)) == FALSE;
        test_line(ok, "GetFileNameFromMapping fails on an empty file");
        CloseHandle(hFile);
    }
}


/*
 * DebugMainLoop
 */

// Load and unload a DLL, for the debugger to see both, then exit.
static int
child(void)
{
    HMODULE hModule = LoadLibraryW(L"version.dll");
    if (!hModule) {
        return EXIT_FAILURE;
    }
    FreeLibrary(hModule);
    return EXIT_SUCCESS;
}


static bool
debugChild(void)
{
    wchar_t szSelf[MAX_PATH];
    GetModuleFileNameW(NULL, szSelf, _countof(szSelf));
    wchar_t szCommand[MAX_PATH + 16];
    _snwprintf(szCommand, _countof(szCommand), L"\"%ls\" --child", szSelf);
    szCommand[_countof(szCommand) - 1] = L'\0';

    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    bool ok = CreateProcessW(NULL, szCommand, NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL,
                             NULL, &si, &pi) != FALSE;
    test_line(ok, "CreateProcessW(\"%ls\")", szCommand);
    if (!ok) {
        test_diagnostic_last_error();
        return false;
    }

    ok = DebugMainLoop() != FALSE;
    test_line(ok, "DebugMainLoop()");

    DWORD dwExitCode = STILL_ACTIVE;
    GetExitCodeProcess(pi.hProcess, &dwExitCode);
    test_line(dwExitCode == EXIT_SUCCESS, "child exit code %lu", dwExitCode);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ok;
}


// Check that debugging a process, which loads and unloads modules, leaves no
// handles open, such as those of the modules' files.
static void
testDebugHandles(void)
{
    SetSymOptions(FALSE);

    // Once first, as the first debug event creates the thread's debug object,
    // which stays.
    if (!debugChild()) {
        return;
    }

    DWORD dwBefore = 0;
    GetProcessHandleCount(GetCurrentProcess(), &dwBefore);
    if (!debugChild()) {
        return;
    }
    DWORD dwAfter = 0;
    GetProcessHandleCount(GetCurrentProcess(), &dwAfter);

    // Wine doesn't count handles
    if (dwBefore == 0 && insideWine()) {
        test_diagnostic("skipping handle count check, as Wine doesn't count handles");
        return;
    }
    test_line(dwAfter == dwBefore, "no handles leaked by DebugMainLoop (%lu before, %lu after)",
              dwBefore, dwAfter);
}


int
main(void)
{
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc == 2 && wcscmp(argv[1], L"--child") == 0) {
        return child();
    }

    testGetFileNameFromMapping();
    testDebugHandles();

    test_exit();
}
