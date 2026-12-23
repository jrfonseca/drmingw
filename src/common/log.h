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

#pragma once

#include <windows.h>


typedef void (*DumpCallback)(const wchar_t *);

EXTERN_C void
setDumpCallback(DumpCallback cb);

EXTERN_C int
lprintf(const wchar_t *format, ...);

// Report progress, or an outcome, for a status line.  nPercent is 0 to 100,
// or -1 when unknown, and a null szText clears the status, as happens at the
// end of each dump.  Called from the thread that dumps.
typedef void (*StatusCallback)(const wchar_t *szText, int nPercent, BOOL bError);

EXTERN_C void
setStatusCallback(StatusCallback cb);

EXTERN_C void
reportStatus(const wchar_t *szText, int nPercent, BOOL bError);

EXTERN_C void
dumpException(HANDLE hProcess, PEXCEPTION_RECORD pExceptionRecord);

EXTERN_C void
dumpStack(HANDLE hProcess, HANDLE hThread, const CONTEXT *pContext);

// Dump the modules seen in the stack backtraces since the last call
EXTERN_C void
dumpStackModules(HANDLE hProcess);

EXTERN_C BOOL
getModuleVersionInfo(LPCWSTR szModule, WORD awVInfo[4]);

EXTERN_C void
dumpModules(HANDLE hProcess);
