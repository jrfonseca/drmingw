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
 * Unwinding of one stack frame without unwind information: through the frame
 * pointer, or by scanning the stack for a return address.
 */

#pragma once

#include "dwarf_unwind.h"


struct scan_unwind_code {
    DWORD64 module_base;
    DWORD64 module_size;
};

struct scan_unwind_function {
    DWORD64 start;
    // A part split off its function, e.g., GCC's .cold, which may come
    // before the function's start
    bool split;
};

struct scan_unwind_env {
    const dwarf_unwind_target *target;
    void *ctx;

    // Whether the address is in executable code of a module
    bool (*code)(void *ctx, DWORD64 address, scan_unwind_code *code);

    // The start of the function the address is in, if known
    bool (*function)(void *ctx, DWORD64 address, scan_unwind_function *function);

    // Where the stack ends, or 0 if unknown
    DWORD64 stack_base;
};

// The most words scanned for a return address
#define SCAN_UNWIND_MAX_WORDS 4096

// Unwinds the frame whose registers are in regs, into its caller's, where
// address is the frame's pc, or, past the first frame, the pc - 1.
dwarf_unwind_result
scan_unwind_step(const scan_unwind_env *env, DWORD64 address, const dwarf_unwind_regs *regs,
                 dwarf_unwind_regs *caller);
