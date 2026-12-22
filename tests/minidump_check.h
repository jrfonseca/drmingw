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

#pragma once

#include <string>

#include <windows.h>
#include <dbghelp.h> // declarations only

#include "tap.h"


// MINIDUMP_SIGNATURE, which MinGW defines as a multi-character constant
static const ULONG32 MDMP_SIGNATURE = 0x504d444d;


// Check a minidump written by DrMingw has an access violation exception and
// DrMingw's comment, returning false if it can't be read (yet).
static bool
checkMinidump(const wchar_t *szFileName, bool bReport)
{
    HANDLE hFile = CreateFileW(szFileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (bReport) {
            test_line(false, "open minidump %ls", szFileName);
        }
        return false;
    }
    DWORD dwSize = GetFileSize(hFile, NULL);
    HANDLE hMapping = dwSize && dwSize != INVALID_FILE_SIZE
                          ? CreateFileMappingW(hFile, NULL, PAGE_READONLY, 0, 0, NULL)
                          : NULL;
    const BYTE *pBase = NULL;
    if (hMapping) {
        pBase = static_cast<const BYTE *>(MapViewOfFile(hMapping, FILE_MAP_READ, 0, 0, 0));
    }

    bool bHeader = false;
    const MINIDUMP_EXCEPTION_STREAM *pException = NULL;
    std::string comment;
    if (pBase && dwSize >= sizeof(MINIDUMP_HEADER)) {
        const MINIDUMP_HEADER *pHeader = reinterpret_cast<const MINIDUMP_HEADER *>(pBase);
        bHeader = pHeader->Signature == MDMP_SIGNATURE &&
                  (ULONG64)pHeader->StreamDirectoryRva +
                          (ULONG64)pHeader->NumberOfStreams * sizeof(MINIDUMP_DIRECTORY) <=
                      dwSize;
        for (ULONG32 i = 0; bHeader && i < pHeader->NumberOfStreams; ++i) {
            const MINIDUMP_DIRECTORY *pDir = reinterpret_cast<const MINIDUMP_DIRECTORY *>(
                                                 pBase + pHeader->StreamDirectoryRva) +
                                             i;
            const MINIDUMP_LOCATION_DESCRIPTOR &loc = pDir->Location;
            if ((ULONG64)loc.Rva + loc.DataSize > dwSize) {
                continue;
            }
            if (pDir->StreamType == ExceptionStream &&
                loc.DataSize >= sizeof(MINIDUMP_EXCEPTION_STREAM)) {
                pException = reinterpret_cast<const MINIDUMP_EXCEPTION_STREAM *>(pBase + loc.Rva);
            } else if (pDir->StreamType == CommentStreamA) {
                comment.assign(reinterpret_cast<const char *>(pBase + loc.Rva), loc.DataSize);
            }
        }
    }

    bool ok = bHeader;
    if (bReport) {
        test_line(bHeader, "minidump header (%lu bytes)", dwSize);
        test_line(pException != NULL, "minidump exception stream");
        if (pException) {
            DWORD dwCode = pException->ExceptionRecord.ExceptionCode;
            test_line(dwCode == EXCEPTION_ACCESS_VIOLATION, "minidump exception code 0x%lx",
                      dwCode);
        }
        test_line(comment.find("Dump generated with DrMingw") != std::string::npos,
                  "minidump comment");
    }

    if (pBase) {
        UnmapViewOfFile(pBase);
    }
    if (hMapping) {
        CloseHandle(hMapping);
    }
    CloseHandle(hFile);
    return ok;
}
