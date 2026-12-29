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
 * Probes stack walks in other programs: runs one under a debugger, suspends its
 * threads at random moments, and walks each stack with mgwhelp's StackWalk64.
 *
 * For x86_64 programs, it compares each walk with RtlVirtualUnwind's, which
 * unwinds with .pdata alone, as exception handling does.  It reads memory
 * directly, so it's given copies of the stack and the modules.
 *
 * i686 has no .pdata, so for its programs it unwinds each frame of the walk
 * again, by each of mgwhelp's ways alone, and compares those.
 *
 * See tools/probe/README.md.
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <windows.h>
#include <winternl.h>
#include <dbghelp.h>

#include "mgwhelp.h"

#ifndef STATUS_WX86_BREAKPOINT
#define STATUS_WX86_BREAKPOINT ((DWORD)0x4000001F)
#endif


static const unsigned MAX_FRAMES = 512;

// Zeros around the copy of the stack, for reads just outside it
static const size_t STACK_SLACK = 65536;

// One for the first example of each group, up to these
static const size_t MAX_DUMPS = 40;


struct Module {
    std::string name;
    std::wstring path;
    WORD machine = 0;
    HANDLE hFile = nullptr;
    DWORD64 base = 0;
    DWORD size = 0;
    // Copied on first use
    BYTE *image = nullptr;
    const RUNTIME_FUNCTION *functions = nullptr;
    size_t function_count = 0;
};

struct Thread {
    HANDLE hThread = nullptr;
    DWORD64 last_pc = 0;
    DWORD64 last_sp = 0;
};

struct Frame {
    DWORD64 pc;
    DWORD64 sp;
};

struct Group {
    unsigned count = 0;
    std::string example;
};

static HANDLE g_hProcess;
static DWORD g_dwProcessId;
// Whether the program is i686
static BOOL g_bWow64;
static std::wstring g_dumpDir;
static std::map<DWORD64, Module> g_modules;
static std::map<DWORD, Thread> g_threads;

static unsigned g_walks;
static unsigned g_unchanged;
static unsigned g_other_stack;
static unsigned g_moved;
static unsigned long long g_frames;
static std::map<std::string, unsigned> g_classes;
static std::map<std::string, Group> g_groups;
static std::set<std::string> g_walked_modules;


static bool
readMemory(DWORD64 address, void *buffer, size_t size)
{
    SIZE_T read = 0;
    return ReadProcessMemory(g_hProcess, (LPCVOID)(DWORD_PTR)address, buffer, size, &read) && read == size;
}


static Module *
findModule(DWORD64 address)
{
    auto it = g_modules.upper_bound(address);
    if (it == g_modules.begin()) {
        return nullptr;
    }
    Module &module = (--it)->second;
    return address - module.base < module.size ? &module : nullptr;
}


static void
addModule(HANDLE hFile, LPVOID lpBase)
{
    Module module;
    module.hFile = hFile;
    module.base = (DWORD_PTR)lpBase;

    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS nt;
    if (readMemory(module.base, &dos, sizeof dos) &&
        readMemory(module.base + dos.e_lfanew, &nt, sizeof nt)) {
        module.machine = nt.FileHeader.Machine;
        module.size = nt.OptionalHeader.SizeOfImage;
    }

    wchar_t path[MAX_PATH] = L"";
    DWORD len = hFile ? GetFinalPathNameByHandleW(hFile, path, MAX_PATH, FILE_NAME_OPENED) : 0;
    if (len == 0 || len >= MAX_PATH) {
        path[0] = L'\0';
    }
    char name[MAX_PATH * 3];
    const wchar_t *sep = wcsrchr(path, L'\\');
    WideCharToMultiByte(CP_UTF8, 0, sep ? sep + 1 : path, -1, name, sizeof name, nullptr, nullptr);
    module.name = name;
    module.path = path;

    if (!SymLoadModuleExW(g_hProcess, hFile, path[0] ? path : nullptr, nullptr, module.base,
                          module.size, nullptr, 0) &&
        GetLastError() != ERROR_SUCCESS) {
        fprintf(stderr, "walkprobe: warning: failed to load the symbols of %s\n", name);
    }
    g_modules[module.base] = module;
}


static void
removeModule(LPVOID lpBase)
{
    auto it = g_modules.find((DWORD_PTR)lpBase);
    if (it == g_modules.end()) {
        return;
    }
    SymUnloadModule64(g_hProcess, it->first);
    if (it->second.image) {
        VirtualFree(it->second.image, 0, MEM_RELEASE);
    }
    if (it->second.hFile) {
        CloseHandle(it->second.hFile);
    }
    g_modules.erase(it);
}


static bool
copyImage(Module &module)
{
    if (module.image) {
        return true;
    }
    if (!module.size) {
        return false;
    }
    module.image =
        (BYTE *)VirtualAlloc(nullptr, module.size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!module.image) {
        return false;
    }
    for (DWORD offset = 0; offset < module.size;) {
        // Regions may be unreadable, such as sections' tails
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQueryEx(g_hProcess, (LPCVOID)(module.base + offset), &mbi, sizeof mbi)) {
            break;
        }
        DWORD64 end = (DWORD64)mbi.BaseAddress + mbi.RegionSize - module.base;
        DWORD size = (DWORD)std::min<DWORD64>(end, module.size) - offset;
        readMemory(module.base + offset, module.image + offset, size);
        offset += size;
    }

    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)module.image;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(module.image + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY &dir =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dir.VirtualAddress && dir.VirtualAddress < module.size &&
        dir.Size <= module.size - dir.VirtualAddress) {
        module.functions = (const RUNTIME_FUNCTION *)(module.image + dir.VirtualAddress);
        module.function_count = dir.Size / sizeof(RUNTIME_FUNCTION);
    }
    return true;
}


static const RUNTIME_FUNCTION *
findFunction(const Module &module, DWORD64 pc)
{
    DWORD rva = (DWORD)(pc - module.base);
    const RUNTIME_FUNCTION *end = module.functions + module.function_count;
    const RUNTIME_FUNCTION *it =
        std::upper_bound(module.functions, end, rva, [](DWORD rva, const RUNTIME_FUNCTION &f) {
            return rva < f.BeginAddress;
        });
    if (it == module.functions) {
        return nullptr;
    }
    --it;
    return rva < it->EndAddress ? it : nullptr;
}


static std::string
describe(const Frame &frame, bool first)
{
    char buffer[1024];
    Module *module = findModule(frame.pc);
    if (!module) {
        snprintf(buffer, sizeof buffer, "0x%llx", (unsigned long long)frame.pc);
        return buffer;
    }
    // Return addresses may be past the end of the function, as in dumpStack()
    DWORD nudge = first ? 0 : 1;
    struct {
        SYMBOL_INFO info;
        char name[512];
    } s;
    memset(&s, 0, sizeof s);
    s.info.SizeOfStruct = sizeof s.info;
    s.info.MaxNameLen = sizeof s.name;
    DWORD64 displacement = 0;
    if (SymFromAddr(g_hProcess, frame.pc - nudge, &displacement, &s.info)) {
        snprintf(buffer, sizeof buffer, "%s!%s+0x%llx", module->name.c_str(), s.info.Name,
                 (unsigned long long)(displacement + nudge));
    } else {
        snprintf(buffer, sizeof buffer, "%s!0x%llx", module->name.c_str(),
                 (unsigned long long)(frame.pc - module->base));
    }
    return buffer;
}


struct Registers {
    DWORD machine;
    DWORD64 pc;
    DWORD64 sp;
    DWORD64 fp;
};

static Registers
registers(const CONTEXT &context)
{
    return {IMAGE_FILE_MACHINE_AMD64, context.Rip, context.Rsp, context.Rbp};
}

static Registers
registers(const WOW64_CONTEXT &context)
{
    return {IMAGE_FILE_MACHINE_I386, context.Eip, context.Esp, context.Ebp};
}


template <class Context>
static void
initFrame(STACKFRAME64 *frame, const Context &context)
{
    Registers regs = registers(context);
    memset(frame, 0, sizeof *frame);
    frame->AddrPC.Offset = regs.pc;
    frame->AddrPC.Mode = AddrModeFlat;
    frame->AddrStack.Offset = regs.sp;
    frame->AddrStack.Mode = AddrModeFlat;
    frame->AddrFrame.Offset = regs.fp;
    frame->AddrFrame.Mode = AddrModeFlat;
}


template <class Context>
static bool
stackWalk(HANDLE hThread, STACKFRAME64 *frame, Context *context)
{
    return StackWalk64(registers(*context).machine, g_hProcess, hThread, frame, context, nullptr,
                       SymFunctionTableAccess64, SymGetModuleBase64, nullptr);
}


// The registers of each frame go to contexts, if given
template <class Context>
static std::vector<Frame>
walkOurs(HANDLE hThread, Context context, std::vector<Context> *contexts = nullptr)
{
    std::vector<Frame> frames;
    STACKFRAME64 frame;
    initFrame(&frame, context);
    while (frames.size() < MAX_FRAMES && stackWalk(hThread, &frame, &context)) {
        frames.push_back({frame.AddrPC.Offset, frame.AddrStack.Offset});
        if (contexts) {
            contexts->push_back(context);
        }
    }
    return frames;
}


// The part of a stack in use, copied elsewhere
class StackCopy
{
public:
    StackCopy(DWORD64 sp, DWORD64 stack_base)
        : start(sp), size((size_t)(stack_base - sp)), buffer(size + 2 * STACK_SLACK)
    {
        ok = readMemory(start, buffer.data() + STACK_SLACK, size);
        delta = (DWORD_PTR)(buffer.data() + STACK_SLACK) - start;
    }

    // Whether the thread ran on since, despite being suspended
    bool changed() const
    {
        std::vector<BYTE> now(size);
        return !readMemory(start, now.data(), size) ||
               memcmp(now.data(), buffer.data() + STACK_SLACK, size) != 0;
    }

    bool contains(DWORD64 address) const { return address - start < size; }
    bool containsLocal(DWORD64 address) const
    {
        return address - (DWORD_PTR)buffer.data() < buffer.size();
    }

    bool ok;
    // From an address in the stack to its copy's
    DWORD64 delta;

private:
    DWORD64 start;
    size_t size;
    std::vector<BYTE> buffer;
};


static DWORD64
stackBase(HANDLE hThread)
{
    typedef LONG(WINAPI * PFN)(HANDLE, int, PVOID, ULONG, PULONG);
    static const PFN pfn =
        (PFN)GetProcAddress(GetModuleHandleW(L"ntdll"), "NtQueryInformationThread");
    struct {
        LONG ExitStatus;
        PVOID TebBaseAddress;
        PVOID ClientId[2];
        ULONG_PTR AffinityMask;
        LONG Priority;
        LONG BasePriority;
    } info;
    if (!pfn || pfn(hThread, 0 /* ThreadBasicInformation */, &info, sizeof info, nullptr) < 0) {
        return 0;
    }
    DWORD_PTR teb = (DWORD_PTR)info.TebBaseAddress;
    if (g_bWow64) {
        // The 32-bit TEB follows the 64-bit one
        NT_TIB32 tib;
        return readMemory(teb + 0x2000, &tib, sizeof tib) ? tib.StackBase : 0;
    }
    NT_TIB tib;
    return readMemory(teb, &tib, sizeof tib) ? (DWORD_PTR)tib.StackBase : 0;
}


// MiniDumpWriteDump describes an i686 program as an x86_64 one when its caller
// is, so this writes what lldb needs to walk one thread
static bool
writeWow64Dump(HANDLE hFile, HANDLE hThread)
{
    WOW64_CONTEXT context;
    memset(&context, 0, sizeof context);
    context.ContextFlags = WOW64_CONTEXT_ALL;
    DWORD64 base = stackBase(hThread);
    if (!Wow64GetThreadContext(hThread, &context) || context.Esp >= base) {
        return false;
    }
    std::vector<BYTE> stack((size_t)(base - context.Esp));
    if (!readMemory(context.Esp, stack.data(), stack.size())) {
        return false;
    }

    std::vector<BYTE> file;
    auto append = [&file](const void *data, size_t size) {
        RVA rva = (RVA)file.size();
        file.insert(file.end(), (const BYTE *)data, (const BYTE *)data + size);
        return rva;
    };

    MINIDUMP_HEADER header = {};
    MINIDUMP_DIRECTORY directory[4] = {};
    header.Signature = 0x504d444d; // MINIDUMP_SIGNATURE, of which GCC warns
    header.Version = MINIDUMP_VERSION;
    header.NumberOfStreams = _countof(directory);
    header.StreamDirectoryRva = sizeof header;
    append(&header, sizeof header);
    append(directory, sizeof directory);
    size_t stream = 0;
    auto addStream = [&](ULONG32 type, const std::vector<BYTE> &data) {
        directory[stream].StreamType = type;
        directory[stream].Location.DataSize = (ULONG32)data.size();
        directory[stream++].Location.Rva = append(data.data(), data.size());
    };
    // A count, followed by the elements
    auto addList = [&](ULONG32 type, const void *elements, size_t size, ULONG32 count) {
        std::vector<BYTE> data((const BYTE *)&count, (const BYTE *)(&count + 1));
        data.insert(data.end(), (const BYTE *)elements, (const BYTE *)elements + size);
        addStream(type, data);
    };
    auto addString = [&](const std::wstring &string) {
        ULONG32 size = (ULONG32)(string.size() * sizeof(wchar_t));
        RVA rva = append(&size, sizeof size);
        append(string.c_str(), size + sizeof(wchar_t));
        return rva;
    };

    MINIDUMP_SYSTEM_INFO system = {};
    system.ProcessorArchitecture = PROCESSOR_ARCHITECTURE_INTEL;
    system.NumberOfProcessors = 1;
    system.MajorVersion = 10;
    system.PlatformId = VER_PLATFORM_WIN32_NT;
    system.CSDVersionRva = addString(L"");
    const BYTE *bytes = (const BYTE *)&system;
    addStream(SystemInfoStream, std::vector<BYTE>(bytes, bytes + sizeof system));

    MINIDUMP_THREAD thread = {};
    thread.ThreadId = GetThreadId(hThread);
    thread.Stack.StartOfMemoryRange = context.Esp;
    thread.Stack.Memory.DataSize = (ULONG32)stack.size();
    thread.Stack.Memory.Rva = append(stack.data(), stack.size());
    thread.ThreadContext.DataSize = sizeof context;
    thread.ThreadContext.Rva = append(&context, sizeof context);
    addList(ThreadListStream, &thread, sizeof thread, 1);
    addList(MemoryListStream, &thread.Stack, sizeof thread.Stack, 1);

    std::vector<MINIDUMP_MODULE> modules;
    for (const auto &it : g_modules) {
        if (it.second.machine == IMAGE_FILE_MACHINE_I386) {
            MINIDUMP_MODULE module = {};
            module.BaseOfImage = it.second.base;
            module.SizeOfImage = it.second.size;
            module.ModuleNameRva = addString(it.second.path);
            modules.push_back(module);
        }
    }
    addList(ModuleListStream, modules.data(), modules.size() * sizeof modules[0],
            (ULONG32)modules.size());

    memcpy(file.data() + sizeof header, directory, sizeof directory);
    DWORD written;
    return WriteFile(hFile, file.data(), (DWORD)file.size(), &written, nullptr);
}


// Named after the thread and the program counter in question, which
// walkdumps.py reads
static std::string
writeDump(HANDLE hThread, DWORD64 pc)
{
    wchar_t name[64];
    _snwprintf(name, _countof(name), L"\\%u-%lu-%llx.dmp", (unsigned)g_groups.size(),
               GetThreadId(hThread), (unsigned long long)pc);
    HANDLE hFile = CreateFileW((g_dumpDir + name).c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return "    failed to create a minidump\n";
    }
    BOOL ok = g_bWow64 ? writeWow64Dump(hFile, hThread)
                       : MiniDumpWriteDump(g_hProcess, g_dwProcessId, hFile, MiniDumpNormal,
                                           nullptr, nullptr, nullptr);
    CloseHandle(hFile);
    char text[96];
    snprintf(text, sizeof text, ok ? "    minidump: %ls\n" : "    failed to write %ls\n", name + 1);
    return text;
}


// The function is the one whose caller is in question
static void
addGroup(const std::string &cls, std::string function, const std::string &example,
         HANDLE hThread, DWORD64 pc)
{
    // Without the offset
    size_t plus = function.rfind('+');
    if (plus != std::string::npos) {
        function.resize(plus);
    }
    Group &group = g_groups[cls + "  " + function];
    if (group.count++ == 0) {
        group.example = example;
        if (!g_dumpDir.empty() && g_groups.size() <= MAX_DUMPS) {
            group.example += writeDump(hThread, pc);
        }
    }
}


static void
setUnwindMode(DWORD mode)
{
    typedef void(WINAPI * PFN)(DWORD);
    static const PFN pfn =
        (PFN)GetProcAddress(GetModuleHandleW(L"mgwhelp"), "MgwSetUnwindMode");
    pfn(mode);
}


enum RefEnd {
    REF_COMPLETE, // reached the thread's start
    REF_LOST,     // no .pdata to go on with
};

static std::vector<Frame>
walkReference(CONTEXT context, const StackCopy &stack, RefEnd *end)
{
    std::vector<Frame> frames;
    *end = REF_LOST;
    while (frames.size() < MAX_FRAMES) {
        if (context.Rip == 0) {
            *end = REF_COMPLETE;
            break;
        }
        frames.push_back({context.Rip, context.Rsp});

        Module *module = findModule(context.Rip);
        if (!module || !copyImage(*module) || !stack.contains(context.Rsp)) {
            break;
        }
        const RUNTIME_FUNCTION *function = findFunction(*module, context.Rip);
        if (!function) {
            if (frames.size() > 1) {
                break;
            }
            // A leaf function, unless it's assembly without .pdata
            context.Rip = *(const DWORD64 *)(context.Rsp + stack.delta);
            if (!findModule(context.Rip)) {
                break;
            }
            context.Rsp += 8;
            continue;
        }

        // The frame register points to the stack too, if set already.  If not,
        // RtlVirtualUnwind may still read through it, so give it an address
        // that can be read.
        const BYTE *info = module->image + function->UnwindData;
        unsigned frame_register = function->UnwindData & 1 ? 0 : info[3] & 0xf;
        DWORD64 *registers = &context.Rax;
        // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
        DWORD64 frame = registers[frame_register];
        if (frame_register) {
            registers[frame_register] = (stack.contains(frame) ? frame : context.Rsp) + stack.delta;
        }
        context.Rsp += stack.delta;

        DWORD64 image = (DWORD64)module->image;
        PVOID handler_data = nullptr;
        DWORD64 establisher = 0;
        KNONVOLATILE_CONTEXT_POINTERS pointers;
        memset(&pointers, 0, sizeof pointers);
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, image + (context.Rip - module->base),
                         const_cast<RUNTIME_FUNCTION *>(function), &context, &handler_data,
                         &establisher, &pointers);

        if (frame_register && !pointers.IntegerContext[frame_register]) {
            registers[frame_register] = frame;
        }
        // Unless an exception's machine frame restored it
        if (stack.containsLocal(context.Rsp)) {
            context.Rsp -= stack.delta;
        }
    }
    return frames;
}


static std::string
formatWalks(const std::vector<Frame> &ours, const std::vector<Frame> &ref, size_t common)
{
    std::string text;
    size_t first = common > 3 ? common - 3 : 0;
    for (int side = 0; side < 2; ++side) {
        const std::vector<Frame> &frames = side ? ref : ours;
        text += side ? "    RtlVirtualUnwind:\n" : "    mgwhelp:\n";
        for (size_t i = first; i < frames.size() && i < common + 4; ++i) {
            char buffer[128];
            snprintf(buffer, sizeof buffer, "    %c %3u  pc=%016llx sp=%016llx  ",
                     i < common ? ' ' : '*', (unsigned)i, (unsigned long long)frames[i].pc,
                     (unsigned long long)frames[i].sp);
            text += buffer + describe(frames[i], i == 0) + "\n";
        }
        char buffer[64];
        snprintf(buffer, sizeof buffer, "          (%u frames)\n", (unsigned)frames.size());
        text += buffer;
    }
    return text;
}


static void
compareWalks(HANDLE hThread, const std::vector<Frame> &ours, const std::vector<Frame> &ref,
             RefEnd end)
{
    size_t common = 0;
    while (common < ours.size() && common < ref.size() && ours[common].pc == ref[common].pc &&
           ours[common].sp == ref[common].sp) {
        ++common;
    }

    const char *cls;
    if (common == ours.size() && common == ref.size()) {
        cls = end == REF_COMPLETE ? "ok" : "both_lost";
    } else if (common == ours.size()) {
        cls = "short";
    } else if (common == ref.size()) {
        cls = end == REF_COMPLETE ? "long" : "ref_lost";
    } else {
        cls = "differs";
    }
    ++g_classes[cls];
    if (strcmp(cls, "ok") == 0) {
        return;
    }

    // By the function that was unwound differently
    std::string from = common ? describe(ours[common - 1], common == 1) : "(first frame)";
    addGroup(cls, from, formatWalks(ours, ref, common), hThread,
             common ? ours[common - 1].pc : ref[0].pc);
}


static void
compareThread(HANDLE hThread, const CONTEXT &context, const StackCopy &stack)
{
    RefEnd end;
    std::vector<Frame> ref = walkReference(context, stack, &end);
    std::vector<Frame> ours = walkOurs(hThread, context);
    if (stack.changed()) {
        ++g_moved;
        return;
    }
    ++g_walks;
    g_frames += ours.size();
    for (const Frame &frame : ref) {
        if (Module *module = findModule(frame.pc)) {
            g_walked_modules.insert(module->name);
        }
    }
    compareWalks(hThread, ours, ref, end);
}


// The caller of the frame with the given registers, found by one way alone
static bool
unwindFrame(HANDLE hThread, WOW64_CONTEXT context, DWORD mode, Frame *caller)
{
    // Always the same, so that mgwhelp frees the walk before
    static STACKFRAME64 frame;
    setUnwindMode(mode);
    initFrame(&frame, context);
    bool ok = stackWalk(hThread, &frame, &context) && stackWalk(hThread, &frame, &context) &&
              frame.AddrPC.Offset != 0;
    setUnwindMode(MGW_UNWIND_DEFAULT);
    *caller = {frame.AddrPC.Offset, frame.AddrStack.Offset};
    return ok;
}


static std::string
formatCaller(const char *how, bool ok, const Frame &caller)
{
    char buffer[128];
    if (!ok) {
        snprintf(buffer, sizeof buffer, "      %-8s none\n", how);
        return buffer;
    }
    snprintf(buffer, sizeof buffer, "      %-8s pc=%08lx sp=%08lx  ", how, (DWORD)caller.pc,
             (DWORD)caller.sp);
    return buffer + describe(caller, false) + "\n";
}


static void
compareThread(HANDLE hThread, const WOW64_CONTEXT &context, const StackCopy &stack)
{
    std::vector<WOW64_CONTEXT> contexts;
    std::vector<Frame> frames = walkOurs(hThread, context, &contexts);

    struct Callers {
        Frame cfi, scan, dbghelp;
        bool has_cfi, has_scan, has_dbghelp;
    };
    std::vector<Callers> all(frames.size());
    for (size_t i = 0; i < frames.size(); ++i) {
        Callers &c = all[i];
        if (i) {
            // These walks take it for the first frame, but it's in a call, where
            // unwind information differs from where the call returns
            --contexts[i].Eip;
        }
        c.has_cfi = unwindFrame(hThread, contexts[i], MGW_UNWIND_CFI, &c.cfi);
        c.has_scan = unwindFrame(hThread, contexts[i], MGW_UNWIND_SCAN, &c.scan);
        c.has_dbghelp = unwindFrame(hThread, contexts[i], MGW_UNWIND_DBGHELP, &c.dbghelp);
    }
    if (stack.changed()) {
        ++g_moved;
        return;
    }
    ++g_walks;
    g_frames += frames.size();

    for (size_t i = 0; i < frames.size(); ++i) {
        const Callers &c = all[i];
        if (Module *module = findModule(frames[i].pc)) {
            g_walked_modules.insert(module->name);
        }
        bool last = i + 1 == frames.size();
        auto check = [&](const std::string &pair, bool has, const Frame &caller,
                         const Frame &reference) {
            // Functions that realign the stack have a copy of their return
            // address, and DbgHelp's stack pointer may be past the arguments
            const char *result = !has                         ? "none"
                                 : caller.pc != reference.pc ? "differs"
                                 : caller.sp != reference.sp ? "ok, other sp"
                                                             : "ok";
            std::string cls = pair + " " + result;
            ++g_classes[cls];
            if (strncmp(result, "ok", 2) == 0) {
                return;
            }
            char buffer[128];
            snprintf(buffer, sizeof buffer, "    %3u  pc=%08lx sp=%08lx  ", (unsigned)i,
                     (DWORD)frames[i].pc, (DWORD)frames[i].sp);
            std::string text = buffer + describe(frames[i], i == 0) + "\n";
            text += formatCaller("cfi", c.has_cfi, c.cfi);
            text += formatCaller("scan", c.has_scan, c.scan);
            text += formatCaller("dbghelp", c.has_dbghelp, c.dbghelp);
            text += last ? "      mgwhelp  end\n" : formatCaller("mgwhelp", true, frames[i + 1]);
            addGroup(cls, describe(frames[i], i == 0), text, hThread, frames[i].pc);
        };
        if (c.has_cfi) {
            check("scan/cfi", c.has_scan, c.scan, c.cfi);
            check("dbghelp/cfi", c.has_dbghelp, c.dbghelp, c.cfi);
        } else if (c.has_scan && !last) {
            check("dbghelp/scan", c.has_dbghelp, c.dbghelp, c.scan);
        }
    }

    // The thread's first function is just below the end of its stack
    const Frame &last = frames.empty() ? Frame{context.Eip, context.Esp} : frames.back();
    bool complete = stackBase(hThread) - last.sp < 1024;
    ++g_classes[complete ? "walk complete" : "walk short"];
    if (!complete) {
        std::string text;
        for (size_t i = frames.size() > 5 ? frames.size() - 5 : 0; i < frames.size(); ++i) {
            char buffer[128];
            snprintf(buffer, sizeof buffer, "    %3u  pc=%08lx sp=%08lx  ", (unsigned)i,
                     (DWORD)frames[i].pc, (DWORD)frames[i].sp);
            text += buffer + describe(frames[i], i == 0) + "\n";
        }
        addGroup("walk short", describe(last, frames.size() < 2), text, hThread, last.pc);
    }
}


static BOOL
getContext(HANDLE hThread, CONTEXT *context)
{
    context->ContextFlags = CONTEXT_FULL;
    return GetThreadContext(hThread, context);
}

static BOOL
getContext(HANDLE hThread, WOW64_CONTEXT *context)
{
    context->ContextFlags = WOW64_CONTEXT_FULL;
    return Wow64GetThreadContext(hThread, context);
}


template <class Context>
static void
sampleThread(Thread &thread)
{
    Context context;
    memset(&context, 0, sizeof context);
    if (!getContext(thread.hThread, &context)) {
        return;
    }
    Registers regs = registers(context);
    if (regs.pc == thread.last_pc && regs.sp == thread.last_sp) {
        ++g_unchanged;
        return;
    }
    thread.last_pc = regs.pc;
    thread.last_sp = regs.sp;

    DWORD64 base = stackBase(thread.hThread);
    if (regs.sp >= base || base - regs.sp > 256ULL * 1024 * 1024) {
        ++g_other_stack;
        return;
    }
    StackCopy stack(regs.sp, base);
    if (!stack.ok) {
        ++g_other_stack;
        return;
    }
    compareThread(thread.hThread, context, stack);
}


static void
sample(void)
{
    std::vector<Thread *> suspended;
    for (auto &entry : g_threads) {
        if (SuspendThread(entry.second.hThread) != (DWORD)-1) {
            suspended.push_back(&entry.second);
        }
    }
    for (Thread *thread : suspended) {
        if (g_bWow64) {
            sampleThread<WOW64_CONTEXT>(*thread);
        } else {
            sampleThread<CONTEXT>(*thread);
        }
    }
    for (Thread *thread : suspended) {
        ResumeThread(thread->hThread);
    }
}


static void
report(unsigned rounds)
{
    printf("rounds: %u  walks: %u  frames: %llu  modules walked: %u\n", rounds, g_walks, g_frames,
           (unsigned)g_walked_modules.size());
    printf("skipped: %u threads that hadn't moved, %u on other stacks, %u that ran while walked\n\n",
           g_unchanged, g_other_stack, g_moved);
    printf("classes:\n");
    for (const auto &entry : g_classes) {
        printf("  %-26s %7u\n", entry.first.c_str(), entry.second);
    }

    std::vector<std::pair<std::string, Group>> groups(g_groups.begin(), g_groups.end());
    std::stable_sort(groups.begin(), groups.end(),
                     [](const std::pair<std::string, Group> &a,
                        const std::pair<std::string, Group> &b) {
                         return a.second.count > b.second.count;
                     });
    printf("\nnot ok, by the function whose caller is in question:\n");
    for (const auto &entry : groups) {
        printf("%6u  %s\n", entry.second.count, entry.first.c_str());
    }
    printf("\nan example of each:\n");
    for (const auto &entry : groups) {
        printf("== %s\n%s", entry.first.c_str(), entry.second.example.c_str());
    }
}


static void
usage(void)
{
    fprintf(stderr, "usage: walkprobe [options] program [arguments]\n"
                    "  -n ROUNDS    stop after this many rounds of samples (default: no limit)\n"
                    "  -t SECONDS   stop after this long (default: 60)\n"
                    "  -i MS        average time between rounds (default: 10)\n"
                    "  -s SEED      random seed for the times (default: 1)\n"
                    "  -d FOLDER    write a minidump for an example of each mismatch\n");
    exit(2);
}


static std::wstring
quoteArgument(const wchar_t *arg)
{
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (; *arg; ++arg) {
        if (*arg == L'"') {
            quoted.append(backslashes + 1, L'\\');
        }
        backslashes = *arg == L'\\' ? backslashes + 1 : 0;
        quoted += *arg;
    }
    quoted.append(backslashes, L'\\');
    return quoted + L"\"";
}


int
wmain(int argc, wchar_t **argv)
{
    unsigned max_rounds = UINT_MAX;
    unsigned max_seconds = 60;
    unsigned interval = 10;
    unsigned seed = 1;
    int arg = 1;
    for (; arg < argc && argv[arg][0] == L'-'; arg += 2) {
        if (arg + 1 >= argc) {
            usage();
        }
        unsigned value = wcstoul(argv[arg + 1], nullptr, 10);
        switch (argv[arg][1]) {
        case L'n':
            max_rounds = value;
            break;
        case L't':
            max_seconds = value;
            break;
        case L'i':
            interval = std::max(value, 1u);
            break;
        case L's':
            seed = value;
            break;
        case L'd':
            g_dumpDir = argv[arg + 1];
            break;
        default:
            usage();
        }
    }
    if (arg >= argc) {
        usage();
    }
    std::wstring command;
    for (; arg < argc; ++arg) {
        command += (command.empty() ? L"" : L" ") + quoteArgument(argv[arg]);
    }

    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, DEBUG_ONLY_THIS_PROCESS,
                        nullptr, nullptr, &si, &pi)) {
        fprintf(stderr, "walkprobe: error: failed to run %ls (%lu)\n", command.c_str(),
                GetLastError());
        return 1;
    }
    g_hProcess = pi.hProcess;
    g_dwProcessId = pi.dwProcessId;

    IsWow64Process(g_hProcess, &g_bWow64);

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    if (!SymInitializeW(g_hProcess, L"", FALSE)) {
        fprintf(stderr, "walkprobe: error: SymInitialize failed (%lu)\n", GetLastError());
        TerminateProcess(g_hProcess, 1);
        return 1;
    }

    std::mt19937 random(seed);
    std::uniform_int_distribution<DWORD> delay(1, 2 * interval - 1);
    ULONGLONG start = GetTickCount64();
    ULONGLONG next = start + delay(random);
    unsigned rounds = 0;
    bool breakpoint = false;
    bool wx86_breakpoint = false;
    bool exited = false;
    DWORD exit_code = 0;
    while (!exited && rounds < max_rounds && GetTickCount64() - start < max_seconds * 1000ULL) {
        ULONGLONG now = GetTickCount64();
        if (now >= next) {
            // Before that, the loader is still starting the process
            if (breakpoint) {
                sample();
                ++rounds;
            }
            next = GetTickCount64() + delay(random);
            now = GetTickCount64();
        }

        DEBUG_EVENT event;
        if (!WaitForDebugEvent(&event, next > now ? (DWORD)(next - now) : 0)) {
            continue;
        }
        DWORD status = DBG_CONTINUE;
        switch (event.dwDebugEventCode) {
        case CREATE_PROCESS_DEBUG_EVENT:
            addModule(event.u.CreateProcessInfo.hFile, event.u.CreateProcessInfo.lpBaseOfImage);
            g_threads[event.dwThreadId].hThread = event.u.CreateProcessInfo.hThread;
            break;
        case CREATE_THREAD_DEBUG_EVENT:
            g_threads[event.dwThreadId].hThread = event.u.CreateThread.hThread;
            break;
        case EXIT_THREAD_DEBUG_EVENT:
            g_threads.erase(event.dwThreadId);
            break;
        case LOAD_DLL_DEBUG_EVENT:
            addModule(event.u.LoadDll.hFile, event.u.LoadDll.lpBaseOfDll);
            break;
        case UNLOAD_DLL_DEBUG_EVENT:
            removeModule(event.u.UnloadDll.lpBaseOfDll);
            break;
        case EXCEPTION_DEBUG_EVENT:
            // The loader's.  On Windows, an i686 program has one of each.
            switch (event.u.Exception.ExceptionRecord.ExceptionCode) {
            case EXCEPTION_BREAKPOINT:
                status = breakpoint ? DBG_EXCEPTION_NOT_HANDLED : DBG_CONTINUE;
                breakpoint = true;
                break;
            case STATUS_WX86_BREAKPOINT:
                status = wx86_breakpoint ? DBG_EXCEPTION_NOT_HANDLED : DBG_CONTINUE;
                breakpoint = wx86_breakpoint = true;
                break;
            default:
                status = DBG_EXCEPTION_NOT_HANDLED;
            }
            break;
        case EXIT_PROCESS_DEBUG_EVENT:
            exited = true;
            exit_code = event.u.ExitProcess.dwExitCode;
            break;
        }
        ContinueDebugEvent(event.dwProcessId, event.dwThreadId, status);
    }

    if (exited) {
        printf("the program exited with 0x%lx\n", exit_code);
    } else {
        TerminateProcess(g_hProcess, 0);
    }
    if (g_walks) {
        report(rounds);
    } else {
        printf("no walks\n");
    }
    return 0;
}
