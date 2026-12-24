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

#include <set>

#include <assert.h>

#include <windows.h>
#include <psapi.h>
#include <dbghelp.h>
#include <ntdef.h>
#include <ntstatus.h>
#include <tlhelp32.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

#include "outdbg.h"
#include "paths.h"
#include "symbols.h"
#include "log.h"
#include "wine.h"


#ifndef STATUS_FATAL_USER_CALLBACK_EXCEPTION
#define STATUS_FATAL_USER_CALLBACK_EXCEPTION ((NTSTATUS)0xC000041DL)
#endif
#ifndef STATUS_CPP_EH_EXCEPTION
#define STATUS_CPP_EH_EXCEPTION ((NTSTATUS)0xE06D7363L)
#endif
#ifndef STATUS_CLR_EXCEPTION
#define STATUS_CLR_EXCEPTION ((NTSTATUS)0xE0434f4DL)
#endif


static void
defaultCallback(const wchar_t *s)
{
    OutputDebugStringW(s);
}


static DumpCallback g_Cb = defaultCallback;


void
setDumpCallback(DumpCallback cb)
{
    g_Cb = cb;
}


int
lprintf(const wchar_t *format, ...)
{
    wchar_t szBuffer[1024];
    int retValue;
    va_list ap;

    va_start(ap, format);
    retValue = _vsnwprintf(szBuffer, _countof(szBuffer), format, ap);
    va_end(ap);

    g_Cb(szBuffer);

    return retValue;
}


static StatusCallback g_StatusCb = nullptr;


void
setStatusCallback(StatusCallback cb)
{
    g_StatusCb = cb;
}


void
reportStatus(const wchar_t *szText, int nPercent, BOOL bError)
{
    if (g_StatusCb) {
        g_StatusCb(szText, nPercent, bError);
    }
}


static BOOL
dumpSourceCode(LPCWSTR lpFileName, DWORD dwLineNumber);


#define MAX_SYM_NAME_SIZE 1024


static void
dumpContext(const WOW64_CONTEXT *pContext)
{
    // Show the registers
    lprintf(L"Registers:\n");

    if (pContext->ContextFlags & WOW64_CONTEXT_INTEGER) {
        lprintf(L"eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx\n", pContext->Eax,
                pContext->Ebx, pContext->Ecx, pContext->Edx, pContext->Esi, pContext->Edi);
    }
    if (pContext->ContextFlags & CONTEXT_CONTROL) {
        lprintf(L"eip=%08lx esp=%08lx ebp=%08lx iopl=%1lx %S %S %S %S %S %S %S %S %S %S\n",
                pContext->Eip, pContext->Esp, pContext->Ebp,
                (pContext->EFlags >> 12) & 3,                  //  IOPL level value
                pContext->EFlags & 0x00100000 ? "vip" : "   ", //  VIP (virtual interrupt pending)
                pContext->EFlags & 0x00080000 ? "vif" : "   ", //  VIF (virtual interrupt flag)
                pContext->EFlags & 0x00000800 ? "ov" : "nv",   //  VIF (virtual interrupt flag)
                pContext->EFlags & 0x00000400 ? "dn" : "up",   //  OF (overflow flag)
                pContext->EFlags & 0x00000200 ? "ei" : "di",   //  IF (interrupt enable flag)
                pContext->EFlags & 0x00000080 ? "ng" : "pl",   //  SF (sign flag)
                pContext->EFlags & 0x00000040 ? "zr" : "nz",   //  ZF (zero flag)
                pContext->EFlags & 0x00000010 ? "ac" : "na",   //  AF (aux carry flag)
                pContext->EFlags & 0x00000004 ? "po" : "pe",   //  PF (parity flag)
                pContext->EFlags & 0x00000001 ? "cy" : "nc"    //  CF (carry flag)
        );
    }
    if (pContext->ContextFlags & WOW64_CONTEXT_SEGMENTS) {
        lprintf(L"cs=%04lx  ss=%04lx  ds=%04lx  es=%04lx  fs=%04lx  gs=%04lx", pContext->SegCs,
                pContext->SegSs, pContext->SegDs, pContext->SegEs, pContext->SegFs,
                pContext->SegGs);
        if (pContext->ContextFlags & WOW64_CONTEXT_CONTROL) {
            lprintf(L"             efl=%08lx", pContext->EFlags);
        }
    } else {
        if (pContext->ContextFlags & WOW64_CONTEXT_CONTROL) {
            lprintf(L"                                                                       "
                    L"efl=%08lx",
                    pContext->EFlags);
        }
    }

    lprintf(L"\n\n");
}


static void
dumpContext(const CONTEXT *pContext)
{
#if defined(_M_IX86)
    dumpContext(reinterpret_cast<const WOW64_CONTEXT *>(pContext));
#elif defined(_M_X64)

    // Show the registers
    lprintf(L"Registers:\n");

    if (pContext->ContextFlags & CONTEXT_INTEGER) {
        lprintf(L"rax=%016I64X rbx=%016I64X rcx=%016I64X\n"
                L"rdx=%016I64X rsi=%016I64X rdi=%016I64X\n"
                L"r8 =%016I64X r9 =%016I64X r10=%016I64X r11=%016I64X\n"
                L"r12=%016I64X r13=%016I64X r14=%016I64X r15=%016I64X\n",
                pContext->Rax, pContext->Rbx, pContext->Rcx,
                pContext->Rdx, pContext->Rsi, pContext->Rdi,
                pContext->R8, pContext->R9, pContext->R10, pContext->R11,
                pContext->R12, pContext->R13, pContext->R14, pContext->R15);
    }
    if (pContext->ContextFlags & CONTEXT_CONTROL) {
        lprintf(L"rip=%016I64X rsp=%016I64X rbp=%016I64X iopl=%1lx %S %S %S %S %S %S %S %S %S %S\n",
                pContext->Rip, pContext->Rsp, pContext->Rbp,
                (pContext->EFlags >> 12) & 3,                  //  IOPL level value
                pContext->EFlags & 0x00100000 ? "vip" : "   ", //  VIP (virtual interrupt pending)
                pContext->EFlags & 0x00080000 ? "vif" : "   ", //  VIF (virtual interrupt flag)
                pContext->EFlags & 0x00000800 ? "ov" : "nv",   //  OF (overflow flag)
                pContext->EFlags & 0x00000400 ? "dn" : "up",   //  DF (direction flag)
                pContext->EFlags & 0x00000200 ? "ei" : "di",   //  IF (interrupt enable flag)
                pContext->EFlags & 0x00000080 ? "ng" : "pl",   //  SF (sign flag)
                pContext->EFlags & 0x00000040 ? "zr" : "nz",   //  ZF (zero flag)
                pContext->EFlags & 0x00000010 ? "ac" : "na",   //  AF (aux carry flag)
                pContext->EFlags & 0x00000004 ? "po" : "pe",   //  PF (parity flag)
                pContext->EFlags & 0x00000001 ? "cy" : "nc"    //  CF (carry flag)
        );
    }
    if (pContext->ContextFlags & CONTEXT_SEGMENTS) {
        lprintf(L"cs=%04x  ss=%04x  ds=%04x  es=%04x  fs=%04x  gs=%04x",
                (unsigned)pContext->SegCs, (unsigned)pContext->SegSs,
                (unsigned)pContext->SegDs, (unsigned)pContext->SegEs,
                (unsigned)pContext->SegFs, (unsigned)pContext->SegGs);
        if (pContext->ContextFlags & CONTEXT_CONTROL) {
            lprintf(L"             efl=%08lx\n", pContext->EFlags);
        } else {
            lprintf(L"\n");
        }
    } else {
        if (pContext->ContextFlags & CONTEXT_CONTROL) {
            lprintf(L"                                                                       "
                    L"efl=%08lx\n",
                    pContext->EFlags);
        }
    }

    if (pContext->ContextFlags & CONTEXT_FLOATING_POINT) {
#define XMM_LINE(ctx, a, b, c, d) \
        lprintf(L"xmm" #a "=%016I64X:%016I64X xmm" #b "=%016I64X:%016I64X " \
                L"xmm" #c "=%016I64X:%016I64X xmm" #d "=%016I64X:%016I64X\n", \
                (ctx)->Xmm##a.High, (ctx)->Xmm##a.Low, \
                (ctx)->Xmm##b.High, (ctx)->Xmm##b.Low, \
                (ctx)->Xmm##c.High, (ctx)->Xmm##c.Low, \
                (ctx)->Xmm##d.High, (ctx)->Xmm##d.Low)
        XMM_LINE(pContext, 0, 1, 2, 3);
        XMM_LINE(pContext, 4, 5, 6, 7);
        XMM_LINE(pContext, 8, 9, 10, 11);
        XMM_LINE(pContext, 12, 13, 14, 15);
#undef XMM_LINE
    }

    lprintf(L"\n\n");

#elif defined(_M_ARM64)

    if (pContext->ContextFlags & CONTEXT_INTEGER) {
        for (unsigned i = 0 ; i < 28 ; i += 4) {
            lprintf(L"X%d=%016I64X X%d=%016I64X X%d=%016I64X X%d=%016I64X\n", i, pContext->X[i],
                    i+1, pContext->X[i+1], i+2, pContext->X[i+2], i+3, pContext->X[i+3]);
        }
        lprintf(L"X%d=%016I64X\n", 28, pContext->X[28]);
    }

    if (pContext->ContextFlags & CONTEXT_CONTROL) {
         lprintf(L"pc=%016I64X sp=%016I64X fp=%016I64X \n",
                 pContext->Pc, pContext->Sp, pContext->Fp);
    }
    lprintf(L"\n\n");

#else
#error
#endif
}


// Base addresses of the modules seen in the stack backtraces so far
static std::set<DWORD64> g_StackModules;


void
dumpStackModules(HANDLE hProcess)
{
    reportStatus(nullptr, -1, FALSE);

    if (g_StackModules.empty()) {
        return;
    }

    BOOL bWow64 = FALSE;
    if (HAVE_WIN64) {
        IsWow64Process(hProcess, &bWow64);
    }
    BOOL b32Bit = !HAVE_WIN64 || bWow64;

    lprintf(L"Modules:\n");

    for (DWORD64 BaseOfImage : g_StackModules) {
        IMAGEHLP_MODULEW64 ModuleInfo;
        ZeroMemory(&ModuleInfo, sizeof ModuleInfo);
        ModuleInfo.SizeOfStruct = sizeof ModuleInfo;
        if (!SymGetModuleInfoW64(hProcess, BaseOfImage, &ModuleInfo)) {
            ModuleInfo.BaseOfImage = BaseOfImage;
        }

        if (b32Bit) {
            lprintf(L"%08lX-%08lX", (DWORD)ModuleInfo.BaseOfImage,
                    (DWORD)(ModuleInfo.BaseOfImage + ModuleInfo.ImageSize));
        } else {
            lprintf(L"%016I64X-%016I64X", ModuleInfo.BaseOfImage,
                    ModuleInfo.BaseOfImage + ModuleInfo.ImageSize);
        }

        wchar_t szModule[MAX_PATH] = {};
        if (GetModuleFileNameExW(hProcess, (HMODULE)(INT_PTR)BaseOfImage, szModule,
                                 _countof(szModule))) {
            lprintf(L"  %ls", getBaseNameW(szModule));
            WORD awVInfo[4];
            if (getModuleVersionInfo(szModule, awVInfo)) {
                lprintf(L"  %hu.%hu.%hu.%hu", awVInfo[0], awVInfo[1], awVInfo[2], awVInfo[3]);
            }
        }

        // Print image and PDB identifiers in the same form as the symbol
        // store keys, so the matching files can be retrieved later.
        if (ModuleInfo.TimeDateStamp) {
            lprintf(L"  image=%08lX%lx", ModuleInfo.TimeDateStamp, ModuleInfo.ImageSize);
        }
        if (ModuleInfo.CVSig == 0x53445352 /* 'RSDS' */ && ModuleInfo.CVData[0]) {
            const GUID &guid = ModuleInfo.PdbSig70;
            lprintf(L"  pdb=%ls/%08lX%04hX%04hX%02X%02X%02X%02X%02X%02X%02X%02X%lX",
                    getBaseNameW(ModuleInfo.CVData), guid.Data1, guid.Data2, guid.Data3,
                    guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4],
                    guid.Data4[5], guid.Data4[6], guid.Data4[7], ModuleInfo.PdbAge);
            if (ModuleInfo.LoadedPdbName[0] == 0) {
                lprintf(L" (not found)");
            }
        }

        lprintf(L"\n");
    }

    lprintf(L"\n");

    g_StackModules.clear();
}


typedef BOOL (WINAPI * PFN_GETPROCESSINFORMATION)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);


// Not yet in MinGW's dbghelp.h
struct StackFrameEx : STACKFRAME64
{
    DWORD StackFrameSize;
    DWORD InlineFrameContext;
};

static_assert(sizeof(StackFrameEx) == sizeof(STACKFRAME64) + 2 * sizeof(DWORD),
              "StackFrameEx should match STACKFRAME_EX");

#define INLINE_FRAME_CONTEXT_IGNORE 0xFFFFFFFF
#define STACK_FRAME_TYPE_INLINE 0x02
#define STACK_FRAME_TYPE_IGNORE 0xFF


#if defined(_M_ARM64)

typedef BOOL (WINAPI *PGET_TARGET_ATTRIBUTE_VALUE64)(HANDLE, DWORD, DWORD64, DWORD64 *);

typedef BOOL (WINAPI *PFN_STACKWALK2)(DWORD, HANDLE, HANDLE, StackFrameEx *, PVOID,
                                      PREAD_PROCESS_MEMORY_ROUTINE64,
                                      PFUNCTION_TABLE_ACCESS_ROUTINE64,
                                      PGET_MODULE_BASE_ROUTINE64, PTRANSLATE_ADDRESS_ROUTINE64,
                                      PGET_TARGET_ATTRIBUTE_VALUE64, DWORD);

#define TARGET_ATTRIBUTE_PACMASK 0x00000001
#define TARGET_ATTIBUTE_PACMASK_LIVETARGET 0xFFFFFFFFFFFFFFFFULL
#define SYM_STKWALK_DEFAULT 0x00000000


// The debuggee runs on this machine, so its pointer authentication mask is
// ours.
static BOOL WINAPI
getTargetAttributeValue(HANDLE hProcess, DWORD Attribute, DWORD64 AttributeData,
                        DWORD64 *AttributeValue)
{
    if (Attribute == TARGET_ATTRIBUTE_PACMASK) {
        *AttributeValue = TARGET_ATTIBUTE_PACMASK_LIVETARGET;
        return TRUE;
    }
    return FALSE;
}

#endif


static BOOL
stackWalk(DWORD MachineType, HANDLE hProcess, HANDLE hThread, StackFrameEx *pStackFrame,
          CONTEXT *pContext)
{
#if defined(_M_ARM64)
    static const PFN_STACKWALK2 pfnStackWalk2 =
        (PFN_STACKWALK2)GetProcAddress(GetModuleHandleW(L"dbghelp"), "StackWalk2");
    if (pfnStackWalk2) {
        // StackWalk2 overwrites this on every call, so set it each time, or
        // it reports inline frames, which StackWalk64 doesn't, with the same
        // PC and SP as their callers.
        pStackFrame->InlineFrameContext = INLINE_FRAME_CONTEXT_IGNORE;
        if (!pfnStackWalk2(MachineType, hProcess, hThread, pStackFrame, pContext,
                           NULL, // ReadMemoryRoutine
                           SymFunctionTableAccess64, SymGetModuleBase64,
                           NULL, // TranslateAddress
                           getTargetAttributeValue, SYM_STKWALK_DEFAULT))
            return FALSE;
        // INLINE_FRAME_CONTEXT's FrameType is its second lowest byte
        BYTE FrameType = (BYTE)(pStackFrame->InlineFrameContext >> 8);
        assert(FrameType == STACK_FRAME_TYPE_IGNORE || (FrameType & STACK_FRAME_TYPE_INLINE) == 0);
        (void)FrameType;
    } else
#endif
    if (!StackWalk64(MachineType, hProcess, hThread, pStackFrame, pContext,
                     NULL, // ReadMemoryRoutine
                     SymFunctionTableAccess64, SymGetModuleBase64,
                     NULL // TranslateAddress
                     ))
        return FALSE;

    assert(pStackFrame->StackFrameSize == sizeof *pStackFrame);
    assert(pStackFrame->AddrPC.Mode == AddrModeFlat);
    assert(pStackFrame->AddrStack.Mode == AddrModeFlat);
    assert(pStackFrame->AddrFrame.Mode == AddrModeFlat);

#if defined(_M_ARM64)
    // No pointer authentication signature, above the 47-bit user-mode address
    // space, which StackWalk2 strips and StackWalk64 doesn't.
    assert(MachineType != IMAGE_FILE_MACHINE_ARM64 ||
           (pStackFrame->AddrPC.Offset & 0xFFFF800000000000ULL) == 0);
#endif

    return TRUE;
}


void
dumpStack(HANDLE hProcess, HANDLE hThread, const CONTEXT *pContext)
{
    DWORD MachineType;

    assert(pContext);

    StackFrameEx StackFrame;
    ZeroMemory(&StackFrame, sizeof StackFrame);
    StackFrame.StackFrameSize = sizeof StackFrame;

#if defined(_M_ARM64)

    USHORT processArch = IMAGE_FILE_MACHINE_UNKNOWN;
    USHORT nativeArch = IMAGE_FILE_MACHINE_UNKNOWN;
    BOOL bRet = IsWow64Process2(hProcess, &processArch, &nativeArch);
    if (!bRet) {
        lprintf(L"warning: IsWow64Process2 failed (0x%08lx)\n", GetLastError());
        return;
    }

    if (processArch == IMAGE_FILE_MACHINE_UNKNOWN) {
        // Not a WOW64 process -- use GetProcessInformation
        // https://learn.microsoft.com/en-us/answers/questions/449019/detect-x86-64-process-on-arm64

        HMODULE hKernelModule = GetModuleHandleW(L"kernel32");
        assert(hKernelModule != nullptr);
        PFN_GETPROCESSINFORMATION pfnGetProcessInformation =
            (PFN_GETPROCESSINFORMATION)GetProcAddress(hKernelModule, "GetProcessInformation");
        assert(pfnGetProcessInformation != nullptr);
        PROCESS_MACHINE_INFORMATION processMachineInfo;
        ZeroMemory(&processMachineInfo, sizeof processMachineInfo);
        if (pfnGetProcessInformation(hProcess, ProcessMachineTypeInfo, &processMachineInfo, sizeof processMachineInfo)) {
            processArch = processMachineInfo.ProcessMachine;
        } else {
            processArch = nativeArch;
        }
    }

    if (processArch == IMAGE_FILE_MACHINE_ARM64) {
        assert((pContext->ContextFlags & CONTEXT_FULL) == CONTEXT_FULL);
        MachineType = IMAGE_FILE_MACHINE_ARM64;
        dumpContext(pContext);
        StackFrame.AddrPC.Offset = pContext->Pc;
        StackFrame.AddrStack.Offset = pContext->Sp;
        StackFrame.AddrFrame.Offset = pContext->Fp;
    } else if (processArch == IMAGE_FILE_MACHINE_AMD64) {
        // XXX: Unfortunate pContext is _not_ an AMD64 context, so StackWalk will fail
        assert((pContext->ContextFlags & CONTEXT_FULL) == CONTEXT_FULL);
        MachineType = IMAGE_FILE_MACHINE_ARM64;
        dumpContext(pContext);
        StackFrame.AddrPC.Offset = pContext->Pc;
        StackFrame.AddrStack.Offset = pContext->Sp;
        StackFrame.AddrFrame.Offset = pContext->Fp;
    } else if (processArch == IMAGE_FILE_MACHINE_I386) {
        const WOW64_CONTEXT *pWow64Context = reinterpret_cast<const WOW64_CONTEXT *>(pContext);
        // NOLINTNEXTLINE(clang-analyzer-core.NullDereference)
        assert((pWow64Context->ContextFlags & WOW64_CONTEXT_FULL) == WOW64_CONTEXT_FULL);
        dumpContext(pWow64Context);
        MachineType = IMAGE_FILE_MACHINE_I386;
        StackFrame.AddrPC.Offset = pWow64Context->Eip;
        StackFrame.AddrStack.Offset = pWow64Context->Esp;
        StackFrame.AddrFrame.Offset = pWow64Context->Ebp;
    } else {
        lprintf(L"error: unsupported process architecture 0x%04x !\n", processArch);
        return;
    }

#else

    BOOL bWow64 = FALSE;
    if (HAVE_WIN64) {
        IsWow64Process(hProcess, &bWow64);
    }
    if (bWow64) {
        const WOW64_CONTEXT *pWow64Context = reinterpret_cast<const WOW64_CONTEXT *>(pContext);
        // NOLINTNEXTLINE(clang-analyzer-core.NullDereference)
        assert((pWow64Context->ContextFlags & WOW64_CONTEXT_FULL) == WOW64_CONTEXT_FULL);
        dumpContext(pWow64Context);
        MachineType = IMAGE_FILE_MACHINE_I386;
        StackFrame.AddrPC.Offset = pWow64Context->Eip;
        StackFrame.AddrStack.Offset = pWow64Context->Esp;
        StackFrame.AddrFrame.Offset = pWow64Context->Ebp;
    } else {
        // NOLINTNEXTLINE(clang-analyzer-core.NullDereference)
        assert((pContext->ContextFlags & CONTEXT_FULL) == CONTEXT_FULL);
        dumpContext(pContext);
#ifndef _WIN64
        MachineType = IMAGE_FILE_MACHINE_I386;
        StackFrame.AddrPC.Offset = pContext->Eip;
        StackFrame.AddrStack.Offset = pContext->Esp;
        StackFrame.AddrFrame.Offset = pContext->Ebp;
#else
        MachineType = IMAGE_FILE_MACHINE_AMD64;
        StackFrame.AddrPC.Offset = pContext->Rip;
        StackFrame.AddrStack.Offset = pContext->Rsp;
        StackFrame.AddrFrame.Offset = pContext->Rbp;
#endif
    }

#endif

    StackFrame.AddrPC.Mode = AddrModeFlat;
    StackFrame.AddrStack.Mode = AddrModeFlat;
    StackFrame.AddrFrame.Mode = AddrModeFlat;

    /*
     * StackWalk modifies Context, so pass a copy.
     */
    CONTEXT Context = *pContext;

    if (MachineType == IMAGE_FILE_MACHINE_I386) {
        lprintf(L"AddrPC   Params\n");
    } else {
        lprintf(L"AddrPC           Params\n");
    }

    BOOL bInsideWine = isInsideWine();

    DWORD64 PrevFrameStackOffset = StackFrame.AddrStack.Offset - 1;
    BOOL bPrevFrameSameStack = FALSE;
    int nudge = 0;

    while (TRUE) {
        char szSymName[MAX_SYM_NAME_SIZE] = "";
        wchar_t szFileName[MAX_PATH] = {};
        DWORD dwLineNumber = 0;

        if (!stackWalk(MachineType, hProcess, hThread, &StackFrame, &Context))
            break;

        DWORD64 AddrPC = StackFrame.AddrPC.Offset;
        HMODULE hModule = (HMODULE)(INT_PTR)SymGetModuleBase64(hProcess, AddrPC);
        wchar_t szModule[MAX_PATH];
        if (hModule && !GetModuleFileNameExW(hProcess, hModule, szModule, _countof(szModule))) {
            hModule = nullptr;
        }

        // Looking up the first frame of a module can take long (e.g., to
        // read its DWARF, or download its PDB)
        if (hModule && g_StackModules.insert((DWORD64)(INT_PTR)hModule).second) {
            wchar_t szStatus[MAX_PATH + 64];
            _snwprintf(szStatus, _countof(szStatus), L"Loading symbols for %ls\u2026",
                       getBaseNameW(szModule));
            szStatus[_countof(szStatus) - 1] = L'\0';
            reportStatus(szStatus, -1, FALSE);
        }

        if (MachineType == IMAGE_FILE_MACHINE_I386) {
            lprintf(L"%08lX %08lX %08lX %08lX", (DWORD)StackFrame.AddrPC.Offset,
                    (DWORD)StackFrame.Params[0], (DWORD)StackFrame.Params[1],
                    (DWORD)StackFrame.Params[2]);
        } else {
            lprintf(L"%016I64X %016I64X %016I64X %016I64X", StackFrame.AddrPC.Offset,
                    StackFrame.Params[0], StackFrame.Params[1], StackFrame.Params[2]);
        }

        BOOL bSymbol = TRUE;
        BOOL bLine = FALSE;
        DWORD dwOffsetFromSymbol = 0;

        if (hModule) {
            lprintf(L"  %ls", getBaseNameW(szModule));

            ULONG SymFlags = 0;
            bSymbol = GetSymFromAddr(hProcess, AddrPC + nudge, szSymName, MAX_SYM_NAME_SIZE,
                                     &dwOffsetFromSymbol, &SymFlags);
            if (bSymbol && (SymFlags & SYMFLAG_EXPORT)) {
                // Without proper symbols, DbgHelp resorts to the nearest
                // preceding DLL export, which is often misleading (e.g., all
                // internal functions resolve to the last export), so print
                // the module relative address first, which can be resolved
                // offline (e.g., with addr2line.exe) once symbols are
                // available.
                lprintf(L"!0x%I64x (%S+0x%lx)", AddrPC - (DWORD64)(INT_PTR)hModule, szSymName,
                        dwOffsetFromSymbol - nudge);
            } else if (bSymbol) {
                lprintf(L"!%S+0x%lx", szSymName, dwOffsetFromSymbol - nudge);

                bLine =
                    GetLineFromAddr(hProcess, AddrPC + nudge, szFileName, _countof(szFileName), &dwLineNumber);
                if (bLine) {
                    lprintf(L"  [%ls:%ld]", szFileName, dwLineNumber);
                }
            } else {
                lprintf(L"!0x%I64x", AddrPC - (DWORD64)(INT_PTR)hModule);
            }
        }

        lprintf(L"\n");

        if (bLine) {
            dumpSourceCode(szFileName, dwLineNumber);
        }

        // Basic sanity check to make sure  the frame is OK.  Bail if not.
        // On ARM64, a leaf function's caller has the same stack pointer, but
        // two leaf functions can't be in a row.
        BOOL bSameStack = StackFrame.AddrStack.Offset == PrevFrameStackOffset;
        if (StackFrame.AddrStack.Offset < PrevFrameStackOffset ||
            (bSameStack && (MachineType != IMAGE_FILE_MACHINE_ARM64 || bPrevFrameSameStack)) ||
            StackFrame.AddrPC.Offset == 0xBAADF00D) {
            break;
        }
        PrevFrameStackOffset = StackFrame.AddrStack.Offset;
        bPrevFrameSameStack = bSameStack;

        // Wine's StackWalk64 implementation on certain yield never ending
        // stack backtraces unless one bails out when AddrFrame is zero.
        if (bInsideWine && StackFrame.AddrFrame.Offset == 0) {
            break;
        }

        /*
         * When we walk into the callers, StackFrame.AddrPC.Offset will not
         * contain the calling function's address, but rather the return
         * address.  This could be the next statement, or sometimes (for
         * no-return functions) a completely different function, so nudge the
         * address by one byte to ensure we get the information about the
         * calling statement itself.
         */
        nudge = -1;
    }

    lprintf(L"\n");
}


/*
 * Get the message string for the exception code.
 *
 * Per https://support.microsoft.com/en-us/kb/259693 one could supposedly get
 * these from ntdll.dll via FormatMessage but the matter of fact is that the
 * FormatMessage is hopeless for that, as described in:
 * - http://www.microsoft.com/msj/0497/hood/hood0497.aspx
 * - http://stackoverflow.com/questions/321898/how-to-get-the-name-description-of-an-exception
 * -
 * http://www.tech-archive.net/Archive/Development/microsoft.public.win32.programmer.kernel/2006-05/msg00683.html
 *
 * See also:
 * - https://msdn.microsoft.com/en-us/library/windows/hardware/ff558784.aspx
 */
static LPCSTR
getExceptionString(NTSTATUS ExceptionCode)
{
    switch (ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION: // 0xC0000005
        return "Access Violation";
    case EXCEPTION_IN_PAGE_ERROR: // 0xC0000006
        return "In Page Error";
    case EXCEPTION_INVALID_HANDLE: // 0xC0000008
        return "Invalid Handle";
    case EXCEPTION_ILLEGAL_INSTRUCTION: // 0xC000001D
        return "Illegal Instruction";
    case EXCEPTION_NONCONTINUABLE_EXCEPTION: // 0xC0000025
        return "Cannot Continue";
    case EXCEPTION_INVALID_DISPOSITION: // 0xC0000026
        return "Invalid Disposition";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: // 0xC000008C
        return "Array bounds exceeded";
    case EXCEPTION_FLT_DENORMAL_OPERAND: // 0xC000008D
        return "Floating-point denormal operand";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: // 0xC000008E
        return "Floating-point division by zero";
    case EXCEPTION_FLT_INEXACT_RESULT: // 0xC000008F
        return "Floating-point inexact result";
    case EXCEPTION_FLT_INVALID_OPERATION: // 0xC0000090
        return "Floating-point invalid operation";
    case EXCEPTION_FLT_OVERFLOW: // 0xC0000091
        return "Floating-point overflow";
    case EXCEPTION_FLT_STACK_CHECK: // 0xC0000092
        return "Floating-point stack check";
    case EXCEPTION_FLT_UNDERFLOW: // 0xC0000093
        return "Floating-point underflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: // 0xC0000094
        return "Integer division by zero";
    case EXCEPTION_INT_OVERFLOW: // 0xC0000095
        return "Integer overflow";
    case EXCEPTION_PRIV_INSTRUCTION: // 0xC0000096
        return "Privileged instruction";
    case EXCEPTION_STACK_OVERFLOW: // 0xC00000FD
        return "Stack Overflow";
    case EXCEPTION_POSSIBLE_DEADLOCK: // 0xC0000194
        return "Possible deadlock condition";
    case STATUS_STACK_BUFFER_OVERRUN: // 0xC0000409
        // https://devblogs.microsoft.com/oldnewthing/20190108-00/?p=100655
        return "Fast Fail";
    case STATUS_FATAL_USER_CALLBACK_EXCEPTION: // 0xC000041D
        return "Fatal User Callback Exception";
    case STATUS_ASSERTION_FAILURE: // 0xC0000420
        return "Assertion failure";

    case STATUS_CLR_EXCEPTION: // 0xE0434f4D
        return "CLR exception";
    case STATUS_CPP_EH_EXCEPTION: // 0xE06D7363
        return "C++ exception handling exception";

    case EXCEPTION_GUARD_PAGE: // 0x80000001
        return "Guard Page Exception";
    case EXCEPTION_DATATYPE_MISALIGNMENT: // 0x80000002
        return "Alignment Fault";
    case EXCEPTION_BREAKPOINT: // 0x80000003
        return "Breakpoint";
    case EXCEPTION_SINGLE_STEP: // 0x80000004
        return "Single Step";

    case STATUS_WX86_BREAKPOINT: // 0x4000001F
        return "Breakpoint";
    case STATUS_FATAL_APP_EXIT: // 0x40000015
        return "Fast Application Exit";
    case DBG_TERMINATE_THREAD: // 0x40010003
        return "Terminate Thread";
    case DBG_TERMINATE_PROCESS: // 0x40010004
        return "Terminate Process";
    case DBG_CONTROL_C: // 0x40010005
        return "Control+C";
    case DBG_CONTROL_BREAK: // 0x40010008
        return "Control+Break";
    case 0x406D1388:
        return "Thread Name Exception";

    case RPC_S_UNKNOWN_IF:
        return "Unknown Interface";
    case RPC_S_SERVER_UNAVAILABLE:
        return "Server Unavailable";

    default:
        return NULL;
    }
}


void
dumpException(HANDLE hProcess, PEXCEPTION_RECORD pExceptionRecord)
{
    NTSTATUS ExceptionCode = pExceptionRecord->ExceptionCode;

    wchar_t szModule[MAX_PATH];
    LPCWSTR lpcszProcess;
    HMODULE hModule;

    if (GetModuleFileNameExW(hProcess, NULL, szModule, _countof(szModule))) {
        lpcszProcess = getBaseNameW(szModule);
    } else {
        lpcszProcess = L"Application";
    }

    // First print information about the type of fault
    lprintf(L"%ls caused", lpcszProcess);

    LPCSTR lpcszException = getExceptionString(ExceptionCode);
    if (lpcszException) {
        LPCSTR lpszArticle;
        switch (lpcszException[0]) {
        case 'A':
        case 'E':
        case 'I':
        case 'O':
        case 'U':
            lpszArticle = "an";
            break;
        default:
            lpszArticle = "a";
            break;
        }

        lprintf(L" %S %S", lpszArticle, lpcszException);
    } else {
        lprintf(L" an Unknown [0x%lX] Exception", ExceptionCode);
    }

    // Now print information about where the fault occurred
    lprintf(L" at location %p", pExceptionRecord->ExceptionAddress);
    if ((hModule = (HMODULE)(INT_PTR)
             SymGetModuleBase64(hProcess, (DWORD64)(INT_PTR)pExceptionRecord->ExceptionAddress)) &&
        GetModuleFileNameExW(hProcess, hModule, szModule, _countof(szModule)))
        lprintf(L" in module %ls", getBaseNameW(szModule));

    // If the exception was an access violation, print out some additional information, to the error
    // log and the debugger.
    // https://msdn.microsoft.com/en-us/library/windows/desktop/aa363082%28v=vs.85%29.aspx
    if ((ExceptionCode == EXCEPTION_ACCESS_VIOLATION || ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
        pExceptionRecord->NumberParameters >= 2) {
        LPCSTR lpszVerb;
        switch (pExceptionRecord->ExceptionInformation[0]) {
        case 0:
            lpszVerb = "Reading from";
            break;
        case 1:
            lpszVerb = "Writing to";
            break;
        case 8:
            lpszVerb = "DEP violation at";
            break;
        default:
            lpszVerb = "Accessing";
            break;
        }

        lprintf(L" %S location %p", lpszVerb, (PVOID)pExceptionRecord->ExceptionInformation[1]);
    }

    // https://devblogs.microsoft.com/oldnewthing/20190108-00/
    if (ExceptionCode == STATUS_STACK_BUFFER_OVERRUN &&
        pExceptionRecord->NumberParameters >= 1) {
        UINT uCode = pExceptionRecord->ExceptionInformation[0];
        static LPCSTR szCodes[] = {
            "LEGACY_GS_VIOLATION",         // FAST_FAIL_LEGACY_GS_VIOLATION
            "VTGUARD_CHECK_FAILURE",       // FAST_FAIL_VTGUARD_CHECK_FAILURE
            "STACK_COOKIE_CHECK_FAILURE",  // FAST_FAIL_STACK_COOKIE_CHECK_FAILURE
            "CORRUPT_LIST_ENTRY",          // FAST_FAIL_CORRUPT_LIST_ENTRY
            "INCORRECT_STACK",             // FAST_FAIL_INCORRECT_STACK
            "INVALID_ARG",                 // FAST_FAIL_INVALID_ARG
            "GS_COOKIE_INIT",              // FAST_FAIL_GS_COOKIE_INIT
            "FATAL_APP_EXIT",              // FAST_FAIL_FATAL_APP_EXIT
            "RANGE_CHECK_FAILURE",         // FAST_FAIL_RANGE_CHECK_FAILURE
            "UNSAFE_REGISTRY_ACCESS",      // FAST_FAIL_UNSAFE_REGISTRY_ACCESS
        };
        LPCSTR szCode;
        if (uCode < _countof(szCodes)) {
            szCode = szCodes[uCode];
        } else{
            szCode = "INVALID_FAST_FAIL_CODE";  // FAST_FAIL_INVALID_FAST_FAIL_CODE
        }

        lprintf(L" with code %u (%S)", uCode, szCode);
    }

    lprintf(L".\n\n");
}


static BOOL
dumpSourceCode(LPCWSTR lpFileName, DWORD dwLineNumber)
{
    FILE *fp;
    unsigned i;
    DWORD dwContext = 2;

    if ((fp = _wfopen(lpFileName, L"r")) == NULL)
        return FALSE;

    i = 0;
    while (!feof(fp) && ++i <= dwLineNumber + dwContext) {
        int c;

        if ((int)i >= (int)dwLineNumber - (int)dwContext) {
            lprintf(i == dwLineNumber ? L">%5i: " : L"%6i: ", i);
            while (!feof(fp) && (c = fgetc(fp)) != '\n')
                if (isprint(c))
                    lprintf(L"%c", c);
            lprintf(L"\n");
        } else {
            while (!feof(fp) && fgetc(fp) != '\n')
                ;
        }
    }

    fclose(fp);
    return TRUE;
}


BOOL
getModuleVersionInfo(LPCWSTR szModule, WORD awVInfo[4])
{
    DWORD dummy, size;
    BOOL success = FALSE;

    size = GetFileVersionInfoSizeW(szModule, &dummy);
    if (size > 0) {
        LPVOID pVer = malloc(size);
        ZeroMemory(pVer, size);
        if (GetFileVersionInfoW(szModule, 0, size, pVer)) {
            VS_FIXEDFILEINFO *pFileInfo;
            if (VerQueryValueW(pVer, L"\\", (LPVOID *)&pFileInfo, (UINT *)&dummy)) {
                awVInfo[0] = HIWORD(pFileInfo->dwFileVersionMS);
                awVInfo[1] = LOWORD(pFileInfo->dwFileVersionMS);
                awVInfo[2] = HIWORD(pFileInfo->dwFileVersionLS);
                awVInfo[3] = LOWORD(pFileInfo->dwFileVersionLS);
                success = TRUE;
            }
        }
        free(pVer);
    }
    return success;
}


void
dumpModules(HANDLE hProcess)
{
    HANDLE hModuleSnap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetProcessId(hProcess));
    if (hModuleSnap == INVALID_HANDLE_VALUE) {
        return;
    }

    DWORD MachineType;
#ifdef _WIN64
    BOOL bWow64 = FALSE;
    IsWow64Process(hProcess, &bWow64);
    if (bWow64) {
        MachineType = IMAGE_FILE_MACHINE_I386;
    } else {
#else
    {
#endif
#ifndef _WIN64
        MachineType = IMAGE_FILE_MACHINE_I386;
#else
        MachineType = IMAGE_FILE_MACHINE_AMD64;
#endif
    }

    MODULEENTRY32W me32;
    me32.dwSize = sizeof me32;
    if (Module32FirstW(hModuleSnap, &me32)) {
        do {
            if (MachineType == IMAGE_FILE_MACHINE_I386) {
                lprintf(
                    L"%08lX-%08lX ",
                    (DWORD)(DWORD64)me32.modBaseAddr,
                    (DWORD)(DWORD64)me32.modBaseAddr + me32.modBaseSize
                );
            } else {
                lprintf(
                    L"%016I64X-%016I64X ",
                    (DWORD64)me32.modBaseAddr,
                    (DWORD64)me32.modBaseAddr + me32.modBaseSize
                );
            }
            const wchar_t *szBaseName = getBaseNameW(me32.szExePath);
            WORD awVInfo[4];
            if (getModuleVersionInfo(me32.szExePath, awVInfo)) {
                lprintf(L"%-12ls\t%hu.%hu.%hu.%hu\n", szBaseName, awVInfo[0], awVInfo[1],
                        awVInfo[2], awVInfo[3]);
            } else {
                lprintf(L"%ls\n", szBaseName);
            }
        } while (Module32NextW(hModuleSnap, &me32));
        lprintf(L"\n");
    }

    CloseHandle(hModuleSnap);
}
