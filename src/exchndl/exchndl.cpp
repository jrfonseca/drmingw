/*
 * Copyright 2002-2013 Jose Fonseca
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

#include "exchndl.h"

#include <assert.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <dbghelp.h>
#include <psapi.h>

#include <algorithm>
#include <string>
#include <vector>

#include "symbols.h"
#include "log.h"
#include "outdbg.h"
#include "package_version.h"


// Declare the static variables
static BOOL g_bHandlerSet = FALSE;
static LPTOP_LEVEL_EXCEPTION_FILTER g_prevExceptionFilter = nullptr;
static std::wstring g_szLogFileName = L"";
static HANDLE g_hReportFile = nullptr;
static BOOL g_bOwnReportFile = FALSE;

static void
writeReport(const wchar_t *szText)
{
    int cbNeeded = WideCharToMultiByte(CP_UTF8, 0, szText, -1, NULL, 0, NULL, NULL);
    if (cbNeeded <= 0) {
        return;
    }
    char *szTextA = (char *)malloc(cbNeeded);
    if (!szTextA) {
        return;
    }
    WideCharToMultiByte(CP_UTF8, 0, szText, -1, szTextA, cbNeeded, NULL, NULL);

    DWORD cbWritten;
    const char *p = szTextA;
    while (*p != '\0') {
        const char *q = p;
        while (*q != '\0' && *q != '\n') {
            ++q;
        }
        WriteFile(g_hReportFile, p, (DWORD)(q - p), &cbWritten, 0);
        if (*q == '\n') {
            WriteFile(g_hReportFile, "\r\n", 2, &cbWritten, 0);
            ++q;
        }
        p = q;
    }

    free(szTextA);
}


// Load the process' modules into DbgHelp, each with a handle to its file, as
// DbgHelp only looks for PDBs in a module's directory when it has one
// (https://github.com/jrfonseca/drmingw/issues/91), which it doesn't when it
// invades the process itself.  The handles must stay open until SymCleanup.
static void
loadModules(HANDLE hProcess, std::vector<HANDLE> &files)
{
    std::vector<HMODULE> modules(256);
    DWORD cbNeeded = 0;
    while (EnumProcessModules(hProcess, modules.data(), modules.size() * sizeof(HMODULE),
                              &cbNeeded) &&
           cbNeeded > modules.size() * sizeof(HMODULE)) {
        modules.resize(cbNeeded / sizeof(HMODULE));
    }
    modules.resize(std::min<size_t>(modules.size(), cbNeeded / sizeof(HMODULE)));

    for (HMODULE hModule : modules) {
        DWORD nSize = MAX_PATH;
        std::vector<WCHAR> path(nSize);
        DWORD dwRet;
        while ((dwRet = GetModuleFileNameW(hModule, path.data(), nSize)) == nSize) {
            nSize *= 2;
            path.resize(nSize);
        }
        MODULEINFO ModuleInfo;
        if (!dwRet || !GetModuleInformation(hProcess, hModule, &ModuleInfo, sizeof ModuleInfo)) {
            continue;
        }

        HANDLE hFile = CreateFileW(path.data(), GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, 0, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            hFile = nullptr;
        } else {
            files.push_back(hFile);
        }

        SymLoadModuleExW(hProcess, hFile, path.data(), nullptr,
                         (DWORD64)(UINT_PTR)ModuleInfo.lpBaseOfDll, ModuleInfo.SizeOfImage,
                         nullptr, 0);
    }
}


static void
GenerateExceptionReport(PEXCEPTION_POINTERS pExceptionInfo)
{
    PEXCEPTION_RECORD pExceptionRecord = pExceptionInfo->ExceptionRecord;

    // Start out with a banner
    lprintf(L"-------------------\n\n");

    SYSTEMTIME SystemTime;
    GetLocalTime(&SystemTime);
    wchar_t szDateStr[128];
    LCID Locale = MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT);
    GetDateFormatW(Locale, 0, &SystemTime, L"dddd',' MMMM d',' yyyy", szDateStr,
                   _countof(szDateStr));
    wchar_t szTimeStr[128];
    GetTimeFormatW(Locale, 0, &SystemTime, L"HH':'mm':'ss", szTimeStr, _countof(szTimeStr));
    lprintf(L"Error occurred on %s at %s.\n\n", szDateStr, szTimeStr);

    HANDLE hProcess = GetCurrentProcess();

    SetSymOptions(FALSE);

    if (InitializeSym(hProcess, FALSE)) {
        std::vector<HANDLE> files;
        loadModules(hProcess, files);

        dumpException(hProcess, pExceptionRecord);

        PCONTEXT pContext = pExceptionInfo->ContextRecord;
        assert(pContext);

        // XXX: In 64-bits WINE we can get context record that don't match the
        // exception record somehow
#if defined(_M_ARM64)
        PVOID ip = (PVOID)pContext->Pc;
#elif defined(_WIN64)
        PVOID ip = (PVOID)pContext->Rip;
#else
        PVOID ip = (PVOID)pContext->Eip;
#endif
        if (pExceptionRecord->ExceptionAddress != ip) {
            lprintf(L"warning: inconsistent exception context record\n");
        }

        dumpStack(hProcess, GetCurrentThread(), pContext);

        if (!SymCleanup(hProcess)) {
            assert(0);
        }

        for (HANDLE hFile : files) {
            CloseHandle(hFile);
        }
    }

    dumpModules(hProcess);

    HMODULE hKernelModule = GetModuleHandleW(L"kernel32");
    BOOL bSuccess = FALSE;
    if (hKernelModule) {
        DWORD nSize = MAX_PATH;
        std::vector<WCHAR> path(nSize);
        DWORD dwRet;
        while ((dwRet = GetModuleFileNameW(hKernelModule, &path[0], nSize)) == nSize) {
            nSize *= 2;
            path.resize(nSize);
        }
        WORD awVInfo[4];
        if (dwRet && getModuleVersionInfo(&path[0], awVInfo)) {
            lprintf(L"Windows %hu.%hu.%hu.%hu\n", awVInfo[0], awVInfo[1], awVInfo[2], awVInfo[3]);
            bSuccess = TRUE;
        }
    }
    if (!bSuccess) {
        lprintf(L"Windows version could not be determined\n");
    }

    lprintf(L"DrMingw " PACKAGE_VERSION "\n");

    lprintf(L"\n");
}

#include <stdio.h>
#include <fcntl.h>
#include <io.h>


// Entry point where control comes on an unhandled exception
static LONG WINAPI
TopLevelExceptionFilter(PEXCEPTION_POINTERS pExceptionInfo)
{
    static LONG cBeenHere = 0;

    if (InterlockedIncrement(&cBeenHere) == 1) {
        UINT fuOldErrorMode;

        fuOldErrorMode =
            SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

        if (!g_hReportFile) {
            if (g_szLogFileName == L"-") {
                g_hReportFile = GetStdHandle(STD_ERROR_HANDLE);
                g_bOwnReportFile = FALSE;
            } else if (!g_szLogFileName.empty()) {
                g_hReportFile =
                    CreateFileW(g_szLogFileName.c_str(), GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_ALWAYS, 0, 0);
                g_bOwnReportFile = TRUE;
            }
        }

        if (g_hReportFile) {
            SetFilePointer(g_hReportFile, 0, 0, FILE_END);

            GenerateExceptionReport(pExceptionInfo);

            FlushFileBuffers(g_hReportFile);
        }

        SetErrorMode(fuOldErrorMode);
    }
    InterlockedDecrement(&cBeenHere);

    if (g_prevExceptionFilter)
        return g_prevExceptionFilter(pExceptionInfo);
    else
        return EXCEPTION_CONTINUE_SEARCH;
}


static void
Setup(void)
{
    setDumpCallback(writeReport);

    // Figure out what the report file will be named, and store it away
    DWORD nSize = MAX_PATH;
    std::vector<WCHAR> path(nSize);
    DWORD dwRet;
    while ((dwRet = GetModuleFileNameW(nullptr, &path[0], nSize)) == nSize) {
        nSize *= 2;
        path.resize(nSize);
    }
    if (dwRet) {
        // Look for the '.' before the "EXE" extension.  Replace the extension
        // with "RPT"
        path.resize(nSize);
        auto found = std::find(path.crbegin(), path.crend(), L'.');
        if (found != path.crend()) {
            // Reverse iterators here, hence crend() points to string start
            path.resize(path.crend() - found - 1);
        }
        path.push_back(L'.');
        path.push_back(L'R');
        path.push_back(L'P');
        path.push_back(L'T');
        g_szLogFileName.replace(g_szLogFileName.begin(), g_szLogFileName.end(), &path[0],
                                path.size());
    } else {
        g_szLogFileName = L"EXCHNDL.RPT";
    }
}


static void
Cleanup(void)
{
    if (g_hReportFile) {
        if (g_bOwnReportFile) {
            CloseHandle(g_hReportFile);
        }
        g_hReportFile = nullptr;
    }
}


static void
SetupHandler(void)
{
    // Install the unhandled exception filter function
    if (!g_bHandlerSet) {
        assert(g_prevExceptionFilter == nullptr);
        g_prevExceptionFilter = SetUnhandledExceptionFilter(TopLevelExceptionFilter);
        assert(g_prevExceptionFilter != TopLevelExceptionFilter);
        g_bHandlerSet = TRUE;
    }
}


static void
CleanupHandler(void)
{
    if (g_bHandlerSet) {
        SetUnhandledExceptionFilter(g_prevExceptionFilter);
        g_prevExceptionFilter = nullptr;
        g_bHandlerSet = FALSE;
    }
}


VOID APIENTRY
ExcHndlInit(void)
{
    SetupHandler();
}


BOOL APIENTRY
ExcHndlSetLogFileNameA(const char *pszLogFileName)
{
    if (!pszLogFileName) {
        OutputDebug("EXCHNDL: specified log name is invalid (nullptr)\n");
        return FALSE;
    }
    int nSize = MultiByteToWideChar(CP_ACP, 0, pszLogFileName, -1, nullptr, 0);
    std::vector<WCHAR> wideLogFileName(nSize);
    MultiByteToWideChar(CP_ACP, 0, pszLogFileName, -1, &wideLogFileName[0], nSize);
    g_szLogFileName = &wideLogFileName[0];
    return TRUE;
}


BOOL APIENTRY
ExcHndlSetLogFileNameW(const WCHAR *pszLogFileName)
{
    if (!pszLogFileName) {
        OutputDebug("EXCHNDL: specified log name is invalid (nullptr)\n");
        return FALSE;
    }
    g_szLogFileName = pszLogFileName;
    return TRUE;
}


EXTERN_C BOOL APIENTRY
DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpvReserved);

BOOL APIENTRY
DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpvReserved)
{
    switch (dwReason) {
    case DLL_PROCESS_ATTACH:
        Setup();
        if (lpvReserved == nullptr) {
            SetupHandler();
        }
        break;

    case DLL_PROCESS_DETACH:
        CleanupHandler();
        Cleanup();
        break;
    }

    return TRUE;
}
