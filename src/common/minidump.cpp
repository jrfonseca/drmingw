/*
 * Copyright 2002-2026 Jose Fonseca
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


#include <stddef.h>
#include <stdlib.h>

#include <string>

#include <windows.h>
#include <winioctl.h>
#include <dbghelp.h>

#include "log.h"
#include "minidump.h"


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
    BOOL bVerbose;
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
        if (pState->bVerbose) {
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


BOOL
WriteMinidump(LPCWSTR szFilePath,
              HANDLE hProcess,
              DWORD dwProcessId,
              PMINIDUMP_EXCEPTION_INFORMATION pExceptionParam,
              BOOL bVerbose)
{
    // FSCTL_SET_COMPRESSION requires both read and write access
    HANDLE hFile = CreateFileW(szFilePath, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        lprintf(L"error: failed to create minidump file %ls (0x%08lx)\n", szFilePath,
                GetLastError());
        return FALSE;
    }

    // Minidumps with process memory can be huge, but they compress well, so
    // enable NTFS compression, which happens transparently as data is
    // written.  This is merely an optimization, as it's not supported by all
    // file systems (e.g., FAT, ReFS, NTFS with clusters larger than 4KB.)
    USHORT CompressionFormat = COMPRESSION_FORMAT_DEFAULT;
    DWORD cbBytesReturned = 0;
    if (!DeviceIoControl(hFile, FSCTL_SET_COMPRESSION, &CompressionFormat,
                         sizeof CompressionFormat, nullptr, 0, &cbBytesReturned, nullptr)) {
        if (bVerbose) {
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
        IsWow64Process(hProcess, &bWow64);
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
    CallbackState.bVerbose = bVerbose;
    MINIDUMP_CALLBACK_INFORMATION CallbackParam;
    CallbackParam.CallbackRoutine = dumpCallback;
    CallbackParam.CallbackParam = &CallbackState;

    BOOL bSuccess =
        MiniDumpWriteDump(hProcess, dwProcessId, hFile, (MINIDUMP_TYPE)DumpType,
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
            bSuccess = MiniDumpWriteDump(hProcess, dwProcessId, hFile,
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
        return TRUE;
    }

    lprintf(L"error: failed to write minidump to %ls (0x%08lx)\n", szFilePath, dwError);

    // Help diagnose out-of-disk-space failures
    std::wstring dir(szFilePath);
    size_t pos = dir.find_last_of(L"\\/");
    dir.resize(pos == std::wstring::npos ? 0 : pos + 1);
    ULARGE_INTEGER FreeBytesAvailable;
    if (GetDiskFreeSpaceExW(dir.empty() ? nullptr : dir.c_str(), &FreeBytesAvailable, nullptr,
                            nullptr)) {
        lprintf(L"info: %I64u MiB of free disk space available\n",
                FreeBytesAvailable.QuadPart >> 20);
    }

    // Don't leave a truncated dump behind, as it would only waste disk space
    if (!DeleteFileW(szFilePath)) {
        lprintf(L"warning: failed to delete %ls (0x%08lx)\n", szFilePath, GetLastError());
    }

    return FALSE;
}
