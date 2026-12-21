/*
 * Copyright 2012 Jose Fonseca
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


#include "libdwarf_private.h"
#include "dwarf_pe.h"

#include <assert.h>
#include <stdlib.h>

#include <windows.h>

#include <string>
#include <vector>

#include "dwarf.h"
#include "libdwarf.h"
#include "dwarf_base_types.h"
#include "dwarf_opaque.h"  // for Dwarf_Debug_s

#include "outdbg.h"
#include "paths.h"


typedef struct pe_access_object_s {
    HANDLE hFileMapping;
    SIZE_T nFileSize;
    union {
        PBYTE lpFileBase;
        PIMAGE_DOS_HEADER pDosHeader;
    };
    PIMAGE_NT_HEADERS pNtHeaders;
    PIMAGE_SECTION_HEADER Sections;
    PIMAGE_SYMBOL pSymbolTable;
    PSTR pStringTable;
    // Names of the sections, NUL-terminated
    char (*SectionNames)[IMAGE_SIZEOF_SHORT_NAME + 1];
    // For a separate debug file, the image, whose sections it has only the
    // headers of (e.g., .eh_frame, with objcopy --only-keep-debug)
    struct pe_access_object_s *pImage;
} pe_access_object_t;


static void
pe_free(pe_access_object_t *pe_obj)
{
    if (pe_obj->pImage) {
        pe_free(pe_obj->pImage);
    }
    UnmapViewOfFile(pe_obj->lpFileBase);
    CloseHandle(pe_obj->hFileMapping);
    free(pe_obj->SectionNames);
    free(pe_obj);
}


static const char *
pe_section_name(pe_access_object_t *pe_obj, WORD i)
{
    const char *name = pe_obj->SectionNames[i];
    if (name[0] == '/') {
        return &pe_obj->pStringTable[atoi(&name[1])];
    }
    if (strcmp(name, ".eh_fram") == 0) {
        // Truncated without a string table, as by strip or lld
        return ".eh_frame";
    }
    return name;
}


// The header of the section that holds the data of the i-th section, in
// pe_obj or its image, if any does
static PIMAGE_SECTION_HEADER
pe_section_data(pe_access_object_t *pe_obj, WORD i, pe_access_object_t **owner)
{
    PIMAGE_SECTION_HEADER pSection = pe_obj->Sections + i;
    if (pSection->PointerToRawData && pSection->SizeOfRawData) {
        *owner = pe_obj;
        return pSection;
    }
    pe_access_object_t *pImage = pe_obj->pImage;
    if (pImage) {
        const char *name = pe_section_name(pe_obj, i);
        for (WORD j = 0; j < pImage->pNtHeaders->FileHeader.NumberOfSections; ++j) {
            if (strcmp(pe_section_name(pImage, j), name) == 0) {
                return pe_section_data(pImage, j, owner);
            }
        }
    }
    return NULL;
}


static int
pe_get_section_info(void *obj,
                    Dwarf_Unsigned section_index,
                    Dwarf_Obj_Access_Section_a *return_section,
                    int *error)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;

    return_section->as_addr = 0;
    if (section_index == 0) {
        /* Non-elf object formats must honor elf convention that pSection index
         * is always empty. */
        return_section->as_size = 0;
        return_section->as_name = "";
    } else {
        WORD i = (WORD)(section_index - 1);
        PIMAGE_SECTION_HEADER pSection = pe_obj->Sections + i;
        // .eh_frame's pc-relative pointers need it
        return_section->as_addr = PEGetImageBase(pe_obj->lpFileBase) + pSection->VirtualAddress;
        pe_access_object_t *owner = NULL;
        PIMAGE_SECTION_HEADER pData = pe_section_data(pe_obj, i, &owner);
        if (!pData) {
            return_section->as_size = 0;
        } else if (pData->Misc.VirtualSize < pData->SizeOfRawData) {
            return_section->as_size = pData->Misc.VirtualSize;
        } else {
            return_section->as_size = pData->SizeOfRawData;
        }
        return_section->as_name = pe_section_name(pe_obj, i);
    }
    return_section->as_type = 0;
    return_section->as_flags = 0;
    return_section->as_offset = 0;
    return_section->as_link = 0;
    return_section->as_info = 0;
    return_section->as_addralign = 0;
    return_section->as_entrysize = 0;

    return DW_DLV_OK;
}


static Dwarf_Small
pe_get_byte_order(void *obj)
{
    return DW_END_little;
}


static Dwarf_Small
pe_get_length_pointer_size(void *obj)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    PIMAGE_OPTIONAL_HEADER pOptionalHeader = &pe_obj->pNtHeaders->OptionalHeader;

    switch (pOptionalHeader->Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        return 4;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        return 8;
    default:
        return 0;
    }
}


static Dwarf_Unsigned
pe_get_filesize(void* obj)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    return pe_obj->nFileSize;
}


static Dwarf_Unsigned
pe_get_section_count(void *obj)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    PIMAGE_FILE_HEADER pFileHeader = &pe_obj->pNtHeaders->FileHeader;
    return pFileHeader->NumberOfSections + 1;
}


static int
pe_load_section(void *obj, Dwarf_Unsigned section_index, Dwarf_Small **return_data, int *error)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    if (section_index == 0) {
        return DW_DLV_NO_ENTRY;
    } else {
        pe_access_object_t *owner = NULL;
        PIMAGE_SECTION_HEADER pData = pe_section_data(pe_obj, (WORD)(section_index - 1), &owner);
        if (!pData) {
            return DW_DLV_NO_ENTRY;
        }
        *return_data = owner->lpFileBase + pData->PointerToRawData;
        return DW_DLV_OK;
    }
}


static const Dwarf_Obj_Access_Methods_a pe_methods = {
    pe_get_section_info,
    pe_get_byte_order,
    pe_get_length_pointer_size,
    pe_get_length_pointer_size,
    pe_get_filesize,
    pe_get_section_count,
    pe_load_section,
    NULL  // om_relocate_a_section
};


static int
pe_init(HANDLE hFile,
        const wchar_t *image,
        pe_access_object_t *pImage,
        Dwarf_Handler errhand,
        Dwarf_Ptr errarg,
        Dwarf_Debug *ret_dbg,
        Dwarf_Error *error)
{
    int res = DW_DLV_ERROR;
    pe_access_object_t *pe_obj;
    DWORD dwFileSizeHi;
    DWORD dwFileSizeLo;
    Dwarf_Unsigned section_count;

    /* Initialize the internal struct */
    pe_obj = (pe_access_object_t *)calloc(1, sizeof *pe_obj);
    if (!pe_obj) {
        goto no_internals;
    }
    pe_obj->pImage = pImage;

    pe_obj->hFileMapping = CreateFileMapping(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!pe_obj->hFileMapping) {
        goto no_file_mapping;
    }

    pe_obj->lpFileBase = (PBYTE)MapViewOfFile(pe_obj->hFileMapping, FILE_MAP_READ, 0, 0, 0);
    if (!pe_obj->lpFileBase) {
        goto no_view_of_file;
    }

    dwFileSizeHi = 0;
    dwFileSizeLo = GetFileSize(hFile, &dwFileSizeHi);
    pe_obj->nFileSize = dwFileSizeLo;
#ifdef _WIN64
    pe_obj->nFileSize |= (SIZE_T)dwFileSizeHi << 32;
#else
    assert(dwFileSizeHi == 0);
#endif

    if (pe_obj->nFileSize < sizeof *pe_obj->pDosHeader ||
        pe_obj->pDosHeader->e_magic != IMAGE_DOS_SIGNATURE) {
        OutputDebug("MGWHELP: %ls - not a PE image\n", image);
        goto no_intfc;
    }
    if ((SIZE_T)pe_obj->pDosHeader->e_lfanew + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) >
        pe_obj->nFileSize) {
        OutputDebug("MGWHELP: %ls - not a PE image\n", image);
        goto no_intfc;
    }
    pe_obj->pNtHeaders = (PIMAGE_NT_HEADERS)(pe_obj->lpFileBase + pe_obj->pDosHeader->e_lfanew);
    if (pe_obj->pNtHeaders->Signature != IMAGE_NT_SIGNATURE) {
        OutputDebug("MGWHELP: %ls - not a PE image\n", image);
        goto no_intfc;
    }
    pe_obj->Sections = (PIMAGE_SECTION_HEADER)((PBYTE)pe_obj->pNtHeaders + sizeof(DWORD) +
                                               sizeof(IMAGE_FILE_HEADER) +
                                               pe_obj->pNtHeaders->FileHeader.SizeOfOptionalHeader);
    pe_obj->pSymbolTable =
        (PIMAGE_SYMBOL)(pe_obj->lpFileBase + pe_obj->pNtHeaders->FileHeader.PointerToSymbolTable);
    if (pe_obj->pNtHeaders->FileHeader.PointerToSymbolTable +
            pe_obj->pNtHeaders->FileHeader.NumberOfSymbols * sizeof pe_obj->pSymbolTable[0] >
        pe_obj->nFileSize) {
        OutputDebug("MGWHELP: %ls - symbol table extends beyond image size\n", image);
        goto no_intfc;
    }

    pe_obj->pStringTable =
        (PSTR)&pe_obj->pSymbolTable[pe_obj->pNtHeaders->FileHeader.NumberOfSymbols];

    pe_obj->SectionNames = (char(*)[IMAGE_SIZEOF_SHORT_NAME + 1])calloc(
        pe_obj->pNtHeaders->FileHeader.NumberOfSections + 1, sizeof pe_obj->SectionNames[0]);
    if (!pe_obj->SectionNames) {
        goto no_intfc;
    }
    for (WORD i = 0; i < pe_obj->pNtHeaders->FileHeader.NumberOfSections; ++i) {
        memcpy(pe_obj->SectionNames[i], pe_obj->Sections[i].Name, IMAGE_SIZEOF_SHORT_NAME);
    }

    // https://sourceware.org/gdb/onlinedocs/gdb/Separate-Debug-Files.html
    section_count = pe_get_section_count(pe_obj);
    for (Dwarf_Unsigned section_index = 0; section_index < section_count; ++section_index) {
        Dwarf_Obj_Access_Section_a doas;
        memset(&doas, 0, sizeof doas);
        int err = 0;
        pe_get_section_info(pe_obj, section_index, &doas, &err);
        if (!doas.as_size) {
            continue;
        }

        if (strcmp(doas.as_name, ".gnu_debuglink") == 0) {
            Dwarf_Small *data;
            if (DW_DLV_OK != pe_load_section(pe_obj, section_index, &data, &err)) {
                continue;
            }
            // debuglink is an ASCII filename from the .gnu_debuglink DWARF section
            const char *debuglink = (const char *)data;
            int wlen = MultiByteToWideChar(CP_UTF8, 0, debuglink, -1, nullptr, 0);
            if (wlen <= 0) {
                continue;
            }
            std::vector<wchar_t> wbuf(wlen);
            MultiByteToWideChar(CP_UTF8, 0, debuglink, -1, wbuf.data(), wlen);
            std::wstring wDebuglink(wbuf.data());

            std::vector<std::wstring> debugSearchDirs;

            // Search on the image directory
            const wchar_t *pImageSep = getSeparatorW(image);
            std::wstring imageDir;
            if (pImageSep) {
                imageDir.append(image, pImageSep);
            }
            debugSearchDirs.emplace_back(imageDir);

            // Then search on a .debug subdirectory
            imageDir.append(L".debug\\");
            debugSearchDirs.emplace_back(imageDir);

            HANDLE hFile = INVALID_HANDLE_VALUE;
            for (auto const &debugSearchDir : debugSearchDirs) {
                std::wstring debugImage(debugSearchDir);
                debugImage.append(wDebuglink);
                const wchar_t *debugImageStr = debugImage.c_str();
                hFile = CreateFileW(debugImageStr, GENERIC_READ, FILE_SHARE_READ, NULL,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
                if (hFile == INVALID_HANDLE_VALUE) {
                    OutputDebug("MGWHELP: %ls - not found\n", debugImageStr);
                } else {
                    res = pe_init(hFile, debugImageStr, pe_obj, errhand, errarg, ret_dbg, error);
                    CloseHandle(hFile);
                    if (res == DW_DLV_OK) {
                        // The debug file's object owns this one now
                        return res;
                    }
                    break;
                }
            }

            break;
        }
    }

    if (res != DW_DLV_OK) {
        Dwarf_Obj_Access_Interface_a *intfc;

        /* Initialize the interface struct */
        intfc = (Dwarf_Obj_Access_Interface_a *)calloc(1, sizeof *intfc);
        if (!intfc) {
            goto no_intfc;
        }
        intfc->ai_object = pe_obj;
        intfc->ai_methods = &pe_methods;

        // GCC 7 emits abbreviations with DW_AT_object_pointer twice, which
        // libdwarf otherwise rejects, losing all the DWARF.  The check guards
        // against crafted binaries, which aren't a concern here.
        dwarf_library_allow_dup_attr(TRUE);

        res = dwarf_object_init_b(intfc, errhand, errarg, DW_GROUPNUMBER_ANY, ret_dbg, error);
        if (res == DW_DLV_OK) {
            return res;
        }

        // Warn if no symbols found, yet this looks like a PE file generated by
        // MinGW.
        // See also http://reverseengineering.stackexchange.com/a/1826
        PIMAGE_OPTIONAL_HEADER pOptionalHeader;
        pOptionalHeader = &pe_obj->pNtHeaders->OptionalHeader;
        if (pOptionalHeader->MajorLinkerVersion == 2 && pOptionalHeader->MinorLinkerVersion >= 21) {
            OutputDebug("MGWHELP: %ls - no dwarf symbols\n", image);
        }

        free(intfc);
    }

no_intfc:
    UnmapViewOfFile(pe_obj->lpFileBase);
no_view_of_file:
    CloseHandle(pe_obj->hFileMapping);
no_file_mapping:
    free(pe_obj->SectionNames);
    free(pe_obj);
no_internals:
    return res;
}


int
mgwhelp_dwarf_pe_init(HANDLE hFile,
                      const wchar_t *image,
                      Dwarf_Handler errhand,
                      Dwarf_Ptr errarg,
                      Dwarf_Debug *ret_dbg,
                      Dwarf_Error *error)
{
    return pe_init(hFile, image, NULL, errhand, errarg, ret_dbg, error);
}


int
dwarf_pe_finish(Dwarf_Debug dbg, Dwarf_Error *error)
{
    Dwarf_Obj_Access_Interface_a *intfc = dbg->de_obj_file;
    pe_access_object_t *pe_obj = (pe_access_object_t *)intfc->ai_object;
    if (error) {
        *error = nullptr;
    }
    // libdwarf refers to the sections' names and data until then
    int res = dwarf_object_finish(dbg);
    free(intfc);
    pe_free(pe_obj);
    return res;
}


/* We must use a memory map of the file, not read memory directly, as the
 * value of ImageBase in memory changes.
 */
DWORD64
PEGetImageBase(PBYTE lpFileBase)
{
    PIMAGE_DOS_HEADER pDosHeader;
    PIMAGE_NT_HEADERS pNtHeaders;
    PIMAGE_OPTIONAL_HEADER pOptionalHeader;
    PIMAGE_OPTIONAL_HEADER32 pOptionalHeader32;
    PIMAGE_OPTIONAL_HEADER64 pOptionalHeader64;
    DWORD64 ImageBase = 0;

    pDosHeader = (PIMAGE_DOS_HEADER)lpFileBase;

    pNtHeaders = (PIMAGE_NT_HEADERS)(lpFileBase + pDosHeader->e_lfanew);

    pOptionalHeader = &pNtHeaders->OptionalHeader;
    pOptionalHeader32 = (PIMAGE_OPTIONAL_HEADER32)pOptionalHeader;
    pOptionalHeader64 = (PIMAGE_OPTIONAL_HEADER64)pOptionalHeader;

    switch (pOptionalHeader->Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        ImageBase = pOptionalHeader32->ImageBase;
        break;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        ImageBase = pOptionalHeader64->ImageBase;
        break;
    default:
        assert(0);
    }

    return ImageBase;
}
