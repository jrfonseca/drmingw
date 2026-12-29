/*
 * Copyright 2026 Jose Fonseca
 * All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sub license, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. NO EVENT SHALL
 * THE COPYRIGHT HOLDERS, AUTHORS AND/OR ITS SUPPLIERS BE LIABLE FOR ANY CLAIM,
 * DAMAGES OR OTHER LIABILITY, WHETHER AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OF OR CONNECTION WITH THE SOFTWARE OR THE
 * USE OR OTHER DEALINGS THE SOFTWARE.
 *
 * The above copyright notice and this permission notice (including the
 * next paragraph) shall be included in all copies or substantial portions
 * of the Software.
 */

/*
 * Stack walks of this process, through frames that mgwhelp unwinds with
 * DWARF call frame information (test_mgwhelp_unwind_asm.S, with each kind of
 * rule, and test_mgwhelp_unwind_nofp.c), frames that DbgHelp unwinds
 * (test_mgwhelp_unwind_dll.c, the C runtime's), and both.
 */

#include "tap.h"

#include <stdlib.h>
#include <string.h>

#include <initializer_list>
#include <algorithm>
#include <string>
#include <vector>

#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>


#define MAGIC_BX 0x11111111
#define MAGIC_SI 0x22222222
#define MAGIC_BP 0x55555555
#define MAGIC_R12 0x12121212


typedef void (*unwind_fn)(void);

extern "C" {

void unwind_callback(void);

void unwind_driver_eh(unwind_fn fn);
void unwind_driver_df(unwind_fn fn);

#define UNWIND_CASES(X) \
    X(cfi_offset) \
    X(cfi_val_offset) \
    X(cfi_register) \
    X(cfi_same_value) \
    X(cfi_undefined) \
    X(cfi_expression) \
    X(cfi_val_expression) \
    X(cfi_cfa_expression) \
    X(cfi_deref) \
    X(cfi_unsupported) \
    X(cfi_no_grow) \
    X(cfi_end) \
    X(cfi_underflow) \
    X(cfi_binary_underflow) \
    X(cfi_overflow) \
    X(cfi_volatile_cfa) \
    X(cfi_ra_unknown) \
    X(cfi_ra_same) \
    X(cfi_ra_bogus) \
    X(nocfi) \
    X(cfi_mixed)

#define DECLARE_CASE(name) void name##_eh(void); void name##_df(void);
UNWIND_CASES(DECLARE_CASE)
#ifndef _WIN64
DECLARE_CASE(cfi_esi_cfa)
DECLARE_CASE(cfi_ebp_cfa)
#endif

void nofp_outer(int n);

void scan_nofp(void);
void scan_stale_caller(void);
void fpo_outer(void);
void thunk_caller(void);
void fp_hotpatch(void);
void realigned(void);
void realigned_nofp(void);
void recursive_caller(void);
void scan_limit(void);
void import_thunk(void);
void import_thunk_return(void);
void stale_register(void);
#ifdef _WIN64
void leaf(void);
void stale_direct(void);
void pdata_stale(void);
void pdata_zero_bp(void);
#endif

__declspec(dllimport) void unwind_dll_call(unwind_fn callback, int depth);

}


struct Frame {
    DWORD64 pc;
    std::string name;
    CONTEXT context;
};

static HANDLE g_hProcess;

// Whether DbgHelp is Wine's, which reads DWARF call frame information too,
// so fails where mgwhelp does
static bool g_bWineDbgHelp;
static std::vector<Frame> g_frames;

#ifdef _WIN64
static const DWORD g_MachineType = IMAGE_FILE_MACHINE_AMD64;
#else
static const DWORD g_MachineType = IMAGE_FILE_MACHINE_I386;
#endif


static std::string
symbolName(DWORD64 Address)
{
    struct {
        SYMBOL_INFO Symbol;
        CHAR Name[256];
    } s;
    memset(&s, 0, sizeof s);
    s.Symbol.SizeOfStruct = sizeof s.Symbol;
    s.Symbol.MaxNameLen = sizeof s.Symbol.Name + sizeof s.Name;
    DWORD64 Displacement = 0;
    if (!SymFromAddr(g_hProcess, Address, &Displacement, &s.Symbol)) {
        return "?";
    }
    return s.Symbol.Name;
}


static void
initFrame(STACKFRAME64 *pStackFrame, const CONTEXT *pContext)
{
    ZeroMemory(pStackFrame, sizeof *pStackFrame);
#ifdef _WIN64
    pStackFrame->AddrPC.Offset = pContext->Rip;
    pStackFrame->AddrStack.Offset = pContext->Rsp;
    pStackFrame->AddrFrame.Offset = pContext->Rbp;
#else
    pStackFrame->AddrPC.Offset = pContext->Eip;
    pStackFrame->AddrStack.Offset = pContext->Esp;
    pStackFrame->AddrFrame.Offset = pContext->Ebp;
#endif
    pStackFrame->AddrPC.Mode = AddrModeFlat;
    pStackFrame->AddrStack.Mode = AddrModeFlat;
    pStackFrame->AddrFrame.Mode = AddrModeFlat;
}


static BOOL
stackWalk(STACKFRAME64 *pStackFrame, CONTEXT *pContext)
{
    return StackWalk64(g_MachineType, g_hProcess, GetCurrentThread(), pStackFrame, pContext,
                       NULL, SymFunctionTableAccess64, SymGetModuleBase64, NULL);
}


static void
walk(const CONTEXT *pContext)
{
    g_frames.clear();
    CONTEXT Context = *pContext;
    STACKFRAME64 StackFrame;
    initFrame(&StackFrame, &Context);
    while (g_frames.size() < 64 && stackWalk(&StackFrame, &Context)) {
        Frame frame;
        frame.pc = StackFrame.AddrPC.Offset;
        // The call, rather than where it returns to
        frame.name = symbolName(g_frames.empty() ? frame.pc : frame.pc - 1);
        frame.context = Context;
        if (g_frames.empty() &&
            (frame.name == "captureContext" || frame.name == "unwind_callback")) {
            continue;
        }
        g_frames.push_back(frame);
    }
}


// RtlCaptureContext captures its caller's frame on x86_64, but its caller's
// caller's on x86, so that, either way, the frames of the cases' functions
// come from unwinding, with all the registers known only in their callees'
extern "C" __attribute__((noinline)) void
captureContext(CONTEXT *pContext)
{
    RtlCaptureContext(pContext);
}


extern "C" __attribute__((noinline)) void
unwind_callback(void)
{
    CONTEXT Context;
    captureContext(&Context);
    walk(&Context);
}


static void
dumpFrames(void)
{
    for (size_t i = 0; i < g_frames.size(); ++i) {
        test_diagnostic("frame %u: %s", (unsigned)i, g_frames[i].name.c_str());
    }
}


// The frames from the top must have these names, or, after a "...", any
// frames up to the next name
static bool
checkFrames(const char *szTest, std::initializer_list<const char *> names, bool bLast = false)
{
    size_t index = 0;
    bool skip = false;
    bool ok = true;
    for (const char *name : names) {
        if (strcmp(name, "...") == 0) {
            skip = true;
            continue;
        }
        while (skip && index < g_frames.size() && g_frames[index].name != name) {
            ++index;
        }
        skip = false;
        if (index >= g_frames.size() || g_frames[index].name != name) {
            ok = false;
            break;
        }
        ++index;
    }
    if (ok && bLast) {
        ok = index == g_frames.size();
    }
    test_line(ok, "%s: frames", szTest);
    if (!ok) {
        dumpFrames();
    }
    return ok;
}


enum {
    CHECK_BX = 1 << 0,
    CHECK_SI = 1 << 1,
    CHECK_BP = 1 << 2,
    CHECK_DI_SP = 1 << 3,  // the callee's CFA
    CHECK_R12 = 1 << 4,
};

#ifdef _WIN64
#define CHECK_CALLEE_SAVED (CHECK_BX | CHECK_SI | CHECK_BP | CHECK_R12)
#else
#define CHECK_CALLEE_SAVED (CHECK_BX | CHECK_SI | CHECK_BP)
#endif


// The registers of the frame of unwind_driver*, as it called the case
static void
checkRegisters(const char *szTest, size_t index, unsigned checks)
{
    if (index >= g_frames.size()) {
        test_line(false, "%s: registers", szTest);
        return;
    }
    const CONTEXT &c = g_frames[index].context;
#ifdef _WIN64
    DWORD64 Bx = c.Rbx, Si = c.Rsi, Bp = c.Rbp, Di = c.Rdi, Sp = c.Rsp, R12 = c.R12;
#else
    DWORD64 Bx = c.Ebx, Si = c.Esi, Bp = c.Ebp, Di = c.Edi, Sp = c.Esp, R12 = MAGIC_R12;
#endif
    bool ok = true;
    if ((checks & CHECK_BX) && Bx != MAGIC_BX) {
        test_diagnostic("bx = 0x%llx", (unsigned long long)Bx);
        ok = false;
    }
    if ((checks & CHECK_SI) && Si != MAGIC_SI) {
        test_diagnostic("si = 0x%llx", (unsigned long long)Si);
        ok = false;
    }
    if ((checks & CHECK_BP) && Bp != MAGIC_BP) {
        test_diagnostic("bp = 0x%llx", (unsigned long long)Bp);
        ok = false;
    }
    if ((checks & CHECK_DI_SP) && Di != Sp) {
        test_diagnostic("di = 0x%llx, sp = 0x%llx", (unsigned long long)Di, (unsigned long long)Sp);
        ok = false;
    }
    if ((checks & CHECK_R12) && R12 != MAGIC_R12) {
        test_diagnostic("r12 = 0x%llx", (unsigned long long)R12);
        ok = false;
    }
    test_line(ok, "%s: registers", szTest);
}


extern "C" __attribute__((noinline)) void
run_asm(void (*driver)(unwind_fn), unwind_fn fn)
{
    driver(fn);
}


struct AsmCase {
    const char *name;
    unwind_fn eh;
    unwind_fn df;
    // The functions from the top, up to unwind_driver*
    std::vector<const char *> frames;
    unsigned checks;
    // Wine's DbgHelp can't unwind its last frame either
    bool fails_with_wine = false;
};


static void
testAsm(const AsmCase &c, bool bDebugFrame)
{
    std::string suffix = bDebugFrame ? "_df" : "_eh";
    std::string test = c.name + suffix;
    std::string driver = "unwind_driver" + suffix;
    run_asm(bDebugFrame ? unwind_driver_df : unwind_driver_eh, bDebugFrame ? c.df : c.eh);

    std::vector<std::string> names;
    for (const char *frame : c.frames) {
        names.push_back(frame + suffix);
    }
    size_t driverIndex = names.size();
    if (c.fails_with_wine && g_bWineDbgHelp) {
        test_diagnostic("%s: only mgwhelp's frames, with Wine's DbgHelp", test.c_str());
        driverIndex = names.size() + 1;
    } else {
        names.push_back(driver);
        names.push_back("run_asm");
    }

    bool ok = g_frames.size() >= names.size();
    for (size_t i = 0; ok && i < names.size(); ++i) {
        ok = g_frames[i].name == names[i];
    }
    test_line(ok, "%s: frames", test.c_str());
    if (!ok) {
        dumpFrames();
    }
    if (driverIndex < names.size()) {
        checkRegisters(test.c_str(), driverIndex, c.checks);
    }
}


static void
testEnd(bool bDebugFrame)
{
    std::string suffix = bDebugFrame ? "_df" : "_eh";
    run_asm(bDebugFrame ? unwind_driver_df : unwind_driver_eh,
            bDebugFrame ? cfi_end_df : cfi_end_eh);
    std::string end = "cfi_end" + suffix;
    checkFrames(("cfi_end" + suffix).c_str(), {end.c_str()}, true);
}


// Functions without unwind information, called from unwind_driver_eh
static void
testScan(const char *szTest, unwind_fn fn, std::initializer_list<const char *> names,
         unsigned checks = 0)
{
    run_asm(unwind_driver_eh, fn);
    std::vector<const char *> all(names);
    all.push_back("unwind_driver_eh");
    all.push_back("run_asm");
    bool ok = g_frames.size() >= all.size();
    for (size_t i = 0; ok && i < all.size(); ++i) {
        ok = g_frames[i].name == all[i];
    }
    test_line(ok, "%s: frames", szTest);
    if (!ok) {
        dumpFrames();
    }
    if (checks) {
        checkRegisters(szTest, names.size(), checks);
    }
}


// A frame bigger than a scan reads, which ends the walk rather than take a
// word past it
static void
run_scan_limit(void)
{
    run_asm(unwind_driver_eh, scan_limit);
    bool ok = g_frames.size() == 1 && g_frames[0].name == "scan_limit";
    test_line(ok, "scan_limit: frames");
    if (!ok) {
        dumpFrames();
    }
}


// A scan that finds no return address before the stack becomes unreadable,
// without a thread to tell where its stack ends
static void
run_scan_end(void)
{
    const SIZE_T size = 4096;
    void *pStack = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    CONTEXT Context;
    captureContext(&Context);
#ifdef _WIN64
    Context.Rip = (DWORD64)(UINT_PTR)scan_nofp;
    Context.Rsp = (DWORD64)(UINT_PTR)pStack;
#else
    Context.Eip = (DWORD)(UINT_PTR)scan_nofp;
    Context.Esp = (DWORD)(UINT_PTR)pStack;
#endif
    STACKFRAME64 StackFrame;
    initFrame(&StackFrame, &Context);
    unsigned frames = 0;
    while (frames < 8 && StackWalk64(g_MachineType, g_hProcess, NULL, &StackFrame, &Context, NULL,
                                     SymFunctionTableAccess64, SymGetModuleBase64, NULL)) {
        ++frames;
    }
    test_line(frames == 1, "scan_end: frames");
    if (frames != 1) {
        test_diagnostic("%u frames", frames);
    }
    VirtualFree(pStack, 0, MEM_RELEASE);
}


static LONG CALLBACK
nullCallHandler(PEXCEPTION_POINTERS pExceptionInfo)
{
    PCONTEXT pContext = pExceptionInfo->ContextRecord;
#ifdef _WIN64
    DWORD64 &Pc = pContext->Rip;
    DWORD64 &Sp = pContext->Rsp;
#else
    DWORD &Pc = pContext->Eip;
    DWORD &Sp = pContext->Esp;
#endif
    if (pExceptionInfo->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || Pc != 0) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    walk(pContext);

    // Return from the call
    Pc = *(UINT_PTR *)(UINT_PTR)Sp;
    Sp += sizeof(UINT_PTR);
    return EXCEPTION_CONTINUE_EXECUTION;
}


// Stopped at the start of a function, with the given words on the stack
static void
testStopped(const char *szTest, unwind_fn fn, std::initializer_list<UINT_PTR> words,
            unwind_fn expected)
{
    const SIZE_T size = 4096;
    void *pStack = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    std::copy(words.begin(), words.end(), (UINT_PTR *)pStack);
    CONTEXT Context;
    captureContext(&Context);
#ifdef _WIN64
    Context.Rip = (DWORD64)(UINT_PTR)fn;
    Context.Rsp = (DWORD64)(UINT_PTR)pStack;
#else
    Context.Eip = (DWORD)(UINT_PTR)fn;
    Context.Esp = (DWORD)(UINT_PTR)pStack;
#endif
    STACKFRAME64 StackFrame;
    initFrame(&StackFrame, &Context);
    DWORD64 pcs[2] = {};
    for (DWORD64 &pc : pcs) {
        if (!StackWalk64(g_MachineType, g_hProcess, NULL, &StackFrame, &Context, NULL,
                         SymFunctionTableAccess64, SymGetModuleBase64, NULL)) {
            break;
        }
        pc = StackFrame.AddrPC.Offset;
    }
    bool ok = pcs[1] == (UINT_PTR)expected;
    test_line(ok, "%s: frames", szTest);
    if (!ok) {
        test_diagnostic("frame 1: %s", symbolName(pcs[1]).c_str());
    }
    VirtualFree(pStack, 0, MEM_RELEASE);
}


static void (*volatile g_nullFunction)(void) = nullptr;

extern "C" __attribute__((noinline)) void
run_null_call(void)
{
    g_nullFunction();
    __asm__ __volatile__("" ::: "memory");
}


extern "C" __attribute__((noinline)) void
run_nofp(void)
{
    nofp_outer(rand());
}


extern "C" __attribute__((noinline)) void
run_dll(void)
{
    unwind_dll_call(unwind_callback, 2);
}


extern "C" int
unwind_compare(const void *a, const void *b)
{
    unwind_callback();
    return *(const int *)a - *(const int *)b;
}


extern "C" __attribute__((noinline)) void
run_qsort(void)
{
    int a[2] = {2, 1};
    qsort(a, 2, sizeof a[0], unwind_compare);
}


// A walk that the caller gives up on, and starts over with the same frame
extern "C" __attribute__((noinline)) void
run_lifetime(void)
{
    CONTEXT Context;
    RtlCaptureContext(&Context);

    STACKFRAME64 StackFrame;
    CONTEXT WalkContext = Context;
    initFrame(&StackFrame, &WalkContext);
    DWORD64 pc = StackFrame.AddrPC.Offset;
    test_line(stackWalk(&StackFrame, &WalkContext) && stackWalk(&StackFrame, &WalkContext),
              "abandoned walk");

    WalkContext = Context;
    initFrame(&StackFrame, &WalkContext);
    bool ok = stackWalk(&StackFrame, &WalkContext) && StackFrame.AddrPC.Offset == pc;
    test_line(ok, "walk with the frame of an abandoned one");

    // A stale or bogus walk is a first call
    WalkContext = Context;
    initFrame(&StackFrame, &WalkContext);
    StackFrame.Reserved[0] = 0x4b4c4157574d474dULL;
    StackFrame.Reserved[1] = 0x1234;
    ok = stackWalk(&StackFrame, &WalkContext) && StackFrame.AddrPC.Offset == pc;
    test_line(ok, "walk with a bogus walk's frame");
}


int
main(int argc, char **argv)
{
    g_hProcess = GetCurrentProcess();

    HMODULE hDbgHelp = GetModuleHandleA("dbghelp.dll");
    g_bWineDbgHelp = hDbgHelp && memcmp((const char *)hDbgHelp + 0x40, "Wine builtin DLL", 16) == 0;

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    bool ok = SymInitialize(g_hProcess, NULL, FALSE);
    test_line(ok, "SymInitialize()");
    if (!ok) {
        test_diagnostic_last_error();
        test_exit();
    }

    // As exchndl does, as Microsoft's DbgHelp, under Wine, doesn't find the
    // modules' unwind data otherwise
    HMODULE hModules[256];
    DWORD cbNeeded = 0;
    ok = EnumProcessModules(g_hProcess, hModules, sizeof hModules, &cbNeeded);
    test_line(ok, "EnumProcessModules()");
    for (DWORD i = 0; ok && i < cbNeeded / sizeof hModules[0] && i < _countof(hModules); ++i) {
        char szPath[MAX_PATH];
        MODULEINFO ModuleInfo;
        if (GetModuleFileNameA(hModules[i], szPath, sizeof szPath) &&
            GetModuleInformation(g_hProcess, hModules[i], &ModuleInfo, sizeof ModuleInfo)) {
            SymLoadModuleEx(g_hProcess, NULL, szPath, NULL,
                            (DWORD64)(UINT_PTR)ModuleInfo.lpBaseOfDll, ModuleInfo.SizeOfImage,
                            NULL, 0);
        }
    }

    // Run again by test_mgwhelp_unwind_false, which mgwhelp reads as it loads
    const char *szUnwind = getenv("MGWHELP_UNWIND");
    if (szUnwind && strcmp(szUnwind, "false") == 0) {
        CONTEXT Context;
        RtlCaptureContext(&Context);
        STACKFRAME64 StackFrame;
        initFrame(&StackFrame, &Context);
        test_line(stackWalk(&StackFrame, &Context) &&
                      StackFrame.Reserved[0] != 0x4b4c4157574d474dULL,
                  "StackWalk64(MGWHELP_UNWIND=false) left to DbgHelp");
        SymCleanup(g_hProcess);
        test_exit();
    }

    std::vector<AsmCase> cases = {
        {"cfi_offset", cfi_offset_eh, cfi_offset_df, {"cfi_offset"}, CHECK_CALLEE_SAVED},
        {"cfi_val_offset", cfi_val_offset_eh, cfi_val_offset_df, {"cfi_val_offset"},
         CHECK_CALLEE_SAVED | CHECK_DI_SP},
        {"cfi_register", cfi_register_eh, cfi_register_df, {"cfi_register"}, CHECK_CALLEE_SAVED},
        {"cfi_same_value", cfi_same_value_eh, cfi_same_value_df, {"cfi_same_value"},
         CHECK_CALLEE_SAVED},
        {"cfi_undefined", cfi_undefined_eh, cfi_undefined_df, {"cfi_undefined"},
         CHECK_CALLEE_SAVED & ~CHECK_SI},
        {"cfi_expression", cfi_expression_eh, cfi_expression_df, {"cfi_expression"},
         CHECK_CALLEE_SAVED},
        {"cfi_val_expression", cfi_val_expression_eh, cfi_val_expression_df,
         {"cfi_val_expression"}, CHECK_CALLEE_SAVED | CHECK_DI_SP},
        {"cfi_cfa_expression", cfi_cfa_expression_eh, cfi_cfa_expression_df,
         {"cfi_cfa_expression"}, CHECK_CALLEE_SAVED},
        {"cfi_deref", cfi_deref_eh, cfi_deref_df, {"cfi_deref"}, CHECK_CALLEE_SAVED},
#ifdef _WIN64
        // DbgHelp restores the registers that calls preserve, from .pdata
        {"cfi_unsupported", cfi_unsupported_eh, cfi_unsupported_df, {"cfi_unsupported"},
         CHECK_CALLEE_SAVED, true},
        {"cfi_no_grow", cfi_no_grow_eh, cfi_no_grow_df, {"cfi_no_grow"}, CHECK_CALLEE_SAVED,
         true},
        {"nocfi", nocfi_eh, nocfi_df, {"nocfi"}, CHECK_CALLEE_SAVED},
#define FALLBACK_CASE(name) {#name, name##_eh, name##_df, {#name}, CHECK_CALLEE_SAVED, true},
        {"cfi_mixed", cfi_mixed_eh, cfi_mixed_df, {"nocfi_inner", "cfi_mixed"},
         CHECK_CALLEE_SAVED},
#else
        // Without a PDB, mgwhelp unwinds these through ebp, which restores only
        // eip, esp and ebp
        {"cfi_unsupported", cfi_unsupported_eh, cfi_unsupported_df, {"cfi_unsupported"}, 0},
        {"cfi_no_grow", cfi_no_grow_eh, cfi_no_grow_df, {"cfi_no_grow"}, 0},
        {"nocfi", nocfi_eh, nocfi_df, {"nocfi"}, 0},
#define FALLBACK_CASE(name) {#name, name##_eh, name##_df, {#name}, 0},
        // ebx is known again, once cfi_mixed's rules restore it
        {"cfi_mixed", cfi_mixed_eh, cfi_mixed_df, {"nocfi_inner", "cfi_mixed"}, CHECK_BX},
        {"cfi_esi_cfa", cfi_esi_cfa_eh, cfi_esi_cfa_df, {"nocfi_esi", "cfi_esi_cfa"}, 0},
        {"cfi_ebp_cfa", cfi_ebp_cfa_eh, cfi_ebp_cfa_df, {"nocfi_ebp", "cfi_ebp_cfa"}, 0},
#endif
        FALLBACK_CASE(cfi_underflow)
        FALLBACK_CASE(cfi_binary_underflow)
        FALLBACK_CASE(cfi_overflow)
        FALLBACK_CASE(cfi_volatile_cfa)
        FALLBACK_CASE(cfi_ra_unknown)
        FALLBACK_CASE(cfi_ra_same)
        FALLBACK_CASE(cfi_ra_bogus)
    };
    for (const AsmCase &c : cases) {
        testAsm(c, false);
        testAsm(c, true);
    }
    testEnd(false);
    testEnd(true);

    run_nofp();
    checkFrames("nofp", {"nofp_inner", "nofp_middle", "nofp_outer", "run_nofp",
                         "main"});

    run_dll();
    checkFrames("dll", {"unwind_dll_recurse", "unwind_dll_recurse",
                        "unwind_dll_recurse", "unwind_dll_call", "run_dll", "main"});

    run_qsort();
    checkFrames("qsort", {"unwind_compare", "...", "run_qsort", "main"});

    run_lifetime();

    testScan("scan_nofp", scan_nofp, {"scan_nofp"});
    testScan("scan_stale", scan_stale_caller, {"scan_stale", "scan_stale_caller"});
    testScan("fpo", fpo_outer, {"fpo_inner", "fpo_outer"});
    testScan("thunk", thunk_caller, {"thunked", "thunk_caller"});
    testScan("fp_hotpatch", fp_hotpatch, {"fp_hotpatch"});
    testScan("realigned", realigned, {"realigned"});
    testScan("realigned_nofp", realigned_nofp, {"scan_nofp", "realigned_nofp"});
    testScan("recursive", recursive_caller,
             {"recursive", "recursive", "recursive", "recursive_caller"});
    run_scan_limit();
    run_scan_end();
    // The call before the return address is to the thunk, not to where it jumps
    testStopped("import_thunk", import_thunk,
                {(UINT_PTR)import_thunk_return, (UINT_PTR)stale_register}, import_thunk_return);
#ifdef _WIN64
    // Tail-called, so the call before the return address is to another function
    testStopped("leaf_tail_called", leaf, {(UINT_PTR)stale_direct, (UINT_PTR)stale_register},
                stale_direct);
    // Not a leaf, but assembly without .pdata that pushed a register
    testStopped("leaf_pushed", leaf, {3, (UINT_PTR)stale_register}, stale_register);
    // DbgHelp restores rbp from .pdata
    testScan("pdata_stale", pdata_stale, {"pdata_stale"}, CHECK_BP);
    testScan("pdata_zero_bp", pdata_zero_bp, {"pdata_stale", "pdata_zero_bp"}, CHECK_BP);
#endif

    {
        PVOID pHandler = AddVectoredExceptionHandler(1, nullCallHandler);
        g_frames.clear();
        run_null_call();
        RemoveVectoredExceptionHandler(pHandler);
        bool ok = g_frames.size() >= 3 && g_frames[0].pc == 0 &&
                  g_frames[1].name == "run_null_call" && g_frames[2].name == "main";
        test_line(ok, "null_call: frames");
        if (!ok) {
            dumpFrames();
        }
    }

#ifndef _WIN64
    // Left to DbgHelp: without a context, which only x86 allows
    {
        CONTEXT Context;
        RtlCaptureContext(&Context);
        STACKFRAME64 StackFrame;
        initFrame(&StackFrame, &Context);
        test_line(StackWalk64(g_MachineType, g_hProcess, GetCurrentThread(), &StackFrame, NULL,
                              NULL, SymFunctionTableAccess64, SymGetModuleBase64, NULL),
                  "StackWalk64(ContextRecord = NULL)");
    }
#endif

    // The ways that tools/probe picks, which only that of DbgHelp leaves to it
    {
        typedef void(WINAPI * PFN)(DWORD);
        PFN pfnSetUnwindMode =
            (PFN)GetProcAddress(GetModuleHandleW(L"mgwhelp"), "MgwSetUnwindMode");
        test_line(pfnSetUnwindMode != NULL, "GetProcAddress(\"MgwSetUnwindMode\")");
        for (DWORD mode : {1, 2, 3, 0}) {
            if (!pfnSetUnwindMode) {
                break;
            }
            pfnSetUnwindMode(mode);
            CONTEXT Context;
            RtlCaptureContext(&Context);
            STACKFRAME64 StackFrame;
            initFrame(&StackFrame, &Context);
            ok = stackWalk(&StackFrame, &Context) &&
                 (StackFrame.Reserved[0] == 0x4b4c4157574d474dULL) == (mode != 1);
            test_line(ok, "MgwSetUnwindMode(%lu)", mode);
        }
    }

    // Left to DbgHelp: a process that mgwhelp doesn't know
    {
        HANDLE hOther = NULL;
        DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &hOther, 0,
                        FALSE, DUPLICATE_SAME_ACCESS);
        CONTEXT Context;
        RtlCaptureContext(&Context);
        STACKFRAME64 StackFrame;
        initFrame(&StackFrame, &Context);
        StackWalk64(g_MachineType, hOther, GetCurrentThread(), &StackFrame, &Context, NULL,
                    SymFunctionTableAccess64, SymGetModuleBase64, NULL);
        test_line(StackFrame.Reserved[0] != 0x4b4c4157574d474dULL,
                  "StackWalk64(unknown process) left to DbgHelp");
        CloseHandle(hOther);
    }

    // Frees the abandoned walk
    ok = SymCleanup(g_hProcess);
    test_line(ok, "SymCleanup()");

    test_exit();
}
