/*
 * Copyright 2013-2014 Jose Fonseca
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


#include "tap.h"
#include "apps/wine.h"
#include "test_mgwhelp.h"

#include <assert.h>
#include <stdlib.h>

#include <vector>

#include <windows.h>
#include <dbghelp.h>
#include <shlwapi.h>


static bool
comparePath(const char *s1, const char *s2)
{
    if (strcmp(s1, s2) == 0) {
        return true;
    }

    s1 = PathFindFileNameA(s1);
    s2 = PathFindFileNameA(s2);

    return strcmp(s1, s2) == 0;
}


static BOOL
g_bStripped = FALSE;


// Not in MinGW's headers
#define SymTagFunction 5


// The entry points without a 64 suffix, whose types differ only on 32-bit.  On
// 64-bit the headers define their names as the others', so look them up.
typedef BOOL (WINAPI *PFN_SYMGETSYMFROMADDR)(HANDLE, DWORD_PTR, PDWORD_PTR, PIMAGEHLP_SYMBOL);
typedef BOOL (WINAPI *PFN_SYMGETLINEFROMADDR)(HANDLE, DWORD_PTR, PDWORD, PIMAGEHLP_LINE);
typedef DWORD_PTR (WINAPI *PFN_SYMLOADMODULE)(HANDLE, HANDLE, PCSTR, PCSTR, DWORD_PTR, DWORD);
typedef BOOL (WINAPI *PFN_SYMUNLOADMODULE)(HANDLE, DWORD_PTR);
typedef BOOL (WINAPI *PFN_SYMUNDNAME)(PIMAGEHLP_SYMBOL, PSTR, DWORD);

template <typename Pfn>
static Pfn
getMgwHelpProc(const char *szName)
{
    Pfn pfn = (Pfn)GetProcAddress(GetModuleHandleA("mgwhelp.dll"), szName);
    if (!pfn) {
        test_line(false, "GetProcAddress(\"%s\")", szName);
    }
    return pfn;
}


static DWORD64
getModuleBase(PVOID pvAddr)
{
    MEMORY_BASIC_INFORMATION mbi;
    return VirtualQuery(pvAddr, &mbi, sizeof mbi) ? (DWORD64)(UINT_PTR)mbi.AllocationBase : 0;
}


// Check that the older entry points agree with SymFromAddr's result
static void
checkOldSym(HANDLE hProcess, DWORD64 dwAddr, PSYMBOL_INFO pSymbol, DWORD64 dwExpectDisplacement)
{
    struct {
        IMAGEHLP_SYMBOL64 Symbol;
        CHAR Name[256];
    } s;
    memset(&s, 0xcc, sizeof s);
    s.Symbol.SizeOfStruct = sizeof s.Symbol;
    s.Symbol.MaxNameLength = sizeof s.Name;
    DWORD64 Displacement = -1;
    bool ok = SymGetSymFromAddr64(hProcess, dwAddr, &Displacement, &s.Symbol);
    test_line(ok, "SymGetSymFromAddr64(%s)", pSymbol->Name);
    if (ok) {
        ok = strcmp(s.Symbol.Name, pSymbol->Name) == 0 && s.Symbol.Address == pSymbol->Address &&
             s.Symbol.Size == pSymbol->Size && s.Symbol.Flags == pSymbol->Flags &&
             Displacement == dwExpectDisplacement;
        test_line(ok, "SymGetSymFromAddr64(%s) matches SymFromAddr", pSymbol->Name);
        if (!ok) {
            test_diagnostic("\"%s\"+0x%I64x at 0x%I64x, size 0x%lx, flags 0x%lx", s.Symbol.Name,
                            Displacement, s.Symbol.Address, s.Symbol.Size, s.Symbol.Flags);
        }
    }

    // Names too long are truncated
    memset(&s, 0xcc, sizeof s);
    s.Symbol.SizeOfStruct = sizeof s.Symbol;
    s.Symbol.MaxNameLength = 3;
    ok = SymGetSymFromAddr64(hProcess, dwAddr, NULL, &s.Symbol) &&
         strncmp(s.Symbol.Name, pSymbol->Name, 2) == 0 && s.Symbol.Name[2] == '\0' &&
         s.Symbol.Name[3] == '\xcc';
    test_line(ok, "SymGetSymFromAddr64(%s) truncated", pSymbol->Name);

    PFN_SYMGETSYMFROMADDR pfn = getMgwHelpProc<PFN_SYMGETSYMFROMADDR>("SymGetSymFromAddr");
    struct {
        IMAGEHLP_SYMBOL Symbol;
        CHAR Name[256];
    } old;
    memset(&old, 0xcc, sizeof old);
    old.Symbol.SizeOfStruct = sizeof old.Symbol;
    old.Symbol.MaxNameLength = sizeof old.Name;
    DWORD_PTR OldDisplacement = -1;
    ok = pfn && pfn(hProcess, (DWORD_PTR)dwAddr, &OldDisplacement, &old.Symbol);
    test_line(ok, "SymGetSymFromAddr(%s)", pSymbol->Name);
    if (ok) {
        ok = strcmp(old.Symbol.Name, pSymbol->Name) == 0 && old.Symbol.Address == pSymbol->Address &&
             old.Symbol.Size == pSymbol->Size && old.Symbol.Flags == pSymbol->Flags &&
             OldDisplacement == dwExpectDisplacement;
        test_line(ok, "SymGetSymFromAddr(%s) matches SymFromAddr", pSymbol->Name);
    }
}


static void
checkOldLine(HANDLE hProcess, DWORD64 dwAddr, PIMAGEHLP_LINE64 pLine, DWORD dwExpectDisplacement)
{
    // The next lookup may reuse its buffer
    char szFileName[1024];
    lstrcpynA(szFileName, pLine->FileName, sizeof szFileName);

    PFN_SYMGETLINEFROMADDR pfn = getMgwHelpProc<PFN_SYMGETLINEFROMADDR>("SymGetLineFromAddr");
    IMAGEHLP_LINE Line;
    memset(&Line, 0xcc, sizeof Line);
    Line.SizeOfStruct = sizeof Line;
    DWORD dwDisplacement = -1;
    bool ok = pfn && pfn(hProcess, (DWORD_PTR)dwAddr, &dwDisplacement, &Line);
    test_line(ok, "SymGetLineFromAddr(0x%I64x)", dwAddr);
    if (ok) {
        ok = strcmp(Line.FileName, szFileName) == 0 && Line.LineNumber == pLine->LineNumber &&
             Line.Address == pLine->Address && Line.Key == pLine->Key &&
             dwDisplacement == dwExpectDisplacement;
        test_line(ok, "SymGetLineFromAddr(0x%I64x) matches SymGetLineFromAddr64", dwAddr);
    }
}


static void
checkSym(HANDLE hProcess,
         PVOID pvSymbol,
         const char *szSymbolName,
         DWORD64 dwExpectDisplacement,
         ULONG ulExpectFlags = 0,
         bool bDwarf = false,
         bool bDbgHelp = false)
{
    bool ok;

    DWORD64 dwAddr = (DWORD64)(UINT_PTR)pvSymbol;

    // Test SymFromAddr
    DWORD64 Displacement = -1;
    struct {
        SYMBOL_INFO Symbol;
        CHAR Name[256];
    } s;
    // Fields left unset mustn't go unnoticed
    memset(&s, 0xcc, sizeof s);
    s.Symbol.SizeOfStruct = sizeof s.Symbol;
    s.Symbol.MaxNameLen = sizeof s.Symbol.Name + sizeof s.Name;
    ok = SymFromAddr(hProcess, dwAddr, &Displacement, &s.Symbol);
    test_line(ok, "SymFromAddr(&%s)", szSymbolName);
    if (!ok) {
        test_diagnostic_last_error();
    } else {
        if (!g_bStripped) {
            ok = strcmp(s.Symbol.Name, szSymbolName) == 0;
        } else {
            // XXX: ignore differences due to demangling
            ok = strncmp(szSymbolName, s.Symbol.Name, strlen(szSymbolName)) == 0;
        }
        test_line(ok, "SymFromAddr(&%s).Name", szSymbolName);
        if (!ok) {
            test_diagnostic("Name = \"%s\" != \"%s\"",
                            s.Symbol.Name, szSymbolName);
        }
        ok = Displacement == dwExpectDisplacement;
        test_line(ok, "SymFromAddr(&%s).Displacement", szSymbolName);
        if (!ok) {
            test_diagnostic("Displacement = %I64x != %I64x",
                            Displacement, dwExpectDisplacement);
        }
        DWORD64 dwExpectAddress = dwAddr - dwExpectDisplacement;
        test_line(s.Symbol.Address == dwExpectAddress,
                  "SymFromAddr(&%s).Address (0x%I64x, expected 0x%I64x)", szSymbolName,
                  s.Symbol.Address, dwExpectAddress);
        // Microsoft's DbgHelp leaves it zero for symbols from DLL exports
        DWORD64 dwExpectBase = getModuleBase(pvSymbol);
        test_line(s.Symbol.ModBase == dwExpectBase || (bDbgHelp && s.Symbol.ModBase == 0),
                  "SymFromAddr(&%s).ModBase (0x%I64x, expected 0x%I64x)", szSymbolName,
                  s.Symbol.ModBase, dwExpectBase);
        test_line(s.Symbol.Flags == ulExpectFlags,
                  "SymFromAddr(&%s).Flags (0x%lx, expected 0x%lx)", szSymbolName,
                  s.Symbol.Flags, ulExpectFlags);
        if (bDwarf) {
            test_line(s.Symbol.Tag == SymTagFunction, "SymFromAddr(&%s).Tag (%lu)", szSymbolName,
                      s.Symbol.Tag);
            test_line(s.Symbol.Size > dwExpectDisplacement && s.Symbol.Size < 0x10000,
                      "SymFromAddr(&%s).Size (0x%lx)", szSymbolName, s.Symbol.Size);
        }

        // Test SymFromAddrW
        struct {
            SYMBOL_INFOW Symbol;
            WCHAR Name[256];
        } w;
        memset(&w, 0xcc, sizeof w);
        w.Symbol.SizeOfStruct = sizeof w.Symbol;
        w.Symbol.MaxNameLen = _countof(w.Name);
        DWORD64 DisplacementW = -1;
        ok = SymFromAddrW(hProcess, dwAddr, &DisplacementW, &w.Symbol);
        test_line(ok, "SymFromAddrW(&%s)", szSymbolName);
        if (!ok) {
            test_diagnostic_last_error();
        } else {
            char szName[256] = "";
            WideCharToMultiByte(CP_ACP, 0, w.Symbol.Name, -1, szName, sizeof szName, NULL, NULL);
            ok = strcmp(szName, s.Symbol.Name) == 0 && w.Symbol.NameLen == s.Symbol.NameLen &&
                 DisplacementW == Displacement && w.Symbol.TypeIndex == s.Symbol.TypeIndex &&
                 w.Symbol.Size == s.Symbol.Size && w.Symbol.ModBase == s.Symbol.ModBase &&
                 w.Symbol.Flags == s.Symbol.Flags && w.Symbol.Value == s.Symbol.Value &&
                 w.Symbol.Address == s.Symbol.Address && w.Symbol.Register == s.Symbol.Register &&
                 w.Symbol.Scope == s.Symbol.Scope && w.Symbol.Tag == s.Symbol.Tag;
            test_line(ok, "SymFromAddrW(&%s) matches SymFromAddr", szSymbolName);
        }

        checkOldSym(hProcess, dwAddr, &s.Symbol, Displacement);
    }
}


static void
checkSymLine(HANDLE hProcess,
             PVOID pvSymbol,
             const char *szSymbolName,
             const char *szFileName,
             DWORD dwLineNumber,
             DWORD64 dwExpectDisplacement)
{
    bool ok;

    DWORD64 dwAddr = (DWORD64)(UINT_PTR)pvSymbol;

    checkSym(hProcess, pvSymbol, szSymbolName, dwExpectDisplacement, 0, !g_bStripped);

    if (g_bStripped) {
        // Don't check line nos
        return;
    }

    // Test SymGetLineFromAddr64
    DWORD dwDisplacement = -1;
    IMAGEHLP_LINE64 Line;
    memset(&Line, 0xcc, sizeof Line);
    Line.SizeOfStruct = sizeof Line;
    ok = SymGetLineFromAddr64(hProcess, dwAddr, &dwDisplacement, &Line);
    test_line(ok, "SymGetLineFromAddr64(&%s)", szSymbolName);
    if (!ok) {
        test_diagnostic_last_error();
    } else {
        ok = comparePath(Line.FileName, szFileName);
        test_line(ok, "SymGetLineFromAddr64(&%s).FileName", szSymbolName);
        if (!ok) {
            test_diagnostic("FileName = \"%s\" != \"%s\"",
                            Line.FileName, szFileName);
        }
        ok = Line.LineNumber == dwLineNumber;
        test_line(ok, "SymGetLineFromAddr64(&%s).LineNumber", szSymbolName);
        if (Line.LineNumber != dwLineNumber) {
            test_diagnostic("LineNumber = %lu != %lu",
                            Line.LineNumber, dwLineNumber);
        }
        // The displacement is from the start of the line, not of the function
        ok = Line.Address + dwDisplacement == dwAddr && dwDisplacement <= dwExpectDisplacement;
        test_line(ok, "SymGetLineFromAddr64(&%s).Address", szSymbolName);
        if (!ok) {
            test_diagnostic("0x%I64x + 0x%lx, for 0x%I64x", Line.Address, dwDisplacement, dwAddr);
        } else {
            DWORD dwStartDisplacement = -1;
            IMAGEHLP_LINE64 Start;
            ZeroMemory(&Start, sizeof Start);
            Start.SizeOfStruct = sizeof Start;
            ok = SymGetLineFromAddr64(hProcess, Line.Address, &dwStartDisplacement, &Start) &&
                 Start.LineNumber == dwLineNumber && Start.Address == Line.Address &&
                 dwStartDisplacement == 0;
            test_line(ok, "SymGetLineFromAddr64(&%s) starts the line", szSymbolName);
        }
        test_line(Line.Key == NULL, "SymGetLineFromAddr64(&%s).Key (%p)", szSymbolName, Line.Key);

        // Test SymGetLineFromAddrW64
        DWORD dwDisplacementW = -1;
        IMAGEHLP_LINEW64 LineW;
        memset(&LineW, 0xcc, sizeof LineW);
        LineW.SizeOfStruct = sizeof LineW;
        ok = SymGetLineFromAddrW64(hProcess, dwAddr, &dwDisplacementW, &LineW);
        test_line(ok, "SymGetLineFromAddrW64(&%s)", szSymbolName);
        if (ok) {
            char szFileNameA[1024] = "";
            WideCharToMultiByte(CP_ACP, 0, LineW.FileName, -1, szFileNameA, sizeof szFileNameA,
                                NULL, NULL);
            ok = strcmp(szFileNameA, Line.FileName) == 0 && LineW.LineNumber == Line.LineNumber &&
                 LineW.Address == Line.Address && LineW.Key == Line.Key &&
                 dwDisplacementW == dwDisplacement;
            test_line(ok, "SymGetLineFromAddrW64(&%s) matches SymGetLineFromAddr64", szSymbolName);
        }

        checkOldLine(hProcess, dwAddr, &Line, dwDisplacement);
    }
}


static void
    __attribute__ ((noinline))
checkCaller(HANDLE hProcess,
            PVOID pvCaller,
            const char *szSymbolName,
            const char *szFileName,
            DWORD dwLineNumber)
{
    void *addr = __builtin_return_address(0);
    DWORD64 displacement = (DWORD64)addr - (DWORD64)pvCaller;
    checkSymLine(hProcess, addr, szSymbolName, szFileName, dwLineNumber, displacement);
}


static void
checkExport(HANDLE hProcess,
            const char *szModuleName,
            const char *szSymbolName)
{
    HMODULE hModule = GetModuleHandleA(szModuleName);
    const PVOID pvSymbol = (PVOID)GetProcAddress(hModule, szSymbolName);
    checkSym(hProcess, pvSymbol, szSymbolName, 0, SYMFLAG_EXPORT, false, true);
}


// The mangled name of test_mgwhelp_ns::export_c(int), from
// test_mgwhelp_export_cxx.cpp
#define MANGLED_EXPORT_C "_ZN15test_mgwhelp_ns8export_cEi"


static void
checkUnDecorate(const char *szDecoratedName, DWORD Flags, const char *szExpected)
{
    char szName[256];
    memset(szName, 'x', sizeof szName);
    DWORD dwRet = UnDecorateSymbolName(szDecoratedName, szName, sizeof szName, Flags);
    bool ok = dwRet == strlen(szExpected) && strcmp(szName, szExpected) == 0;
    test_line(ok, "UnDecorateSymbolName(\"%s\", 0x%lx)", szDecoratedName, Flags);
    if (!ok) {
        test_diagnostic("\"%.*s\" (%lu) != \"%s\"", (int)sizeof szName, szName, dwRet,
                        szExpected);
    }

    wchar_t szDecoratedNameW[256];
    MultiByteToWideChar(CP_ACP, 0, szDecoratedName, -1, szDecoratedNameW, _countof(szDecoratedNameW));
    wchar_t szNameW[256];
    dwRet = UnDecorateSymbolNameW(szDecoratedNameW, szNameW, _countof(szNameW), Flags);
    char szNameA[256] = "";
    WideCharToMultiByte(CP_ACP, 0, szNameW, -1, szNameA, sizeof szNameA, NULL, NULL);
    ok = dwRet == strlen(szExpected) && strcmp(szNameA, szExpected) == 0;
    test_line(ok, "UnDecorateSymbolNameW(\"%s\", 0x%lx)", szDecoratedName, Flags);
    if (!ok) {
        test_diagnostic("\"%s\" (%lu) != \"%s\"", szNameA, dwRet, szExpected);
    }

    // SymUnDName(64) take no flags, and give only the name.  Except Wine's, for
    // MSVC's names, which are left to DbgHelp.
    if (Flags != UNDNAME_NAME_ONLY || (szDecoratedName[0] == '?' && insideWine())) {
        return;
    }
    struct {
        IMAGEHLP_SYMBOL64 Symbol;
        CHAR Name[256];
    } s;
    memset(&s, 0, sizeof s);
    s.Symbol.SizeOfStruct = sizeof s.Symbol;
    s.Symbol.MaxNameLength = sizeof s.Name;
    lstrcpynA(s.Symbol.Name, szDecoratedName, sizeof s.Name);
    memset(szName, 'x', sizeof szName);
    ok = SymUnDName64(&s.Symbol, szName, sizeof szName) && strcmp(szName, szExpected) == 0;
    test_line(ok, "SymUnDName64(\"%s\")", szDecoratedName);
    if (!ok) {
        test_diagnostic("\"%.*s\" != \"%s\"", (int)sizeof szName, szName, szExpected);
    }

    PFN_SYMUNDNAME pfn = getMgwHelpProc<PFN_SYMUNDNAME>("SymUnDName");
    struct {
        IMAGEHLP_SYMBOL Symbol;
        CHAR Name[256];
    } old;
    memset(&old, 0, sizeof old);
    old.Symbol.SizeOfStruct = sizeof old.Symbol;
    old.Symbol.MaxNameLength = sizeof old.Name;
    lstrcpynA(old.Symbol.Name, szDecoratedName, sizeof old.Name);
    memset(szName, 'x', sizeof szName);
    ok = pfn && pfn(&old.Symbol, szName, sizeof szName) && strcmp(szName, szExpected) == 0;
    test_line(ok, "SymUnDName(\"%s\")", szDecoratedName);
    if (!ok) {
        test_diagnostic("\"%.*s\" != \"%s\"", (int)sizeof szName, szName, szExpected);
    }
}


// Load a module through the ANSI entry point.
static void
loadModule(HANDLE hProcess, HMODULE hModule)
{
    char szImageName[MAX_PATH];
    GetModuleFileNameA(hModule, szImageName, _countof(szImageName));
    DWORD64 BaseOfDll = (DWORD64)(UINT_PTR)hModule;
    DWORD64 dwRet = SymLoadModuleEx(hProcess, NULL, szImageName, NULL, BaseOfDll, 0, NULL, 0);
    bool ok = dwRet == BaseOfDll;
    test_line(ok, "SymLoadModuleEx(\"%s\")", szImageName);
    if (!ok) {
        test_diagnostic("SymLoadModuleEx() = 0x%llx (expected 0x%llx)",
                        (unsigned long long)dwRet, (unsigned long long)BaseOfDll);
        test_diagnostic_last_error();
    }
}



// Whether the copy of this executable can be overwritten, as rebuilding it
// would.  Windows refuses to while a mapping of it remains, whereas merely
// opening it exclusively succeeds once the mapping's file handle is closed.
static bool
canOverwrite(const char *szSelf, const char *szCopy)
{
    if (!CopyFileA(szSelf, szCopy, FALSE)) {
        test_diagnostic_last_error();
        return false;
    }
    return true;
}


// Load a copy of this executable, which the loader doesn't hold, at an
// address no other module is at.
static bool
loadCopy(HANDLE hProcess, const char *szCopy, PVOID pBase)
{
    DWORD64 BaseOfDll = (DWORD64)(UINT_PTR)pBase;
    DWORD64 dwRet = SymLoadModuleEx(hProcess, NULL, szCopy, NULL, BaseOfDll, 0, NULL, 0);
    bool ok = dwRet == BaseOfDll;
    test_line(ok, "SymLoadModuleEx(\"%s\")", szCopy);
    if (!ok) {
        test_diagnostic_last_error();
    }
    return ok;
}



static const DWORD foo_line = __LINE__; static int foo(int a, int b) {
    return a * b;
}

// Functions that GCC gives no linkage name, so only the DIEs around them tell
// their namespace and class
namespace test_mgwhelp_ns {
namespace {
struct Internal {
    static int method(int x);
};
static const DWORD internal_line = __LINE__; int Internal::method(int x) {
    return x + 1;
}
} // namespace
} // namespace test_mgwhelp_ns


/*
 * GNU ld sorts .text$* sections by name, after all .text sections, so the
 * code of interleaved_b(), from test_mgwhelp_b.cpp, lands in between
 * interleaved_a1() and interleaved_a3().  This compilation unit's address
 * range therefore covers interleaved_b(), and its line table has a sequence
 * for each of its sections, which lookups must not confuse.
 *
 * Furthermore, the sequences are in the order the sections are first used
 * here, so interleaved_a3() is defined first, so that its sequence comes
 * before interleaved_a1()'s, and the gap between the end of the .text
 * sequence and the start of interleaved_a3()'s spans interleaved_a1().
 *
 * https://github.com/jrfonseca/drmingw/pull/95
 * https://github.com/jrfonseca/drmingw/pull/97
 */

static const DWORD interleaved_a3_line = __LINE__; __attribute__((section(".text$a3"), noinline)) static int interleaved_a3(int x) {
    return x * 7;
}

static const DWORD interleaved_a1_line = __LINE__; __attribute__((section(".text$a1"), noinline)) static int interleaved_a1(int x) {
    return x * 3;
}


/*
 * Assembly whose symbols aren't all declared as functions, as in libgcc's
 * cygwin.S, where __chkstk_ms follows a function: each must be named after
 * itself, not after the function before it, and the function must win over a
 * label at its address.
 */
#ifdef __i386__
#define ASM_SYM(name) "_" #name
#else
#define ASM_SYM(name) #name
#endif

extern "C" void asm_function(void);
extern "C" void asm_label(void);

__asm__(
    ".section .text$asm_symbols,\"xr\"\n"
    ".globl " ASM_SYM(asm_function_alias) "\n"
    ".globl " ASM_SYM(asm_function) "\n"
    ".def " ASM_SYM(asm_function) "; .scl 2; .type 32; .endef\n"
    ASM_SYM(asm_function_alias) ":\n"
    ASM_SYM(asm_function) ":\n"
    "    nop\n"
    "    ret\n"
    ".globl " ASM_SYM(asm_label) "\n"
    ASM_SYM(asm_label) ":\n"
    "    nop\n"
    "    ret\n"
    ".text\n");


// Look up foo() in a copy of this executable, loaded at a base where the
// process' memory doesn't hold it.  A base of zero has DbgHelp choose one.
static void
checkUnmapped(HANDLE hProcess,
              const char *szSelf,
              const char *szCopy,
              DWORD64 BaseOfDll,
              const char *szFunction)
{
    DWORD64 dwBase = 0;
    if (strcmp(szFunction, "SymLoadModuleEx") == 0) {
        dwBase = SymLoadModuleEx(hProcess, NULL, szCopy, NULL, BaseOfDll, 0, NULL, 0);
    } else if (strcmp(szFunction, "SymLoadModule64") == 0) {
        dwBase = SymLoadModule64(hProcess, NULL, szCopy, NULL, BaseOfDll, 0);
    } else {
        PFN_SYMLOADMODULE pfn = getMgwHelpProc<PFN_SYMLOADMODULE>(szFunction);
        if (pfn) {
            dwBase = pfn(hProcess, NULL, szCopy, NULL, (DWORD_PTR)BaseOfDll, 0);
        }
    }
    bool ok = BaseOfDll ? dwBase == BaseOfDll : dwBase != 0;
    test_line(ok, "%s(\"%s\", 0x%I64x) = 0x%I64x", szFunction, szCopy, BaseOfDll, dwBase);
    if (!ok) {
        test_diagnostic_last_error();
        return;
    }

    DWORD64 dwAddr = dwBase + (DWORD64)(UINT_PTR)&foo - getModuleBase((PVOID)&foo);

    // On the heap, as GCC otherwise assumes that Name has a single character
    // when optimizing
    const ULONG nMaxNameLen = 256;
    std::vector<char> buffer(sizeof(SYMBOL_INFO) + nMaxNameLen);
    PSYMBOL_INFO pSymbol = (PSYMBOL_INFO)buffer.data();
    pSymbol->SizeOfStruct = sizeof *pSymbol;
    pSymbol->MaxNameLen = nMaxNameLen;
    DWORD64 Displacement = -1;
    ok = SymFromAddr(hProcess, dwAddr, &Displacement, pSymbol);
    test_line(ok, "SymFromAddr(unmapped foo)");
    if (ok) {
        // The stripped builds' COFF symbols have the parameters
        test_line(strncmp(pSymbol->Name, "foo", 3) == 0 && Displacement == 0 &&
                      pSymbol->ModBase == dwBase && pSymbol->Address == dwAddr,
                  "SymFromAddr(unmapped foo) = \"%s\"+0x%I64x at 0x%I64x of 0x%I64x",
                  pSymbol->Name, Displacement, pSymbol->Address, pSymbol->ModBase);
        checkOldSym(hProcess, dwAddr, pSymbol, Displacement);
    }

    if (!g_bStripped) {
        DWORD dwDisplacement = -1;
        IMAGEHLP_LINE64 Line;
        ZeroMemory(&Line, sizeof Line);
        Line.SizeOfStruct = sizeof Line;
        ok = SymGetLineFromAddr64(hProcess, dwAddr, &dwDisplacement, &Line);
        test_line(ok && Line.LineNumber == foo_line && comparePath(Line.FileName, __FILE__) &&
                      Line.Address == dwAddr,
                  "SymGetLineFromAddr64(unmapped foo)");
        if (ok) {
            checkOldLine(hProcess, dwAddr, &Line, dwDisplacement);
        }
    }

    if (strcmp(szFunction, "SymLoadModule") == 0) {
        PFN_SYMUNLOADMODULE pfn = getMgwHelpProc<PFN_SYMUNLOADMODULE>("SymUnloadModule");
        ok = pfn && pfn(hProcess, (DWORD_PTR)dwBase);
        test_line(ok, "SymUnloadModule(0x%I64x)", dwBase);
    } else {
        ok = SymUnloadModule64(hProcess, dwBase);
        test_line(ok, "SymUnloadModule64(0x%I64x)", dwBase);
    }
    test_line(canOverwrite(szSelf, szCopy), "module file released once unloaded");
}


// A base in the middle of a large free region, away from where the system puts
// new allocations
static DWORD64
findFreeBase(void)
{
    const SIZE_T size = 256 << 20;
    PVOID p = VirtualAlloc(NULL, size, MEM_RESERVE, PAGE_NOACCESS);
    if (!p) {
        return 0;
    }
    VirtualFree(p, 0, MEM_RELEASE);
    return (DWORD64)(UINT_PTR)p + size / 2;
}


#define LINE_BARRIER rand();


int
main(int argc, char **argv)
{
    HANDLE hProcess = GetCurrentProcess();
    bool ok;

    if (strstr(argv[0], "test_mgwhelp_stripped")) {
        g_bStripped = TRUE;
    }

    HMODULE hMgwHelpDll = GetModuleHandleA("mgwhelp.dll");
    if (!hMgwHelpDll) {
        test_line(false, "GetModuleHandleA(\"mgwhelp.dll\")");
    } else {
        test_line(GetProcAddress(hMgwHelpDll, "SymInitialize") != NULL, "GetProcAddress(\"SymInitialize\")");
        test_line(GetProcAddress(hMgwHelpDll, "SymInitialize@12") == NULL, "!GetProcAddress(\"SymInitialize\")");
        test_line(GetProcAddress(hMgwHelpDll, "EnumDirTree") != NULL, "GetProcAddress(\"EnumDirTree\")");
        test_line(GetProcAddress(hMgwHelpDll, "EnumDirTree@24") == NULL, "!GetProcAddress(\"EnumDirTree\")");
        test_line(GetProcAddress(hMgwHelpDll, "SymGetOptions") != NULL, "GetProcAddress(\"SymGetOptions\")");
        test_line(GetProcAddress(hMgwHelpDll, "SymGetOptions@0") == NULL, "!GetProcAddress(\"SymGetOptions\")");
    }

    // Don't invade the process, but load the modules we look up in ourselves,
    // so that every lookup below uses the modules that MgwSymLoadModuleEx
    // registered.
    char szSelf[MAX_PATH];
    GetModuleFileNameA(NULL, szSelf, _countof(szSelf));
    char szCopy[MAX_PATH];
    char szTempPath[MAX_PATH];
    GetTempPathA(_countof(szTempPath), szTempPath);
    _snprintf(szCopy, _countof(szCopy), "%stest_mgwhelp_%lu.exe", szTempPath,
              GetCurrentProcessId());
    szCopy[_countof(szCopy) - 1] = '\0';
    ok = CopyFileA(szSelf, szCopy, FALSE) != FALSE;
    test_line(ok, "CopyFileA(\"%s\")", szCopy);
    if (!ok) {
        test_diagnostic_last_error();
    }

    ok = SymInitialize(hProcess, "", FALSE);
    test_line(ok, "SymInitialize()");
    if (!ok) {
        test_diagnostic_last_error();
    } {
        loadModule(hProcess, GetModuleHandleA(NULL));
        loadModule(hProcess, GetModuleHandleA("kernel32"));

        checkSymLine(hProcess, (PVOID)&foo, "foo", __FILE__, foo_line, 0);

        checkSymLine(hProcess, (PVOID)&test_mgwhelp_ns::Internal::method,
                     "test_mgwhelp_ns::(anonymous namespace)::Internal::method", __FILE__,
                     test_mgwhelp_ns::internal_line, 0);

        checkSymLine(hProcess, (PVOID)&interleaved_a1, "interleaved_a1", __FILE__, interleaved_a1_line, 0);
        checkSymLine(hProcess, (PVOID)&interleaved_b, "interleaved_b", "test_mgwhelp_b.cpp", interleaved_b_line, 0);
        checkSymLine(hProcess, (PVOID)&interleaved_a3, "interleaved_a3", __FILE__, interleaved_a3_line, 0);

        checkCaller(hProcess, (PVOID)&main, "main", __FILE__, __LINE__); LINE_BARRIER

        // Only COFF symbols name these, which the split builds strip
        PIMAGE_DOS_HEADER pDosHeader = (PIMAGE_DOS_HEADER)GetModuleHandleA(NULL);
        PIMAGE_NT_HEADERS pNtHeaders = (PIMAGE_NT_HEADERS)((PBYTE)pDosHeader + pDosHeader->e_lfanew);
        if (pNtHeaders->FileHeader.NumberOfSymbols) {
            checkSym(hProcess, (PVOID)&asm_function, "asm_function", 0);
            checkSym(hProcess, (PBYTE)&asm_label + 1, "asm_label", 1);
        }

        // Test DbgHelp fallback
        // XXX: Doesn't work reliably on Wine
        if (!insideWine()) {
            checkExport(hProcess, "kernel32", "Sleep");
        }

        // Test the fallback to the nearest preceding DLL export, with a DLL
        // without symbols, which DbgHelp doesn't know about, as the process
        // wasn't invaded, so that neither can name addresses within it.
        HMODULE hExportDll = LoadLibraryA("test_mgwhelp_export.dll");
        test_line(hExportDll != NULL, "LoadLibraryA(\"test_mgwhelp_export.dll\")");
        if (!hExportDll) {
            test_diagnostic_last_error();
        } else {
            PBYTE pExport = (PBYTE)GetProcAddress(hExportDll, "test_mgwhelp_export_b");
            test_line(pExport != NULL, "GetProcAddress(\"test_mgwhelp_export_b\")");
            if (pExport) {
                checkSym(hProcess, pExport + 1, "test_mgwhelp_export_b", 1, SYMFLAG_EXPORT);
            }

            // A C++ export, whose name gets demangled
            pExport = (PBYTE)GetProcAddress(hExportDll, MANGLED_EXPORT_C);
            test_line(pExport != NULL, "GetProcAddress(\"" MANGLED_EXPORT_C "\")");
            if (pExport) {
                checkSym(hProcess, pExport + 1, "test_mgwhelp_ns::export_c", 1,
                         SYMFLAG_EXPORT);
            }
            FreeLibrary(hExportDll);
        }

        checkUnDecorate(MANGLED_EXPORT_C, UNDNAME_COMPLETE, "test_mgwhelp_ns::export_c(int)");
        checkUnDecorate(MANGLED_EXPORT_C, UNDNAME_NAME_ONLY, "test_mgwhelp_ns::export_c");
        checkUnDecorate(MANGLED_EXPORT_C, UNDNAME_NO_ARGUMENTS, "test_mgwhelp_ns::export_c");

        // With x86's leading underscore, as public symbols have in some PDBs
        checkUnDecorate("_" MANGLED_EXPORT_C, UNDNAME_COMPLETE, "test_mgwhelp_ns::export_c(int)");
        checkUnDecorate("_" MANGLED_EXPORT_C, UNDNAME_NAME_ONLY, "test_mgwhelp_ns::export_c");

        // An MSVC name, which is left to DbgHelp
        checkUnDecorate("?f@@YAXXZ", UNDNAME_COMPLETE, "void __cdecl f(void)");
        checkUnDecorate("?f@@YAXXZ", UNDNAME_NAME_ONLY, "f");

        // C++20 module-attached name and templated lambda
        checkUnDecorate("_ZW3mod1fv", UNDNAME_COMPLETE, "f@mod()");
        checkUnDecorate("_ZZ4mainENKUlTyT_E_clIiEEDaS_", UNDNAME_COMPLETE,
                        "auto main::{lambda<typename $T0>($T0)#1}::operator()<int>(int) const");

        // A lambda in a static data member, as a template argument, which
        // LLVM's demangler doesn't handle, as in Krita's use of lager
        checkUnDecorate("_Z6getsetIN7to_baseIiE3getMUlRKT_E_EEDaS5_", UNDNAME_COMPLETE,
                        "auto getset<to_base<int>::get::{lambda(auto:1 const&)#1}>"
                        "(to_base<int>::get::{lambda(auto:1 const&)#1} const&)");

        // Clang's manglings libiberty doesn't handle, but LLVM's demangler
        // does.  The declaration of the template parameter an argument binds
        // to, from template <class T, enable_if_t<..., int> = 0> void f(T), as
        // in libc++'s std::sort
        checkUnDecorate("_Z1fIiTnNSt9enable_ifIXsr3stdE13is_integral_vIT_EEiE4typeELi0EEvS1_",
                        UNDNAME_COMPLETE, "void f<int, 0>(int)");
        checkUnDecorate("_Z1fIiTnNSt9enable_ifIXsr3stdE13is_integral_vIT_EEiE4typeELi0EEvS1_",
                        UNDNAME_NAME_ONLY, "f<int, 0>");
        // A parameter constrained by a concept
        checkUnDecorate("_ZNSt3__131__from_chars_floating_point_infITkNS_14floating_pointEdEENS_19__from_chars_resultIT_EEPKcS5_S5_b",
                        UNDNAME_COMPLETE,
                        "std::__1::__from_chars_result<double> "
                        "std::__1::__from_chars_floating_point_inf<double>"
                        "(char const*, char const*, char const*, bool)");
        // A constructor template with an ABI tag
        checkUnDecorate("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEC2B8ne210106ILi0EEEPKc",
                        UNDNAME_COMPLETE,
                        "std::__1::basic_string<char, std::__1::char_traits<char>, "
                        "std::__1::allocator<char>>::basic_string[abi:ne210106]<0>(char const*)");

        // Modules release their file once unloaded
        PVOID pBase = VirtualAlloc(NULL, pNtHeaders->OptionalHeader.SizeOfImage, MEM_RESERVE,
                                   PAGE_NOACCESS);
        bool bLoaded = loadCopy(hProcess, szCopy, pBase);
        if (bLoaded) {
            ok = SymUnloadModule64(hProcess, (DWORD64)(UINT_PTR)pBase);
            test_line(ok, "SymUnloadModule64()");
            test_line(canOverwrite(szSelf, szCopy), "module file released by SymUnloadModule64");

            // And all their handles, which DbgHelp may have opened for good
            // on the first load.  At another base, so that a module which
            // wasn't unloaded isn't merely reused.
            PVOID pBase2 = VirtualAlloc(NULL, pNtHeaders->OptionalHeader.SizeOfImage,
                                        MEM_RESERVE, PAGE_NOACCESS);
            DWORD dwBefore = 0;
            GetProcessHandleCount(hProcess, &dwBefore);
            if (loadCopy(hProcess, szCopy, pBase2)) {
                SymUnloadModule64(hProcess, (DWORD64)(UINT_PTR)pBase2);
                DWORD dwAfter = 0;
                GetProcessHandleCount(hProcess, &dwAfter);
                if (dwBefore == 0 && insideWine()) {
                    test_diagnostic("skipping handle count check, as Wine doesn't count handles");
                } else {
                    test_line(dwAfter == dwBefore,
                              "no handles leaked by SymUnloadModule64 (%lu before, %lu after)",
                              dwBefore, dwAfter);
                }
            }
            VirtualFree(pBase2, 0, MEM_RELEASE);
        }

        DWORD64 dwFreeBase = findFreeBase();
        test_line(dwFreeBase != 0, "findFreeBase()");
        // The split builds' debug files aren't next to the copy
        if (pNtHeaders->FileHeader.NumberOfSymbols) {
            checkUnmapped(hProcess, szSelf, szCopy, dwFreeBase, "SymLoadModuleEx");
            checkUnmapped(hProcess, szSelf, szCopy, dwFreeBase, "SymLoadModule64");
            checkUnmapped(hProcess, szSelf, szCopy, dwFreeBase, "SymLoadModule");
        }

        // Or once cleaned up
        bLoaded = loadCopy(hProcess, szCopy, pBase);

        ok = SymCleanup(hProcess);
        test_line(ok, "SymCleanup()");
        if (!ok) {
            test_diagnostic_last_error();
        }

        if (bLoaded) {
            test_line(canOverwrite(szSelf, szCopy), "module file released by SymCleanup");
        }
        VirtualFree(pBase, 0, MEM_RELEASE);

        // DbgHelp chooses the image's preferred base, which mustn't be taken
        // by this executable's own module
        if (pNtHeaders->FileHeader.NumberOfSymbols) {
            ok = SymInitialize(hProcess, "", FALSE);
            test_line(ok, "SymInitialize()");
            checkUnmapped(hProcess, szSelf, szCopy, 0, "SymLoadModuleEx");
            checkUnmapped(hProcess, szSelf, szCopy, 0, "SymLoadModule64");
            SymCleanup(hProcess);
        }
    }

    DeleteFileA(szCopy);

    test_exit();
}
