/*
 * Copyright 2013-2015 Jose Fonseca
 * Copyright 2009 Kai Wang
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 *
 * Based on elftoolchain-0.6.1/addr2line/addr2line.c
 */



#include "dwarf_find.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <utility>

#include "dwarf.h"
#include "libdwarf.h"
#include "outdbg.h"


/*
 * libdwarf aborts on errors when given no Dwarf_Error to return them in, so
 * every call gets one of these, which frees the error, if any.
 */
class Error
{
public:
    explicit Error(Dwarf_Debug dbg) : dbg(dbg) {}
    ~Error() { reset(); }
    Error(const Error &) = delete;
    Error &operator=(const Error &) = delete;

    operator Dwarf_Error *()
    {
        reset();
        return &error;
    }

private:
    void reset()
    {
        if (error) {
            dwarf_dealloc_error(dbg, error);
            error = nullptr;
        }
    }

    Dwarf_Debug dbg;
    Dwarf_Error error = nullptr;
};


class Die
{
public:
    Die() = default;
    ~Die() { reset(); }
    Die(const Die &) = delete;
    Die &operator=(const Die &) = delete;
    Die(Die &&other) noexcept : die(other.die) { other.die = nullptr; }
    Die &operator=(Die &&other) noexcept
    {
        std::swap(die, other.die);
        return *this;
    }

    operator Dwarf_Die() const { return die; }

    Dwarf_Die *out()
    {
        reset();
        return &die;
    }

private:
    void reset()
    {
        if (die) {
            dwarf_dealloc_die(die);
            die = nullptr;
        }
    }

    Dwarf_Die die = nullptr;
};


class Attribute
{
public:
    Attribute() = default;
    ~Attribute()
    {
        if (attr) {
            dwarf_dealloc_attribute(attr);
        }
    }
    Attribute(const Attribute &) = delete;
    Attribute &operator=(const Attribute &) = delete;

    operator Dwarf_Attribute() const { return attr; }
    Dwarf_Attribute *out() { return &attr; }

private:
    Dwarf_Attribute attr = nullptr;
};


static bool
getudata(Dwarf_Debug dbg, Dwarf_Die die, Dwarf_Half attrnum, Dwarf_Unsigned *value)
{
    Error error(dbg);
    Attribute attr;
    return dwarf_attr(die, attrnum, attr.out(), error) == DW_DLV_OK &&
           dwarf_formudata(attr, value, error) == DW_DLV_OK;
}


/*
 * Address ranges.  Those that start at 0 are of code that the linker
 * discarded (e.g., with --gc-sections), so they're left out.
 */

static void
add_range(std::vector<dwarf_range> &ranges, Dwarf_Addr low, Dwarf_Addr high)
{
    if (low && high > low) {
        ranges.push_back({low, high});
    }
}

static int
getlowhighpc(Dwarf_Die die, Dwarf_Addr *lowpc_out, Dwarf_Addr *highpc_out, Dwarf_Error *error)
{
    Dwarf_Addr hipc = 0;
    int res = 0;
    Dwarf_Half form = 0;
    enum Dwarf_Form_Class formclass = DW_FORM_CLASS_UNKNOWN;

    res = dwarf_lowpc(die, lowpc_out, error);
    if (res == DW_DLV_OK) {
        res = dwarf_highpc_b(die, &hipc, &form, &formclass, error);
        if (res == DW_DLV_OK) {
            if (formclass == DW_FORM_CLASS_CONSTANT) {
                hipc += *lowpc_out;
            }
            *highpc_out = hipc;
            return DW_DLV_OK;
        }
    }
    return DW_DLV_NO_ENTRY;
}

/*
 * DWARF 2-4 .debug_ranges.  Entries are relative to the base address, which is
 * the compilation unit's DW_AT_low_pc until a base address selection entry
 * changes it.
 */
static int
record_range(Dwarf_Debug dbg,
             Dwarf_Die die,
             Dwarf_Unsigned rangesoffset,
             Dwarf_Addr base,
             std::vector<dwarf_range> &ranges)
{
    Error error(dbg);
    Dwarf_Ranges *rangesbuf = nullptr;
    Dwarf_Signed count = 0;
    int res = dwarf_get_ranges_b(dbg, rangesoffset, die, nullptr, &rangesbuf, &count, nullptr,
                                 error);
    if (res != DW_DLV_OK) {
        return res;
    }
    for (Dwarf_Signed i = 0; i < count; ++i) {
        const Dwarf_Ranges *cur = rangesbuf + i;
        switch (cur->dwr_type) {
        case DW_RANGES_ENTRY:
            add_range(ranges, cur->dwr_addr1 + base, cur->dwr_addr2 + base);
            break;
        case DW_RANGES_ADDRESS_SELECTION:
            base = cur->dwr_addr2;
            break;
        default:
            break;
        }
    }
    dwarf_dealloc_ranges(dbg, rangesbuf, count);
    return DW_DLV_OK;
}

/*
 * DWARF 5 .debug_rnglists, referred to by offset, or by index
 * (DW_FORM_rnglistx).  libdwarf applies base addresses itself.
 */
static int
record_rnglist(Dwarf_Debug dbg,
               Dwarf_Attribute attr,
               Dwarf_Half form,
               Dwarf_Unsigned attrvalue,
               std::vector<dwarf_range> &ranges)
{
    Error error(dbg);
    Dwarf_Unsigned entries_count = 0;
    Dwarf_Unsigned global_offset_of_rle_set = 0;
    Dwarf_Rnglists_Head rnglhead = nullptr;
    int res = dwarf_rnglists_get_rle_head(attr, form, attrvalue, &rnglhead, &entries_count,
                                          &global_offset_of_rle_set, error);
    if (res != DW_DLV_OK) {
        return res;
    }
    for (Dwarf_Unsigned i = 0; i < entries_count; ++i) {
        unsigned entrylen = 0;
        unsigned code = 0;
        Dwarf_Unsigned rawlowpc = 0;
        Dwarf_Unsigned rawhighpc = 0;
        Dwarf_Bool debug_addr_unavailable = FALSE;
        Dwarf_Unsigned lowpc = 0;
        Dwarf_Unsigned highpc = 0;
        res = dwarf_get_rnglists_entry_fields_a(rnglhead, i, &entrylen, &code, &rawlowpc,
                                                &rawhighpc, &debug_addr_unavailable, &lowpc,
                                                &highpc, error);
        if (res != DW_DLV_OK || code == DW_RLE_end_of_list) {
            break;
        }
        if (code == DW_RLE_base_addressx || code == DW_RLE_base_address ||
            debug_addr_unavailable) {
            continue;
        }
        add_range(ranges, lowpc, highpc);
    }
    dwarf_dealloc_rnglists_head(rnglhead);
    return DW_DLV_OK;
}

/*
 * The address ranges of a compilation unit, function, inlined function or
 * lexical block, from DW_AT_low_pc/DW_AT_high_pc, or else DW_AT_ranges.
 * Returns false if it has neither, or they can't be read.
 */
static bool
record_die(Dwarf_Debug dbg, Dwarf_Die die, Dwarf_Addr cu_base, std::vector<dwarf_range> &ranges)
{
    Error error(dbg);

    Dwarf_Addr lowpc = 0;
    Dwarf_Addr highpc = 0;
    if (getlowhighpc(die, &lowpc, &highpc, error) == DW_DLV_OK) {
        add_range(ranges, lowpc, highpc);
        return true;
    }

    Attribute attr;
    if (dwarf_attr(die, DW_AT_ranges, attr.out(), error) != DW_DLV_OK) {
        return false;
    }

    Dwarf_Half form = 0;
    Dwarf_Unsigned attrvalue = 0;
    if (dwarf_whatform(attr, &form, error) != DW_DLV_OK) {
        return false;
    }
    int res;
    if (form == DW_FORM_sec_offset) {
        Dwarf_Off offset = 0;
        res = dwarf_global_formref(attr, &offset, error);
        attrvalue = offset;
    } else {
        // DW_FORM_rnglistx, or DWARF 2-3's DW_FORM_data4/8
        res = dwarf_formudata(attr, &attrvalue, error);
    }
    if (res != DW_DLV_OK) {
        return false;
    }

    Dwarf_Half version = 0;
    Dwarf_Half offset_size = 0;
    if (dwarf_get_version_of_die(die, &version, &offset_size) != DW_DLV_OK) {
        return false;
    }

    if (version <= 4) {
        res = record_range(dbg, die, attrvalue, cu_base, ranges);
    } else {
        res = record_rnglist(dbg, attr, form, attrvalue, ranges);
    }
    return res == DW_DLV_OK;
}

static bool
ranges_contain(const std::vector<dwarf_range> &ranges, Dwarf_Addr addr, Dwarf_Addr *low)
{
    for (const dwarf_range &range : ranges) {
        if (range.low <= addr && addr < range.high) {
            *low = range.low;
            return true;
        }
    }
    return false;
}


/*
 * The compilation units and their address ranges, read once, so that neither
 * .debug_aranges, which Clang doesn't emit, nor the ranges' hull, which may
 * span other units' code, is needed.
 */
static void
read_cus(dwarf_module *dwarf)
{
    Dwarf_Debug dbg = dwarf->dbg;
    Error error(dbg);

    while (true) {
        Die cu_die;
        Dwarf_Unsigned cu_header_length = 0;
        Dwarf_Half version_stamp = 0;
        Dwarf_Unsigned abbrev_offset = 0;
        Dwarf_Half address_size = 0;
        Dwarf_Half offset_size = 0;
        Dwarf_Half extension_size = 0;
        Dwarf_Sig8 signature;
        Dwarf_Unsigned typeoffset = 0;
        Dwarf_Unsigned next_cu_header = 0;
        Dwarf_Half header_cu_type = 0;
        memset(&signature, 0, sizeof signature);
        if (dwarf_next_cu_header_e(dbg, TRUE, cu_die.out(), &cu_header_length, &version_stamp,
                                   &abbrev_offset, &address_size, &offset_size, &extension_size,
                                   &signature, &typeoffset, &next_cu_header, &header_cu_type,
                                   error) != DW_DLV_OK) {
            break;
        }

        dwarf_cu cu;
        if (dwarf_dieoffset(cu_die, &cu.die_offset, error) != DW_DLV_OK) {
            continue;
        }
        Dwarf_Addr lowpc = 0;
        if (dwarf_lowpc(cu_die, &lowpc, error) == DW_DLV_OK) {
            cu.base = lowpc;
        }
        cu.has_ranges = record_die(dbg, cu_die, cu.base, cu.ranges);
        dwarf->cus.push_back(std::move(cu));
    }
}

/*
 * Loading is marked done only once it is, so that running out of memory midway
 * (std::bad_alloc) leaves it to be done again.  libdwarf frees what it was
 * left with when the module is closed.
 */
static void
create_aranges(dwarf_module *dwarf)
{
    if (!dwarf->cus_loaded) {
        dwarf->cus.clear();
        read_cus(dwarf);
        dwarf->cus_loaded = true;
    }
}

/*
 * Calls func on the compilation units that may hold addr: first those whose
 * ranges do, then those without address attributes, until it returns true.
 * Units whose ranges were all discarded hold no code.
 */
template <typename Func>
static bool
for_each_cu(dwarf_module *dwarf, Dwarf_Addr addr, Func func)
{
    create_aranges(dwarf);

    for (dwarf_cu &cu : dwarf->cus) {
        Dwarf_Addr low;
        if (ranges_contain(cu.ranges, addr, &low) && func(cu)) {
            return true;
        }
    }
    for (dwarf_cu &cu : dwarf->cus) {
        if (!cu.has_ranges && func(cu)) {
            return true;
        }
    }
    return false;
}


/*
 * The line table, read once per compilation unit.  Rows can only be compared
 * with those of the same sequence, as sequences need not be in address order,
 * so each row becomes a span up to the next row of its sequence, and the spans
 * are sorted.  Sequences at address 0 are of code the linker discarded.
 */
static void
read_lines(Dwarf_Debug dbg, dwarf_cu &cu)
{
    Error error(dbg);

    Die cu_die;
    if (dwarf_offdie_b(dbg, cu.die_offset, TRUE, cu_die.out(), error) != DW_DLV_OK) {
        return;
    }

    Dwarf_Unsigned version = 0;
    Dwarf_Small table_count = 0;
    Dwarf_Line_Context context = nullptr;
    if (dwarf_srclines_b(cu_die, &version, &table_count, &context, error) != DW_DLV_OK) {
        return;
    }

    Dwarf_Line *linebuf = nullptr;
    Dwarf_Signed linecount = 0;
    if (table_count == 1 &&
        dwarf_srclines_from_linecontext(context, &linebuf, &linecount, error) == DW_DLV_OK) {
        cu.line_version = version;

        bool in_sequence = false;
        Dwarf_Addr sequence_addr = 0;
        dwarf_line_span prev = {};
        for (Dwarf_Signed i = 0; i < linecount; ++i) {
            Dwarf_Addr lineaddr = 0;
            Dwarf_Bool end_sequence = FALSE;
            if (dwarf_lineaddr(linebuf[i], &lineaddr, error) != DW_DLV_OK ||
                dwarf_lineendsequence(linebuf[i], &end_sequence, error) != DW_DLV_OK) {
                break;
            }

            if (in_sequence && lineaddr > prev.low && sequence_addr) {
                prev.high = lineaddr;
                cu.lines.push_back(prev);
            }

            if (end_sequence) {
                in_sequence = false;
                continue;
            }
            if (!in_sequence) {
                in_sequence = true;
                sequence_addr = lineaddr;
            }

            Dwarf_Unsigned lineno = 0;
            Dwarf_Unsigned fileno = 0;
            dwarf_lineno(linebuf[i], &lineno, error);
            dwarf_line_srcfileno(linebuf[i], &fileno, error);
            prev = {lineaddr, 0, lineno, fileno};
        }

        std::stable_sort(cu.lines.begin(), cu.lines.end(),
                         [](const dwarf_line_span &a, const dwarf_line_span &b) {
                             return a.low < b.low;
                         });
    }
    dwarf_srclines_dealloc_b(context);

    char **srcfiles = nullptr;
    Dwarf_Signed filecount = 0;
    if (dwarf_srcfiles(cu_die, &srcfiles, &filecount, error) == DW_DLV_OK) {
        for (Dwarf_Signed i = 0; i < filecount; ++i) {
            cu.files.emplace_back(srcfiles[i]);
            dwarf_dealloc(dbg, srcfiles[i], DW_DLA_STRING);
        }
        dwarf_dealloc(dbg, (void *)srcfiles, DW_DLA_LIST);
    }
}

static void
load_lines(Dwarf_Debug dbg, dwarf_cu &cu)
{
    if (!cu.lines_loaded) {
        cu.lines.clear();
        cu.files.clear();
        read_lines(dbg, cu);
        cu.lines_loaded = true;
    }
}

static const dwarf_line_span *
find_line_span(const dwarf_cu &cu, Dwarf_Addr addr)
{
    auto it = std::upper_bound(
        cu.lines.begin(), cu.lines.end(), addr,
        [](Dwarf_Addr a, const dwarf_line_span &span) { return a < span.low; });
    if (it == cu.lines.begin()) {
        return nullptr;
    }
    --it;
    return addr < it->high ? &*it : nullptr;
}

// File numbers start at 1 before DWARF 5, and at 0 since
static const std::string *
file_name(const dwarf_cu &cu, Dwarf_Unsigned fileno)
{
    Dwarf_Unsigned first = cu.line_version >= 5 ? 0 : 1;
    if (fileno < first || fileno - first >= cu.files.size()) {
        return nullptr;
    }
    return &cu.files[fileno - first];
}


struct func_info {
    Dwarf_Off die_offset = 0;
    // the DIE its instances refer to, and the line it's declared at
    Dwarf_Off origin = 0;
    Dwarf_Unsigned decl_line = 0;
    // the function's range that holds the address
    Dwarf_Addr low = 0;
    Dwarf_Addr high = 0;

    // call site of the outermost inlined function that holds the address
    bool has_call = false;
    Dwarf_Unsigned call_file = 0;
    Dwarf_Unsigned call_line = 0;
};

static Die
first_child(Dwarf_Debug dbg, Dwarf_Die die)
{
    Error error(dbg);
    Die child;
    dwarf_child(die, child.out(), error);
    return child;
}

static Die
next_sibling(Dwarf_Debug dbg, Dwarf_Die die)
{
    Error error(dbg);
    Die sibling;
    dwarf_siblingof_b(dbg, die, TRUE, sibling.out(), error);
    return sibling;
}

static bool
get_reference(Dwarf_Debug dbg, Dwarf_Die die, Dwarf_Half attrnum, Dwarf_Off *offset)
{
    Error error(dbg);
    Attribute attr;
    return dwarf_attr(die, attrnum, attr.out(), error) == DW_DLV_OK &&
           dwarf_global_formref(attr, offset, error) == DW_DLV_OK;
}

/*
 * The line a function is declared at, which may be on its declaration, if it's
 * a method, or 0.
 */
static Dwarf_Unsigned
get_decl_line(Dwarf_Debug dbg, Dwarf_Off die_offset)
{
    Error error(dbg);
    Dwarf_Unsigned line = 0;
    Die die;
    if (dwarf_offdie_b(dbg, die_offset, TRUE, die.out(), error) == DW_DLV_OK &&
        !getudata(dbg, die, DW_AT_decl_line, &line) &&
        get_reference(dbg, die, DW_AT_specification, &die_offset) &&
        dwarf_offdie_b(dbg, die_offset, TRUE, die.out(), error) == DW_DLV_OK) {
        getudata(dbg, die, DW_AT_decl_line, &line);
    }
    return line;
}

/*
 * Finds the inlined functions in a function that hold addr, from the outermost
 * in, also through lexical blocks, and keeps the call site of the outermost
 * one that has one, which is where in the function the address is.  Skipped
 * for the next one in are call sites:
 * - at line 0, as of Clang's __cxx_global_var_init in the initializers it
 *   generates;
 * - of the function in itself, at the line it's declared, which GCC makes up
 *   when it splits a function, and then inlines the part back.
 */
static void
search_inlined(Dwarf_Debug dbg, Die die, Dwarf_Addr addr, Dwarf_Addr cu_base, func_info &info)
{
    Error error(dbg);
    while (die) {
        Dwarf_Half tag = 0;
        if (dwarf_tag(die, &tag, error) == DW_DLV_OK &&
            (tag == DW_TAG_inlined_subroutine || tag == DW_TAG_lexical_block)) {
            std::vector<dwarf_range> ranges;
            Dwarf_Addr low;
            bool has_ranges = record_die(dbg, die, cu_base, ranges);
            if (ranges_contain(ranges, addr, &low)) {
                Dwarf_Unsigned call_file = 0;
                Dwarf_Unsigned call_line = 0;
                if (tag == DW_TAG_inlined_subroutine && !info.has_call &&
                    getudata(dbg, die, DW_AT_call_file, &call_file) &&
                    getudata(dbg, die, DW_AT_call_line, &call_line) && call_line) {
                    Dwarf_Off origin = 0;
                    if (call_line != info.decl_line ||
                        !get_reference(dbg, die, DW_AT_abstract_origin, &origin) ||
                        origin != info.origin) {
                        info.has_call = true;
                        info.call_file = call_file;
                        info.call_line = call_line;
                    }
                }
                search_inlined(dbg, first_child(dbg, die), addr, cu_base, info);
                return;
            }
            if (!has_ranges && tag == DW_TAG_lexical_block) {
                search_inlined(dbg, first_child(dbg, die), addr, cu_base, info);
            }
        }
        die = next_sibling(dbg, die);
    }
}

static bool
is_declaration(Dwarf_Debug dbg, Dwarf_Die die)
{
    Error error(dbg);
    Dwarf_Bool present = FALSE;
    return dwarf_hasattr(die, DW_AT_declaration, &present, error) == DW_DLV_OK && present;
}

static bool
is_scope(Dwarf_Half tag)
{
    return tag == DW_TAG_namespace || tag == DW_TAG_class_type || tag == DW_TAG_structure_type ||
           tag == DW_TAG_union_type;
}

/*
 * Indexes the address ranges of the functions in a compilation unit, and its
 * namespaces and classes, searching all DIEs, as functions may be inside
 * namespaces, classes, or other functions.  Function declarations are skipped,
 * as C++ headers' classes have many.  The DIEs searched are those from die on,
 * up to the offset end.
 */
static void
index_funcs(Dwarf_Debug dbg, Die die, Dwarf_Off end, dwarf_cu &cu)
{
    Error error(dbg);
    while (die) {
        Dwarf_Half tag = 0;
        dwarf_tag(die, &tag, error);
        if (tag == DW_TAG_subprogram && is_declaration(dbg, die)) {
            die = next_sibling(dbg, die);
            continue;
        }
        if (tag == DW_TAG_subprogram) {
            std::vector<dwarf_range> ranges;
            Dwarf_Off die_offset = 0;
            if (record_die(dbg, die, cu.base, ranges) &&
                dwarf_dieoffset(die, &die_offset, error) == DW_DLV_OK) {
                for (const dwarf_range &range : ranges) {
                    cu.funcs.push_back({range.low, range.high, die_offset});
                }
            }
        }

        Die next = next_sibling(dbg, die);
        Dwarf_Off next_offset = end;
        if (next) {
            dwarf_dieoffset(next, &next_offset, error);
        }

        Dwarf_Off scope_offset = 0;
        if (is_scope(tag) && dwarf_dieoffset(die, &scope_offset, error) == DW_DLV_OK) {
            cu.scopes.push_back({scope_offset, next_offset});
        }

        index_funcs(dbg, first_child(dbg, die), next_offset, cu);

        die = std::move(next);
    }
}

/*
 * The functions' index, built once per compilation unit, rather than searching
 * all its DIEs on each lookup, which took a quarter of a second in a unit of
 * 5 MB.
 */
static void
load_funcs(Dwarf_Debug dbg, dwarf_cu &cu)
{
    if (cu.funcs_loaded) {
        return;
    }
    cu.funcs.clear();
    cu.funcs_max_high.clear();
    cu.scopes.clear();

    Error error(dbg);
    Die cu_die;
    if (dwarf_offdie_b(dbg, cu.die_offset, TRUE, cu_die.out(), error) == DW_DLV_OK) {
        index_funcs(dbg, first_child(dbg, cu_die), ~(Dwarf_Off)0, cu);
    }
    std::sort(cu.funcs.begin(), cu.funcs.end(),
              [](const dwarf_func &a, const dwarf_func &b) { return a.low < b.low; });
    Dwarf_Addr max_high = 0;
    for (const dwarf_func &func : cu.funcs) {
        max_high = std::max(max_high, func.high);
        cu.funcs_max_high.push_back(max_high);
    }
    cu.funcs_loaded = true;
}

/*
 * Finds the function that holds addr.  Functions may hold others, which are
 * inside them in the DIE tree, and so at higher offsets, and the outermost one
 * is taken.
 */
static bool
search_func_in_cu(Dwarf_Debug dbg, dwarf_cu &cu, Dwarf_Addr addr, func_info &info)
{
    load_funcs(dbg, cu);

    auto it = std::upper_bound(
        cu.funcs.begin(), cu.funcs.end(), addr,
        [](Dwarf_Addr addr, const dwarf_func &func) { return addr < func.low; });
    const dwarf_func *found = nullptr;
    for (size_t i = it - cu.funcs.begin(); i > 0 && cu.funcs_max_high[i - 1] > addr; --i) {
        const dwarf_func &func = cu.funcs[i - 1];
        if (addr < func.high && (!found || func.die_offset < found->die_offset)) {
            found = &func;
        }
    }
    if (!found) {
        return false;
    }

    info.die_offset = found->die_offset;
    info.low = found->low;
    info.high = found->high;

    Error error(dbg);
    Die die;
    if (dwarf_offdie_b(dbg, found->die_offset, TRUE, die.out(), error) == DW_DLV_OK) {
        info.origin = found->die_offset;
        get_reference(dbg, die, DW_AT_abstract_origin, &info.origin);
        info.decl_line = get_decl_line(dbg, info.origin);
        search_inlined(dbg, first_child(dbg, die), addr, cu.base, info);
    }
    return true;
}


static bool
get_string(Dwarf_Debug dbg, Dwarf_Die die, Dwarf_Half attrnum, const char **str)
{
    Error error(dbg);
    Attribute attr;
    char *s = nullptr;
    if (dwarf_attr(die, attrnum, attr.out(), error) != DW_DLV_OK ||
        dwarf_formstring(attr, &s, error) != DW_DLV_OK) {
        return false;
    }
    *str = s;
    return true;
}

/*
 * The namespaces and classes that hold a DIE, as a prefix for its name.  As
 * demanglers do, namespaces without a name get one, but classes don't.
 */
static std::string
scope_prefix(dwarf_module *dwarf, Dwarf_Off die_offset)
{
    Dwarf_Debug dbg = dwarf->dbg;
    Error error(dbg);
    std::string prefix;

    // Not always the unit of the function's code, with LTO
    auto it = std::upper_bound(
        dwarf->cus.begin(), dwarf->cus.end(), die_offset,
        [](Dwarf_Off offset, const dwarf_cu &cu) { return offset < cu.die_offset; });
    if (it == dwarf->cus.begin()) {
        return prefix;
    }
    dwarf_cu &cu = *--it;
    load_funcs(dbg, cu);

    for (const dwarf_scope &scope : cu.scopes) {
        if (scope.begin >= die_offset) {
            break;
        }
        if (die_offset >= scope.end) {
            continue;
        }
        Die die;
        Dwarf_Half tag = 0;
        const char *str = nullptr;
        if (dwarf_offdie_b(dbg, scope.begin, TRUE, die.out(), error) != DW_DLV_OK ||
            dwarf_tag(die, &tag, error) != DW_DLV_OK) {
            continue;
        }
        if (get_string(dbg, die, DW_AT_name, &str)) {
            prefix.append(str).append("::");
        } else if (tag == DW_TAG_namespace) {
            prefix.append("(anonymous namespace)::");
        }
    }
    return prefix;
}

/*
 * The name of a function, which may be on the DIE it's an instance of
 * (DW_AT_abstract_origin), or on its declaration (DW_AT_specification), or on
 * the declaration of the latter.  A C++ mangled linkage name (_Z...) is
 * preferred anywhere along that chain, as it has the namespace and class, which
 * mgwhelp demangles; other linkage names, such as i686's _WinMain@16, are only
 * for functions without a name, such as Clang's .omp_task_entry. for OpenMP
 * tasks.  GCC gives no linkage name to functions that other units can't call,
 * such as static ones, so those get the namespace and class from the DIEs.
 */
static std::string
func_name(dwarf_module *dwarf, Dwarf_Off die_offset, bool *unqualified)
{
    *unqualified = false;
    Dwarf_Debug dbg = dwarf->dbg;
    Error error(dbg);
    std::string name;
    Dwarf_Off name_offset = 0;
    std::string linkage_name;

    Die die;
    if (dwarf_offdie_b(dbg, die_offset, TRUE, die.out(), error) != DW_DLV_OK) {
        return name;
    }

    for (int depth = 0; die && depth < 8; ++depth) {
        const char *str = nullptr;
        if (get_string(dbg, die, DW_AT_linkage_name, &str) ||
            get_string(dbg, die, DW_AT_MIPS_linkage_name, &str)) {
            if (strncmp(str, "_Z", 2) == 0) {
                return str;
            }
            if (linkage_name.empty()) {
                linkage_name = str;
            }
        }
        if (name.empty() && get_string(dbg, die, DW_AT_name, &str)) {
            name = str;
            name_offset = die_offset;
        }

        if ((!get_reference(dbg, die, DW_AT_abstract_origin, &die_offset) &&
             !get_reference(dbg, die, DW_AT_specification, &die_offset)) ||
            dwarf_offdie_b(dbg, die_offset, TRUE, die.out(), error) != DW_DLV_OK) {
            break;
        }
    }

    if (name.empty()) {
        return linkage_name;
    }
    std::string prefix = scope_prefix(dwarf, name_offset);
    *unqualified = prefix.empty();
    return prefix + name;
}


static bool
find_symbol(dwarf_module *dwarf, Dwarf_Addr addr, struct dwarf_symbol_info *info)
{
    Dwarf_Debug dbg = dwarf->dbg;
    return for_each_cu(dwarf, addr, [&](dwarf_cu &cu) {
        func_info func;
        if (!search_func_in_cu(dbg, cu, addr, func)) {
            return false;
        }
        // Without a name, e.g., if GCC's LTO lost the DIE it would come from,
        // the PE symbols name it.
        info->functionname = func_name(dwarf, func.die_offset, &info->unqualified);
        info->offset_addr = addr - func.low;
        info->size = func.high - func.low;
        return true;
    }) && !info->functionname.empty();
}

static bool
find_line(dwarf_module *dwarf, Dwarf_Addr addr, struct dwarf_line_info *info)
{
    Dwarf_Debug dbg = dwarf->dbg;
    return for_each_cu(dwarf, addr, [&](dwarf_cu &cu) {
        load_lines(dbg, cu);
        const dwarf_line_span *span = find_line_span(cu, addr);
        if (!span) {
            return false;
        }

        Dwarf_Unsigned fileno = span->file;
        Dwarf_Unsigned lineno = span->line;

        // Code inlined into a function is where the function calls it.  A
        // function may have no DIE (e.g., Clang's -gline-tables-only emits
        // none for those nothing was inlined into), but the line is still
        // there.
        func_info func;
        if (search_func_in_cu(dbg, cu, addr, func) && func.has_call) {
            fileno = func.call_file;
            lineno = func.call_line;
        }

        // Line 0 is code that no source line accounts for
        const std::string *filename = file_name(cu, fileno);
        if (!filename || !lineno) {
            return false;
        }

        // File names in DWARF are in the ANSI code page
        int len = MultiByteToWideChar(CP_ACP, 0, filename->c_str(), -1, nullptr, 0);
        if (len <= 0) {
            return false;
        }
        info->filename.resize(len);
        MultiByteToWideChar(CP_ACP, 0, filename->c_str(), -1, &info->filename[0], len);
        info->filename.resize(len - 1);
        info->line = lineno;
        info->offset_addr = addr - span->low;
        return true;
    });
}


/*
 * The process may be out of memory, as when exchndl reports the crash it caused,
 * and nothing must be thrown back through the DbgHelp API.
 */

bool
dwarf_find_symbol(dwarf_module *dwarf, Dwarf_Addr addr, struct dwarf_symbol_info *info)
{
    try {
        return find_symbol(dwarf, addr, info);
    } catch (const std::bad_alloc &) {
        return false;
    }
}

bool
dwarf_find_line(dwarf_module *dwarf, Dwarf_Addr addr, struct dwarf_line_info *info)
{
    try {
        return find_line(dwarf, addr, info);
    } catch (const std::bad_alloc &) {
        return false;
    }
}
