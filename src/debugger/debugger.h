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


struct DebugOptions {
    bool breakpoint_flag = false; // Treat breakpoints as exceptions
    int verbosity = 0; // -1 quiet, 0 default, 1 verbose, 2 extra verbose
    bool debug_flag = false;
    bool first_chance = false;
    bool minidump = false;
    const wchar_t *minidumpDir = nullptr;
    HANDLE hEvent = nullptr; // Signal an event after process is attached
    DWORD dwThreadId = 0;    // Resume thread after process is attached
    ULONG64 jitDebugInfo = 0;     // Address of the debuggee's JIT_DEBUG_INFO
    bool hold = false; // Hold the debuggee after an unhandled exception, until released
};

EXTERN_C DebugOptions debugOptions;

EXTERN_C BOOL
ObtainSeDebugPrivilege(void);
EXTERN_C BOOL
DebugMainLoop(void);

// Called once every known debuggee has exited, to tell whether any other
// process is yet to be reported (e.g., one spawned just before its parent
// exited), in which case DebugMainLoop keeps waiting for debug events.
typedef BOOL (*PendingProcessesCallback)(void);
EXTERN_C void
DebugSetPendingProcessesCallback(PendingProcessesCallback cb);

// Have DebugMainLoop dump the given thread's stack, and exit.  Can be called
// from any thread, and returns immediately.
EXTERN_C void
TrapThread(DWORD dwProcessId, DWORD dwThreadId);

// Whether the debugger is busy dumping stacks or writing minidumps
EXTERN_C BOOL
DebuggerIsBusy(void);

// Total time, in milliseconds, the debugger spent busy dumping stacks or
// writing minidumps
EXTERN_C DWORD
DebuggerBusyTime(void);

// Whether a debuggee is held, after reporting its unhandled exception (see
// DebugOptions::hold)
EXTERN_C BOOL
DebugIsHolding(void);

// Write a minidump of the held debuggee, and of its exception, to the given
// file.  Called from a thread other than the one running DebugMainLoop.
EXTERN_C BOOL
DebugWriteMinidump(LPCWSTR szFilePath);

// Let the held debuggee, if any, and any later one, be terminated
EXTERN_C void
DebugReleaseProcess(void);


/*
 * Internals, exposed for testing
 */

// Get the path of a file from a mapping of it, which is the fallback for when
// GetFinalPathNameByHandle fails.
EXTERN_C BOOL
GetFileNameFromMapping(HANDLE hFile, LPWSTR lpszFilePath, DWORD cchFilePath);
