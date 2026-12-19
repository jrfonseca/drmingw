/*
 * Copyright 2014 Jose Fonseca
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


/*
 * Simple addr2line like utility.
 */


#define __STDC_FORMAT_MACROS 1

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <wchar.h>

#include <string>
#include <vector>

#include <io.h>
#include <fcntl.h>

#include <windows.h>
#include <dbghelp.h>

#include <getoptW.h>

#include "symbols.h"
#include "wine.h"


EXTERN_C BOOL IMAGEAPI SymRegisterCallbackW64(HANDLE, PSYMBOL_REGISTERED_CALLBACK64, ULONG64);


static void
usage(const wchar_t *argv0)
{
    fwprintf(stderr,
             L"usage: %ls -e EXECUTABLE ADDRESS ...\n"
             L"\n"
             L"options:\n"
             L"  -C             demangle C++ function names\n"
             L"  -D             enables debugging output (for debugging addr2line itself)\n"
             L"  -e EXECUTABLE  specify the EXE/DLL\n"
             L"  -f             show functions\n"
             L"  -H             displays command line help text\n"
             L"  -p             pretty print\n",
             argv0);
}


static BOOL CALLBACK
callback(HANDLE hProcess, ULONG ActionCode, ULONG64 CallbackData, ULONG64 UserContext)
{
    if (ActionCode == CBA_DEBUG_INFO) {
        fputws((LPCWSTR)(UINT_PTR)CallbackData, stderr);
        return TRUE;
    }

    return FALSE;
}


// DbgHelp and mgwhelp truncate names to the buffer given, and names have no
// set limit (e.g., GCC's), so retry with larger buffers until the name takes
// less than half of one.  Not merely short of the end, as Microsoft's
// UnDecorateSymbolName stops two characters short of it, for names it copies
// as they are.
static const DWORD MAX_NAME_SIZE = 1 << 20;


static bool
getSymbolName(HANDLE hProcess, DWORD64 dwAddr, std::string &name)
{
    for (DWORD nSize = 512; nSize <= MAX_NAME_SIZE; nSize *= 2) {
        std::vector<char> buffer(sizeof(SYMBOL_INFO) + nSize);
        PSYMBOL_INFO pSymbol = (PSYMBOL_INFO)buffer.data();
        pSymbol->SizeOfStruct = sizeof *pSymbol;
        pSymbol->MaxNameLen = nSize;
        DWORD64 dwDisplacement = 0;
        if (!SymFromAddr(hProcess, dwAddr, &dwDisplacement, pSymbol)) {
            return false;
        }
        size_t length = strnlen(pSymbol->Name, nSize);
        if (length < nSize / 2 || nSize == MAX_NAME_SIZE) {
            name.assign(pSymbol->Name, length);
            return true;
        }
    }
    return false;
}


static void
undecorate(std::string &name)
{
    for (DWORD nSize = 512; nSize <= MAX_NAME_SIZE; nSize *= 2) {
        std::vector<char> buffer(nSize);
        DWORD length = UnDecorateSymbolName(name.c_str(), buffer.data(), nSize, UNDNAME_COMPLETE);
        if (!length) {
            return;
        }
        if (length < nSize / 2 || nSize == MAX_NAME_SIZE) {
            name.assign(buffer.data(), length);
            return;
        }
    }
}


int
wmain(int argc, wchar_t **argv)
{
    // Wine 10.0's UCRT writes wide characters to stderr one byte at a time
    // unless it is explicitly unbuffered, which fails in Unicode mode
    setvbuf(stderr, nullptr, _IONBF, 0);
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);

    BOOL bRet;
    bool debug = false;
    wchar_t *szModule = nullptr;
    bool functions = false;
    bool demangle = false;
    bool pretty = false;

    while (1) {
        int opt = getoptW(argc, argv, L"?CDe:fHp");

        switch (opt) {
        case L'C':
            demangle = true;
            break;
        case L'D':
            debug = true;
            break;
        case L'e':
            szModule = optarg;
            break;
        case L'f':
            functions = true;
            break;
        case L'H':
            usage(argv[0]);
            return EXIT_SUCCESS;
        case L'p':
            pretty = true;
            break;
        case L'?':
            fwprintf(stderr, L"error: invalid option `%lc`\n", optopt);
            [[fallthrough]];
        default:
            usage(argv[0]);
            return EXIT_FAILURE;
        case -1:
            break;
        }
        if (opt == -1) {
            break;
        }
    }

    if (szModule == nullptr) {
        usage(argv[0]);
        return EXIT_FAILURE;
    }

    // The module isn't loaded, but given to DbgHelp with a handle to its file,
    // which DbgHelp reads it from, and which makes it look for its PDB next to
    // it.
    HANDLE hFile = CreateFileW(szModule, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, 0, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        fwprintf(stderr, L"error: failed to load %ls\n", szModule);
        return EXIT_FAILURE;
    }

    DWORD dwSymOptions = SymGetOptions();

    dwSymOptions |= SYMOPT_LOAD_LINES;

#ifndef NDEBUG
    dwSymOptions |= SYMOPT_DEBUG;
#endif

    // We can get more information by calling UnDecorateSymbolName() ourselves.
    dwSymOptions &= ~SYMOPT_UNDNAME;

    SymSetOptions(dwSymOptions);

    HANDLE hProcess = GetCurrentProcess();
    bRet = InitializeSym(hProcess, FALSE);
    if (!bRet) {
        fwprintf(stderr, L"warning: failed to initialize DbgHelp\n");
        return EXIT_FAILURE;
    }

    if (debug) {
        SymRegisterCallbackW64(hProcess, &callback, 0);
    }

    // Without a base, DbgHelp loads the module at its preferred one
    DWORD64 BaseOfDll = SymLoadModuleExW(hProcess, hFile, szModule, NULL, 0, 0, NULL, 0);
    if (!BaseOfDll) {
        fwprintf(stderr, L"error: failed to load %ls\n", szModule);
        SymCleanup(hProcess);
        CloseHandle(hFile);
        return EXIT_FAILURE;
    }

    if (!GetModuleHandleW(L"symsrv.dll")) {
        fwprintf(stderr, L"warning: symbol server not loaded\n");
    }

    while (optind < argc) {
        const wchar_t *arg = argv[optind++];

        DWORD64 dwRelAddr;
        if (arg[0] == L'0' && arg[1] == L'x') {
            dwRelAddr = wcstoull(&arg[2], nullptr, 16);
        } else {
            dwRelAddr = wcstoull(arg, nullptr, 10);
        }

        UINT_PTR dwAddr = BaseOfDll + dwRelAddr;

        if (functions) {
            std::string function = "??";
            if (getSymbolName(hProcess, dwAddr, function) && demangle) {
                undecorate(function);
            }
            fwprintf(stdout, L"%hs", function.c_str());
            fputws(pretty ? L" at " : L"\n", stdout);
        }

        IMAGEHLP_LINEW64 line;
        ZeroMemory(&line, sizeof line);
        line.SizeOfStruct = sizeof line;
        DWORD dwLineDisplacement = 0;
        bRet = SymGetLineFromAddrW64(hProcess, dwAddr, &dwLineDisplacement, &line);
        if (bRet) {
            fwprintf(stdout, L"%ls:%lu\n", line.FileName, line.LineNumber);
        } else {
            fputws(L"??:?\n", stdout);
        }
        fflush(stdout);
    }


    SymCleanup(hProcess);


    CloseHandle(hFile);


    return 0;
}
