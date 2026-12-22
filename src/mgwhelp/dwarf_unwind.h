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
 * Unwinding of one stack frame with DWARF call frame information.
 */

#pragma once

#include <windows.h>

#include "dwarf_find.h"


enum dwarf_unwind_machine {
    DWARF_UNWIND_I386,
    DWARF_UNWIND_AMD64,
};

// Registers, by DWARF register number
//
// i386:   0 eax, 1 ecx, 2 edx, 3 ebx, 4 esp, 5 ebp, 6 esi, 7 edi, 8 eip
// x86_64: 0 rax, 1 rdx, 2 rcx, 3 rbx, 4 rsi, 5 rdi, 6 rbp, 7 rsp, 8-15 r8-r15, 16 rip
#define DWARF_UNWIND_MAX_REGS 17

struct dwarf_unwind_regs {
    DWORD64 r[DWARF_UNWIND_MAX_REGS];
    DWORD valid;  // bit mask of the registers whose values are known
};

typedef bool (*dwarf_unwind_read_fn)(void *ctx, DWORD64 address, void *buffer, DWORD size);

struct dwarf_unwind_target {
    dwarf_unwind_machine machine;
    dwarf_unwind_read_fn read;
    void *ctx;
    bool debug;  // log each step with OutputDebugString
};

enum dwarf_unwind_result {
    DWARF_UNWIND_NO_FDE,  // no call frame information for the address
    DWARF_UNWIND_FAILED,  // there is, but it couldn't be applied
    DWARF_UNWIND_OK,
    DWARF_UNWIND_END,  // the return address is undefined: the outermost frame
};

unsigned
dwarf_unwind_sp(dwarf_unwind_machine machine);

unsigned
dwarf_unwind_fp(dwarf_unwind_machine machine);

unsigned
dwarf_unwind_pc(dwarf_unwind_machine machine);

DWORD
dwarf_unwind_callee_saved(dwarf_unwind_machine machine);

// Unwinds the frame whose registers are in regs, into its caller's, looking up
// the call frame information at vma, the module's address (at its preferred
// base) for the frame's pc.
dwarf_unwind_result
dwarf_unwind_step(dwarf_module *dwarf, const dwarf_unwind_target *target, Dwarf_Addr vma,
                  const dwarf_unwind_regs *regs, dwarf_unwind_regs *caller);

// Logs the known registers with OutputDebugString
void
dwarf_unwind_log_regs(dwarf_unwind_machine machine, const char *what,
                      const dwarf_unwind_regs *regs);

void
dwarf_unwind_free(dwarf_module *dwarf);
