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

#include <windows.h>
#include <dbghelp.h>


// Write a minidump of a process, and of its exception, if any, to the given
// file, reporting the outcome through lprintf.  The process may be the
// caller's own, or a debuggee.  A partially written file is deleted.
EXTERN_C BOOL
WriteMinidump(LPCWSTR szFilePath,
              HANDLE hProcess,
              DWORD dwProcessId,
              PMINIDUMP_EXCEPTION_INFORMATION pExceptionParam,
              BOOL bVerbose);
