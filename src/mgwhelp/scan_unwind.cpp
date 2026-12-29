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
 * A word on the stack may be a return address when it points into a module's
 * code, just past a call instruction.  Where the call's target can be worked
 * out, it should be the function the frame is in, which rules out most return
 * addresses that earlier calls left behind.  So the scan takes the first word
 * after a call to the function, or else the first after a call whose target
 * isn't known (through a register or vtable), or else the first after a call
 * to another function, as a function that was tail-called has.  On x86_64, the
 * word at the stack pointer goes before all these in the first frame, which
 * should be a leaf's.
 */

#include "scan_unwind.h"

#include <string.h>

#include "outdbg.h"


enum candidate_kind {
    CANDIDATE_NONE,     // not a return address
    CANDIDATE_REFUTED,  // after a call to another function
    CANDIDATE_UNKNOWN,  // after a call whose target isn't known
    CANDIDATE_CONFIRMED,  // after a call to the frame's function
};

static const char *const candidate_names[] = {
    "none",
    "refuted",
    "unknown",
    "confirmed",
};

struct callee_info {
    DWORD64 address;
    bool has_code;
    scan_unwind_code code;
    bool has_function;
    scan_unwind_function function;
};


static unsigned
word_size(const scan_unwind_env *env)
{
    return env->target->machine == DWARF_UNWIND_I386 ? 4 : 8;
}


static DWORD64
wrap(const scan_unwind_env *env, DWORD64 address)
{
    return env->target->machine == DWARF_UNWIND_I386 ? (DWORD)address : address;
}


static bool
read_memory(const scan_unwind_env *env, DWORD64 address, void *buffer, DWORD size)
{
    return env->target->read(env->target->ctx, address, buffer, size);
}


static bool
read_word(const scan_unwind_env *env, DWORD64 address, DWORD64 *value)
{
    if (env->target->machine == DWARF_UNWIND_I386) {
        DWORD word;
        if (!read_memory(env, address, &word, sizeof word)) {
            return false;
        }
        *value = word;
        return true;
    }
    return read_memory(env, address, value, sizeof *value);
}


static INT32
read_int32(const BYTE *p)
{
    INT32 value;
    memcpy(&value, p, sizeof value);
    return value;
}


// The pointer that a [disp32] operand, absolute on x86 and relative to the
// next instruction on x86_64, refers to
static DWORD64
disp32_address(const scan_unwind_env *env, DWORD64 next, INT32 disp)
{
    if (env->target->machine == DWARF_UNWIND_I386) {
        return (DWORD)disp;
    }
    return next + (INT64)disp;
}


// Decodes the call instruction that ends at ret: e8 rel32, or ff /2
static bool
decode_call(const scan_unwind_env *env, DWORD64 ret, bool *target_known, DWORD64 *target)
{
    // b[8 - n] is the byte at ret - n
    BYTE b[8];
    if (ret < sizeof b || !read_memory(env, ret - sizeof b, b, sizeof b)) {
        return false;
    }

    if (b[3] == 0xe8) {
        *target_known = true;
        *target = wrap(env, ret + (INT64)read_int32(&b[4]));
        return true;
    }

    for (unsigned length = 2; length <= 7; ++length) {
        const BYTE *insn = &b[8 - length];
        if (insn[0] != 0xff || ((insn[1] >> 3) & 7) != 2) {
            continue;
        }
        unsigned mod = insn[1] >> 6;
        unsigned rm = insn[1] & 7;
        unsigned expected = 2;
        if (mod != 3) {
            if (rm == 4) {
                if (length < 3) {
                    continue;
                }
                ++expected;
                if (mod == 0 && (insn[2] & 7) == 5) {
                    expected += 4;
                }
            } else if (mod == 0 && rm == 5) {
                expected += 4;
            }
            if (mod == 1) {
                expected += 1;
            } else if (mod == 2) {
                expected += 4;
            }
        }
        if (expected != length) {
            continue;
        }

        *target_known = false;
        if (mod == 0 && rm == 5) {
            DWORD64 pointer = disp32_address(env, ret, read_int32(&insn[2]));
            *target_known = read_word(env, pointer, target);
        }
        return true;
    }

    return false;
}


// Import thunks and incremental linking thunks: jmp rel32 or rel8, or
// jmp [disp32].  Up to the address the frame is at, which may be a thunk's.
static DWORD64
follow_thunks(const scan_unwind_env *env, DWORD64 target, DWORD64 address)
{
    for (unsigned i = 0; i < 2 && target != address; ++i) {
        BYTE b[6];
        if (!read_memory(env, target, b, sizeof b)) {
            break;
        }
        if (b[0] == 0xe9) {
            target = wrap(env, target + 5 + (INT64)read_int32(&b[1]));
        } else if (b[0] == 0xeb) {
            target = wrap(env, target + 2 + (INT64)(signed char)b[1]);
        } else if (b[0] == 0xff && b[1] == 0x25) {
            DWORD64 pointer = disp32_address(env, target + 6, read_int32(&b[2]));
            if (!read_word(env, pointer, &target)) {
                break;
            }
        } else {
            break;
        }
    }
    return target;
}


static candidate_kind
check_candidate(const scan_unwind_env *env, const callee_info *callee, DWORD64 slot, DWORD64 ret)
{
    bool debug = env->target->debug;

    scan_unwind_code code;
    if (!env->code(env->ctx, ret, &code)) {
        return CANDIDATE_NONE;
    }

    bool target_known = false;
    DWORD64 target = 0;
    if (!decode_call(env, ret, &target_known, &target)) {
        if (debug) {
            OutputDebug("MGWHELP: unwind: scan: [0x%I64x] = 0x%I64x: no call before it\n", slot,
                        ret);
        }
        return CANDIDATE_NONE;
    }

    candidate_kind kind = CANDIDATE_UNKNOWN;
    const char *why = "";
    if (target_known && callee->has_code) {
        target = follow_thunks(env, target, callee->address);
        if (target - callee->code.module_base >= callee->code.module_size) {
            kind = CANDIDATE_REFUTED;
            why = ", in another module";
        } else if (!(callee->has_function && callee->function.split) &&
                   (target > callee->address ||
                    (callee->has_function && target < callee->function.start))) {
            kind = CANDIDATE_REFUTED;
            why = ", another function";
        } else {
            kind = CANDIDATE_CONFIRMED;
        }
    }

    // Left by a call the function itself made, as no tail call returns there
    scan_unwind_function function;
    if (kind == CANDIDATE_REFUTED && callee->has_function &&
        env->function(env->ctx, ret - 1, &function) &&
        function.start == callee->function.start) {
        kind = CANDIDATE_NONE;
        why = ", from the function itself";
    }

    if (debug) {
        if (target_known) {
            OutputDebug("MGWHELP: unwind: scan: [0x%I64x] = 0x%I64x: call 0x%I64x: %s%s\n", slot,
                        ret, target, kind == CANDIDATE_NONE ? "refuted" : candidate_names[kind],
                        why);
        } else {
            OutputDebug("MGWHELP: unwind: scan: [0x%I64x] = 0x%I64x: indirect call: %s\n", slot,
                        ret, candidate_names[kind]);
        }
    }
    return kind;
}


static bool
has_frame_pointer_prologue(const scan_unwind_env *env, const callee_info *callee)
{
    if (!callee->has_function || callee->function.split) {
        return false;
    }

    // Each optionally after mov edi, edi (8b ff), for hot patching
    static const BYTE i386_prologues[][3] = {
        {0x55, 0x89, 0xe5},  // push ebp; mov ebp, esp (GNU as)
        {0x55, 0x8b, 0xec},  // push ebp; mov ebp, esp
    };
    static const BYTE amd64_prologues[][4] = {
        {0x55, 0x48, 0x89, 0xe5},  // push rbp; mov rbp, rsp (GNU as)
        {0x55, 0x48, 0x8b, 0xec},  // push rbp; mov rbp, rsp
    };

    DWORD64 start = callee->function.start;
    BYTE b[6];
    if (!read_memory(env, start, b, sizeof b)) {
        return false;
    }
    unsigned skip = 0;
    if (b[0] == 0x8b && b[1] == 0xff) {
        skip = 2;
    }

    unsigned length = 0;
    if (env->target->machine == DWARF_UNWIND_I386) {
        for (auto &prologue : i386_prologues) {
            if (memcmp(b + skip, prologue, sizeof prologue) == 0) {
                length = skip + sizeof prologue;
            }
        }
    } else {
        for (auto &prologue : amd64_prologues) {
            if (memcmp(b + skip, prologue, sizeof prologue) == 0) {
                length = skip + sizeof prologue;
            }
        }
    }

    // Not until the frame pointer is set
    return length && callee->address >= start + length;
}


// A function that realigns the stack pushes a copy of its return address just
// below the aligned address, for debuggers' sake, which leaves the original
// less than the alignment above it
static DWORD64
original_slot(const scan_unwind_env *env, const callee_info *callee, DWORD64 slot, DWORD64 ret)
{
    static const DWORD64 MAX_ALIGNMENT = 32;

    // Recursion leaves the same address in several frames
    scan_unwind_function function;
    if (callee->has_function && env->function(env->ctx, ret - 1, &function) &&
        function.start == callee->function.start) {
        return slot;
    }

    unsigned w = word_size(env);
    DWORD64 aligned = slot + w;
    DWORD64 alignment = aligned & (~aligned + 1);
    if (alignment < 16) {
        return slot;
    }
    if (alignment > MAX_ALIGNMENT) {
        alignment = MAX_ALIGNMENT;
    }
    for (DWORD64 other = aligned; other < aligned + alignment; other += w) {
        DWORD64 value;
        if ((env->stack_base > slot && other >= env->stack_base) ||
            !read_word(env, other, &value)) {
            break;
        }
        if (value == ret) {
            return other;
        }
    }
    return slot;
}


static dwarf_unwind_result
take(const scan_unwind_env *env, const callee_info *callee, const dwarf_unwind_regs *regs,
     dwarf_unwind_regs *caller, DWORD64 slot, DWORD64 ret, const char *how)
{
    dwarf_unwind_machine machine = env->target->machine;
    unsigned sp = dwarf_unwind_sp(machine);
    unsigned fp = dwarf_unwind_fp(machine);
    unsigned pc = dwarf_unwind_pc(machine);
    unsigned w = word_size(env);

    DWORD64 frame = regs->r[fp];
    bool fp_valid = (regs->valid >> fp) & 1;
    if (fp_valid && slot == frame + w) {
        // The frame pointer's caller's value is below the return address
        fp_valid = read_word(env, frame, &frame);
    }

    slot = original_slot(env, callee, slot, ret);

    ZeroMemory(caller, sizeof *caller);
    caller->r[pc] = ret;
    caller->r[sp] = slot + w;
    caller->valid = (1u << pc) | (1u << sp);
    if (fp_valid) {
        caller->r[fp] = frame;
        caller->valid |= 1u << fp;
    }

    if (env->target->debug) {
        OutputDebug("MGWHELP: unwind: scan: %s: return address at 0x%I64x\n", how, slot);
    }
    return DWARF_UNWIND_OK;
}


dwarf_unwind_result
scan_unwind_step(const scan_unwind_env *env, DWORD64 address, const dwarf_unwind_regs *regs,
                 dwarf_unwind_regs *caller)
{
    dwarf_unwind_machine machine = env->target->machine;
    unsigned sp = dwarf_unwind_sp(machine);
    unsigned fp = dwarf_unwind_fp(machine);
    unsigned w = word_size(env);
    bool debug = env->target->debug;

    if (!((regs->valid >> sp) & 1)) {
        return DWARF_UNWIND_FAILED;
    }
    DWORD64 stack = regs->r[sp];
    DWORD64 limit = stack + (DWORD64)SCAN_UNWIND_MAX_WORDS * w;
    if (env->stack_base > stack && env->stack_base < limit) {
        limit = env->stack_base;
    }

    callee_info callee = {};
    callee.address = address;
    callee.has_code = env->code(env->ctx, address, &callee.code);
    if (callee.has_code) {
        callee.has_function = env->function(env->ctx, address, &callee.function) &&
                              callee.function.start <= address;
    }
    if (debug) {
        if (callee.has_function) {
            OutputDebug("MGWHELP: unwind: scan: 0x%I64x: function at 0x%I64x%s, stack 0x%I64x to "
                        "0x%I64x\n",
                        address, callee.function.start, callee.function.split ? " (split)" : "",
                        stack, limit);
        } else {
            OutputDebug("MGWHELP: unwind: scan: 0x%I64x: %s, stack 0x%I64x to 0x%I64x\n",
                        address, callee.has_code ? "function unknown" : "not in code", stack,
                        limit);
        }
    }

    // On x86_64, a function without .pdata should be a leaf, so when a thread
    // stops in one, the return address is at the stack pointer.  The call before
    // it is to another function when this one was tail-called.
    bool first_frame = regs->r[dwarf_unwind_pc(machine)] == address;
    if (machine == DWARF_UNWIND_AMD64 && first_frame && callee.has_code &&
        !has_frame_pointer_prologue(env, &callee)) {
        DWORD64 ret;
        if (read_word(env, stack, &ret) &&
            check_candidate(env, &callee, stack, ret) != CANDIDATE_NONE) {
            return take(env, &callee, regs, caller, stack, ret, "leaf");
        }
    }

    // Frame pointers are followed when the function sets one up, or when the
    // call before the return address went to the function
    if ((regs->valid >> fp) & 1) {
        DWORD64 frame = regs->r[fp];
        DWORD64 frame_limit = env->stack_base > stack ? env->stack_base : limit;
        DWORD64 ret;
        if (frame >= stack && frame + 2 * (DWORD64)w <= frame_limit && frame % w == 0 &&
            read_word(env, frame + w, &ret)) {
            candidate_kind kind = check_candidate(env, &callee, frame + w, ret);
            if (kind == CANDIDATE_CONFIRMED ||
                (kind != CANDIDATE_NONE && has_frame_pointer_prologue(env, &callee))) {
                return take(env, &callee, regs, caller, frame + w, ret, "frame pointer");
            }
        }
    }

    // The first return address after a call to this function, or else after
    // a call that may be to it, or else after any call, which tail calls leave
    DWORD64 first[CANDIDATE_CONFIRMED + 1] = {};
    DWORD64 first_ret[CANDIDATE_CONFIRMED + 1] = {};
    bool found[CANDIDATE_CONFIRMED + 1] = {};

    BYTE page[4096];
    for (DWORD64 chunk = stack - stack % w; chunk < limit && !found[CANDIDATE_CONFIRMED];) {
        DWORD64 end = (chunk & ~(DWORD64)(sizeof page - 1)) + sizeof page;
        if (end > limit) {
            end = limit;
        }
        DWORD size = (DWORD)(end - chunk);
        if (!read_memory(env, chunk, page, size)) {
            if (debug) {
                OutputDebug("MGWHELP: unwind: scan: stack unreadable at 0x%I64x\n", chunk);
            }
            break;
        }
        for (DWORD offset = 0; offset + w <= size; offset += w) {
            DWORD64 ret = 0;
            memcpy(&ret, page + offset, w);
            if (ret == 0) {
                continue;
            }
            DWORD64 slot = chunk + offset;
            candidate_kind kind = check_candidate(env, &callee, slot, ret);
            if (kind != CANDIDATE_NONE && !found[kind]) {
                found[kind] = true;
                first[kind] = slot;
                first_ret[kind] = ret;
                if (kind == CANDIDATE_CONFIRMED) {
                    break;
                }
            }
        }
        chunk = end;
    }

    for (int kind = CANDIDATE_CONFIRMED; kind > CANDIDATE_NONE; --kind) {
        if (found[kind]) {
            return take(env, &callee, regs, caller, first[kind], first_ret[kind],
                        candidate_names[kind]);
        }
    }

    if (debug) {
        OutputDebug("MGWHELP: unwind: scan: no return address\n");
    }
    return DWARF_UNWIND_END;
}
