/*
 * Copyright 2013-2015 Jose Fonseca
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

#include <string>

#include <stdbool.h>

#include <dwarf.h>
#include <libdwarf.h>

#include <vector>


#ifdef __cplusplus
extern "C" {
#endif


struct dwarf_symbol_info {
    std::string functionname;
    // whether functionname has no namespace or class, for lack of a linkage name
    // or DIEs that tell whether there's one
    bool unqualified;
    unsigned int offset_addr;
    // of the function's range that holds the address
    unsigned int size;
};

struct dwarf_line_info {
    std::wstring filename;
    unsigned int line = 0;
    unsigned int offset_addr;
};

struct dwarf_range {
    Dwarf_Addr low;
    Dwarf_Addr high;
};

// The rows of a line table, each up to the next one of its sequence
struct dwarf_line_span {
    Dwarf_Addr low;
    Dwarf_Addr high;
    Dwarf_Unsigned line;
    Dwarf_Unsigned file;
};

// An address range of a function, which is an instance of the subprogram DIE
// at die_offset
struct dwarf_func {
    Dwarf_Addr low;
    Dwarf_Addr high;
    Dwarf_Off die_offset;
};

// A namespace or class, whose DIE is at begin, and its descendants before end
struct dwarf_scope {
    Dwarf_Off begin;
    Dwarf_Off end;
};

struct dwarf_cu {
    Dwarf_Off die_offset = 0;
    Dwarf_Addr base = 0;
    bool has_ranges = false;
    std::vector<dwarf_range> ranges;

    bool lines_loaded = false;
    Dwarf_Unsigned line_version = 0;
    std::vector<dwarf_line_span> lines;
    std::vector<std::string> files;

    bool funcs_loaded = false;
    // Sorted by low, with the highest high up to each
    std::vector<dwarf_func> funcs;
    std::vector<Dwarf_Addr> funcs_max_high;
    // Sorted by begin, so outer ones come before those inside them
    std::vector<dwarf_scope> scopes;
};

struct dwarf_fde_list {
    Dwarf_Cie *cies = nullptr;
    Dwarf_Signed cie_count = 0;
    Dwarf_Fde *fdes = nullptr;
    Dwarf_Signed fde_count = 0;
};

struct dwarf_module {
    Dwarf_Debug dbg = nullptr;

    // Whether there is debug information, rather than only call frame
    // information (e.g., .eh_frame alone, in a module with a PDB)
    bool has_debug_info = false;

    bool cus_loaded = false;
    std::vector<dwarf_cu> cus;

    // Call frame information, from .eh_frame and .debug_frame
    bool fdes_loaded = false;
    dwarf_fde_list eh_frame;
    dwarf_fde_list debug_frame;
};

bool
dwarf_find_symbol(dwarf_module *dwarf, Dwarf_Addr addr, struct dwarf_symbol_info *info);

bool
dwarf_find_line(dwarf_module *dwarf, Dwarf_Addr addr, struct dwarf_line_info *info);

#ifdef __cplusplus
}
#endif
