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


#include <algorithm>
#include <map>
#include <string>

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <winioctl.h>
#include <ntdef.h>
#include <ntstatus.h>
#include <psapi.h>

#include "debugger.h"
#include "log.h"
#include "outdbg.h"
#include "symbols.h"
#include "paths.h"
#include "wine.h"

#if __MINGW64_VERSION_MAJOR < 14
typedef struct _IMAGEHLP_DEFERRED_SYMBOL_LOADW64 {
    DWORD   SizeOfStruct;
    DWORD64 BaseOfImage;
    DWORD   CheckSum;
    DWORD   TimeDateStamp;
    WCHAR   FileName[MAX_PATH + 1];
    BOOLEAN Reparse;
    HANDLE  hFile;
    DWORD   Flags;
} IMAGEHLP_DEFERRED_SYMBOL_LOADW64, *PIMAGEHLP_DEFERRED_SYMBOL_LOADW64;
#endif


EXTERN_C BOOL IMAGEAPI SymRegisterCallbackW64(HANDLE, PSYMBOL_REGISTERED_CALLBACK64, ULONG64);


DebugOptions debugOptions;


typedef struct {
    HANDLE hThread;
} THREAD_INFO, *PTHREAD_INFO;

typedef std::map<DWORD, THREAD_INFO> THREAD_INFO_LIST;

typedef struct {
    HANDLE hProcess;
    THREAD_INFO_LIST Threads;
    // Names given by Thread Name Exceptions.  Kept apart from Threads, as
    // threads created suspended can be named before they're reported.
    std::map<DWORD, std::wstring> ThreadNames;
    BOOL fBreakpointSignalled;
    BOOL fWowBreakpointSignalled;
    BOOL fDumpWritten;
} PROCESS_INFO, *PPROCESS_INFO;

typedef std::map<DWORD, PROCESS_INFO> PROCESS_INFO_LIST;
static PROCESS_INFO_LIST g_Processes;


BOOL
ObtainSeDebugPrivilege(void)
{
    HANDLE hToken;
    PTOKEN_PRIVILEGES NewPrivileges;
    BYTE OldPriv[1024];
    PBYTE pbOldPriv;
    ULONG cbNeeded;
    BOOLEAN fRc;
    LUID LuidPrivilege;

    // Make sure we have access to adjust and to get the old token privileges
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        OutputDebug("OpenProcessToken failed with 0x%08lx\n", GetLastError());

        return FALSE;
    }

    cbNeeded = 0;

    // Initialize the privilege adjustment structure
    LookupPrivilegeValue(NULL, SE_DEBUG_NAME, &LuidPrivilege);

    NewPrivileges =
        (PTOKEN_PRIVILEGES)LocalAlloc(LMEM_ZEROINIT,
                                      sizeof(TOKEN_PRIVILEGES) +
                                          (1 - ANYSIZE_ARRAY) * sizeof(LUID_AND_ATTRIBUTES));
    if (NewPrivileges == NULL) {
        return FALSE;
    }

    NewPrivileges->PrivilegeCount = 1;
    NewPrivileges->Privileges[0].Luid = LuidPrivilege;
    NewPrivileges->Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    // Enable the privilege
    pbOldPriv = OldPriv;
    fRc = AdjustTokenPrivileges(hToken, FALSE, NewPrivileges, 1024, (PTOKEN_PRIVILEGES)pbOldPriv,
                                &cbNeeded);

    if (!fRc) {
        // If the stack was too small to hold the privileges
        // then allocate off the heap
        if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
            pbOldPriv = (PBYTE)LocalAlloc(LMEM_FIXED, cbNeeded);
            if (pbOldPriv == NULL) {
                return FALSE;
            }

            fRc = AdjustTokenPrivileges(hToken, FALSE, NewPrivileges, cbNeeded,
                                        (PTOKEN_PRIVILEGES)pbOldPriv, &cbNeeded);
        }
    }
    return fRc;
}


static BOOL
symCallbackDeferedSymbol(const wchar_t *szVerb, ULONG64 CallbackData)
{
    PIMAGEHLP_DEFERRED_SYMBOL_LOADW64 pData =
        (PIMAGEHLP_DEFERRED_SYMBOL_LOADW64)(UINT_PTR)CallbackData;
    lprintf(L"%s deferred symbol load of: %s (hFile = %p)\n", szVerb, pData->FileName, pData->hFile);
    return FALSE;
}


static BOOL CALLBACK
symCallback(HANDLE hProcess, ULONG ActionCode, ULONG64 CallbackData, ULONG64 UserContext)
{
    if (ActionCode == CBA_DEBUG_INFO) {
        lprintf(L"%s", (LPCWSTR)(UINT_PTR)CallbackData);
        return TRUE;
    }

    if (1) {
        if (ActionCode == CBA_DEFERRED_SYMBOL_LOAD_PARTIAL) {
            PIMAGEHLP_DEFERRED_SYMBOL_LOADW64 pData =
                (PIMAGEHLP_DEFERRED_SYMBOL_LOADW64)(UINT_PTR)CallbackData;
            lprintf(L"error: partial symbol load of %s\n", pData->FileName);
            return FALSE;
        }
    } else {
        // Debug partial symbols
        switch (ActionCode) {
        case CBA_DEFERRED_SYMBOL_LOAD_START:
            return symCallbackDeferedSymbol(L"Starting", CallbackData);
        case CBA_DEFERRED_SYMBOL_LOAD_COMPLETE:
            return symCallbackDeferedSymbol(L"Completed", CallbackData);
        case CBA_DEFERRED_SYMBOL_LOAD_FAILURE:
            return symCallbackDeferedSymbol(L"Failed", CallbackData);
        case CBA_DEFERRED_SYMBOL_LOAD_CANCEL:
            return FALSE;
        case CBA_DEFERRED_SYMBOL_LOAD_PARTIAL:
            return symCallbackDeferedSymbol(L"Partial", CallbackData);
        }
    }

    return FALSE;
}


// https://msdn.microsoft.com/en-us/library/aa366789.aspx
BOOL
GetFileNameFromMapping(HANDLE hFile, LPWSTR lpszFilePath, DWORD cchFilePath)
{
    DWORD dwFileSizeHi = 0;
    DWORD dwFileSizeLo = GetFileSize(hFile, &dwFileSizeHi);
    if (dwFileSizeLo == 0 && dwFileSizeHi == 0) {
        // Cannot map a file with a length of zero.
        return FALSE;
    }

    BOOL bSuccess = FALSE;
    HANDLE hFileMap = CreateFileMapping(hFile, NULL, PAGE_READONLY, 0, 1, NULL);
    if (hFileMap) {
        LPVOID pMem = MapViewOfFile(hFileMap, FILE_MAP_READ, 0, 0, 1);
        if (pMem) {
            if (GetMappedFileNameW(GetCurrentProcess(), pMem, lpszFilePath, cchFilePath)) {
                // Wine returns NT paths to DOS devices (e.g., `\??\C:\...`)
                // rather than device names, so merely turn these into their
                // Win32 equivalent (`\\?\C:\...`.)
                if (wcsncmp(lpszFilePath, L"\\??\\", 4) == 0) {
                    lpszFilePath[1] = L'\\';
                    bSuccess = TRUE;
                }

                // Translate path with device name to drive letters.
                wchar_t szDriveStrings[512] = L"";
                if (!bSuccess &&
                    GetLogicalDriveStringsW(_countof(szDriveStrings) - 1, szDriveStrings)) {
                    wchar_t szDrive[3] = L" :";
                    BOOL bFound = FALSE;
                    wchar_t *p = szDriveStrings;

                    do {
                        // Copy the drive letter to the template string
                        *szDrive = *p;

                        // Look up each device name
                        wchar_t szName[MAX_PATH];
                        if (QueryDosDeviceW(szDrive, szName, _countof(szName))) {
                            size_t uNameLen = wcslen(szName);
                            if (uNameLen < MAX_PATH) {
                                bFound = _wcsnicmp(lpszFilePath, szName, uNameLen) == 0 &&
                                         lpszFilePath[uNameLen] == L'\\';
                                if (bFound) {
                                    // Replace device path with DOS path
                                    std::wstring s(L"\\\\?\\");
                                    s.append(szDrive);
                                    s.append(&lpszFilePath[uNameLen]);
                                    wcsncpy(lpszFilePath, s.c_str(), cchFilePath);
                                    lpszFilePath[cchFilePath - 1] = L'\0';
                                }
                            }
                        }

                        // Go to the next NULL character.
                        while (*p++)
                            ;
                    } while (!bFound && *p); // end of string
                }

                bSuccess = TRUE;
            }
            UnmapViewOfFile(pMem);
        }
        CloseHandle(hFileMap);
    }

    return bSuccess;
}


static BOOL
GetFileNameFromHandle(HANDLE hFile, LPWSTR lpszFilePath, DWORD cchFilePath)
{
    // FILE_NAME_NORMALIZED (the default) can fail on SMB files with
    // ERROR_ACCESS_DENIED.  Use FILE_NAME_OPENED instead.
    DWORD dwRet = GetFinalPathNameByHandleW(hFile, lpszFilePath, cchFilePath, FILE_NAME_OPENED);
    if (dwRet == 0) {
        OutputDebug("GetFinalPathNameByHandle failed with 0x%08lx\n", GetLastError());
        // fallback to MapViewOfFile
        // https://github.com/jrfonseca/drmingw/issues/65
    } else {
        return dwRet < cchFilePath;
    }

    return GetFileNameFromMapping(hFile, lpszFilePath, cchFilePath);
}


static DWORD
getModuleSize(HANDLE hProcess, LPVOID lpBaseOfDll)
{
    DWORD Size = 0;
    while (true) {
        LPCVOID lpAddress = (PBYTE)lpBaseOfDll + Size;

        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQueryEx(hProcess, lpAddress, &mbi, sizeof mbi) == 0 ||
            mbi.AllocationBase != lpBaseOfDll) {
            break;
        }

        Size += mbi.RegionSize;
    }

    return Size;
}


static void
loadModule(HANDLE hProcess, HANDLE hFile, PCWSTR pszImageName, LPVOID lpBaseOfDll)
{
    bool deferred = SymGetOptions() & SYMOPT_DEFERRED_LOADS;

    // We must pass DllSize for deferred symbols to work correctly
    // https://groups.google.com/forum/#!topic/comp.os.ms-windows.programmer.win32/ulkwYhM3020
    DWORD DllSize = 0;
    if (deferred) {
        DllSize = getModuleSize(hProcess, lpBaseOfDll);
    }

    if (!SymLoadModuleExW(hProcess, hFile, pszImageName, NULL, (UINT_PTR)lpBaseOfDll, DllSize,
                          NULL, 0)) {
        OutputDebug("warning: SymLoadModule64 failed: 0x%08lx\n", GetLastError());
    }

    // DbgHelp keeps an copy of hFile, and closing the handle here may cause
    // CBA_DEFERRED_SYMBOL_LOAD_PARTIAL events.
    if (hFile && !deferred) {
        CloseHandle(hFile);
    }
}


static char *
readProcessString(HANDLE hProcess, LPCVOID lpBaseAddress, SIZE_T nSize)
{
    LPSTR lpszBuffer = (LPSTR)malloc(nSize + 1);
    SIZE_T NumberOfBytesRead = 0;

    if (!ReadProcessMemory(hProcess, lpBaseAddress, lpszBuffer, nSize, &NumberOfBytesRead)) {
        lpszBuffer[0] = '\0';
    }

    assert(NumberOfBytesRead <= nSize);
    lpszBuffer[NumberOfBytesRead] = '\0';
    return lpszBuffer;
}


// Read a NUL-terminated string, up to a page boundary at a time, so that it
// doesn't matter whether the memory after it is readable, as access is
// granted per page.
static std::string
readProcessStringZ(HANDLE hProcess, LPCVOID lpBaseAddress, SIZE_T cchMax)
{
    SYSTEM_INFO SystemInfo;
    GetSystemInfo(&SystemInfo);
    const UINT_PTR PageSize = SystemInfo.dwPageSize;

    std::string s;
    UINT_PTR Address = (UINT_PTR)lpBaseAddress;
    while (s.size() < cchMax) {
        SIZE_T cbChunk = PageSize - Address % PageSize;
        cbChunk = std::min<SIZE_T>(cbChunk, cchMax - s.size());

        char szChunk[4096];
        cbChunk = std::min<SIZE_T>(cbChunk, sizeof szChunk);

        SIZE_T cbRead = 0;
        if (!ReadProcessMemory(hProcess, (LPCVOID)Address, szChunk, cbChunk, &cbRead) ||
            cbRead != cbChunk) {
            break;
        }

        const char *pNul = (const char *)memchr(szChunk, '\0', cbChunk);
        if (pNul) {
            s.append(szChunk, pNul - szChunk);
            break;
        }
        s.append(szChunk, cbChunk);
        Address += cbChunk;
    }
    return s;
}


/*
 * Thread Name Exception, as raised by the MSVC way of naming threads.
 *
 * https://learn.microsoft.com/en-us/visualstudio/debugger/tips-for-debugging-threads
 */
#define MS_VC_EXCEPTION 0x406D1388

static void
handleThreadNameException(const DEBUG_EVENT &DebugEvent, PPROCESS_INFO pProcessInfo)
{
    const EXCEPTION_RECORD &ExceptionRecord = DebugEvent.u.Exception.ExceptionRecord;

    // THREADNAME_INFO's DWORD members share their ULONG_PTR slots with
    // padding or other members on 64-bit, so truncate them.
    if (ExceptionRecord.NumberParameters < 3 ||
        (DWORD)ExceptionRecord.ExceptionInformation[0] != 0x1000) {
        return;
    }
    LPCVOID lpszName = (LPCVOID)ExceptionRecord.ExceptionInformation[1];
    DWORD dwThreadId = (DWORD)ExceptionRecord.ExceptionInformation[2];
    if (dwThreadId == (DWORD)-1) {
        dwThreadId = DebugEvent.dwThreadId;
    }

    std::string name = readProcessStringZ(pProcessInfo->hProcess, lpszName, 256);
    std::wstring wname;
    int cchName = MultiByteToWideChar(CP_ACP, 0, name.data(), (int)name.size(), nullptr, 0);
    if (cchName > 0) {
        wname.resize(cchName);
        MultiByteToWideChar(CP_ACP, 0, name.data(), (int)name.size(), &wname[0], cchName);
    }

    if (debugOptions.verbose_flag) {
        lprintf(L"THREAD_NAME PID=%lu TID=%lu dwThreadID=%lu szName=\"%ls\"\n",
                DebugEvent.dwProcessId, DebugEvent.dwThreadId, dwThreadId, wname.c_str());
    }

    pProcessInfo->ThreadNames[dwThreadId] = wname;
}


typedef HRESULT(WINAPI *PFN_GETTHREADDESCRIPTION)(HANDLE, PWSTR *);

// Get the description set with SetThreadDescription, available on Windows 10
// 1607 and newer.
static std::wstring
getThreadDescription(DWORD dwThreadId, HANDLE hThread)
{
    static PFN_GETTHREADDESCRIPTION pfnGetThreadDescription =
        (PFN_GETTHREADDESCRIPTION)GetProcAddress(GetModuleHandleW(L"kernel32"),
                                                 "GetThreadDescription");
    std::wstring description;
    if (!pfnGetThreadDescription) {
        return description;
    }

    PWSTR pszDescription = nullptr;
    HRESULT hr = hThread ? pfnGetThreadDescription(hThread, &pszDescription) : E_FAIL;
    if (FAILED(hr)) {
        // Debug event thread handles aren't guaranteed to have
        // THREAD_QUERY_LIMITED_INFORMATION access
        HANDLE hQueryThread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, dwThreadId);
        if (hQueryThread) {
            hr = pfnGetThreadDescription(hQueryThread, &pszDescription);
            CloseHandle(hQueryThread);
        }
    }
    if (SUCCEEDED(hr) && pszDescription) {
        description = pszDescription;
        LocalFree(pszDescription);
    }
    return description;
}


// Print which thread the stack belongs to, but only when it has a name
static void
dumpThreadHeader(PPROCESS_INFO pProcessInfo, DWORD dwThreadId, HANDLE hThread)
{
    std::wstring name;
    auto it = pProcessInfo->ThreadNames.find(dwThreadId);
    if (it != pProcessInfo->ThreadNames.end()) {
        name = it->second;
    }
    if (name.empty()) {
        name = getThreadDescription(dwThreadId, hThread);
    }
    if (!name.empty()) {
        lprintf(L"Thread %lu \"%ls\":\n", dwThreadId, name.c_str());
    }
}


static BOOL
getThreadContext(HANDLE hProcess, HANDLE hThread, PCONTEXT pContext)
{
    ZeroMemory(pContext, sizeof *pContext);

#ifdef _WIN64
    BOOL bWow64 = FALSE;
    IsWow64Process(hProcess, &bWow64);
    if (bWow64) {
        PWOW64_CONTEXT pWow64Context = reinterpret_cast<PWOW64_CONTEXT>(pContext);
        static_assert(sizeof *pContext >= sizeof *pWow64Context,
                      "WOW64_CONTEXT should fit in CONTEXT");
        pWow64Context->ContextFlags = WOW64_CONTEXT_ALL;
        return Wow64GetThreadContext(hThread, pWow64Context);
    }
#endif

    pContext->ContextFlags = CONTEXT_ALL;
    return GetThreadContext(hThread, pContext);
}


/*
 * MinGW's dbghelp.h lacks the MINIDUMP_CALLBACK_INPUT::ReadMemoryFailure
 * member, and wrongly places MINIDUMP_CALLBACK_OUTPUT::Status outside the
 * union, so declare the relevant layouts as per Windows SDK.
 */
#pragma pack(push, 4)
struct DUMP_READ_MEMORY_FAILURE_INPUT {
    ULONG ProcessId;
    HANDLE ProcessHandle;
    ULONG CallbackType;
    ULONG64 Offset;
    ULONG Bytes;
    HRESULT FailureStatus;
};
#pragma pack(pop)

static_assert(offsetof(DUMP_READ_MEMORY_FAILURE_INPUT, Offset) ==
                  offsetof(MINIDUMP_CALLBACK_INPUT, Thread),
              "unexpected MINIDUMP_CALLBACK_INPUT layout");

struct DUMP_CALLBACK_STATE {
    ULONG64 ullSkippedBytes;
    ULONG ulSkippedRegions;
};

static BOOL CALLBACK
dumpCallback(PVOID CallbackParam,
             PMINIDUMP_CALLBACK_INPUT CallbackInput,
             PMINIDUMP_CALLBACK_OUTPUT CallbackOutput)
{
    switch (CallbackInput->CallbackType) {
    case IncludeModuleCallback:
    case ModuleCallback:
    case IncludeThreadCallback:
    case ThreadCallback:
    case ThreadExCallback:
        // Include everything
        return TRUE;

    case CancelCallback:
        // Stop receiving cancel callbacks
        CallbackOutput->CheckCancel = FALSE;
        CallbackOutput->Cancel = FALSE;
        return TRUE;

    case ReadMemoryFailureCallback: {
        // Memory might be unreadable (e.g., memory mapped by graphics
        // drivers, or regions freed meanwhile.)  By default this aborts the
        // whole dump, so skip the region instead.
        auto pInput = reinterpret_cast<const DUMP_READ_MEMORY_FAILURE_INPUT *>(CallbackInput);
        auto pState = static_cast<DUMP_CALLBACK_STATE *>(CallbackParam);
        pState->ullSkippedBytes += pInput->Bytes;
        pState->ulSkippedRegions += 1;
        if (debugOptions.verbose_flag) {
            lprintf(L"warning: failed to read %lu bytes at 0x%I64x (0x%08lx)\n", pInput->Bytes,
                    pInput->Offset, pInput->FailureStatus);
        }
        // MINIDUMP_CALLBACK_OUTPUT::Status lies at the start of the union
        *reinterpret_cast<HRESULT *>(CallbackOutput) = S_OK;
        return TRUE;
    }

    default:
        // Behave as if there was no callback
        return FALSE;
    }
}


static void
writeDump(DWORD dwProcessId,
          PPROCESS_INFO pProcessInfo,
          PMINIDUMP_EXCEPTION_INFORMATION pExceptionParam)
{
    if (pProcessInfo->fDumpWritten) {
        return;
    }
    pProcessInfo->fDumpWritten = TRUE;

    std::wstring filePath;
    if (debugOptions.minidumpDir) {
        filePath += debugOptions.minidumpDir;
        filePath += L'\\';
    }
    filePath += std::to_wstring(dwProcessId);
    filePath += L".dmp";
    LPCWSTR szFilePath = filePath.c_str();

    // FSCTL_SET_COMPRESSION requires both read and write access
    HANDLE hFile = CreateFileW(szFilePath, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        lprintf(L"error: failed to create minidump file %ls (0x%08lx)\n", szFilePath,
                GetLastError());
        return;
    }

    // Minidumps with process memory can be huge, but they compress well, so
    // enable NTFS compression, which happens transparently as data is
    // written.  This is merely an optimization, as it's not supported by all
    // file systems (e.g., FAT, ReFS, NTFS with clusters larger than 4KB.)
    USHORT CompressionFormat = COMPRESSION_FORMAT_DEFAULT;
    DWORD cbBytesReturned = 0;
    if (!DeviceIoControl(hFile, FSCTL_SET_COMPRESSION, &CompressionFormat,
                         sizeof CompressionFormat, nullptr, 0, &cbBytesReturned, nullptr)) {
        if (debugOptions.verbose_flag) {
            lprintf(L"warning: failed to enable NTFS compression for %ls (0x%08lx)\n",
                    szFilePath, GetLastError());
        }
    }

    /*
     * http://www.debuginfo.com/articles/effminidumps2.html#minidump
     */
    UINT DumpType = MiniDumpWithPrivateReadWriteMemory | MiniDumpWithDataSegs |
                    MiniDumpWithHandleData | MiniDumpWithFullMemoryInfo | MiniDumpWithThreadInfo |
                    MiniDumpWithUnloadedModules;

    std::string comment = "Dump generated with DrMingw\n";

    BOOL bWow64 = FALSE;
    if (HAVE_WIN64) {
        IsWow64Process(pProcessInfo->hProcess, &bWow64);
    }
    if (bWow64) {
        comment += "Enter `.effmach x86` command to debug this WOW64 dump with WinDbg "
                   "(https://bit.ly/2TLG7hl)\n";
    }

    MINIDUMP_USER_STREAM UserStreams[1];
    UserStreams[0].Type = CommentStreamA;
    UserStreams[0].BufferSize = comment.length();
    UserStreams[0].Buffer = (PVOID)comment.c_str();

    MINIDUMP_USER_STREAM_INFORMATION UserStreamParam;
    UserStreamParam.UserStreamCount = _countof(UserStreams);
    UserStreamParam.UserStreamArray = UserStreams;

    DUMP_CALLBACK_STATE CallbackState = {};
    MINIDUMP_CALLBACK_INFORMATION CallbackParam;
    CallbackParam.CallbackRoutine = dumpCallback;
    CallbackParam.CallbackParam = &CallbackState;

    BOOL bSuccess =
        MiniDumpWriteDump(pProcessInfo->hProcess, dwProcessId, hFile, (MINIDUMP_TYPE)DumpType,
                          pExceptionParam, &UserStreamParam, &CallbackParam);
    // MiniDumpWriteDump sets an HRESULT as the last error
    DWORD dwError = bSuccess ? ERROR_SUCCESS : GetLastError();

    if (!bSuccess) {
        lprintf(L"warning: failed to write full minidump (0x%08lx); retrying with a smaller one\n",
                dwError);

        // Truncate the file and try again without process memory
        LARGE_INTEGER liZero = {};
        if (SetFilePointerEx(hFile, liZero, nullptr, FILE_BEGIN) && SetEndOfFile(hFile)) {
            DumpType = MiniDumpNormal | MiniDumpWithHandleData | MiniDumpWithThreadInfo |
                       MiniDumpWithUnloadedModules;
            bSuccess = MiniDumpWriteDump(pProcessInfo->hProcess, dwProcessId, hFile,
                                         (MINIDUMP_TYPE)DumpType, pExceptionParam,
                                         &UserStreamParam, &CallbackParam);
            if (!bSuccess) {
                dwError = GetLastError();
            }
        }
    }

    if (CallbackState.ullSkippedBytes) {
        lprintf(L"warning: skipped %I64u bytes of unreadable memory in %lu regions\n",
                CallbackState.ullSkippedBytes, CallbackState.ulSkippedRegions);
    }

    CloseHandle(hFile);

    if (bSuccess) {
        lprintf(L"info: minidump written to %ls\n", szFilePath);
        return;
    }

    lprintf(L"error: failed to write minidump to %ls (0x%08lx)\n", szFilePath, dwError);

    // Help diagnose out-of-disk-space failures
    ULARGE_INTEGER FreeBytesAvailable;
    if (GetDiskFreeSpaceExW(debugOptions.minidumpDir, &FreeBytesAvailable, nullptr, nullptr)) {
        lprintf(L"info: %I64u MiB of free disk space available\n",
                FreeBytesAvailable.QuadPart >> 20);
    }

    // Don't leave a truncated dump behind, as it would only waste disk space
    if (!DeleteFileW(szFilePath)) {
        lprintf(L"warning: failed to delete %ls (0x%08lx)\n", szFilePath, GetLastError());
    }
}


// Write the minidump of an exception, given the context used for its stack
// trace, if any.
static void
writeExceptionDump(DWORD dwProcessId,
                   PPROCESS_INFO pProcessInfo,
                   DWORD dwThreadId,
                   HANDLE hThread,
                   PEXCEPTION_RECORD pExceptionRecord,
                   const CONTEXT *pContext)
{
    if (!pContext) {
        writeDump(dwProcessId, pProcessInfo, nullptr);
        return;
    }

    CONTEXT ExceptionContext = *pContext;
#ifdef _WIN64
    // A 64-bit debugger always writes 64-bit minidumps, even of WOW64
    // processes, so the minidump's exception context must be the thread's
    // native 64-bit context, rather than the WOW64 one used for the stack
    // trace.  The 32-bit state can still be inspected with WinDbg's `.effmach
    // x86` command, as the minidump's comment says.
    BOOL bWow64 = FALSE;
    IsWow64Process(pProcessInfo->hProcess, &bWow64);
    if (bWow64) {
        ZeroMemory(&ExceptionContext, sizeof ExceptionContext);
        ExceptionContext.ContextFlags = CONTEXT_ALL;
        if (!GetThreadContext(hThread, &ExceptionContext)) {
            writeDump(dwProcessId, pProcessInfo, nullptr);
            return;
        }
    }
#endif

    EXCEPTION_POINTERS ExceptionPointers;
    ExceptionPointers.ExceptionRecord = pExceptionRecord;
    ExceptionPointers.ContextRecord = &ExceptionContext;

    MINIDUMP_EXCEPTION_INFORMATION ExceptionParam;
    ExceptionParam.ThreadId = dwThreadId;
    ExceptionParam.ExceptionPointers = &ExceptionPointers;
    ExceptionParam.ClientPointers = FALSE;

    writeDump(dwProcessId, pProcessInfo, &ExceptionParam);
}


static bool
readProcessMemory(HANDLE hProcess, ULONG64 ullAddress, LPVOID lpBuffer, SIZE_T nSize)
{
    if (ullAddress > (UINT_PTR)-1) {
        return false;
    }
    SIZE_T NumberOfBytesRead = 0;
    return ReadProcessMemory(hProcess, (LPCVOID)(UINT_PTR)ullAddress, lpBuffer, nSize,
                             &NumberOfBytesRead) &&
           NumberOfBytesRead == nSize;
}


#if defined(__x86_64__) || defined(_M_X64)
#define NATIVE_PROCESSOR_ARCHITECTURE PROCESSOR_ARCHITECTURE_AMD64
#elif defined(__i386__) || defined(_M_IX86)
#define NATIVE_PROCESSOR_ARCHITECTURE PROCESSOR_ARCHITECTURE_INTEL
#elif defined(__aarch64__) || defined(_M_ARM64)
#define NATIVE_PROCESSOR_ARCHITECTURE PROCESSOR_ARCHITECTURE_ARM64
#else
#error "unsupported architecture"
#endif


/*
 * Read the JIT_DEBUG_INFO, in the debuggee's memory, whose address the system
 * passes to the AeDebug debugger, with the exception record and context of
 * the unhandled exception.  For WOW64 processes, the context is read as a
 * WOW64_CONTEXT, as getThreadContext does.
 *
 * https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/-jdinfo--use-jit-debug-info-
 */
static bool
readJitDebugInfo(HANDLE hProcess,
                 ULONG64 ullAddress,
                 DWORD *pdwThreadId,
                 PEXCEPTION_RECORD pExceptionRecord,
                 PCONTEXT pContext)
{
    JIT_DEBUG_INFO JitDebugInfo;
    if (!readProcessMemory(hProcess, ullAddress, &JitDebugInfo, sizeof JitDebugInfo)) {
        return false;
    }

    if (debugOptions.verbose_flag) {
        lprintf(L"JIT_DEBUG_INFO dwSize=%lu dwProcessorArchitecture=%lu dwThreadID=%lu "
                L"lpExceptionRecord=0x%I64x lpContextRecord=0x%I64x\n",
                JitDebugInfo.dwSize, JitDebugInfo.dwProcessorArchitecture, JitDebugInfo.dwThreadID,
                JitDebugInfo.lpExceptionRecord, JitDebugInfo.lpContextRecord);
    }

    if (JitDebugInfo.dwSize != sizeof JitDebugInfo) {
        return false;
    }
    *pdwThreadId = JitDebugInfo.dwThreadID;

    ZeroMemory(pExceptionRecord, sizeof *pExceptionRecord);
    ZeroMemory(pContext, sizeof *pContext);

#ifdef _WIN64
    BOOL bWow64 = FALSE;
    IsWow64Process(hProcess, &bWow64);
    if (bWow64) {
        if (JitDebugInfo.dwProcessorArchitecture != PROCESSOR_ARCHITECTURE_INTEL) {
            return false;
        }

        EXCEPTION_RECORD32 ExceptionRecord32;
        if (!readProcessMemory(hProcess, JitDebugInfo.lpExceptionRecord, &ExceptionRecord32,
                               sizeof ExceptionRecord32)) {
            return false;
        }
        pExceptionRecord->ExceptionCode = ExceptionRecord32.ExceptionCode;
        pExceptionRecord->ExceptionFlags = ExceptionRecord32.ExceptionFlags;
        pExceptionRecord->ExceptionAddress = (PVOID)(UINT_PTR)ExceptionRecord32.ExceptionAddress;
        pExceptionRecord->NumberParameters =
            std::min<DWORD>(ExceptionRecord32.NumberParameters, EXCEPTION_MAXIMUM_PARAMETERS);
        for (DWORD i = 0; i < pExceptionRecord->NumberParameters; ++i) {
            pExceptionRecord->ExceptionInformation[i] = ExceptionRecord32.ExceptionInformation[i];
        }

        static_assert(sizeof *pContext >= sizeof(WOW64_CONTEXT),
                      "WOW64_CONTEXT should fit in CONTEXT");
        return readProcessMemory(hProcess, JitDebugInfo.lpContextRecord, pContext,
                                 sizeof(WOW64_CONTEXT));
    }
#endif

    if (JitDebugInfo.dwProcessorArchitecture != NATIVE_PROCESSOR_ARCHITECTURE) {
        return false;
    }

    if (!readProcessMemory(hProcess, JitDebugInfo.lpExceptionRecord, pExceptionRecord,
                           sizeof *pExceptionRecord)) {
        return false;
    }
    pExceptionRecord->ExceptionRecord = nullptr;
    pExceptionRecord->NumberParameters =
        std::min<DWORD>(pExceptionRecord->NumberParameters, EXCEPTION_MAXIMUM_PARAMETERS);

    return readProcessMemory(hProcess, JitDebugInfo.lpContextRecord, pContext, sizeof *pContext);
}


/*
 * Track when the debugger is busy dumping stacks or writing minidumps, so
 * that timeouts (e.g., catchsegv's) don't kill the process meanwhile, as
 * that would truncate the output, and make MiniDumpWriteDump fail.
 *
 * Also accumulate the time spent busy, so that timeouts can discount it, as
 * symbol resolution (which may involve downloading PDBs from a symbol
 * server) can take arbitrarily long, while the debuggee is suspended.
 */
static volatile LONG g_lBusy = 0;
static volatile LONG g_lBusyMilliseconds = 0;

namespace {
class BusyGuard {
    ULONGLONG m_ullStart;

public:
    BusyGuard() : m_ullStart(GetTickCount64()) { InterlockedIncrement(&g_lBusy); }
    ~BusyGuard()
    {
        // Update the busy time before clearing the busy flag, so that
        // observers never see an idle debugger with stale busy time.
        LONG lElapsed = (LONG)(GetTickCount64() - m_ullStart);
        InterlockedExchangeAdd(&g_lBusyMilliseconds, lElapsed);
        InterlockedDecrement(&g_lBusy);
    }
    BusyGuard(const BusyGuard &) = delete;
    BusyGuard &
    operator=(const BusyGuard &) = delete;
};
} // namespace

BOOL
DebuggerIsBusy(void)
{
    return InterlockedCompareExchange(&g_lBusy, 0, 0) != 0;
}

DWORD
DebuggerBusyTime(void)
{
    return (DWORD)InterlockedCompareExchange(&g_lBusyMilliseconds, 0, 0);
}


// Trap a particular thread
BOOL
TrapThread(DWORD dwProcessId, DWORD dwThreadId)
{
    PPROCESS_INFO pProcessInfo;
    PTHREAD_INFO pThreadInfo;
    HANDLE hProcess;
    HANDLE hThread;

    /* FIXME: synchronize access to globals */

    pProcessInfo = &g_Processes[dwProcessId];
    hProcess = pProcessInfo->hProcess;
    assert(hProcess);

    pThreadInfo = &pProcessInfo->Threads[dwThreadId];
    hThread = pThreadInfo->hThread;
    assert(hThread);

    DWORD dwRet = SuspendThread(hThread);
    if (dwRet != (DWORD)-1) {
        CONTEXT Context;
        if (getThreadContext(hProcess, hThread, &Context)) {
            dumpThreadHeader(pProcessInfo, dwThreadId, hThread);
            dumpStack(hProcess, hThread, &Context);
        }
        dumpStackModules(hProcess);
        writeDump(dwProcessId, pProcessInfo, nullptr);

        // TODO: Flag fTerminating

        exit(3);
    }

    TerminateProcess(hProcess, 3);

    return TRUE;
}

// Abnormal termination can yield all sort of exit codes:
// - abort exits with 3
// - MS C/C++ Runtime might also exit with
//   - STATUS_INVALID_CRUNTIME_PARAMETER:
//   - STATUS_STACK_BUFFER_OVERRUN: // STATUS_SECURITY_CHECK_FAILURE
//   - STATUS_FATAL_APP_EXIT
// - EnterCriticalSection with unitalize CS will terminate with the calling HMODULE
//
static BOOL
isAbnormalExitCode(DWORD dwExitCode)
{
    return dwExitCode > 255 || dwExitCode == 3;
}


static PendingProcessesCallback g_pfnPendingProcesses = nullptr;


void
DebugSetPendingProcessesCallback(PendingProcessesCallback cb)
{
    g_pfnPendingProcesses = cb;
}


BOOL
DebugMainLoop(void)
{
    BOOL fFinished = FALSE;
    BOOL fTerminating = FALSE;
    BOOL fDraining = FALSE; // Every known debuggee exited

    while (!fFinished) {
        DEBUG_EVENT DebugEvent;                // debugging event information
        DWORD dwContinueStatus = DBG_CONTINUE; // exception continuation
        PPROCESS_INFO pProcessInfo;
        PTHREAD_INFO pThreadInfo;

        // Wait for a debugging event to occur.  Once every known debuggee
        // exited, only wait briefly, as long as other processes are pending.
        DWORD dwTimeout = INFINITE;
        if (fDraining) {
            if (!g_pfnPendingProcesses()) {
                break;
            }
            dwTimeout = 100;
        }
        if (!WaitForDebugEvent(&DebugEvent, dwTimeout)) {
            if (fDraining && GetLastError() == ERROR_SEM_TIMEOUT) {
                continue;
            }

            OutputDebug("WaitForDebugEvent: 0x%08lx", GetLastError());

            return FALSE;
        }

        // Process the debugging event code.
        switch (DebugEvent.dwDebugEventCode) {
        case EXCEPTION_DEBUG_EVENT: {
            PEXCEPTION_RECORD pExceptionRecord = &DebugEvent.u.Exception.ExceptionRecord;
            NTSTATUS ExceptionCode = pExceptionRecord->ExceptionCode;

            // Process the exception code. When handling
            // exceptions, remember to set the continuation
            // status parameter (dwContinueStatus). This value
            // is used by the ContinueDebugEvent function.
            if (debugOptions.verbose_flag) {
                lprintf(L"EXCEPTION PID=%lu TID=%lu ExceptionCode=0x%lx dwFirstChance=%lu\n",
                        DebugEvent.dwProcessId, DebugEvent.dwThreadId,
                        pExceptionRecord->ExceptionCode, DebugEvent.u.Exception.dwFirstChance);
            }

            // Find the process in the process list
            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];

            dwContinueStatus = DBG_EXCEPTION_NOT_HANDLED;

            if (DebugEvent.u.Exception.dwFirstChance) {
                if (pExceptionRecord->ExceptionCode == (DWORD)STATUS_BREAKPOINT) {
                    // Signal the aedebug event
                    if (!pProcessInfo->fBreakpointSignalled) {
                        pProcessInfo->fBreakpointSignalled = TRUE;

                        // Read the JIT debug info before signalling the
                        // event, as the system frees it afterwards.
                        bool bJitDebugInfo = false;
                        DWORD dwJitThreadId = 0;
                        EXCEPTION_RECORD JitExceptionRecord;
                        CONTEXT JitContext;
                        if (debugOptions.jitDebugInfo && !debugOptions.dwThreadId) {
                            bJitDebugInfo =
                                readJitDebugInfo(pProcessInfo->hProcess, debugOptions.jitDebugInfo,
                                                 &dwJitThreadId, &JitExceptionRecord,
                                                 &JitContext) &&
                                pProcessInfo->Threads.count(dwJitThreadId);
                            if (!bJitDebugInfo) {
                                lprintf(L"warning: ignoring invalid JIT debug info at 0x%I64x\n",
                                        debugOptions.jitDebugInfo);
                            }
                            debugOptions.jitDebugInfo = 0;
                        }

                        if (debugOptions.hEvent) {
                            SetEvent(debugOptions.hEvent);
                            CloseHandle(debugOptions.hEvent);
                        }

                        if (debugOptions.dwThreadId) {
                            DWORD dwThreadId = debugOptions.dwThreadId;
                            const DWORD dwFailed = (DWORD)-1;
                            DWORD dwRet = dwFailed;
                            pThreadInfo = &pProcessInfo->Threads[dwThreadId];
                            HANDLE hThread = pThreadInfo->hThread;
                            if (hThread != NULL) {
                                dwRet = ResumeThread(hThread);
                            }
                            if (dwRet == dwFailed) {
                                lprintf(L"error: failed to resume thread %lu\n", dwThreadId);
                            }
                        }

                        // Report the unhandled exception, rather than waiting
                        // for it to be raised again, which isn't guaranteed.
                        if (bJitDebugInfo) {
                            BusyGuard busyGuard;
                            HANDLE hProcess = pProcessInfo->hProcess;
                            HANDLE hThread = pProcessInfo->Threads[dwJitThreadId].hThread;
                            dumpException(hProcess, &JitExceptionRecord);
                            dumpThreadHeader(pProcessInfo, dwJitThreadId, hThread);
                            dumpStack(hProcess, hThread, &JitContext);
                            dumpStackModules(hProcess);
                            writeExceptionDump(DebugEvent.dwProcessId, pProcessInfo, dwJitThreadId,
                                               hThread, &JitExceptionRecord, &JitContext);
                            fTerminating = TRUE;
                            TerminateProcess(hProcess, (UINT)JitExceptionRecord.ExceptionCode);
                            dwContinueStatus = DBG_CONTINUE;
                            break;
                        }

                        /*
                         * We ignore first-chance breakpoints by default.
                         *
                         * We get one of these whenever we attach to a process.
                         * But in some cases, we never get a second-chance, e.g.,
                         * when we're attached through MSVCRT's abort().
                         */
                        if (!debugOptions.breakpoint_flag) {
                            dwContinueStatus = DBG_CONTINUE;
                            break;
                        }
                    }
                }

                if (ExceptionCode == STATUS_WX86_BREAKPOINT) {
                    if (!pProcessInfo->fWowBreakpointSignalled) {
                        pProcessInfo->fWowBreakpointSignalled = TRUE;
                        dwContinueStatus = DBG_CONTINUE;
                        break;
                    }
                }

                /*
                 * Note down the thread name, and let the thread carry on,
                 * as debuggers are expected to.
                 */
                if (ExceptionCode == MS_VC_EXCEPTION) {
                    handleThreadNameException(DebugEvent, pProcessInfo);
                    dwContinueStatus = DBG_CONTINUE;
                    break;
                }

                if (ExceptionCode == DBG_CONTROL_C || ExceptionCode == DBG_CONTROL_BREAK) {
                    dwContinueStatus = DBG_CONTINUE;
                } else if (ExceptionCode == EXCEPTION_STACK_OVERFLOW && isInsideWine()) {
                    // Wine never seems to throw a 2nd chance exception for
                    // stack overflows, so dump stack on 1st chance
                } else if (!debugOptions.first_chance) {
                    // Ignore other first change exceptions
                    break;
                }
            }

            BusyGuard busyGuard;

            dumpException(pProcessInfo->hProcess, &DebugEvent.u.Exception.ExceptionRecord);

            // Find the thread in the thread list
            CONTEXT ExceptionContext;
            BOOL bExceptionContext = FALSE;
            HANDLE hExceptionThread = nullptr;
            THREAD_INFO_LIST::const_iterator it;
            for (it = pProcessInfo->Threads.begin(); it != pProcessInfo->Threads.end(); ++it) {
                DWORD dwThreadId = it->first;
                HANDLE hThread = it->second.hThread;
                if (dwThreadId != DebugEvent.dwThreadId && ExceptionCode != STATUS_BREAKPOINT &&
                    ExceptionCode != STATUS_WX86_BREAKPOINT && ExceptionCode != DBG_CONTROL_C &&
                    ExceptionCode != DBG_CONTROL_BREAK) {
                    continue;
                }

                CONTEXT Context;
                if (!getThreadContext(pProcessInfo->hProcess, hThread, &Context)) {
                    continue;
                }

                dumpThreadHeader(pProcessInfo, dwThreadId, hThread);
                dumpStack(pProcessInfo->hProcess, hThread, &Context);

                if (dwThreadId == DebugEvent.dwThreadId) {
                    ExceptionContext = Context;
                    bExceptionContext = TRUE;
                    hExceptionThread = hThread;
                }
            }

            dumpStackModules(pProcessInfo->hProcess);

            if (!DebugEvent.u.Exception.dwFirstChance) {
                writeExceptionDump(DebugEvent.dwProcessId, pProcessInfo, DebugEvent.dwThreadId,
                                   hExceptionThread, pExceptionRecord,
                                   bExceptionContext ? &ExceptionContext : nullptr);
            }

            if (!DebugEvent.u.Exception.dwFirstChance) {
                /*
                 * Terminate the process. As continuing would cause the JIT debugger
                 * to be invoked again.
                 */
                fTerminating = TRUE;
                TerminateProcess(pProcessInfo->hProcess, (UINT)ExceptionCode);
            }

            break;
        }

        case CREATE_THREAD_DEBUG_EVENT:
            if (debugOptions.verbose_flag) {
                lprintf(L"CREATE_THREAD PID=%lu TID=%lu\n", DebugEvent.dwProcessId,
                        DebugEvent.dwThreadId);
            }

            // Add the thread to the thread list
            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];
            pThreadInfo = &pProcessInfo->Threads[DebugEvent.dwThreadId];
            pThreadInfo->hThread = DebugEvent.u.CreateThread.hThread;
            break;

        case CREATE_PROCESS_DEBUG_EVENT: {
            HANDLE hFile = DebugEvent.u.CreateProcessInfo.hFile;

            fDraining = FALSE;

            wchar_t szImageName[MAX_PATH];
            wchar_t *lpImageName = nullptr;
            if (hFile && GetFileNameFromHandle(hFile, szImageName, _countof(szImageName))) {
                lpImageName = szImageName;
            }

            if (debugOptions.verbose_flag) {
                lprintf(L"CREATE_PROCESS PID=%lu TID=%lu lpBaseOfImage=%p %ls\n",
                        DebugEvent.dwProcessId, DebugEvent.dwThreadId,
                        DebugEvent.u.CreateProcessInfo.lpBaseOfImage,
                        lpImageName ? lpImageName : L"");
            }

            HANDLE hProcess = DebugEvent.u.CreateProcessInfo.hProcess;

            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];
            pProcessInfo->hProcess = hProcess;
            pProcessInfo->fDumpWritten = !debugOptions.minidump;

            pThreadInfo = &pProcessInfo->Threads[DebugEvent.dwThreadId];
            pThreadInfo->hThread = DebugEvent.u.CreateProcessInfo.hThread;

            if (!InitializeSym(hProcess, FALSE)) {
                OutputDebug("error: SymInitialize failed: 0x%08lx\n", GetLastError());
                exit(EXIT_FAILURE);
            }

            SymRegisterCallbackW64(hProcess, &symCallback, 0);

            loadModule(hProcess, hFile, lpImageName, DebugEvent.u.CreateProcessInfo.lpBaseOfImage);

            break;
        }

        case EXIT_THREAD_DEBUG_EVENT:
            if (debugOptions.verbose_flag) {
                lprintf(L"EXIT_THREAD PID=%lu TID=%lu dwExitCode=0x%lx\n", DebugEvent.dwProcessId,
                        DebugEvent.dwThreadId, DebugEvent.u.ExitThread.dwExitCode);
            }

            // Remove the thread from the thread list
            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];

            // Dump the stack on abort()
            if (!fTerminating && isAbnormalExitCode(DebugEvent.u.ExitThread.dwExitCode)) {
                BusyGuard busyGuard;
                pThreadInfo = &pProcessInfo->Threads[DebugEvent.dwThreadId];
                HANDLE hProcess = pProcessInfo->hProcess;
                HANDLE hThread = pThreadInfo->hThread;
                CONTEXT Context;
                if (getThreadContext(hProcess, hThread, &Context)) {
                    dumpThreadHeader(pProcessInfo, DebugEvent.dwThreadId, hThread);
                    dumpStack(hProcess, hThread, &Context);
                }
                dumpStackModules(hProcess);
            }

            pProcessInfo->Threads.erase(DebugEvent.dwThreadId);
            pProcessInfo->ThreadNames.erase(DebugEvent.dwThreadId);
            break;

        case EXIT_PROCESS_DEBUG_EVENT: {
            if (debugOptions.verbose_flag) {
                lprintf(L"EXIT_PROCESS PID=%lu TID=%lu dwExitCode=0x%lx\n", DebugEvent.dwProcessId,
                        DebugEvent.dwThreadId, DebugEvent.u.ExitProcess.dwExitCode);
            }

            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];

            // Dump the stack on abort()
            if (!fTerminating && isAbnormalExitCode(DebugEvent.u.ExitThread.dwExitCode)) {
                BusyGuard busyGuard;
                pThreadInfo = &pProcessInfo->Threads[DebugEvent.dwThreadId];
                HANDLE hProcess = pProcessInfo->hProcess;
                HANDLE hThread = pThreadInfo->hThread;
                CONTEXT Context;
                if (getThreadContext(hProcess, hThread, &Context)) {
                    dumpThreadHeader(pProcessInfo, DebugEvent.dwThreadId, hThread);
                    dumpStack(hProcess, hThread, &Context);
                }
                dumpStackModules(hProcess);

                writeDump(DebugEvent.dwProcessId, pProcessInfo, nullptr);
            }

            if (!SymCleanup(pProcessInfo->hProcess)) {
                OutputDebug("SymCleanup failed with 0x%08lx\n", GetLastError());
            }

            // Remove the process from the process list, which invalidates
            // pProcessInfo
            g_Processes.erase(DebugEvent.dwProcessId);
            pProcessInfo = nullptr;

            if (g_Processes.empty()) {
                if (g_pfnPendingProcesses) {
                    fDraining = TRUE;
                } else {
                    fFinished = TRUE;
                }
            }

            break;
        }

        case LOAD_DLL_DEBUG_EVENT: {
            HANDLE hFile = DebugEvent.u.LoadDll.hFile;

            wchar_t szImageName[MAX_PATH];
            wchar_t *lpImageName = nullptr;
            if (hFile && GetFileNameFromHandle(hFile, szImageName, _countof(szImageName))) {
                lpImageName = szImageName;
            }

            if (debugOptions.verbose_flag) {
                lprintf(L"LOAD_DLL PID=%lu TID=%lu lpBaseOfDll=%p %ls\n", DebugEvent.dwProcessId,
                        DebugEvent.dwThreadId, DebugEvent.u.LoadDll.lpBaseOfDll,
                        lpImageName ? lpImageName : L"");
            }

            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];

            loadModule(pProcessInfo->hProcess, hFile, lpImageName,
                       DebugEvent.u.LoadDll.lpBaseOfDll);

            break;
        }

        case UNLOAD_DLL_DEBUG_EVENT:
            if (debugOptions.verbose_flag) {
                lprintf(L"UNLOAD_DLL PID=%lu TID=%lu lpBaseOfDll=%p\n", DebugEvent.dwProcessId,
                        DebugEvent.dwThreadId, DebugEvent.u.UnloadDll.lpBaseOfDll);
            }

            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];

            SymUnloadModule64(pProcessInfo->hProcess, (UINT_PTR)DebugEvent.u.UnloadDll.lpBaseOfDll);

            break;

        case OUTPUT_DEBUG_STRING_EVENT: {
            if (debugOptions.verbose_flag) {
                lprintf(L"OUTPUT_DEBUG_STRING PID=%lu TID=%lu\n", DebugEvent.dwProcessId,
                        DebugEvent.dwThreadId);
            }
            if (debugOptions.no_debug_string) break;

            pProcessInfo = &g_Processes[DebugEvent.dwProcessId];

            assert(!DebugEvent.u.DebugString.fUnicode);

            LPSTR lpDebugStringData =
                readProcessString(pProcessInfo->hProcess,
                                  DebugEvent.u.DebugString.lpDebugStringData,
                                  DebugEvent.u.DebugString.nDebugStringLength);

            lprintf(L"%S", lpDebugStringData);

            free(lpDebugStringData);
            break;
        }

        case RIP_EVENT:
            if (debugOptions.verbose_flag) {
                lprintf(L"RIP PID=%lu TID=%lu dwError=0x%lx dwType=%lu\n", DebugEvent.dwProcessId,
                        DebugEvent.dwThreadId, DebugEvent.u.RipInfo.dwError,
                        DebugEvent.u.RipInfo.dwType);
            }
            break;

        default:
            if (debugOptions.verbose_flag) {
                lprintf(L"EVENT%lu PID=%lu TID=%lu\n", DebugEvent.dwDebugEventCode,
                        DebugEvent.dwProcessId, DebugEvent.dwThreadId);
            }
            break;
        }

        // Resume executing the thread that reported the debugging event.
        ContinueDebugEvent(DebugEvent.dwProcessId, DebugEvent.dwThreadId, dwContinueStatus);
    }

    return TRUE;
}
