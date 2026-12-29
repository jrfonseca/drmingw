/*
 * Copyright 2009-2012 Jose Fonseca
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

EXTERN_C BOOL WINAPI
MgwSymInitialize(HANDLE hProcess, PCSTR UserSearchPath, BOOL fInvadeProcess);

EXTERN_C BOOL WINAPI
MgwSymCleanup(HANDLE hProcess);

EXTERN_C BOOL WINAPI
MgwStackWalk64(DWORD MachineType,
               HANDLE hProcess,
               HANDLE hThread,
               LPSTACKFRAME64 StackFrame,
               PVOID ContextRecord,
               PREAD_PROCESS_MEMORY_ROUTINE64 ReadMemoryRoutine,
               PFUNCTION_TABLE_ACCESS_ROUTINE64 FunctionTableAccessRoutine,
               PGET_MODULE_BASE_ROUTINE64 GetModuleBaseRoutine,
               PTRANSLATE_ADDRESS_ROUTINE64 TranslateAddress);

EXTERN_C DWORD WINAPI
MgwSymSetOptions(DWORD SymOptions);

EXTERN_C BOOL WINAPI
MgwSymUnloadModule(HANDLE hProcess, DWORD_PTR BaseOfDll);

EXTERN_C BOOL WINAPI
MgwSymUnloadModule64(HANDLE hProcess, DWORD64 BaseOfDll);

EXTERN_C DWORD64 WINAPI
MgwSymLoadModuleEx(HANDLE hProcess,
                   HANDLE hFile,
                   PCSTR ImageName,
                   PCSTR ModuleName,
                   DWORD64 BaseOfDll,
                   DWORD DllSize,
                   PMODLOAD_DATA Data,
                   DWORD Flags);

EXTERN_C DWORD64 WINAPI
MgwSymLoadModuleExW(HANDLE hProcess,
                    HANDLE hFile,
                    PCWSTR ImageName,
                    PCWSTR ModuleName,
                    DWORD64 BaseOfDll,
                    DWORD DllSize,
                    PMODLOAD_DATA Data,
                    DWORD Flags);

EXTERN_C BOOL WINAPI
MgwSymFromAddr(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFO Symbol);

EXTERN_C BOOL WINAPI
MgwSymGetLineFromAddr64(HANDLE hProcess,
                        DWORD64 dwAddr,
                        PDWORD pdwDisplacement,
                        PIMAGEHLP_LINE64 Line);

EXTERN_C DWORD WINAPI
MgwUnDecorateSymbolName(PCSTR DecoratedName,
                        PSTR UnDecoratedName,
                        DWORD UndecoratedLength,
                        DWORD Flags);

EXTERN_C BOOL WINAPI
MgwSymInitializeW(HANDLE hProcess, PCWSTR UserSearchPath, BOOL fInvadeProcess);

EXTERN_C BOOL WINAPI
MgwSymFromAddrW(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFOW SymbolW);

EXTERN_C BOOL WINAPI
MgwSymGetLineFromAddrW64(HANDLE hProcess,
                         DWORD64 dwAddr,
                         PDWORD pdwDisplacement,
                         PIMAGEHLP_LINEW64 LineW);

EXTERN_C DWORD WINAPI
MgwUnDecorateSymbolNameW(PCWSTR DecoratedName,
                         PWSTR UnDecoratedName,
                         DWORD UndecoratedLength,
                         DWORD Flags);

EXTERN_C DWORD64 WINAPI
MgwSymLoadModule64(HANDLE hProcess,
                   HANDLE hFile,
                   PCSTR ImageName,
                   PCSTR ModuleName,
                   DWORD64 BaseOfDll,
                   DWORD SizeOfDll);

EXTERN_C DWORD_PTR WINAPI
MgwSymLoadModule(HANDLE hProcess,
                 HANDLE hFile,
                 PCSTR ImageName,
                 PCSTR ModuleName,
                 DWORD_PTR BaseOfDll,
                 DWORD SizeOfDll);

EXTERN_C BOOL WINAPI
MgwSymGetSymFromAddr64(HANDLE hProcess,
                       DWORD64 qwAddr,
                       PDWORD64 pdwDisplacement,
                       PIMAGEHLP_SYMBOL64 Symbol);

EXTERN_C BOOL WINAPI
MgwSymGetSymFromAddr(HANDLE hProcess,
                     DWORD_PTR dwAddr,
                     PDWORD_PTR pdwDisplacement,
                     PIMAGEHLP_SYMBOL Symbol);

EXTERN_C BOOL WINAPI
MgwSymGetLineFromAddr(HANDLE hProcess,
                      DWORD_PTR dwAddr,
                      PDWORD pdwDisplacement,
                      PIMAGEHLP_LINE Line);

EXTERN_C BOOL WINAPI
MgwSymUnDName64(PIMAGEHLP_SYMBOL64 sym, PSTR UnDecName, DWORD UnDecNameLength);

EXTERN_C BOOL WINAPI
MgwSymUnDName(PIMAGEHLP_SYMBOL sym, PSTR UnDecName, DWORD UnDecNameLength);

// How StackWalk64 finds the caller of each frame, for tools/probe
#define MGW_UNWIND_DEFAULT 0
#define MGW_UNWIND_DBGHELP 1 // Leave the whole walk to DbgHelp
#define MGW_UNWIND_CFI 2     // Only DWARF call frame information
#define MGW_UNWIND_SCAN 3    // Only the frame pointer, or a stack scan

EXTERN_C void WINAPI
MgwSetUnwindMode(DWORD Mode);
