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


#include "dwarf_unwind.h"

#include <inttypes.h>

#include <string>
#include <vector>

#include "outdbg.h"


struct dwarf_unwind_arch {
    const char *const *names;
    unsigned reg_count;
    unsigned sp;
    unsigned fp;
    unsigned pc;
    DWORD callee_saved;
    unsigned address_size;
};

static const char *const i386_names[] = {
    "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "eip",
};

static const char *const amd64_names[] = {
    "rax", "rdx", "rcx", "rbx", "rsi", "rdi", "rbp", "rsp", "r8",
    "r9",  "r10", "r11", "r12", "r13", "r14", "r15", "rip",
};

static const dwarf_unwind_arch dwarf_unwind_archs[] = {
    // DWARF_UNWIND_I386
    {i386_names, 9, 4, 5, 8, (1 << 3) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7), 4},
    // DWARF_UNWIND_AMD64, per the Windows x64 calling convention
    {amd64_names, 17, 7, 6, 16,
     (1 << 3) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 12) | (1 << 13) | (1 << 14) |
         (1 << 15),
     8},
};


unsigned
dwarf_unwind_sp(dwarf_unwind_machine machine)
{
    return dwarf_unwind_archs[machine].sp;
}

unsigned
dwarf_unwind_fp(dwarf_unwind_machine machine)
{
    return dwarf_unwind_archs[machine].fp;
}

unsigned
dwarf_unwind_pc(dwarf_unwind_machine machine)
{
    return dwarf_unwind_archs[machine].pc;
}

DWORD
dwarf_unwind_callee_saved(dwarf_unwind_machine machine)
{
    return dwarf_unwind_archs[machine].callee_saved;
}


void
dwarf_unwind_log_regs(dwarf_unwind_machine machine, const char *what,
                      const dwarf_unwind_regs *regs)
{
    const dwarf_unwind_arch *arch = &dwarf_unwind_archs[machine];
    std::string line;
    for (unsigned i = 0; i < arch->reg_count; ++i) {
        if (regs->valid & (1u << i)) {
            char buf[32];
            snprintf(buf, sizeof buf, " %s=%" PRIx64, arch->names[i], regs->r[i]);
            line += buf;
        }
    }
    OutputDebugStringA(("MGWHELP: unwind: " + std::string(what) + line + "\n").c_str());
}


static const char *
section_name(bool debug_frame)
{
    return debug_frame ? ".debug_frame" : ".eh_frame";
}


static std::string
block_hex(const Dwarf_Block &block)
{
    std::string hex;
    const unsigned char *data = (const unsigned char *)block.bl_data;
    for (Dwarf_Unsigned i = 0; i < block.bl_len; ++i) {
        char buf[4];
        snprintf(buf, sizeof buf, "%s%02x", i ? " " : "", data[i]);
        hex += buf;
    }
    return hex;
}


// The rule of a column, as text
static std::string
rule_text(const Dwarf_Regtable_Entry3 &entry)
{
    char buf[64];
    switch (entry.dw_value_type) {
    case DW_EXPR_OFFSET:
        if (entry.dw_regnum == DW_FRAME_UNDEFINED_VAL) {
            return "undefined";
        }
        if (entry.dw_regnum == DW_FRAME_SAME_VAL) {
            return "same";
        }
        if (entry.dw_offset_relevant && entry.dw_regnum == DW_FRAME_CFA_COL) {
            snprintf(buf, sizeof buf, "offset(%" PRId64 ")", (int64_t)entry.dw_offset);
        } else if (entry.dw_offset_relevant) {
            snprintf(buf, sizeof buf, "offset(%" PRId64 ") of reg%u", (int64_t)entry.dw_offset,
                     (unsigned)entry.dw_regnum);
        } else {
            snprintf(buf, sizeof buf, "register(reg%u)", (unsigned)entry.dw_regnum);
        }
        return buf;
    case DW_EXPR_VAL_OFFSET:
        snprintf(buf, sizeof buf, "val_offset(%" PRId64 ")", (int64_t)entry.dw_offset);
        return buf;
    case DW_EXPR_EXPRESSION:
        return "expression(" + block_hex(entry.dw_block) + ")";
    case DW_EXPR_VAL_EXPRESSION:
        return "val_expression(" + block_hex(entry.dw_block) + ")";
    }
    snprintf(buf, sizeof buf, "type %u", (unsigned)entry.dw_value_type);
    return buf;
}


static void
dealloc_error(Dwarf_Debug dbg, Dwarf_Error &error)
{
    if (error) {
        dwarf_dealloc_error(dbg, error);
        error = nullptr;
    }
}


static void
load_fdes(dwarf_module *dwarf)
{
    if (dwarf->fdes_loaded) {
        return;
    }
    dwarf->fdes_loaded = true;

    Dwarf_Error error = nullptr;
    dwarf_fde_list &eh = dwarf->eh_frame;
    if (dwarf_get_fde_list_eh(dwarf->dbg, &eh.cies, &eh.cie_count, &eh.fdes, &eh.fde_count,
                              &error) != DW_DLV_OK) {
        eh = dwarf_fde_list();
        dealloc_error(dwarf->dbg, error);
    }
    dwarf_fde_list &debug = dwarf->debug_frame;
    if (dwarf_get_fde_list(dwarf->dbg, &debug.cies, &debug.cie_count, &debug.fdes,
                           &debug.fde_count, &error) != DW_DLV_OK) {
        debug = dwarf_fde_list();
        dealloc_error(dwarf->dbg, error);
    }
}


static void
fail(Dwarf_Debug dbg, bool debug, const char *what, Dwarf_Error &error)
{
    if (debug) {
        OutputDebug("MGWHELP: unwind: failed: %s%s%s\n", what, error ? ": " : "",
                    error ? dwarf_errmsg(error) : "");
    }
    dealloc_error(dbg, error);
}


static bool
find_fde(Dwarf_Debug dbg, const dwarf_fde_list &list, Dwarf_Addr vma, Dwarf_Fde *fde,
         Dwarf_Addr *low, Dwarf_Addr *high)
{
    if (!list.fdes) {
        return false;
    }
    Dwarf_Error error = nullptr;
    int res = dwarf_get_fde_at_pc(list.fdes, vma, fde, low, high, &error);
    dealloc_error(dbg, error);
    return res == DW_DLV_OK;
}


namespace {

enum rule_result {
    RULE_VALUE,
    RULE_SAME,
    RULE_UNKNOWN,
    RULE_UNDEFINED,
};

struct unwinder {
    Dwarf_Debug dbg;
    const dwarf_unwind_target *target;
    const dwarf_unwind_arch *arch;
    const dwarf_unwind_regs *regs;
    DWORD64 mask;

    bool
    reg(Dwarf_Unsigned number, DWORD64 *value) const
    {
        if (number >= arch->reg_count || !(regs->valid & (1u << number))) {
            return false;
        }
        *value = regs->r[number];
        return true;
    }

    bool
    read(DWORD64 address, DWORD64 *value) const
    {
        *value = 0;
        return target->read(target->ctx, address & mask, value, arch->address_size);
    }

    bool
    eval(const Dwarf_Block &block, bool push_cfa, DWORD64 cfa, DWORD64 *result) const;

    rule_result
    rule(const Dwarf_Regtable_Entry3 &entry, unsigned number, DWORD64 cfa, DWORD64 *value) const;
};

} // namespace


// The caller's value of a column, by its rule
rule_result
unwinder::rule(const Dwarf_Regtable_Entry3 &entry, unsigned number, DWORD64 cfa,
               DWORD64 *value) const
{
    bool ok = false;
    switch (entry.dw_value_type) {
    case DW_EXPR_OFFSET:
        if (entry.dw_regnum == DW_FRAME_UNDEFINED_VAL) {
            return RULE_UNDEFINED;
        }
        if (entry.dw_regnum == DW_FRAME_SAME_VAL) {
            return reg(number, value) ? RULE_SAME : RULE_UNKNOWN;
        }
        if (entry.dw_offset_relevant) {
            ok = entry.dw_regnum == DW_FRAME_CFA_COL && read(cfa + entry.dw_offset, value);
        } else {
            ok = reg(entry.dw_regnum, value);
        }
        break;
    case DW_EXPR_VAL_OFFSET:
        *value = cfa + entry.dw_offset;
        ok = true;
        break;
    case DW_EXPR_EXPRESSION:
        ok = eval(entry.dw_block, true, cfa, value) && read(*value, value);
        break;
    case DW_EXPR_VAL_EXPRESSION:
        ok = eval(entry.dw_block, true, cfa, value);
        break;
    }
    return ok ? RULE_VALUE : RULE_UNKNOWN;
}


// Evaluates the DWARF expressions that compilers use for call frame
// information: register-relative addresses, constants, arithmetic and loads.
bool
unwinder::eval(const Dwarf_Block &block, bool push_cfa, DWORD64 cfa, DWORD64 *result) const
{
    Dwarf_Loc_Head_c head = nullptr;
    Dwarf_Unsigned list_len = 0;
    Dwarf_Error error = nullptr;
    if (dwarf_loclist_from_expr_c(dbg, block.bl_data, block.bl_len, arch->address_size,
                                  4,  // offset size
                                  4,  // DWARF version
                                  &head, &list_len, &error) != DW_DLV_OK) {
        fail(dbg, target->debug, "expression", error);
        return false;
    }

    bool ok = false;
    Dwarf_Small lle_value = 0;
    Dwarf_Unsigned raw_low = 0;
    Dwarf_Unsigned raw_high = 0;
    Dwarf_Bool debug_addr_unavailable = false;
    Dwarf_Addr low = 0;
    Dwarf_Addr high = 0;
    Dwarf_Unsigned op_count = 0;
    Dwarf_Locdesc_c locdesc = nullptr;
    Dwarf_Small source = 0;
    Dwarf_Unsigned expression_offset = 0;
    Dwarf_Unsigned locdesc_offset = 0;
    if (list_len == 1 &&
        dwarf_get_locdesc_entry_d(head, 0, &lle_value, &raw_low, &raw_high,
                                  &debug_addr_unavailable, &low, &high, &op_count, &locdesc,
                                  &source, &expression_offset, &locdesc_offset,
                                  &error) == DW_DLV_OK) {
        DWORD64 stack[16];
        unsigned depth = 0;
        if (push_cfa) {
            stack[depth++] = cfa;
        }

        ok = true;
        for (Dwarf_Unsigned i = 0; ok && i < op_count; ++i) {
            Dwarf_Small op = 0;
            Dwarf_Unsigned operand1 = 0;
            Dwarf_Unsigned operand2 = 0;
            Dwarf_Unsigned operand3 = 0;
            Dwarf_Unsigned branch_offset = 0;
            if (dwarf_get_location_op_value_c(locdesc, i, &op, &operand1, &operand2, &operand3,
                                              &branch_offset, &error) != DW_DLV_OK) {
                fail(dbg, target->debug, "expression operation", error);
                ok = false;
                break;
            }

            DWORD64 value = 0;
            if (op >= DW_OP_lit0 && op <= DW_OP_lit31) {
                value = op - DW_OP_lit0;
            } else if (op >= DW_OP_breg0 && op <= DW_OP_breg31) {
                ok = reg(op - DW_OP_breg0, &value);
                value += operand1;
            } else {
                switch (op) {
                case DW_OP_const1u:
                case DW_OP_const1s:
                case DW_OP_const2u:
                case DW_OP_const2s:
                case DW_OP_const4u:
                case DW_OP_const4s:
                case DW_OP_const8u:
                case DW_OP_const8s:
                case DW_OP_constu:
                case DW_OP_consts:
                    value = operand1;
                    break;
                case DW_OP_bregx:
                    ok = reg(operand1, &value);
                    value += operand2;
                    break;
                case DW_OP_deref:
                case DW_OP_plus_uconst:
                    if (depth < 1) {
                        ok = false;
                        break;
                    }
                    value = stack[--depth];
                    if (op == DW_OP_deref) {
                        ok = read(value, &value);
                    } else {
                        value += operand1;
                    }
                    break;
                case DW_OP_plus:
                case DW_OP_minus:
                case DW_OP_and: {
                    if (depth < 2) {
                        ok = false;
                        break;
                    }
                    DWORD64 rhs = stack[--depth];
                    DWORD64 lhs = stack[--depth];
                    value = op == DW_OP_plus ? lhs + rhs : op == DW_OP_minus ? lhs - rhs : lhs & rhs;
                    break;
                }
                default:
                    if (target->debug) {
                        OutputDebug("MGWHELP: unwind: unsupported DW_OP 0x%02x\n", op);
                    }
                    ok = false;
                    break;
                }
            }

            if (ok) {
                if (depth >= sizeof stack / sizeof stack[0]) {
                    ok = false;
                } else {
                    stack[depth++] = value & mask;
                }
            }
        }

        ok = ok && depth > 0;
        if (ok) {
            *result = stack[depth - 1];
        }
    }

    if (target->debug) {
        if (ok) {
            OutputDebug("MGWHELP: unwind: expression %s = 0x%" PRIx64 "\n",
                        block_hex(block).c_str(), *result);
        } else {
            OutputDebug("MGWHELP: unwind: expression %s failed\n", block_hex(block).c_str());
        }
    }
    dealloc_error(dbg, error);
    dwarf_dealloc_loc_head_c(head);
    return ok;
}


static bool
is_same(const Dwarf_Regtable_Entry3 &entry)
{
    return entry.dw_value_type == DW_EXPR_OFFSET && entry.dw_regnum == DW_FRAME_SAME_VAL;
}


// A column's rule and its result, unless it is a known same value
static void
append_rule(std::string &line, const char *name, const Dwarf_Regtable_Entry3 &entry,
            rule_result result, DWORD64 value)
{
    if (is_same(entry) && result != RULE_UNKNOWN) {
        return;
    }
    char buf[32];
    switch (result) {
    case RULE_VALUE:
    case RULE_SAME:
        snprintf(buf, sizeof buf, "0x%" PRIx64, value);
        break;
    case RULE_UNKNOWN:
        snprintf(buf, sizeof buf, "unknown");
        break;
    case RULE_UNDEFINED:
        snprintf(buf, sizeof buf, "undefined");
        break;
    }
    line += std::string(" ") + name + "=" + rule_text(entry) + "=" + buf;
}


dwarf_unwind_result
dwarf_unwind_step(dwarf_module *dwarf, const dwarf_unwind_target *target, Dwarf_Addr vma,
                  const dwarf_unwind_regs *regs, dwarf_unwind_regs *caller)
{
    bool debug = target->debug;

    if (!dwarf->dbg) {
        if (debug) {
            OutputDebug("MGWHELP: unwind: no DWARF\n");
        }
        return DWARF_UNWIND_NO_FDE;
    }

    load_fdes(dwarf);

    Dwarf_Fde fde = nullptr;
    Dwarf_Addr low = 0;
    Dwarf_Addr high = 0;
    bool debug_frame = false;
    if (!find_fde(dwarf->dbg, dwarf->eh_frame, vma, &fde, &low, &high)) {
        debug_frame = true;
        if (!find_fde(dwarf->dbg, dwarf->debug_frame, vma, &fde, &low, &high)) {
            if (debug) {
                OutputDebug("MGWHELP: unwind: no FDE for 0x%" PRIx64 " (%" PRIu64
                            " in .eh_frame, %" PRIu64 " in .debug_frame)\n",
                            (uint64_t)vma, (uint64_t)dwarf->eh_frame.fde_count,
                            (uint64_t)dwarf->debug_frame.fde_count);
            }
            return DWARF_UNWIND_NO_FDE;
        }
    }

    const dwarf_unwind_arch *arch = &dwarf_unwind_archs[target->machine];
    unwinder u = {dwarf->dbg, target, arch, regs,
                  arch->address_size == 4 ? 0xffffffffULL : ~0ULL};

    Dwarf_Error error = nullptr;

    Dwarf_Cie cie = nullptr;
    Dwarf_Unsigned cie_size = 0;
    Dwarf_Small version = 0;
    char *augmenter = nullptr;
    Dwarf_Unsigned code_alignment = 0;
    Dwarf_Signed data_alignment = 0;
    Dwarf_Half ra = 0;
    Dwarf_Small *initial_instructions = nullptr;
    Dwarf_Unsigned initial_instructions_length = 0;
    Dwarf_Half offset_size = 0;
    if (dwarf_get_cie_of_fde(fde, &cie, &error) != DW_DLV_OK ||
        dwarf_get_cie_info_b(cie, &cie_size, &version, &augmenter, &code_alignment,
                             &data_alignment, &ra, &initial_instructions,
                             &initial_instructions_length, &offset_size, &error) != DW_DLV_OK) {
        fail(dwarf->dbg, debug, "CIE", error);
        return DWARF_UNWIND_FAILED;
    }
    if (debug) {
        OutputDebug("MGWHELP: unwind: FDE 0x%" PRIx64 "-0x%" PRIx64 " in %s, CIE version %u"
                    " augmentation \"%s\" code_align %" PRIu64 " data_align %" PRId64
                    " ra %u\n",
                    (uint64_t)low, (uint64_t)high, section_name(debug_frame), version,
                    augmenter ? augmenter : "", (uint64_t)code_alignment,
                    (int64_t)data_alignment, ra);
    }
    if (ra >= DW_FRAME_LAST_REG_NUM) {
        fail(dwarf->dbg, debug, "return address column", error);
        return DWARF_UNWIND_FAILED;
    }

    // As many columns as libdwarf has, or it rejects rules for other
    // registers (e.g., XMM ones)
    std::vector<Dwarf_Regtable_Entry3> rules(DW_FRAME_LAST_REG_NUM);
    Dwarf_Regtable3 table = {};
    table.rt3_reg_table_size = DW_FRAME_LAST_REG_NUM;
    table.rt3_rules = rules.data();
    Dwarf_Addr row_pc = 0;
    if (dwarf_get_fde_info_for_all_regs3(fde, vma, &table, &row_pc, &error) != DW_DLV_OK) {
        fail(dwarf->dbg, debug, "rules", error);
        return DWARF_UNWIND_FAILED;
    }

    DWORD64 cfa = 0;
    const Dwarf_Regtable_Entry3 &cfa_rule = table.rt3_cfa_rule;
    bool cfa_ok = false;
    switch (cfa_rule.dw_value_type) {
    case DW_EXPR_OFFSET:
        cfa_ok = u.reg(cfa_rule.dw_regnum, &cfa);
        if (cfa_rule.dw_offset_relevant) {
            cfa += cfa_rule.dw_offset;
        }
        break;
    case DW_EXPR_EXPRESSION:
    case DW_EXPR_VAL_EXPRESSION:
        cfa_ok = u.eval(cfa_rule.dw_block, false, 0, &cfa);
        break;
    default:
        break;
    }
    cfa &= u.mask;
    if (debug) {
        std::string text = rule_text(cfa_rule);
        if (cfa_rule.dw_value_type == DW_EXPR_OFFSET) {
            char buf[64];
            snprintf(buf, sizeof buf, "reg%u%+" PRId64, (unsigned)cfa_rule.dw_regnum,
                     cfa_rule.dw_offset_relevant ? (int64_t)cfa_rule.dw_offset : (int64_t)0);
            text = buf;
        }
        OutputDebug("MGWHELP: unwind: row 0x%" PRIx64 " cfa = %s = %s0x%" PRIx64 "\n",
                    (uint64_t)row_pc, text.c_str(), cfa_ok ? "" : "unknown ", cfa);
    }
    if (!cfa_ok) {
        return DWARF_UNWIND_FAILED;
    }

    std::string line;
    *caller = *regs;
    caller->valid = 0;
    for (unsigned number = 0; number < arch->reg_count; ++number) {
        DWORD64 value = 0;
        rule_result result = u.rule(rules[number], number, cfa, &value);
        if (debug && (arch->callee_saved & (1u << number) || !is_same(rules[number]))) {
            append_rule(line, arch->names[number], rules[number], result, value);
        }
        // The callee may have changed the registers it needn't preserve
        if (result == RULE_VALUE ||
            (result == RULE_SAME && (arch->callee_saved & (1u << number)))) {
            caller->r[number] = value & u.mask;
            caller->valid |= 1u << number;
        }
    }

    // The return address's column needn't be a register's, as with GCC for
    // x86_64 Windows, whose is 32
    DWORD64 pc = 0;
    rule_result ra_result = u.rule(rules[ra], ra, cfa, &pc);
    if (debug) {
        // Even a same value rule, which is no return address
        append_rule(line, "ra", rules[ra], ra_result == RULE_SAME ? RULE_UNKNOWN : ra_result,
                    pc);
        OutputDebugStringA(("MGWHELP: unwind: rules (others same):" + line + "\n").c_str());
    }
    switch (ra_result) {
    case RULE_VALUE:
        break;
    case RULE_UNDEFINED:
        return DWARF_UNWIND_END;
    case RULE_SAME:
    case RULE_UNKNOWN:
        return DWARF_UNWIND_FAILED;
    }
    caller->r[arch->pc] = pc & u.mask;
    caller->valid |= 1u << arch->pc;
    caller->r[arch->sp] = cfa;
    caller->valid |= 1u << arch->sp;

    DWORD64 sp = 0;
    if (!u.reg(arch->sp, &sp) || cfa <= sp || caller->r[arch->pc] == 0) {
        if (debug) {
            OutputDebug("MGWHELP: unwind: failed: %s\n",
                        caller->r[arch->pc] == 0 ? "return address 0"
                                                 : "the stack doesn't grow");
        }
        return DWARF_UNWIND_FAILED;
    }

    return DWARF_UNWIND_OK;
}


static void
free_fdes(Dwarf_Debug dbg, dwarf_fde_list &list)
{
    if (list.fdes) {
        dwarf_dealloc_fde_cie_list(dbg, list.cies, list.cie_count, list.fdes, list.fde_count);
    }
    list = dwarf_fde_list();
}


void
dwarf_unwind_free(dwarf_module *dwarf)
{
    if (dwarf->dbg) {
        free_fdes(dwarf->dbg, dwarf->eh_frame);
        free_fdes(dwarf->dbg, dwarf->debug_frame);
    }
    dwarf->fdes_loaded = false;
}
