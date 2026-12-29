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
 * Functions without unwind information (no call frame information, nor, on
 * x86_64, .pdata), each built so that only one way of unwinding gets its
 * caller right.
 */

#if defined(__i386__)
#define SYM(x) _##x
#else
#define SYM(x) x
#endif
#define BEGIN(x) \
    .globl SYM(x); .def SYM(x); .scl 2; .type 32; .endef; .p2align 4; SYM(x):

#define CLOBBER 0x0bad0bad

    .text

#if defined(__i386__)

// Where earlier calls would have returned to, but never run: after a call to
// another function, after a call to an import, and after a call through a
// register, which may have been to any function.  And after an instruction
// whose last bytes, ff 14, start a call, but one too short for its SIB byte.
BEGIN(stale_sites)
    call SYM(scan_nofp)
stale_direct:
    call *__imp__GetTickCount@0
stale_import:
    call *%eax
    .globl _stale_register
_stale_register:
stale_register:
    call *(%eax,%ebx,4)
stale_sib:
    call *0x10(,%ebx,4)
stale_sib_disp:
    ret
    movl $0x14ff0000, %eax
stale_not_call:
    ret

// No frame pointer, so only a scan finds the return address
BEGIN(scan_nofp)
    pushl %ebp
    subl $24, %esp
    movl $CLOBBER, %ebp
    xorl %eax, %eax
    movl %eax, 0(%esp)
    movl %eax, 4(%esp)
    movl %eax, 8(%esp)
    movl %eax, 12(%esp)
    movl %eax, 16(%esp)
    movl %eax, 20(%esp)
    call SYM(unwind_callback)
    addl $24, %esp
    popl %ebp
    ret

// Below its return address, which is after a call to it, those of
// stale_sites
BEGIN(scan_stale)
    pushl %ebp
    subl $24, %esp
    movl $CLOBBER, %ebp
    movl $stale_register, 0(%esp)
    movl $stale_direct, 4(%esp)
    movl $stale_import, 8(%esp)
    movl $stale_sib, 12(%esp)
    movl $stale_sib_disp, 16(%esp)
    movl $stale_not_call, 20(%esp)
    call SYM(unwind_callback)
    addl $24, %esp
    popl %ebp
    ret

BEGIN(scan_stale_caller)
    pushl %ebp
    movl %esp, %ebp
    call SYM(scan_stale)
    popl %ebp
    ret

// A function without a frame pointer, called by one with it, so that the
// frame pointer chain skips it
BEGIN(fpo_outer)
    pushl %ebp
    movl %esp, %ebp
    subl $8, %esp
    call SYM(fpo_inner)
    movl %ebp, %esp
    popl %ebp
    ret

BEGIN(fpo_inner)
    subl $12, %esp
    xorl %eax, %eax
    movl %eax, 0(%esp)
    movl %eax, 4(%esp)
    movl %eax, 8(%esp)
    call SYM(unwind_callback)
    addl $12, %esp
    ret

// Calls through a jmp, as incremental linking does, to a function with a
// return address below its own that may be after a call to it
BEGIN(thunk_caller)
    subl $12, %esp
    call thunk_jmp
    addl $12, %esp
    ret
thunk_jmp:
    jmp SYM(thunked)

BEGIN(thunked)
    subl $12, %esp
    movl $stale_register, 0(%esp)
    xorl %eax, %eax
    movl %eax, 4(%esp)
    movl %eax, 8(%esp)
    call SYM(unwind_callback)
    addl $12, %esp
    ret

// A frame pointer, set up after a mov edi, edi for hot patching, and with
// the other encoding of mov ebp, esp, below which is a return address that a
// scan would take
BEGIN(fp_hotpatch)
    .byte 0x8b, 0xff
    pushl %ebp
    .byte 0x8b, 0xec
    subl $8, %esp
    movl $stale_register, 0(%esp)
    movl $0, 4(%esp)
    call SYM(unwind_callback)
    movl %ebp, %esp
    popl %ebp
    ret

// Realign the stack, as GCC does, with a copy of the return address below the
// aligned address.  The second calls a function that hides the frame pointer.
#define REALIGNED(name, callee) \
BEGIN(name) \
    leal 4(%esp), %ecx; \
    andl $-16, %esp; \
    pushl -4(%ecx); \
    pushl %ebp; \
    movl %esp, %ebp; \
    pushl %ecx; \
    subl $4, %esp; \
    call SYM(callee); \
    addl $4, %esp; \
    popl %ecx; \
    popl %ebp; \
    leal -4(%ecx), %esp; \
    ret
REALIGNED(realigned, unwind_callback)
REALIGNED(realigned_nofp, scan_nofp)

// Returns to the same address twice in a few words too, but in frames of its own
BEGIN(recursive_caller)
    pushl %ebx
    movl $3, %ebx
    call SYM(recursive)
    popl %ebx
    ret

BEGIN(recursive)
    pushl %eax
    decl %ebx
    jz 1f
    call SYM(recursive)
    popl %eax
    ret
1:
    call SYM(unwind_callback)
    popl %eax
    ret

// Its return address is past the words a scan reads, 16 KB here, so the walk
// ends there.  The frame is zeroed, so that no word a scan reads is one, and
// doesn't end on a page boundary, so that neither does the scan.
BEGIN(scan_limit)
    pushl %ebp
    pushl %esi
    pushl %edi
    movl %esp, %esi
    movl $5, %ecx
1:
    subl $4096, %esp
    orl $0, (%esp)
    loop 1b
    andl $-4096, %esp
    orl $0, (%esp)
    subl $64, %esp
    orl $0, (%esp)
    movl %esp, %edi
    movl %esi, %ecx
    subl %esp, %ecx
    shrl $2, %ecx
    xorl %eax, %eax
    rep stosl
    movl $CLOBBER, %ebp
    call SYM(unwind_callback)
    movl %esi, %esp
    popl %edi
    popl %esi
    popl %ebp
    ret

// An import thunk, and where a call to it returns
BEGIN(import_thunk_caller)
    call SYM(import_thunk)
    .globl SYM(import_thunk_return)
SYM(import_thunk_return):
    ret

BEGIN(import_thunk)
    jmp *__imp__GetTickCount@0

#elif defined(__x86_64__)

BEGIN(stale_sites)
    call SYM(scan_nofp)
    .globl stale_direct
stale_direct:
    call *__imp_GetTickCount(%rip)
stale_import:
    call *%rax
    .globl stale_register
stale_register:
    call *(%rax,%rbx,8)
stale_sib:
    call *0x10(,%rbx,8)
stale_sib_disp:
    ret
    movl $0x14ff0000, %eax
stale_not_call:
    ret

// Without .pdata, which DbgHelp would take for a leaf function
BEGIN(scan_nofp)
    pushq %rbp
    subq $48, %rsp
    movq $CLOBBER, %rbp
    xorl %eax, %eax
    movq %rax, 32(%rsp)
    movq %rax, 40(%rsp)
    call SYM(unwind_callback)
    addq $48, %rsp
    popq %rbp
    ret

// Above the callee's home space
BEGIN(scan_stale)
    pushq %rbp
    subq $80, %rsp
    movq $CLOBBER, %rbp
    leaq stale_register(%rip), %rax
    movq %rax, 32(%rsp)
    leaq stale_direct(%rip), %rax
    movq %rax, 40(%rsp)
    leaq stale_import(%rip), %rax
    movq %rax, 48(%rsp)
    leaq stale_sib(%rip), %rax
    movq %rax, 56(%rsp)
    leaq stale_sib_disp(%rip), %rax
    movq %rax, 64(%rsp)
    leaq stale_not_call(%rip), %rax
    movq %rax, 72(%rsp)
    call SYM(unwind_callback)
    addq $80, %rsp
    popq %rbp
    ret

BEGIN(scan_stale_caller)
    pushq %rbp
    movq %rsp, %rbp
    subq $32, %rsp
    call SYM(scan_stale)
    movq %rbp, %rsp
    popq %rbp
    ret

BEGIN(fpo_outer)
    pushq %rbp
    movq %rsp, %rbp
    subq $32, %rsp
    call SYM(fpo_inner)
    movq %rbp, %rsp
    popq %rbp
    ret

BEGIN(fpo_inner)
    subq $56, %rsp
    xorl %eax, %eax
    movq %rax, 32(%rsp)
    movq %rax, 40(%rsp)
    movq %rax, 48(%rsp)
    call SYM(unwind_callback)
    addq $56, %rsp
    ret

BEGIN(thunk_caller)
    subq $40, %rsp
    call thunk_jmp
    addq $40, %rsp
    ret
thunk_jmp:
    jmp SYM(thunked)

BEGIN(thunked)
    subq $56, %rsp
    leaq stale_register(%rip), %rax
    movq %rax, 32(%rsp)
    xorl %eax, %eax
    movq %rax, 40(%rsp)
    movq %rax, 48(%rsp)
    call SYM(unwind_callback)
    addq $56, %rsp
    ret

// With the other encoding of mov rbp, rsp
BEGIN(fp_hotpatch)
    pushq %rbp
    .byte 0x48, 0x8b, 0xec
    subq $48, %rsp
    leaq stale_register(%rip), %rax
    movq %rax, 32(%rsp)
    movq $0, 40(%rsp)
    call SYM(unwind_callback)
    movq %rbp, %rsp
    popq %rbp
    ret

#define REALIGNED(name, callee) \
BEGIN(name) \
    leaq 8(%rsp), %r10; \
    andq $-32, %rsp; \
    pushq -8(%r10); \
    pushq %rbp; \
    movq %rsp, %rbp; \
    pushq %r10; \
    subq $40, %rsp; \
    call SYM(callee); \
    addq $40, %rsp; \
    popq %r10; \
    popq %rbp; \
    leaq -8(%r10), %rsp; \
    ret
REALIGNED(realigned, unwind_callback)
REALIGNED(realigned_nofp, scan_nofp)

BEGIN(recursive_caller)
    pushq %rbx
    movl $3, %ebx
    call SYM(recursive)
    popq %rbx
    ret

BEGIN(recursive)
    pushq %rax
    decl %ebx
    jz 1f
    call SYM(recursive)
    popq %rax
    ret
1:
    subq $32, %rsp
    call SYM(unwind_callback)
    addq $32, %rsp
    popq %rax
    ret

// Past 32 KB here
BEGIN(scan_limit)
    pushq %rbp
    pushq %rsi
    pushq %rdi
    movq %rsp, %rsi
    movl $9, %ecx
1:
    subq $4096, %rsp
    orq $0, (%rsp)
    loop 1b
    andq $-4096, %rsp
    orq $0, (%rsp)
    subq $64, %rsp
    orq $0, (%rsp)
    movq %rsp, %rdi
    movq %rsi, %rcx
    subq %rsp, %rcx
    shrq $3, %rcx
    xorl %eax, %eax
    rep stosq
    movq $CLOBBER, %rbp
    call SYM(unwind_callback)
    movq %rsi, %rsp
    popq %rdi
    popq %rsi
    popq %rbp
    ret

// An import thunk, and where a call to it returns
BEGIN(import_thunk_caller)
    call SYM(import_thunk)
    .globl SYM(import_thunk_return)
SYM(import_thunk_return):
    ret

BEGIN(import_thunk)
    jmp *__imp_GetTickCount(%rip)

// Without .pdata, as leaf functions are
BEGIN(leaf)
    xorl %eax, %eax
    ret

// With .pdata, but a word below its return address that a scan would take
// for one, so that only DbgHelp's unwinding through .pdata gets it right
BEGIN(pdata_stale)
    .seh_proc SYM(pdata_stale)
    pushq %rbp
    .seh_pushreg %rbp
    subq $48, %rsp
    .seh_stackalloc 48
    .seh_endprologue
    movq $CLOBBER, %rbp
    leaq stale_register(%rip), %rax
    movq %rax, 32(%rsp)
    call SYM(unwind_callback)
    addq $48, %rsp
    popq %rbp
    ret
    .seh_endproc

// Calls a function that only DbgHelp unwinds, with rbp zero, which isn't the end
// of the stack, as without a frame pointer it's a register like any other
BEGIN(pdata_zero_bp)
    .seh_proc SYM(pdata_zero_bp)
    pushq %rbp
    .seh_pushreg %rbp
    subq $32, %rsp
    .seh_stackalloc 32
    .seh_endprologue
    xorl %ebp, %ebp
    call SYM(pdata_stale)
    addq $32, %rsp
    popq %rbp
    ret
    .seh_endproc

#endif
