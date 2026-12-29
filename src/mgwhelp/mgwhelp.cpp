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


#include <assert.h>
#include <inttypes.h>
#include <cstdlib>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <malloc.h>

#include <algorithm>
#include <new>
#include <string>
#include <vector>

#include <windows.h>
#include <psapi.h>

#include "outdbg.h"

#include "mgwhelp.h"

#include "dwarf_pe.h"
#include "dwarf_find.h"
#include "dwarf_unwind.h"
#include "scan_unwind.h"
#include "wine.h"

#include "demangle.h"
#include "llvm/Demangle/Demangle.h"


static std::wstring
to_wide(UINT CodePage, const char *s)
{
    size_t len = MultiByteToWideChar(CodePage, 0, s, -1, nullptr, 0);
    std::wstring w(len, L'\0');
    if (!w.empty()) {
        MultiByteToWideChar(CodePage, 0, s, -1, &w[0], (int)w.size());
        w.pop_back();
    }
    return w;
}


static std::string
from_wide(UINT CodePage, const wchar_t *w)
{
    size_t len = WideCharToMultiByte(CodePage, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(len, '\0');
    if (!s.empty()) {
        WideCharToMultiByte(CodePage, 0, w, -1, &s[0], (int)s.size(), nullptr, nullptr);
        s.pop_back();
    }
    return s;
}


// Copy a string into a buffer of Size characters, truncating it if need be,
// as DbgHelp does, and return the length copied
template <typename Char>
static DWORD
copy_truncated(Char *Buffer, DWORD Size, const std::basic_string<Char> &String)
{
    if (!Size) {
        return 0;
    }
    DWORD Length = (DWORD)std::min<size_t>(String.size(), Size - 1);
    std::copy_n(String.data(), Length, Buffer);
    Buffer[Length] = 0;
    return Length;
}


struct mgwhelp_module {
    struct mgwhelp_module *next;

    DWORD64 Base;
    wchar_t LoadedImageName[MAX_PATH];

    HANDLE hFileMapping;
    PBYTE lpFileBase;
    SIZE_T nFileSize;

    DWORD64 image_base_vma;
    DWORD SizeOfImage;

    // Loaded at a base where the process' memory doesn't hold the module
    bool Unmapped;

    // Whether DbgHelp loaded a PDB for the module: -1 until asked
    int has_pdb = -1;

    dwarf_module dwarf;
};


struct mgwhelp_process {
    struct mgwhelp_process *next;

    HANDLE hProcess;

    struct mgwhelp_module *modules;

    struct mgwhelp_walk *walks;
};


struct mgwhelp_process *processes = NULL;


static DWORD64 WINAPI
GetModuleBase(HANDLE hProcess, DWORD64 dwAddress);


/*
 * Search for the symbol on PE's symbol table.
 *
 * Symbols for which there's no DWARF debugging information might still appear there, put by MinGW
 * linker.
 *
 * - https://msdn.microsoft.com/en-gb/library/ms809762.aspx
 *   - https://www.microsoft.com/msj/backissues86.aspx
 * - http://go.microsoft.com/fwlink/p/?linkid=84140
 */
[[maybe_unused]] static BOOL
pe_find_symbol(struct mgwhelp_module *module,
               DWORD64 Addr,
               std::string &SymbolNameOut,
               PDWORD64 pDisplacement)
{
    PBYTE lpFileBase = module->lpFileBase;
    PIMAGE_DOS_HEADER pDosHeader;
    PIMAGE_NT_HEADERS pNtHeaders;
    PIMAGE_OPTIONAL_HEADER pOptionalHeader;
    PIMAGE_OPTIONAL_HEADER32 pOptionalHeader32;
    PIMAGE_OPTIONAL_HEADER64 pOptionalHeader64;
    DWORD64 ImageBase = 0;
    BOOL bUnderscore = TRUE;

    pDosHeader = (PIMAGE_DOS_HEADER)lpFileBase;
    pNtHeaders = (PIMAGE_NT_HEADERS)(lpFileBase + pDosHeader->e_lfanew);
    PIMAGE_SECTION_HEADER Sections =
        (PIMAGE_SECTION_HEADER)((PBYTE)pNtHeaders + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) +
                                pNtHeaders->FileHeader.SizeOfOptionalHeader);
    PIMAGE_SYMBOL pSymbolTable =
        (PIMAGE_SYMBOL)(lpFileBase + pNtHeaders->FileHeader.PointerToSymbolTable);
    PSTR pStringTable = (PSTR)&pSymbolTable[pNtHeaders->FileHeader.NumberOfSymbols];
    pOptionalHeader = &pNtHeaders->OptionalHeader;
    pOptionalHeader32 = (PIMAGE_OPTIONAL_HEADER32)pOptionalHeader;
    pOptionalHeader64 = (PIMAGE_OPTIONAL_HEADER64)pOptionalHeader;

    if (pNtHeaders->FileHeader.PointerToSymbolTable +
            pNtHeaders->FileHeader.NumberOfSymbols * sizeof pSymbolTable[0] >
        module->nFileSize) {
        OutputDebug("MGWHELP: %ls - symbol table extends beyond image size\n",
                    module->LoadedImageName);
        return FALSE;
    }

    switch (pOptionalHeader->Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        ImageBase = pOptionalHeader32->ImageBase;
        break;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        ImageBase = pOptionalHeader64->ImageBase;
        bUnderscore = FALSE;
        break;
    default:
        assert(0);
        return FALSE;
    }

    DWORD64 Displacement = ~(DWORD64)0;
    BOOL bRet = FALSE;
    BOOL bFunction = FALSE;

    DWORD i;
    for (i = 0; i < pNtHeaders->FileHeader.NumberOfSymbols; ++i) {
        PIMAGE_SYMBOL pSymbol = &pSymbolTable[i];

        // Assemblers mark only the functions declared with .def as such, so
        // also take other symbols in code sections, such as libgcc's
        // __chkstk_ms, unless a function is at the same address.
        SHORT SectionNumber = pSymbol->SectionNumber;
        BOOL bIsFunction = ISFCN(pSymbol->Type);
        BOOL bIsCode = !bIsFunction && pSymbol->Type == IMAGE_SYM_TYPE_NULL &&
                       SectionNumber > 0 &&
                       SectionNumber <= pNtHeaders->FileHeader.NumberOfSections &&
                       (Sections[SectionNumber - 1].Characteristics & IMAGE_SCN_CNT_CODE) &&
                       (pSymbol->StorageClass == IMAGE_SYM_CLASS_EXTERNAL ||
                        pSymbol->StorageClass == IMAGE_SYM_CLASS_STATIC);

        if (bIsFunction || bIsCode) {
            DWORD64 SymbolAddr = pSymbol->Value;
            if (SectionNumber > 0) {
                PIMAGE_SECTION_HEADER pSection = Sections + SectionNumber - 1;
                SymbolAddr += ImageBase + pSection->VirtualAddress;
            }

            LPCSTR SymbolName;
            char ShortName[9];
            if (pSymbol->N.Name.Short != 0) {
                strncpy(ShortName, (LPCSTR)pSymbol->N.ShortName, 8);
                ShortName[8] = '\0';
                SymbolName = ShortName;
            } else {
                SymbolName = &pStringTable[pSymbol->N.Name.Long];
            }

            if (bUnderscore && SymbolName[0] == '_') {
                SymbolName = &SymbolName[1];
            }

            if (0) {
                OutputDebug("%04lu: 0x%08I64X %s\n", i, SymbolAddr, SymbolName);
            }

            // Sections have symbols too, such as .text, but some functions'
            // names also start with a dot, such as Clang's .omp_task_entry.
            if (SymbolAddr <= Addr && (bIsFunction || SymbolName[0] != '.')) {
                DWORD64 SymbolDisp = Addr - SymbolAddr;
                if (SymbolDisp < Displacement ||
                    (SymbolDisp == Displacement && bIsFunction && !bFunction)) {
                    SymbolNameOut = SymbolName;

                    bRet = TRUE;
                    bFunction = bIsFunction;

                    Displacement = SymbolDisp;

                    if (Displacement == 0 && bFunction) {
                        break;
                    }
                }
            }
        }

        i += pSymbol->NumberOfAuxSymbols;
    }

    if (pDisplacement) {
        *pDisplacement = Displacement;
    }

    return bRet;
}


/*
 * Get a pointer to Size bytes at the given RVA within the module's file
 * mapping, or NULL when not entirely within one section's raw data.
 */
static PBYTE
pe_rva_to_ptr(struct mgwhelp_module *module, PIMAGE_NT_HEADERS pNtHeaders, DWORD Rva, SIZE_T Size)
{
    PIMAGE_SECTION_HEADER pSection = IMAGE_FIRST_SECTION(pNtHeaders);
    for (WORD i = 0; i < pNtHeaders->FileHeader.NumberOfSections; ++i, ++pSection) {
        if (Rva >= pSection->VirtualAddress &&
            Rva - pSection->VirtualAddress <= pSection->SizeOfRawData &&
            Size <= pSection->SizeOfRawData - (Rva - pSection->VirtualAddress)) {
            SIZE_T FileOffset = (SIZE_T)pSection->PointerToRawData + (Rva - pSection->VirtualAddress);
            if (FileOffset > module->nFileSize || Size > module->nFileSize - FileOffset) {
                return NULL;
            }
            return module->lpFileBase + FileOffset;
        }
    }
    return NULL;
}


/*
 * Find the nearest DLL export preceding the given address, like DbgHelp does
 * for modules without symbols.  Wine's DbgHelp only matches an export's exact
 * address, which is rarely useful for stack traces.
 */
static BOOL
pe_find_export(struct mgwhelp_module *module,
               DWORD64 Addr,
               std::string &SymbolName,
               PDWORD64 pDisplacement)
{
    PBYTE lpFileBase = module->lpFileBase;
    PIMAGE_DOS_HEADER pDosHeader = (PIMAGE_DOS_HEADER)lpFileBase;
    PIMAGE_NT_HEADERS pNtHeaders = (PIMAGE_NT_HEADERS)(lpFileBase + pDosHeader->e_lfanew);

    PIMAGE_DATA_DIRECTORY pDataDirectory;
    DWORD NumberOfRvaAndSizes;
    switch (pNtHeaders->OptionalHeader.Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC: {
        PIMAGE_OPTIONAL_HEADER32 pOptionalHeader32 =
            (PIMAGE_OPTIONAL_HEADER32)&pNtHeaders->OptionalHeader;
        pDataDirectory = pOptionalHeader32->DataDirectory;
        NumberOfRvaAndSizes = pOptionalHeader32->NumberOfRvaAndSizes;
        break;
    }
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC: {
        PIMAGE_OPTIONAL_HEADER64 pOptionalHeader64 =
            (PIMAGE_OPTIONAL_HEADER64)&pNtHeaders->OptionalHeader;
        pDataDirectory = pOptionalHeader64->DataDirectory;
        NumberOfRvaAndSizes = pOptionalHeader64->NumberOfRvaAndSizes;
        break;
    }
    default:
        return FALSE;
    }
    if (NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT) {
        return FALSE;
    }
    DWORD ExportDirRva = pDataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
    DWORD ExportDirSize = pDataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size;
    if (!ExportDirRva || !ExportDirSize) {
        return FALSE;
    }

    PIMAGE_EXPORT_DIRECTORY pExportDir = (PIMAGE_EXPORT_DIRECTORY)pe_rva_to_ptr(
        module, pNtHeaders, ExportDirRva, sizeof(IMAGE_EXPORT_DIRECTORY));
    if (!pExportDir) {
        return FALSE;
    }
    PDWORD pFunctions = (PDWORD)pe_rva_to_ptr(module, pNtHeaders, pExportDir->AddressOfFunctions,
                                              pExportDir->NumberOfFunctions * sizeof(DWORD));
    PDWORD pNames = (PDWORD)pe_rva_to_ptr(module, pNtHeaders, pExportDir->AddressOfNames,
                                          pExportDir->NumberOfNames * sizeof(DWORD));
    PWORD pOrdinals = (PWORD)pe_rva_to_ptr(module, pNtHeaders, pExportDir->AddressOfNameOrdinals,
                                           pExportDir->NumberOfNames * sizeof(WORD));
    if (!pFunctions || !pNames || !pOrdinals) {
        return FALSE;
    }

    DWORD64 Rva = Addr - module->image_base_vma;
    DWORD64 Displacement = ~(DWORD64)0;
    DWORD NameIndex = 0;
    BOOL bRet = FALSE;
    for (DWORD i = 0; i < pExportDir->NumberOfNames; ++i) {
        // Names are sorted alphabetically, and map to functions via ordinals
        WORD Ordinal = pOrdinals[i];
        if (Ordinal >= pExportDir->NumberOfFunctions) {
            continue;
        }
        DWORD FunctionRva = pFunctions[Ordinal];
        // Skip forwarders, whose RVA points to a string within the export
        // directory, e.g., "NTDLL.RtlAllocateHeap"
        if (!FunctionRva ||
            (FunctionRva >= ExportDirRva && FunctionRva - ExportDirRva < ExportDirSize)) {
            continue;
        }
        if (FunctionRva <= Rva && Rva - FunctionRva < Displacement) {
            Displacement = Rva - FunctionRva;
            NameIndex = i;
            bRet = TRUE;
        }
    }
    if (!bRet) {
        return FALSE;
    }

    LPCSTR pName = (LPCSTR)pe_rva_to_ptr(module, pNtHeaders, pNames[NameIndex], 1);
    if (!pName) {
        return FALSE;
    }
    SIZE_T MaxLen = module->lpFileBase + module->nFileSize - (PBYTE)pName;
    SymbolName.assign(pName, strnlen(pName, MaxLen));

    if (pDisplacement) {
        *pDisplacement = Displacement;
    }

    return TRUE;
}


static struct mgwhelp_module *
mgwhelp_module_create(struct mgwhelp_process *process, HANDLE hFile, PCWSTR ImageName, DWORD64 Base)
{
    struct mgwhelp_module *module;
    BOOL bOwnFile;
    DWORD dwFileSizeHi;
    DWORD dwFileSizeLo;
    Dwarf_Error error;

    module = new (std::nothrow) mgwhelp_module();
    if (!module) {
        goto no_module;
    }

    module->Base = Base;

    if (ImageName) {
        wcsncpy(module->LoadedImageName, ImageName, _countof(module->LoadedImageName));
        module->LoadedImageName[MAX_PATH - 1] = L'\0';
    } else {
        /* SymGetModuleInfo64 is not reliable for this, as explained in
         * https://msdn.microsoft.com/en-us/library/windows/desktop/ms681336.aspx
         */
        DWORD dwRet;
        dwRet = GetModuleFileNameExW(process->hProcess, (HMODULE)(UINT_PTR)Base,
                                     module->LoadedImageName, _countof(module->LoadedImageName));
        if (dwRet == 0) {
            OutputDebug("MGWHELP: could not determine module name\n");
            goto no_module_name;
        }
    }

    bOwnFile = FALSE;
    if (!hFile) {
        hFile = CreateFileW(module->LoadedImageName, GENERIC_READ, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
        if (hFile == INVALID_HANDLE_VALUE) {
            OutputDebug("MGWHELP: %ls - file not found\n", module->LoadedImageName);
            goto no_module_name;
        }
        bOwnFile = TRUE;
    }

    module->hFileMapping = CreateFileMapping(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!module->hFileMapping) {
        goto no_file_mapping;
    }

    module->lpFileBase = (PBYTE)MapViewOfFile(module->hFileMapping, FILE_MAP_READ, 0, 0, 0);
    if (!module->lpFileBase) {
        goto no_view_of_file;
    }

    dwFileSizeHi = 0;
    dwFileSizeLo = GetFileSize(hFile, &dwFileSizeHi);
    module->nFileSize = dwFileSizeLo;
#ifdef _WIN64
    module->nFileSize |= (SIZE_T)dwFileSizeHi << 32;
#else
    assert(dwFileSizeHi == 0);
#endif

    module->image_base_vma = PEGetImageBase(module->lpFileBase);
    // At the same offset in PE32 and PE32+ optional headers
    module->SizeOfImage =
        ((PIMAGE_NT_HEADERS)(module->lpFileBase +
                             ((PIMAGE_DOS_HEADER)module->lpFileBase)->e_lfanew))
            ->OptionalHeader.SizeOfImage;

    error = 0;
    mgwhelp_dwarf_pe_init(hFile, module->LoadedImageName, 0, 0, &module->dwarf.dbg, &error);
    if (module->dwarf.dbg) {
        // Whatever its section's name, e.g., .zdebug_info when compressed
        Dwarf_Unsigned debug_info_size = 0;
        dwarf_get_section_max_offsets_d(module->dwarf.dbg, &debug_info_size, nullptr, nullptr,
                                        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                        nullptr, nullptr, nullptr, nullptr, nullptr);
        module->dwarf.has_debug_info = debug_info_size != 0;
    }

    if (bOwnFile) {
        CloseHandle(hFile);
    }

    module->next = process->modules;
    process->modules = module;

    return module;

no_view_of_file:
    CloseHandle(module->hFileMapping);
no_file_mapping:
    if (bOwnFile) {
        CloseHandle(hFile);
    }
no_module_name:
    delete module;
no_module:
    return NULL;
}


static void
mgwhelp_module_destroy(struct mgwhelp_module *module)
{
    if (module->dwarf.dbg) {
        dwarf_unwind_free(&module->dwarf);
        Dwarf_Error error = 0;
        dwarf_pe_finish(module->dwarf.dbg, &error);
    }

    UnmapViewOfFile(module->lpFileBase);
    CloseHandle(module->hFileMapping);
    delete module;
}


static struct mgwhelp_process *
mgwhelp_process_lookup(HANDLE hProcess);

static struct mgwhelp_module *
mgwhelp_module_lookup(HANDLE hProcess, HANDLE hFile, PCWSTR ImageName, DWORD64 Base)
{
    struct mgwhelp_process *process;
    struct mgwhelp_module *module;

    process = mgwhelp_process_lookup(hProcess);
    if (!process) {
        return NULL;
    }

    module = process->modules;
    while (module) {
        if (module->Base == Base)
            return module;

        module = module->next;
    }

    return mgwhelp_module_create(process, hFile, ImageName, Base);
}


static struct mgwhelp_process *
mgwhelp_process_lookup(HANDLE hProcess)
{
    struct mgwhelp_process *process;

    process = processes;
    while (process) {
        if (process->hProcess == hProcess)
            return process;

        process = process->next;
    }

    return NULL;
}


static struct mgwhelp_module *
mgwhelp_find_unmapped_module(HANDLE hProcess, DWORD64 Address)
{
    struct mgwhelp_process *process = mgwhelp_process_lookup(hProcess);
    if (process) {
        for (struct mgwhelp_module *module = process->modules; module; module = module->next) {
            if (module->Unmapped && Address >= module->Base &&
                Address - module->Base < module->SizeOfImage) {
                return module;
            }
        }
    }
    return NULL;
}


static struct mgwhelp_module *
mgwhelp_find_module(HANDLE hProcess, DWORD64 Address, PDWORD64 pOffset)
{
    struct mgwhelp_module *module = mgwhelp_find_unmapped_module(hProcess, Address);
    if (!module) {
        DWORD64 Base = GetModuleBase(hProcess, Address);
        if (!Base) {
            return NULL;
        }

        module = mgwhelp_module_lookup(hProcess, 0, NULL, Base);
        if (!module) {
            return NULL;
        }
    }

    *pOffset = module->image_base_vma + Address - (DWORD64)module->Base;

    return module;
}


static void
mgwhelp_initialize(HANDLE hProcess)
{
    struct mgwhelp_process *process;

    process = (struct mgwhelp_process *)calloc(1, sizeof *process);
    if (process) {
        process->hProcess = hProcess;

        process->next = processes;
        processes = process;
    }
}


BOOL WINAPI
MgwSymInitialize(HANDLE hProcess, PCSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret;

    ret = SymInitialize(hProcess, UserSearchPath, fInvadeProcess);

    if (ret) {
        mgwhelp_initialize(hProcess);
    }

    return ret;
}


BOOL WINAPI
MgwSymInitializeW(HANDLE hProcess, PCWSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret;

    ret = SymInitializeW(hProcess, UserSearchPath, fInvadeProcess);

    if (ret) {
        mgwhelp_initialize(hProcess);
    }

    return ret;
}


DWORD WINAPI
MgwSymSetOptions(DWORD SymOptions)
{
    return SymSetOptions(SymOptions);
}


static void
mgwhelp_module_loaded(HANDLE hProcess, HANDLE hFile, PCWSTR ImageName, DWORD64 BaseOfDll,
                      DWORD64 dwRet)
{
    // Without a base, DbgHelp picks one, which SymLoadModuleEx returns
    DWORD64 Base = BaseOfDll ? BaseOfDll : dwRet;
    if (!Base) {
        return;
    }

    // Before mapping the file, which might land there
    bool Unmapped = !BaseOfDll || GetModuleBase(hProcess, Base) != Base;

    struct mgwhelp_module *module = mgwhelp_module_lookup(hProcess, hFile, ImageName, Base);
    if (module && Unmapped) {
        module->Unmapped = true;
    }
}


static void
mgwhelp_module_loaded(HANDLE hProcess, HANDLE hFile, PCSTR ImageName, DWORD64 BaseOfDll,
                      DWORD64 dwRet)
{
    wchar_t ImageNameBuf[MAX_PATH];
    PCWSTR ImageNameW = nullptr;
    if (ImageName) {
        MultiByteToWideChar(CP_ACP, 0, ImageName, -1, ImageNameBuf, _countof(ImageNameBuf));
        ImageNameW = ImageNameBuf;
    }
    mgwhelp_module_loaded(hProcess, hFile, ImageNameW, BaseOfDll, dwRet);
}


DWORD64 WINAPI
MgwSymLoadModuleEx(HANDLE hProcess,
                   HANDLE hFile,
                   PCSTR ImageName,
                   PCSTR ModuleName,
                   DWORD64 BaseOfDll,
                   DWORD DllSize,
                   PMODLOAD_DATA Data,
                   DWORD Flags)
{
    DWORD64 dwRet;

    dwRet =
        SymLoadModuleEx(hProcess, hFile, ImageName, ModuleName, BaseOfDll, DllSize, Data, Flags);

    mgwhelp_module_loaded(hProcess, hFile, ImageName, BaseOfDll, dwRet);

    return dwRet;
}


DWORD64 WINAPI
MgwSymLoadModuleExW(HANDLE hProcess,
                    HANDLE hFile,
                    PCWSTR ImageName,
                    PCWSTR ModuleName,
                    DWORD64 BaseOfDll,
                    DWORD DllSize,
                    PMODLOAD_DATA Data,
                    DWORD Flags)
{
    DWORD64 dwRet;

    dwRet =
        SymLoadModuleExW(hProcess, hFile, ImageName, ModuleName, BaseOfDll, DllSize, Data, Flags);

    mgwhelp_module_loaded(hProcess, hFile, ImageName, BaseOfDll, dwRet);

    return dwRet;
}


/*
 * The GetModuleBase function retrieves the base address of the module that
 * contains the specified address.
 *
 * Same as SymGetModuleBase64, but that seems to often cause problems.
 */
static DWORD64 WINAPI
GetModuleBase(HANDLE hProcess, DWORD64 dwAddress)
{
    if (hProcess == GetCurrentProcess()) {
        HMODULE hModule = NULL;
        BOOL bRet = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       (LPCWSTR)(UINT_PTR)dwAddress, &hModule);
        if (bRet) {
            return (DWORD64)(UINT_PTR)hModule;
        }
    }

    MEMORY_BASIC_INFORMATION Buffer;
    if (VirtualQueryEx(hProcess, (LPCVOID)(UINT_PTR)dwAddress, &Buffer, sizeof Buffer) != 0) {
        return (DWORD64)(UINT_PTR)Buffer.AllocationBase;
    }

    return SymGetModuleBase64(hProcess, dwAddress);
}


// Public symbols in some x86 PDBs keep the underscore that x86 prepends to names
static const char *
skip_x86_underscore(const char *name)
{
    return strncmp(name, "__Z", 3) == 0 ? name + 1 : name;
}


static bool
is_itanium_mangled(const char *name)
{
    name = skip_x86_underscore(name);
    return name[0] == '_' && name[1] == 'Z';
}


// Longest name to demangle with LLVM's demangler, which recurses without limit,
// and would overflow the stack with a long enough malformed name.  Names over
// 1200 characters are rare.
#define MAX_LLVM_MANGLED_LEN 2048


static char *
demangle(const char *mangled, DWORD Flags)
{
    assert(mangled);

    // There can be false positives, such as "_ZwTerminateProcess@8"
    if (!is_itanium_mangled(mangled)) {
        return NULL;
    }
    mangled = skip_x86_underscore(mangled);

    int options = DMGL_PARAMS | DMGL_TYPES;
    if (Flags & UNDNAME_NAME_ONLY) {
        options = DMGL_NO_OPTS;
    }
    if (Flags & UNDNAME_NO_ARGUMENTS) {
        options &= ~DMGL_PARAMS;
    }

    char *demangled = cplus_demangle_v3(mangled, options);
    if (demangled) {
        return demangled;
    }

    // Each demangler rejects names the other handles: libiberty's, some that
    // only Clang emits.
    size_t len = strlen(mangled);
    if (len > MAX_LLVM_MANGLED_LEN) {
        return NULL;
    }
    return llvm::itaniumDemangle(std::string_view(mangled, len), (options & DMGL_PARAMS) != 0);
}


BOOL WINAPI
MgwSymFromAddr(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFO Symbol)
{
    // A name of MaxNameLen bytes has at most as many characters
    std::vector<char> buffer(sizeof(SYMBOL_INFOW) + Symbol->MaxNameLen * sizeof(WCHAR));
    PSYMBOL_INFOW SymbolW = (PSYMBOL_INFOW)buffer.data();
    SymbolW->SizeOfStruct = sizeof *SymbolW;
    SymbolW->MaxNameLen = Symbol->MaxNameLen;
    if (MgwSymFromAddrW(hProcess, Address, Displacement, SymbolW)) {
        // Propagate the other fields, e.g. Flags, which lets callers detect
        // symbols that were merely derived from DLL exports
        Symbol->TypeIndex = SymbolW->TypeIndex;
        Symbol->Size = SymbolW->Size;
        Symbol->ModBase = SymbolW->ModBase;
        Symbol->Flags = SymbolW->Flags;
        Symbol->Value = SymbolW->Value;
        Symbol->Address = SymbolW->Address;
        Symbol->Register = SymbolW->Register;
        Symbol->Scope = SymbolW->Scope;
        Symbol->Tag = SymbolW->Tag;
        Symbol->NameLen =
            copy_truncated(Symbol->Name, Symbol->MaxNameLen, from_wide(CP_ACP, SymbolW->Name));
        return TRUE;
    } else {
        return FALSE;
    }
}


BOOL WINAPI
MgwSymGetLineFromAddr64(HANDLE hProcess,
                        DWORD64 dwAddr,
                        PDWORD pdwDisplacement,
                        PIMAGEHLP_LINE64 Line)
{
    IMAGEHLP_LINEW64 LineW;
    ZeroMemory(&LineW, sizeof LineW);
    LineW.SizeOfStruct = sizeof LineW;
    if (MgwSymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, &LineW)) {
        // https://msdn.microsoft.com/en-us/library/windows/desktop/ms681330.aspx
        // states that SymGetLineFromAddrW64 "returns a pointer to a buffer
        // that may be reused by another function" and that callers should be
        // "sure to copy the data returned to another buffer immediately",
        // therefore the static buffer should be safe.
        static CHAR FileName[1024];
        Line->FileName = FileName;
        WideCharToMultiByte(CP_ACP, 0, LineW.FileName, -1, Line->FileName, sizeof(FileName),
                            nullptr, nullptr);
        Line->Key = LineW.Key;
        Line->LineNumber = LineW.LineNumber;
        Line->Address = LineW.Address;
        return TRUE;
    } else {
        return FALSE;
    }
}


DWORD WINAPI
MgwUnDecorateSymbolName(PCSTR DecoratedName,
                        PSTR UnDecoratedName,
                        DWORD UndecoratedLength,
                        DWORD Flags)
{
    std::vector<wchar_t> UnDecoratedNameW(UndecoratedLength);
    if (!MgwUnDecorateSymbolNameW(to_wide(CP_ACP, DecoratedName).c_str(), UnDecoratedNameW.data(),
                                  UndecoratedLength, Flags)) {
        return 0;
    }
    return copy_truncated(UnDecoratedName, UndecoratedLength,
                          from_wide(CP_ACP, UnDecoratedNameW.data()));
}


static PIMAGE_NT_HEADERS
pe_nt_headers(struct mgwhelp_module *module)
{
    PIMAGE_DOS_HEADER pDosHeader = (PIMAGE_DOS_HEADER)module->lpFileBase;
    return (PIMAGE_NT_HEADERS)(module->lpFileBase + pDosHeader->e_lfanew);
}


static PIMAGE_DATA_DIRECTORY
pe_data_directory(PIMAGE_NT_HEADERS pNtHeaders, unsigned index)
{
    if (pNtHeaders->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        PIMAGE_OPTIONAL_HEADER64 pOptionalHeader =
            (PIMAGE_OPTIONAL_HEADER64)&pNtHeaders->OptionalHeader;
        if (index < pOptionalHeader->NumberOfRvaAndSizes) {
            return &pOptionalHeader->DataDirectory[index];
        }
    } else {
        PIMAGE_OPTIONAL_HEADER32 pOptionalHeader =
            (PIMAGE_OPTIONAL_HEADER32)&pNtHeaders->OptionalHeader;
        if (index < pOptionalHeader->NumberOfRvaAndSizes) {
            return &pOptionalHeader->DataDirectory[index];
        }
    }
    return NULL;
}


// Whether the module's debug directory names a PDB, unlike LLD's build ids,
// which have an empty name
static bool
pe_has_codeview(struct mgwhelp_module *module)
{
    PIMAGE_NT_HEADERS pNtHeaders = pe_nt_headers(module);
    PIMAGE_DATA_DIRECTORY pDirectory = pe_data_directory(pNtHeaders, IMAGE_DIRECTORY_ENTRY_DEBUG);
    if (!pDirectory || !pDirectory->VirtualAddress) {
        return false;
    }
    PIMAGE_DEBUG_DIRECTORY pDebug = (PIMAGE_DEBUG_DIRECTORY)pe_rva_to_ptr(
        module, pNtHeaders, pDirectory->VirtualAddress, pDirectory->Size);
    if (!pDebug) {
        return false;
    }
    for (DWORD i = 0; i < pDirectory->Size / sizeof *pDebug; ++i) {
        DWORD Offset = pDebug[i].PointerToRawData;
        DWORD Size = pDebug[i].SizeOfData;
        if (pDebug[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || Offset > module->nFileSize ||
            Size > module->nFileSize - Offset) {
            continue;
        }
        const BYTE *pData = module->lpFileBase + Offset;
        // RSDS: GUID and age; NB10: offset, signature and age
        DWORD NameOffset = 0;
        if (Size >= 4 && memcmp(pData, "RSDS", 4) == 0) {
            NameOffset = 4 + 16 + 4;
        } else if (Size >= 4 && memcmp(pData, "NB10", 4) == 0) {
            NameOffset = 4 + 4 + 4 + 4;
        }
        if (NameOffset && NameOffset < Size && pData[NameOffset] != 0) {
            return true;
        }
    }
    return false;
}


static bool
module_has_pdb(HANDLE hProcess, struct mgwhelp_module *module, DWORD64 Address, bool debug)
{
    if (module->has_pdb < 0) {
        bool has_pdb = false;
        if (pe_has_codeview(module)) {
            IMAGEHLP_MODULEW64 ModuleInfo;
            ZeroMemory(&ModuleInfo, sizeof ModuleInfo);
            ModuleInfo.SizeOfStruct = sizeof ModuleInfo;
            BOOL bRet = SymGetModuleInfoW64(hProcess, module->Base, &ModuleInfo);
            if (bRet && ModuleInfo.SymType == SymDeferred) {
                // Looking up a symbol loads the module's
                BYTE buffer[sizeof(SYMBOL_INFOW) + 256 * sizeof(WCHAR)] = {};
                PSYMBOL_INFOW Symbol = (PSYMBOL_INFOW)buffer;
                Symbol->SizeOfStruct = sizeof *Symbol;
                Symbol->MaxNameLen = 256;
                DWORD64 Displacement = 0;
                SymFromAddrW(hProcess, Address, &Displacement, Symbol);
                bRet = SymGetModuleInfoW64(hProcess, module->Base, &ModuleInfo);
            }
            // Wine's DbgHelp has SymDia for modules with DWARF too
            has_pdb = bRet && (ModuleInfo.SymType == SymPdb || ModuleInfo.SymType == SymDia) &&
                      ModuleInfo.LoadedPdbName[0] != L'\0';
        }
        module->has_pdb = has_pdb;
    }
    if (debug) {
        OutputDebug("MGWHELP: %ls - %s\n", module->LoadedImageName,
                    module->has_pdb ? "PDB loaded" : "no PDB");
    }
    return module->has_pdb;
}


/*
 * Stack walks.
 *
 * On x86 and x86_64, mgwhelp walks the stack itself, so that it can unwind
 * frames with DWARF call frame information, which Microsoft's DbgHelp
 * ignores.  Frames that DbgHelp has unwind information for, from a PDB, or on
 * x86_64 from .pdata, are unwound by DbgHelp, whose own walk carries on
 * through consecutive such frames, so that the state it keeps from one to the
 * next (e.g., FPO's) isn't lost.  Frames without any unwind information are
 * unwound through the frame pointer, or by scanning the stack for a return
 * address (scan_unwind.cpp).
 *
 * Each call returns one frame, and unwinds into its caller ahead of time, as
 * DbgHelp does, for AddrReturn and Params.
 */

#if defined(__i386__) || defined(__x86_64__)

#define MGWHELP_WALK_MAGIC 0x4b4c4157574d474dULL  // "MGWWALK"

#ifdef _WIN64
typedef WOW64_CONTEXT X86_CONTEXT;
#else
typedef CONTEXT X86_CONTEXT;
#endif

struct mgwhelp_walk {
    struct mgwhelp_walk *next;

    LPSTACKFRAME64 owner;
    DWORD MachineType;
    dwarf_unwind_machine machine;

    unsigned index;
    dwarf_unwind_regs regs;
    unsigned mode;
    bool debug;

    DWORD64 stack_base;

    bool has_caller;
    dwarf_unwind_regs caller;

    // Whether DbgHelp unwound the caller, and its walk can go on from there
    bool dbghelp_live;
    STACKFRAME64 dbghelp_frame;
    alignas(16) BYTE dbghelp_context[sizeof(CONTEXT)];
};


static const size_t x86_context_offsets[] = {
    offsetof(X86_CONTEXT, Eax), offsetof(X86_CONTEXT, Ecx), offsetof(X86_CONTEXT, Edx),
    offsetof(X86_CONTEXT, Ebx), offsetof(X86_CONTEXT, Esp), offsetof(X86_CONTEXT, Ebp),
    offsetof(X86_CONTEXT, Esi), offsetof(X86_CONTEXT, Edi), offsetof(X86_CONTEXT, Eip),
};

#ifdef _WIN64
static const size_t amd64_context_offsets[] = {
    offsetof(CONTEXT, Rax), offsetof(CONTEXT, Rdx), offsetof(CONTEXT, Rcx),
    offsetof(CONTEXT, Rbx), offsetof(CONTEXT, Rsi), offsetof(CONTEXT, Rdi),
    offsetof(CONTEXT, Rbp), offsetof(CONTEXT, Rsp), offsetof(CONTEXT, R8),
    offsetof(CONTEXT, R9),  offsetof(CONTEXT, R10), offsetof(CONTEXT, R11),
    offsetof(CONTEXT, R12), offsetof(CONTEXT, R13), offsetof(CONTEXT, R14),
    offsetof(CONTEXT, R15), offsetof(CONTEXT, Rip),
};
#endif


static size_t
context_size(dwarf_unwind_machine machine)
{
    return machine == DWARF_UNWIND_I386 ? sizeof(X86_CONTEXT) : sizeof(CONTEXT);
}


static void
context_to_regs(dwarf_unwind_machine machine, const void *pContext, dwarf_unwind_regs *regs)
{
    const BYTE *p = (const BYTE *)pContext;
    ZeroMemory(regs, sizeof *regs);
    if (machine == DWARF_UNWIND_I386) {
        for (unsigned i = 0; i < _countof(x86_context_offsets); ++i) {
            regs->r[i] = *(const DWORD *)(p + x86_context_offsets[i]);
        }
        regs->valid = (1u << _countof(x86_context_offsets)) - 1;
    } else {
#ifdef _WIN64
        for (unsigned i = 0; i < _countof(amd64_context_offsets); ++i) {
            regs->r[i] = *(const DWORD64 *)(p + amd64_context_offsets[i]);
        }
        regs->valid = (1u << _countof(amd64_context_offsets)) - 1;
#endif
    }
}


static void
regs_to_context(dwarf_unwind_machine machine, const dwarf_unwind_regs *regs, void *pContext)
{
    BYTE *p = (BYTE *)pContext;
    if (machine == DWARF_UNWIND_I386) {
        for (unsigned i = 0; i < _countof(x86_context_offsets); ++i) {
            if (regs->valid & (1u << i)) {
                *(DWORD *)(p + x86_context_offsets[i]) = (DWORD)regs->r[i];
            }
        }
    } else {
#ifdef _WIN64
        for (unsigned i = 0; i < _countof(amd64_context_offsets); ++i) {
            if (regs->valid & (1u << i)) {
                *(DWORD64 *)(p + amd64_context_offsets[i]) = regs->r[i];
            }
        }
#endif
    }
}


struct walk_memory {
    HANDLE hProcess;
    PREAD_PROCESS_MEMORY_ROUTINE64 ReadMemoryRoutine;
    bool debug;
};


static BOOL CALLBACK
walk_read_process_memory(HANDLE hProcess,
                         DWORD64 qwBaseAddress,
                         PVOID lpBuffer,
                         DWORD nSize,
                         LPDWORD lpNumberOfBytesRead)
{
    SIZE_T NumberOfBytesRead = 0;
    BOOL bRet = ReadProcessMemory(hProcess, (LPCVOID)(UINT_PTR)qwBaseAddress, lpBuffer, nSize,
                                  &NumberOfBytesRead);
    *lpNumberOfBytesRead = (DWORD)NumberOfBytesRead;
    return bRet;
}


static bool
walk_read_memory(void *ctx, DWORD64 address, void *buffer, DWORD size)
{
    const walk_memory *memory = (const walk_memory *)ctx;
    DWORD dwRead = 0;
    bool ok = memory->ReadMemoryRoutine(memory->hProcess, address, buffer, size, &dwRead) &&
              dwRead == size;
    if (memory->debug) {
        DWORD64 value = 0;
        if (ok) {
            memcpy(&value, buffer, std::min<size_t>(size, sizeof value));
            OutputDebug("MGWHELP: unwind: read 0x%I64x [%lu] = 0x%I64x\n", address, size, value);
        } else {
            OutputDebug("MGWHELP: unwind: read 0x%I64x [%lu] failed\n", address, size);
        }
    }
    return ok;
}


// Abandoned walks' frames may be gone, so only the caller's own is cleared
static void
walk_destroy(struct mgwhelp_process *process, struct mgwhelp_walk *walk,
             LPSTACKFRAME64 StackFrame = nullptr)
{
    for (struct mgwhelp_walk **link = &process->walks; *link; link = &(*link)->next) {
        if (*link == walk) {
            *link = walk->next;
            break;
        }
    }
    if (StackFrame && StackFrame->Reserved[1] == (DWORD64)(UINT_PTR)walk) {
        StackFrame->Reserved[0] = 0;
        StackFrame->Reserved[1] = 0;
    }
    delete walk;
}


// The walk of the stack frame, unless it is a first call
static struct mgwhelp_walk *
walk_lookup(struct mgwhelp_process *process, LPSTACKFRAME64 StackFrame)
{
    for (struct mgwhelp_walk *walk = process->walks; walk; walk = walk->next) {
        if (walk->owner == StackFrame) {
            if (StackFrame->Reserved[0] == MGWHELP_WALK_MAGIC &&
                StackFrame->Reserved[1] == (DWORD64)(UINT_PTR)walk) {
                return walk;
            }
            // The caller started over with the same frame
            walk_destroy(process, walk);
            return NULL;
        }
    }
    return NULL;
}


// Whether the module's exception directory has an entry for the address, at
// the module's preferred base
static bool
pe_has_runtime_function(struct mgwhelp_module *module, DWORD64 vma)
{
    PIMAGE_NT_HEADERS pNtHeaders = pe_nt_headers(module);
    if (pNtHeaders->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) {
        return false;
    }
    PIMAGE_DATA_DIRECTORY pDirectory =
        pe_data_directory(pNtHeaders, IMAGE_DIRECTORY_ENTRY_EXCEPTION);
    if (!pDirectory || !pDirectory->VirtualAddress) {
        return false;
    }
    struct runtime_function {
        DWORD BeginAddress;
        DWORD EndAddress;
        DWORD UnwindData;
    };
    const runtime_function *functions = (const runtime_function *)pe_rva_to_ptr(
        module, pNtHeaders, pDirectory->VirtualAddress, pDirectory->Size);
    if (!functions) {
        return false;
    }
    DWORD64 rva = vma - module->image_base_vma;
    size_t lo = 0;
    size_t hi = pDirectory->Size / sizeof *functions;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (rva < functions[mid].BeginAddress) {
            hi = mid;
        } else if (rva >= functions[mid].EndAddress) {
            lo = mid + 1;
        } else {
            return true;
        }
    }
    return false;
}


// Whether DbgHelp has unwind information for the address
static bool
dbghelp_can_unwind(HANDLE hProcess, struct mgwhelp_module *module, DWORD64 Address,
                   DWORD64 Offset, bool debug)
{
    if (!module_has_pdb(hProcess, module, Address, debug)) {
        return pe_has_runtime_function(module, Offset);
    }
    // On i386, code compiled without debug information has no frame data in the
    // PDB, and DbgHelp then guesses, skipping frames
    return pe_nt_headers(module)->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
           SymFunctionTableAccess64(hProcess, Address);
}


// Where the thread's stack ends, or 0 if unknown
static DWORD64
walk_stack_base(HANDLE hProcess, HANDLE hThread, dwarf_unwind_machine machine,
                PREAD_PROCESS_MEMORY_ROUTINE64 ReadMemoryRoutine)
{
    struct thread_basic_information {
        LONG ExitStatus;
        PVOID TebBaseAddress;
        PVOID ClientId[2];
        ULONG_PTR AffinityMask;
        LONG Priority;
        LONG BasePriority;
    };
    typedef LONG(WINAPI * PFNNTQUERYINFORMATIONTHREAD)(HANDLE, int, PVOID, ULONG, PULONG);
    static PFNNTQUERYINFORMATIONTHREAD pfnNtQueryInformationThread =
        (PFNNTQUERYINFORMATIONTHREAD)GetProcAddress(GetModuleHandleW(L"ntdll"),
                                                     "NtQueryInformationThread");
    if (!hThread || !pfnNtQueryInformationThread) {
        return 0;
    }
    thread_basic_information Information = {};
    if (pfnNtQueryInformationThread(hThread, 0 /* ThreadBasicInformation */, &Information,
                                    sizeof Information, NULL) < 0) {
        return 0;
    }
    DWORD64 Teb = (DWORD64)(UINT_PTR)Information.TebBaseAddress;
    if (!Teb) {
        return 0;
    }

    walk_memory memory = {hProcess, ReadMemoryRoutine};
    if (machine == DWARF_UNWIND_I386) {
#ifdef _WIN64
        // The 32-bit TEB of a WOW64 thread follows its 64-bit one
        Teb += 0x2000;
#endif
        DWORD StackBase = 0;
        walk_read_memory(&memory, Teb + offsetof(NT_TIB32, StackBase), &StackBase,
                         sizeof StackBase);
        return StackBase;
    }
    DWORD64 StackBase = 0;
    walk_read_memory(&memory, Teb + offsetof(NT_TIB64, StackBase), &StackBase, sizeof StackBase);
    return StackBase;
}


struct walk_scan {
    HANDLE hProcess;
    struct region {
        DWORD64 start;
        DWORD64 end;
        bool code;
        DWORD64 base;
        DWORD64 size;
    } regions[8];
    unsigned next_region;
};


static bool
walk_scan_code(void *ctx, DWORD64 address, scan_unwind_code *code)
{
    walk_scan *scan = (walk_scan *)ctx;
    for (auto &region : scan->regions) {
        if (address >= region.start && address < region.end) {
            code->module_base = region.base;
            code->module_size = region.size;
            return region.code;
        }
    }

    MEMORY_BASIC_INFORMATION Buffer;
    if (address != (UINT_PTR)address ||
        VirtualQueryEx(scan->hProcess, (LPCVOID)(UINT_PTR)address, &Buffer, sizeof Buffer) !=
            sizeof Buffer) {
        return false;
    }
    walk_scan::region &region = scan->regions[scan->next_region++ % _countof(scan->regions)];
    region.start = (DWORD64)(UINT_PTR)Buffer.BaseAddress;
    region.end = region.start + Buffer.RegionSize;
    region.code = Buffer.State == MEM_COMMIT && Buffer.Type == MEM_IMAGE &&
                  !(Buffer.Protect & PAGE_GUARD) &&
                  (Buffer.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                     PAGE_EXECUTE_WRITECOPY));
    region.base = (DWORD64)(UINT_PTR)Buffer.AllocationBase;
    region.size = region.end - region.base;
    if (region.code) {
        struct mgwhelp_module *module =
            mgwhelp_module_lookup(scan->hProcess, 0, NULL, region.base);
        if (module && module->SizeOfImage) {
            region.size = module->SizeOfImage;
        }
    }
    code->module_base = region.base;
    code->module_size = region.size;
    return region.code;
}


static bool
walk_scan_function(void *ctx, DWORD64 address, scan_unwind_function *function)
{
    walk_scan *scan = (walk_scan *)ctx;
    BYTE buffer[sizeof(SYMBOL_INFOW) + 512 * sizeof(WCHAR)] = {};
    PSYMBOL_INFOW Symbol = (PSYMBOL_INFOW)buffer;
    Symbol->SizeOfStruct = sizeof *Symbol;
    Symbol->MaxNameLen = 512;
    DWORD64 Displacement = 0;
    if (!MgwSymFromAddrW(scan->hProcess, address, &Displacement, Symbol) ||
        Displacement > address) {
        return false;
    }
    function->start = address - Displacement;
    function->split = wcsstr(Symbol->Name, L".cold") != nullptr;
    return true;
}


// Unwinds with DbgHelp, carrying on with its walk if it unwound the frame
// before too
static bool
walk_dbghelp(struct mgwhelp_walk *walk,
             HANDLE hProcess,
             HANDLE hThread,
             PREAD_PROCESS_MEMORY_ROUTINE64 ReadMemoryRoutine,
             PFUNCTION_TABLE_ACCESS_ROUTINE64 FunctionTableAccessRoutine,
             PGET_MODULE_BASE_ROUTINE64 GetModuleBaseRoutine,
             PTRANSLATE_ADDRESS_ROUTINE64 TranslateAddress,
             const void *pContext)
{
    dwarf_unwind_machine machine = walk->machine;
    unsigned pc = dwarf_unwind_pc(machine);
    unsigned sp = dwarf_unwind_sp(machine);
    unsigned fp = dwarf_unwind_fp(machine);
    STACKFRAME64 *frame = &walk->dbghelp_frame;

    if (!walk->dbghelp_live) {
        // DbgHelp takes the first frame's address to be the current
        // instruction's, so give it the call's, which a return address after
        // a noreturn call is past the end of
        dwarf_unwind_regs regs = walk->regs;
        if (walk->index) {
            --regs.r[pc];
        }

        ZeroMemory(frame, sizeof *frame);
        frame->AddrPC.Offset = regs.r[pc];
        frame->AddrPC.Mode = AddrModeFlat;
        frame->AddrStack.Offset = regs.r[sp];
        frame->AddrStack.Mode = AddrModeFlat;
        frame->AddrFrame.Offset = regs.r[fp];
        frame->AddrFrame.Mode = AddrModeFlat;
        memcpy(walk->dbghelp_context, pContext, context_size(machine));
        regs_to_context(machine, &regs, walk->dbghelp_context);

        if (walk->debug) {
            OutputDebug("MGWHELP: unwind: dbghelp: enter at pc=0x%I64x sp=0x%I64x fp=0x%I64x\n",
                        frame->AddrPC.Offset, frame->AddrStack.Offset, frame->AddrFrame.Offset);
        }
        if (!StackWalk64(walk->MachineType, hProcess, hThread, frame, walk->dbghelp_context,
                         ReadMemoryRoutine, FunctionTableAccessRoutine, GetModuleBaseRoutine,
                         TranslateAddress)) {
            if (walk->debug) {
                OutputDebug("MGWHELP: unwind: dbghelp: failed (error %lu)\n", GetLastError());
            }
            return false;
        }
        walk->dbghelp_live = true;
    } else if (walk->debug) {
        OutputDebug("MGWHELP: unwind: dbghelp: continue\n");
    }

    if (!StackWalk64(walk->MachineType, hProcess, hThread, frame, walk->dbghelp_context,
                     ReadMemoryRoutine, FunctionTableAccessRoutine, GetModuleBaseRoutine,
                     TranslateAddress)) {
        if (walk->debug) {
            OutputDebug("MGWHELP: unwind: dbghelp: no caller (error %lu)\n", GetLastError());
        }
        walk->dbghelp_live = false;
        return false;
    }
    if (walk->debug) {
        OutputDebug("MGWHELP: unwind: dbghelp: caller pc=0x%I64x sp=0x%I64x fp=0x%I64x\n",
                    frame->AddrPC.Offset, frame->AddrStack.Offset, frame->AddrFrame.Offset);
    }

    dwarf_unwind_regs *caller = &walk->caller;
    if (machine == DWARF_UNWIND_AMD64) {
        // DbgHelp restores the registers that calls preserve, rbp included,
        // which AddrFrame isn't
        context_to_regs(machine, walk->dbghelp_context, caller);
        caller->valid &= dwarf_unwind_callee_saved(machine);
    } else {
        *caller = walk->regs;
        caller->valid = 0;
        caller->r[fp] = frame->AddrFrame.Offset;
        caller->valid |= 1u << fp;
    }
    caller->r[pc] = frame->AddrPC.Offset;
    caller->r[sp] = frame->AddrStack.Offset;
    caller->valid |= (1u << pc) | (1u << sp);

    // Wine's DbgHelp's walks through the frame pointer would otherwise go on
    // forever.  On x86_64, it unwinds with .pdata, and rbp may well be zero.
    if (frame->AddrPC.Offset == 0 || frame->AddrStack.Offset <= walk->regs.r[sp] ||
        (machine == DWARF_UNWIND_I386 && frame->AddrFrame.Offset == 0 && isInsideWine())) {
        if (walk->debug) {
            OutputDebug("MGWHELP: unwind: dbghelp: end\n");
        }
        walk->dbghelp_live = false;
        return false;
    }

    return true;
}


static bool
walk_unwind(struct mgwhelp_walk *walk,
            HANDLE hProcess,
            HANDLE hThread,
            PREAD_PROCESS_MEMORY_ROUTINE64 ReadMemoryRoutine,
            PFUNCTION_TABLE_ACCESS_ROUTINE64 FunctionTableAccessRoutine,
            PGET_MODULE_BASE_ROUTINE64 GetModuleBaseRoutine,
            PTRANSLATE_ADDRESS_ROUTINE64 TranslateAddress,
            const void *pContext)
{
    DWORD64 pc = walk->regs.r[dwarf_unwind_pc(walk->machine)];

    // A return address may be past the end of the calling function, after a
    // call to a noreturn function
    DWORD64 Address = walk->index ? pc - 1 : pc;

    DWORD64 Offset = 0;
    struct mgwhelp_module *module = mgwhelp_find_module(hProcess, Address, &Offset);
    if (walk->debug) {
        if (module) {
            OutputDebug("MGWHELP: unwind: 0x%I64x in %ls, base 0x%I64x, vma 0x%I64x\n", Address,
                        module->LoadedImageName, module->Base, Offset);
        } else {
            OutputDebug("MGWHELP: unwind: 0x%I64x in no module\n", Address);
        }
    }
    walk_memory memory = {hProcess, ReadMemoryRoutine, walk->debug};
    dwarf_unwind_target target = {walk->machine, walk_read_memory, &memory, walk->debug};
    if (module && walk->mode != MGW_UNWIND_SCAN) {
        switch (dwarf_unwind_step(&module->dwarf, &target, Offset, &walk->regs, &walk->caller)) {
        case DWARF_UNWIND_OK: {
            walk->dbghelp_live = false;
            if (walk->debug) {
                dwarf_unwind_log_regs(walk->machine, "cfi: caller", &walk->caller);
            }
            // Wine's i386 KiUserCallbackDispatcher is described as if the code it
            // interrupted had called it, so unwinding that takes an argument for
            // the return address
            BYTE code;
            DWORD64 ret = walk->caller.r[dwarf_unwind_pc(walk->machine)];
            // A scan can't tell which registers the function changed, so the
            // rules may use a wrong one, and leave the stack
            unsigned sp = dwarf_unwind_sp(walk->machine);
            bool off_stack = walk->regs.r[sp] < walk->stack_base &&
                             walk->caller.r[sp] > walk->stack_base;
            if (walk->mode == MGW_UNWIND_CFI ||
                (!off_stack &&
                 (ret == 0 || walk_read_memory(&memory, ret, &code, sizeof code)))) {
                return true;
            }
            break;
        }
        case DWARF_UNWIND_END:
            if (walk->debug) {
                OutputDebug("MGWHELP: unwind: cfi: end\n");
            }
            return false;
        case DWARF_UNWIND_NO_FDE:
        case DWARF_UNWIND_FAILED:
            break;
        }
    }

    if (walk->mode == MGW_UNWIND_CFI) {
        return false;
    }

    // Modules DbgHelp chose a base for aren't in the process' memory
    if (!module || walk->mode == MGW_UNWIND_SCAN ||
        (!module->Unmapped && !dbghelp_can_unwind(hProcess, module, Address, Offset, walk->debug))) {
        walk->dbghelp_live = false;
        walk_scan scan = {hProcess};
        scan_unwind_env env = {&target, &scan, walk_scan_code, walk_scan_function,
                               walk->stack_base};
        switch (scan_unwind_step(&env, Address, &walk->regs, &walk->caller)) {
        case DWARF_UNWIND_OK:
            if (walk->debug) {
                dwarf_unwind_log_regs(walk->machine, "scan: caller", &walk->caller);
            }
            return walk->caller.r[dwarf_unwind_pc(walk->machine)] != 0;
        case DWARF_UNWIND_END:
            if (module && module_has_pdb(hProcess, module, Address, walk->debug)) {
                break;
            }
            return false;
        case DWARF_UNWIND_NO_FDE:
        case DWARF_UNWIND_FAILED:
            break;
        }
    }

    if (walk->mode == MGW_UNWIND_SCAN) {
        return false;
    }

    bool ok = walk_dbghelp(walk, hProcess, hThread, ReadMemoryRoutine, FunctionTableAccessRoutine,
                           GetModuleBaseRoutine, TranslateAddress, pContext);
    if (ok && walk->debug) {
        dwarf_unwind_log_regs(walk->machine, "dbghelp: caller", &walk->caller);
    }
    return ok;
}


static BOOL
walk_stack(struct mgwhelp_process *process,
           DWORD MachineType,
           dwarf_unwind_machine machine,
           HANDLE hProcess,
           HANDLE hThread,
           LPSTACKFRAME64 StackFrame,
           PVOID ContextRecord,
           PREAD_PROCESS_MEMORY_ROUTINE64 ReadMemoryRoutine,
           PFUNCTION_TABLE_ACCESS_ROUTINE64 FunctionTableAccessRoutine,
           PGET_MODULE_BASE_ROUTINE64 GetModuleBaseRoutine,
           PTRANSLATE_ADDRESS_ROUTINE64 TranslateAddress,
           unsigned mode,
           bool debug)
{
    if (!ReadMemoryRoutine) {
        ReadMemoryRoutine = walk_read_process_memory;
    }

    struct mgwhelp_walk *walk = walk_lookup(process, StackFrame);
    if (walk) {
        walk->debug = debug;
        if (!walk->has_caller) {
            if (debug) {
                OutputDebug("MGWHELP: unwind: walk 0x%I64x: end\n", (DWORD64)(UINT_PTR)walk);
            }
            walk_destroy(process, walk, StackFrame);
            return FALSE;
        }
        walk->regs = walk->caller;
        ++walk->index;
    } else {
        walk = new (std::nothrow) mgwhelp_walk();
        if (!walk) {
            return FALSE;
        }
        walk->owner = StackFrame;
        walk->MachineType = MachineType;
        walk->machine = machine;
        walk->mode = mode;
        walk->debug = debug;
        if (debug) {
            OutputDebug("MGWHELP: unwind: walk 0x%I64x: start, %s\n", (DWORD64)(UINT_PTR)walk,
                        machine == DWARF_UNWIND_I386 ? "i386" : "amd64");
        }
        context_to_regs(machine, ContextRecord, &walk->regs);
        walk->stack_base = walk_stack_base(hProcess, hThread, machine, ReadMemoryRoutine);
        if (debug) {
            OutputDebug("MGWHELP: unwind: stack base 0x%I64x\n", walk->stack_base);
        }
        walk->next = process->walks;
        process->walks = walk;
        StackFrame->Reserved[0] = MGWHELP_WALK_MAGIC;
        StackFrame->Reserved[1] = (DWORD64)(UINT_PTR)walk;
    }

    regs_to_context(machine, &walk->regs, ContextRecord);

    if (debug) {
        char what[64];
        snprintf(what, sizeof what, "walk 0x%" PRIx64 ": frame %u:", (uint64_t)(UINT_PTR)walk,
                 walk->index);
        dwarf_unwind_log_regs(machine, what, &walk->regs);
    }

    walk->has_caller = walk_unwind(walk, hProcess, hThread, ReadMemoryRoutine,
                                   FunctionTableAccessRoutine, GetModuleBaseRoutine,
                                   TranslateAddress, ContextRecord);

    const dwarf_unwind_regs *regs = &walk->regs;
    StackFrame->AddrPC.Offset = regs->r[dwarf_unwind_pc(machine)];
    StackFrame->AddrPC.Mode = AddrModeFlat;
    StackFrame->AddrStack.Offset = regs->r[dwarf_unwind_sp(machine)];
    StackFrame->AddrStack.Mode = AddrModeFlat;
    StackFrame->AddrFrame.Offset = regs->r[dwarf_unwind_fp(machine)];
    StackFrame->AddrFrame.Mode = AddrModeFlat;
    StackFrame->AddrReturn.Offset = 0;
    StackFrame->AddrReturn.Mode = AddrModeFlat;
    ZeroMemory(StackFrame->Params, sizeof StackFrame->Params);
    StackFrame->FuncTableEntry = nullptr;
    StackFrame->Far = FALSE;
    StackFrame->Virtual = TRUE;

    if (walk->has_caller) {
        const dwarf_unwind_regs *caller = &walk->caller;
        StackFrame->AddrReturn.Offset = caller->r[dwarf_unwind_pc(machine)];

        // The arguments, or their home space, above the return address
        DWORD64 Address = caller->r[dwarf_unwind_sp(machine)];
        walk_memory memory = {hProcess, ReadMemoryRoutine};
        for (unsigned i = 0; i < _countof(StackFrame->Params); ++i) {
            if (machine == DWARF_UNWIND_I386) {
                DWORD Param = 0;
                walk_read_memory(&memory, Address + (DWORD64)i * sizeof Param, &Param,
                                 sizeof Param);
                StackFrame->Params[i] = Param;
            } else {
                DWORD64 Param = 0;
                walk_read_memory(&memory, Address + (DWORD64)i * sizeof Param, &Param,
                                 sizeof Param);
                StackFrame->Params[i] = Param;
            }
        }
    }

    return TRUE;
}


static void
walks_destroy(struct mgwhelp_process *process)
{
    while (process->walks) {
        walk_destroy(process, process->walks);
    }
}


static bool walk_debug = false;

static unsigned
walk_get_mode(void)
{
    char value[16];
    DWORD length = GetEnvironmentVariableA("MGWHELP_UNWIND", value, sizeof value);
    if (length == 0 || length >= sizeof value) {
        return MGW_UNWIND_DEFAULT;
    }
    if (_stricmp(value, "false") == 0 || strcmp(value, "0") == 0) {
        return MGW_UNWIND_DBGHELP;
    }
    walk_debug = _stricmp(value, "debug") == 0;
    return MGW_UNWIND_DEFAULT;
}

static unsigned walk_mode = walk_get_mode();

#else

static void
walks_destroy(struct mgwhelp_process *process)
{
}

#endif


BOOL WINAPI
MgwStackWalk64(DWORD MachineType,
               HANDLE hProcess,
               HANDLE hThread,
               LPSTACKFRAME64 StackFrame,
               PVOID ContextRecord,
               PREAD_PROCESS_MEMORY_ROUTINE64 ReadMemoryRoutine,
               PFUNCTION_TABLE_ACCESS_ROUTINE64 FunctionTableAccessRoutine,
               PGET_MODULE_BASE_ROUTINE64 GetModuleBaseRoutine,
               PTRANSLATE_ADDRESS_ROUTINE64 TranslateAddress)
{
#if defined(__i386__) || defined(__x86_64__)
    struct mgwhelp_process *process = mgwhelp_process_lookup(hProcess);
    unsigned mode = process && ContextRecord ? walk_mode : MGW_UNWIND_DBGHELP;
    if (mode != MGW_UNWIND_DBGHELP) {
        if (MachineType == IMAGE_FILE_MACHINE_I386) {
            return walk_stack(process, MachineType, DWARF_UNWIND_I386, hProcess, hThread,
                              StackFrame, ContextRecord, ReadMemoryRoutine,
                              FunctionTableAccessRoutine, GetModuleBaseRoutine, TranslateAddress,
                              mode, walk_debug);
        }
#ifdef _WIN64
        if (MachineType == IMAGE_FILE_MACHINE_AMD64) {
            return walk_stack(process, MachineType, DWARF_UNWIND_AMD64, hProcess, hThread,
                              StackFrame, ContextRecord, ReadMemoryRoutine,
                              FunctionTableAccessRoutine, GetModuleBaseRoutine, TranslateAddress,
                              mode, walk_debug);
        }
#endif
    }
#endif

    return StackWalk64(MachineType, hProcess, hThread, StackFrame, ContextRecord,
                       ReadMemoryRoutine, FunctionTableAccessRoutine, GetModuleBaseRoutine,
                       TranslateAddress);
}


void WINAPI
MgwSetUnwindMode(DWORD Mode)
{
#if defined(__i386__) || defined(__x86_64__)
    walk_mode = Mode;
#endif
}


BOOL WINAPI
MgwSymCleanup(HANDLE hProcess)
{
    struct mgwhelp_process **link;
    struct mgwhelp_process *process;
    struct mgwhelp_module *module;

    link = &processes;
    process = *link;
    while (process) {
        if (process->hProcess == hProcess) {
            walks_destroy(process);

            module = process->modules;
            while (module) {
                struct mgwhelp_module *next = module->next;

                mgwhelp_module_destroy(module);

                module = next;
            }

            *link = process->next;
            free(process);
            break;
        }

        link = &process->next;
        process = *link;
    }

    return SymCleanup(hProcess);
}


static void
mgwhelp_module_unload(HANDLE hProcess, DWORD64 BaseOfDll)
{
    struct mgwhelp_process *process = mgwhelp_process_lookup(hProcess);
    if (!process) {
        return;
    }

    for (struct mgwhelp_module **link = &process->modules; *link; link = &(*link)->next) {
        struct mgwhelp_module *module = *link;
        if (module->Base == BaseOfDll) {
            *link = module->next;
            mgwhelp_module_destroy(module);
            return;
        }
    }
}


BOOL WINAPI
MgwSymUnloadModule64(HANDLE hProcess, DWORD64 BaseOfDll)
{
    mgwhelp_module_unload(hProcess, BaseOfDll);
    return SymUnloadModule64(hProcess, BaseOfDll);
}


BOOL WINAPI
MgwSymUnloadModule(HANDLE hProcess, DWORD_PTR BaseOfDll)
{
    mgwhelp_module_unload(hProcess, BaseOfDll);
    return SymUnloadModule(hProcess, BaseOfDll);
}


/*
 * Replace the bare name DWARF gives a C++ function with the mangled one of the
 * PE symbol at its address, if any, for the namespace and class.  GCC's LTO
 * leaves both, and the linkage name, out of the DWARF.
 */
static void
pe_qualify_name(struct mgwhelp_module *module, DWORD64 Addr, std::string &Name)
{
    std::string SymbolName;
    DWORD64 Displacement = 0;
    if (!module->lpFileBase || !pe_find_symbol(module, Addr, SymbolName, &Displacement) ||
        Displacement != 0 || !is_itanium_mangled(SymbolName.c_str())) {
        return;
    }

    // Identical functions may be folded into one, with the symbols of all, so
    // check that it's the same one.  Operators are mangled as codes.
    size_t Start = Name[0] == '~' ? 1 : 0;
    std::string Identifier = Name.substr(Start, Name.find('<', Start) - Start);
    if (Identifier.compare(0, 8, "operator") != 0 &&
        SymbolName.find(std::to_string(Identifier.size()) + Identifier) == std::string::npos) {
        return;
    }

    // Leave out suffixes, such as .lto_priv.0, .cold, or stdcall's @4, as
    // linkage names in DWARF do
    Name = SymbolName.substr(0, SymbolName.find_first_of(".@"));
}


// Unicode stubs


// From cvconst.h, which MinGW lacks
enum {
    SymTagFunction = 5,
    SymTagPublicSymbol = 10,
};


// Fill in a symbol that DbgHelp didn't find
static void
fill_symbol(PSYMBOL_INFOW Symbol,
            UINT CodePage,
            const std::string &Name,
            const struct mgwhelp_module *module,
            DWORD64 Address,
            ULONG Size,
            ULONG Flags,
            ULONG Tag)
{
    char *demangled = nullptr;
    if (SymGetOptions() & SYMOPT_UNDNAME) {
        demangled = demangle(Name.c_str(), UNDNAME_NAME_ONLY);
    }
    Symbol->NameLen = copy_truncated(Symbol->Name, Symbol->MaxNameLen,
                                     to_wide(CodePage, demangled ? demangled : Name.c_str()));
    free(demangled);

    Symbol->TypeIndex = 0;
    Symbol->Size = Size;
    Symbol->ModBase = module->Base;
    Symbol->Flags = Flags;
    Symbol->Value = 0;
    Symbol->Address = Address;
    Symbol->Register = 0;
    Symbol->Scope = 0;
    Symbol->Tag = Tag;
}


// Whether to ask DbgHelp for what the module's DWARF lacks.  Modules with PDBs
// can have DWARF too, e.g., from the objects of llvm-mingw's CRT.
static bool
dbghelp_has_symbols(HANDLE hProcess, struct mgwhelp_module *module, DWORD64 Address)
{
    return !(module && module->dwarf.has_debug_info) ||
           module_has_pdb(hProcess, module, Address, false);
}


BOOL WINAPI
MgwSymFromAddrW(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFOW Symbol)
{
    // search DWARF symbols first, since we support modules without .debug_aranges
    DWORD64 Offset;
    mgwhelp_module *module = mgwhelp_find_module(hProcess, Address, &Offset);

    if (module && module->dwarf.dbg) {
        struct dwarf_symbol_info info = {};
        if (dwarf_find_symbol(&module->dwarf, Offset, &info)) {
            if (info.unqualified) {
                pe_qualify_name(module, Offset - info.offset_addr, info.functionname);
            }
            fill_symbol(Symbol, CP_UTF8, info.functionname, module, Address - info.offset_addr,
                        info.size, 0, SymTagFunction);
            if (Displacement) {
                *Displacement = info.offset_addr;
            }
            return TRUE;
        }
    }

    std::string symbol_name;
    DWORD64 SymbolDisplacement = 0;

    if (module && module->lpFileBase &&
        pe_find_symbol(module, Offset, symbol_name, &SymbolDisplacement)) {
        // COFF symbols have no size
        fill_symbol(Symbol, CP_ACP, symbol_name, module, Address - SymbolDisplacement, 0, 0,
                    SymTagPublicSymbol);
        if (Displacement) {
            *Displacement = SymbolDisplacement;
        }
        return TRUE;
    }

    // DbgHelp reads PDBs, so must come before DLL exports.  Native DbgHelp
    // resorts to the nearest preceding export by itself, but Wine's doesn't.
    // Modules with DWARF and no PDB are mgwhelp's alone, lest Wine's DbgHelp,
    // which reads DWARF too, hide where mgwhelp fails.
    if (dbghelp_has_symbols(hProcess, module, Address) &&
        SymFromAddrW(hProcess, Address, Displacement, Symbol)) {
        return TRUE;
    }

    if (module && module->lpFileBase &&
        pe_find_export(module, Offset, symbol_name, &SymbolDisplacement)) {
        // The flag lets callers tell apart symbols merely derived from DLL exports
        fill_symbol(Symbol, CP_ACP, symbol_name, module, Address - SymbolDisplacement, 0,
                    SYMFLAG_EXPORT, SymTagPublicSymbol);
        if (Displacement) {
            *Displacement = SymbolDisplacement;
        }
        return TRUE;
    }

    return FALSE;
}


BOOL WINAPI
MgwSymGetLineFromAddrW64(HANDLE hProcess,
                         DWORD64 dwAddr,
                         PDWORD pdwDisplacement,
                         PIMAGEHLP_LINEW64 Line)
{
    DWORD64 Offset;
    mgwhelp_module *module = mgwhelp_find_module(hProcess, dwAddr, &Offset);

    if (module && module->dwarf.has_debug_info) {
        struct dwarf_line_info info = {};
        if (dwarf_find_line(&module->dwarf, Offset, &info)) {
            static wchar_t buf[1024];
            Line->FileName = buf;
            wcsncpy(buf, info.filename.c_str(), _countof(buf));
            buf[_countof(buf) - 1] = L'\0';
            Line->Key = NULL;
            Line->LineNumber = info.line;
            Line->Address = dwAddr - info.offset_addr;

            if (pdwDisplacement) {
                *pdwDisplacement = info.offset_addr;
            }
            return TRUE;
        }

    }

    // As in MgwSymFromAddrW
    if (!dbghelp_has_symbols(hProcess, module, dwAddr)) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }

    return SymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, Line);
}

EXTERN_C DWORD WINAPI
MgwUnDecorateSymbolNameW(PCWSTR DecoratedName,
                         PWSTR UnDecoratedName,
                         DWORD UndecoratedLength,
                         DWORD Flags)
{
    assert(DecoratedName != NULL);

    char *output_buffer = demangle(from_wide(CP_UTF8, DecoratedName).c_str(), Flags);
    if (output_buffer) {
        DWORD len =
            copy_truncated(UnDecoratedName, UndecoratedLength, to_wide(CP_UTF8, output_buffer));
        free(output_buffer);
        return len;
    }

    return UnDecorateSymbolNameW(DecoratedName, UnDecoratedName, UndecoratedLength, Flags);
}


/*
 * Older entry points.  Those without a 64 suffix take 32-bit addresses on
 * 32-bit, but are the same as the others on 64-bit, where the headers define
 * the names of their types and functions as the others'.
 */


DWORD64 WINAPI
MgwSymLoadModule64(HANDLE hProcess,
                   HANDLE hFile,
                   PCSTR ImageName,
                   PCSTR ModuleName,
                   DWORD64 BaseOfDll,
                   DWORD SizeOfDll)
{
    DWORD64 dwRet = SymLoadModule64(hProcess, hFile, ImageName, ModuleName, BaseOfDll, SizeOfDll);
    mgwhelp_module_loaded(hProcess, hFile, ImageName, BaseOfDll, dwRet);
    return dwRet;
}


DWORD_PTR WINAPI
MgwSymLoadModule(HANDLE hProcess,
                 HANDLE hFile,
                 PCSTR ImageName,
                 PCSTR ModuleName,
                 DWORD_PTR BaseOfDll,
                 DWORD SizeOfDll)
{
    DWORD_PTR dwRet = SymLoadModule(hProcess, hFile, ImageName, ModuleName, BaseOfDll, SizeOfDll);
    mgwhelp_module_loaded(hProcess, hFile, ImageName, BaseOfDll, dwRet);
    return dwRet;
}


template <typename Address, typename Symbol>
static BOOL
get_sym_from_addr(HANDLE hProcess, Address dwAddr, Address *pdwDisplacement, Symbol *pSymbol)
{
    std::vector<char> buffer(sizeof(SYMBOL_INFO) + pSymbol->MaxNameLength);
    PSYMBOL_INFO pInfo = (PSYMBOL_INFO)buffer.data();
    pInfo->SizeOfStruct = sizeof *pInfo;
    pInfo->MaxNameLen = pSymbol->MaxNameLength;
    DWORD64 Displacement = 0;
    if (!MgwSymFromAddr(hProcess, dwAddr, &Displacement, pInfo)) {
        return FALSE;
    }

    pSymbol->Address = (Address)pInfo->Address;
    pSymbol->Size = pInfo->Size;
    pSymbol->Flags = pInfo->Flags;
    copy_truncated(pSymbol->Name, pSymbol->MaxNameLength, std::string(pInfo->Name));
    if (pdwDisplacement) {
        *pdwDisplacement = (Address)Displacement;
    }
    return TRUE;
}


BOOL WINAPI
MgwSymGetSymFromAddr64(HANDLE hProcess,
                       DWORD64 qwAddr,
                       PDWORD64 pdwDisplacement,
                       PIMAGEHLP_SYMBOL64 Symbol)
{
    return get_sym_from_addr(hProcess, qwAddr, pdwDisplacement, Symbol);
}


BOOL WINAPI
MgwSymGetSymFromAddr(HANDLE hProcess,
                     DWORD_PTR dwAddr,
                     PDWORD_PTR pdwDisplacement,
                     PIMAGEHLP_SYMBOL Symbol)
{
    return get_sym_from_addr(hProcess, dwAddr, pdwDisplacement, Symbol);
}


BOOL WINAPI
MgwSymGetLineFromAddr(HANDLE hProcess,
                      DWORD_PTR dwAddr,
                      PDWORD pdwDisplacement,
                      PIMAGEHLP_LINE Line)
{
    IMAGEHLP_LINE64 Line64;
    ZeroMemory(&Line64, sizeof Line64);
    Line64.SizeOfStruct = sizeof Line64;
    if (!MgwSymGetLineFromAddr64(hProcess, dwAddr, pdwDisplacement, &Line64)) {
        return FALSE;
    }

    Line->Key = Line64.Key;
    Line->LineNumber = Line64.LineNumber;
    Line->FileName = Line64.FileName;
    Line->Address = (DWORD_PTR)Line64.Address;
    return TRUE;
}


// What Microsoft's SymUnDName64 gives for MSVC's names
static BOOL
undecorate_name_only(PCSTR Name, PSTR UnDecName, DWORD UnDecNameLength)
{
    return MgwUnDecorateSymbolName(Name, UnDecName, UnDecNameLength, UNDNAME_NAME_ONLY) != 0;
}


BOOL WINAPI
MgwSymUnDName64(PIMAGEHLP_SYMBOL64 sym, PSTR UnDecName, DWORD UnDecNameLength)
{
    if (is_itanium_mangled(sym->Name)) {
        return undecorate_name_only(sym->Name, UnDecName, UnDecNameLength);
    }
    return SymUnDName64(sym, UnDecName, UnDecNameLength);
}


BOOL WINAPI
MgwSymUnDName(PIMAGEHLP_SYMBOL sym, PSTR UnDecName, DWORD UnDecNameLength)
{
    if (is_itanium_mangled(sym->Name)) {
        return undecorate_name_only(sym->Name, UnDecName, UnDecNameLength);
    }
    return SymUnDName(sym, UnDecName, UnDecNameLength);
}
