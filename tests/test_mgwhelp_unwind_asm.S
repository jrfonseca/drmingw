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
 * Functions with each kind of DWARF call frame information rule, for
 * test_mgwhelp_unwind.cpp.  unwind_driver(fn) sets the registers that calls
 * preserve to known values, and calls fn, which changes them as its rules
 * describe, and calls unwind_callback(), which walks the stack.
 *
 * test_mgwhelp_unwind_df.S includes this with UNWIND_DEBUG_FRAME, for
 * .debug_frame rather than .eh_frame.
 */

#ifdef UNWIND_DEBUG_FRAME
#define UNWIND_SUFFIX _df
    .cfi_sections .debug_frame
#else
#define UNWIND_SUFFIX _eh
    .cfi_sections .eh_frame
#endif

#define CAT(a, b) a##b
#define XCAT(a, b) CAT(a, b)
#if defined(__i386__)
#define SYM(x) XCAT(_, x)
#else
#define SYM(x) x
#endif
#define FN(x) SYM(XCAT(x, UNWIND_SUFFIX))
#define BEGIN(x) \
    .globl FN(x); .def FN(x); .scl 2; .type 32; .endef; .p2align 4; FN(x):

#define MAGIC_BX 0x11111111
#define MAGIC_SI 0x22222222
#define MAGIC_BP 0x55555555
#define MAGIC_R12 0x12121212
#define CLOBBER 0x0bad0bad

    .text

#if defined(__i386__)

BEGIN(unwind_driver)
    .cfi_startproc
    pushl %ebp
    .cfi_adjust_cfa_offset 4
    .cfi_rel_offset %ebp, 0
    pushl %ebx
    .cfi_adjust_cfa_offset 4
    .cfi_rel_offset %ebx, 0
    pushl %esi
    .cfi_adjust_cfa_offset 4
    .cfi_rel_offset %esi, 0
    pushl %edi
    .cfi_adjust_cfa_offset 4
    .cfi_rel_offset %edi, 0
    movl 20(%esp), %eax
    movl $MAGIC_BX, %ebx
    movl $MAGIC_SI, %esi
    movl $MAGIC_BP, %ebp
    // The stack pointer after the call, which is the callee's CFA
    movl %esp, %edi
    call *%eax
    popl %edi
    .cfi_adjust_cfa_offset -4
    .cfi_restore %edi
    popl %esi
    .cfi_adjust_cfa_offset -4
    .cfi_restore %esi
    popl %ebx
    .cfi_adjust_cfa_offset -4
    .cfi_restore %ebx
    popl %ebp
    .cfi_adjust_cfa_offset -4
    .cfi_restore %ebp
    ret
    .cfi_endproc

// ebx: offset(-8)
BEGIN(cfi_offset)
    .cfi_startproc
    pushl %ebx
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebx, -8
    movl $CLOBBER, %ebx
    call SYM(unwind_callback)
    popl %ebx
    .cfi_adjust_cfa_offset -4
    .cfi_restore %ebx
    ret
    .cfi_endproc

// edi: val_offset(0)
BEGIN(cfi_val_offset)
    .cfi_startproc
    pushl %edi
    .cfi_adjust_cfa_offset 4
    .cfi_escape 0x14, 0x07, 0x00
    movl $CLOBBER, %edi
    call SYM(unwind_callback)
    popl %edi
    .cfi_adjust_cfa_offset -4
    .cfi_restore %edi
    ret
    .cfi_endproc

// ebx: register(esi)
BEGIN(cfi_register)
    .cfi_startproc
    pushl %esi
    .cfi_adjust_cfa_offset 4
    .cfi_offset %esi, -8
    movl %ebx, %esi
    .cfi_register %ebx, %esi
    movl $CLOBBER, %ebx
    call SYM(unwind_callback)
    movl %esi, %ebx
    .cfi_restore %ebx
    popl %esi
    .cfi_adjust_cfa_offset -4
    .cfi_restore %esi
    ret
    .cfi_endproc

// ebx: same_value
BEGIN(cfi_same_value)
    .cfi_startproc
    .cfi_same_value %ebx
    subl $4, %esp
    .cfi_adjust_cfa_offset 4
    call SYM(unwind_callback)
    addl $4, %esp
    .cfi_adjust_cfa_offset -4
    ret
    .cfi_endproc

// esi: undefined
BEGIN(cfi_undefined)
    .cfi_startproc
    pushl %esi
    .cfi_adjust_cfa_offset 4
    .cfi_undefined %esi
    movl $CLOBBER, %esi
    call SYM(unwind_callback)
    popl %esi
    .cfi_adjust_cfa_offset -4
    .cfi_restore %esi
    ret
    .cfi_endproc

// ebx: expression(DW_OP_lit8, DW_OP_minus), i.e., at CFA - 8
BEGIN(cfi_expression)
    .cfi_startproc
    pushl %ebx
    .cfi_adjust_cfa_offset 4
    .cfi_escape 0x10, 0x03, 0x02, 0x38, 0x1c
    movl $CLOBBER, %ebx
    call SYM(unwind_callback)
    popl %ebx
    .cfi_adjust_cfa_offset -4
    .cfi_restore %ebx
    ret
    .cfi_endproc

// edi: val_expression(DW_OP_breg4 8), i.e., the CFA
BEGIN(cfi_val_expression)
    .cfi_startproc
    pushl %edi
    .cfi_adjust_cfa_offset 4
    .cfi_escape 0x16, 0x07, 0x02, 0x74, 0x08
    movl $CLOBBER, %edi
    call SYM(unwind_callback)
    popl %edi
    .cfi_adjust_cfa_offset -4
    .cfi_restore %edi
    ret
    .cfi_endproc

// CFA: ebp + 8, with each kind of constant
BEGIN(cfi_cfa_expression)
    .cfi_startproc
    pushl %ebp
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebp, -8
    movl %esp, %ebp
    .cfi_escape 0x0f, 0x3f, 0x75, 0x00, 0x08, 0x04, 0x22, 0x09, 0x04, 0x22, 0x0a, 0x00, 0x00, 0x22, 0x0b, 0x00, 0x00, 0x22, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x10, 0x00, 0x22, 0x11, 0x00, 0x22, 0x30, 0x22, 0x11, 0x7f, 0x1a, 0x30, 0x1c, 0x23, 0x00
    pushl %ebx
    .cfi_offset %ebx, -12
    movl $CLOBBER, %ebx
    call SYM(unwind_callback)
    popl %ebx
    .cfi_restore %ebx
    popl %ebp
    .cfi_def_cfa %esp, 4
    .cfi_restore %ebp
    ret
    .cfi_endproc

// CFA: DW_OP_bregx 5 -4, DW_OP_deref, i.e., loaded from where it's stored
BEGIN(cfi_deref)
    .cfi_startproc
    pushl %ebp
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebp, -8
    movl %esp, %ebp
    .cfi_def_cfa_register %ebp
    leal 8(%ebp), %eax
    pushl %eax
    .cfi_escape 0x0f, 0x04, 0x92, 0x05, 0x7c, 0x06
    pushl %ebx
    .cfi_offset %ebx, -16
    movl $CLOBBER, %ebx
    call SYM(unwind_callback)
    popl %ebx
    .cfi_restore %ebx
    movl %ebp, %esp
    popl %ebp
    .cfi_def_cfa %esp, 4
    .cfi_restore %ebp
    ret
    .cfi_endproc

// CFA: DW_OP_call_frame_cfa, which mgwhelp doesn't evaluate, so it's
// unwound through ebp
BEGIN(cfi_unsupported)
    .cfi_startproc
    pushl %ebp
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebp, -8
    movl %esp, %ebp
    .cfi_escape 0x0f, 0x01, 0x9c
    call SYM(unwind_callback)
    popl %ebp
    .cfi_def_cfa %esp, 4
    .cfi_restore %ebp
    ret
    .cfi_endproc

// CFA: esp + 0, below the return address, so it's unwound through ebp
BEGIN(cfi_no_grow)
    .cfi_startproc
    pushl %ebp
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebp, -8
    movl %esp, %ebp
    .cfi_def_cfa %esp, 0
    call SYM(unwind_callback)
    popl %ebp
    .cfi_def_cfa %esp, 4
    .cfi_restore %ebp
    ret
    .cfi_endproc

// eip: undefined, i.e., the outermost frame
BEGIN(cfi_end)
    .cfi_startproc
    .cfi_undefined 8
    subl $4, %esp
    .cfi_adjust_cfa_offset 4
    call SYM(unwind_callback)
    addl $4, %esp
    .cfi_adjust_cfa_offset -4
    ret
    .cfi_endproc

// Rules that mgwhelp can't use, so they're unwound through ebp
#define FALLBACK(x, ...) \
    BEGIN(x) .cfi_startproc; pushl %ebp; .cfi_adjust_cfa_offset 4; .cfi_offset %ebp, -8; \
    movl %esp, %ebp; __VA_ARGS__; call SYM(unwind_callback); popl %ebp; \
    .cfi_def_cfa %esp, 4; .cfi_restore %ebp; ret; .cfi_endproc

// CFA: DW_OP_deref, of an empty stack
FALLBACK(cfi_underflow, .cfi_escape 0x0f, 0x01, 0x06)
// CFA: DW_OP_lit0, DW_OP_plus, with one operand
FALLBACK(cfi_binary_underflow, .cfi_escape 0x0f, 0x02, 0x30, 0x22)
// CFA: 17 DW_OP_lit0, more than the evaluator's stack holds
FALLBACK(cfi_overflow, .cfi_escape 0x0f, 0x11, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30)
// CFA: eax + 8, which calls don't preserve, so unknown
FALLBACK(cfi_volatile_cfa, .cfi_def_cfa %eax, 8)
// Return address: register(eax), unknown
FALLBACK(cfi_ra_unknown, .cfi_register 8, 0)
// Return address: same_value
FALLBACK(cfi_ra_same, .cfi_same_value 8)
// Return address: val_expression(DW_OP_lit4), which is no address
FALLBACK(cfi_ra_bogus, .cfi_escape 0x16, 0x08, 0x01, 0x34)

// No call frame information, so it's unwound through ebp
BEGIN(nocfi)
    pushl %ebp
    movl %esp, %ebp
    pushl %esi
    movl $CLOBBER, %esi
    call SYM(unwind_callback)
    popl %esi
    popl %ebp
    ret

// ebx: offset(-8), in the caller of a function unwound through ebp, which
// can't tell ebx
BEGIN(cfi_mixed)
    .cfi_startproc
    pushl %ebx
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebx, -8
    movl $CLOBBER, %ebx
    call FN(nocfi_inner)
    popl %ebx
    .cfi_adjust_cfa_offset -4
    .cfi_restore %ebx
    ret
    .cfi_endproc

BEGIN(nocfi_inner)
    pushl %ebp
    movl %esp, %ebp
    call SYM(unwind_callback)
    popl %ebp
    ret

// CFA: esi + 12, in the caller of a function unwound through ebp, which
// can't tell esi, so it's unwound through ebp too
BEGIN(cfi_esi_cfa)
    .cfi_startproc
    pushl %ebp
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebp, -8
    movl %esp, %ebp
    pushl %esi
    .cfi_adjust_cfa_offset 4
    .cfi_offset %esi, -12
    movl %esp, %esi
    .cfi_def_cfa %esi, 12
    call FN(nocfi_esi)
    popl %esi
    .cfi_def_cfa %esp, 8
    .cfi_restore %esi
    popl %ebp
    .cfi_def_cfa %esp, 4
    .cfi_restore %ebp
    ret
    .cfi_endproc

// Leaves esi near the stack pointer, so that a CFA from it would be wrong but
// readable
BEGIN(nocfi_esi)
    pushl %ebp
    movl %esp, %ebp
    pushl %esi
    movl %esp, %esi
    call SYM(unwind_callback)
    popl %esi
    popl %ebp
    ret

// CFA: ebp + 8, but a scan of its callee can't tell that it changed ebp
BEGIN(cfi_ebp_cfa)
    .cfi_startproc
    pushl %ebp
    .cfi_adjust_cfa_offset 4
    .cfi_offset %ebp, -8
    movl %esp, %ebp
    .cfi_def_cfa %ebp, 8
    call FN(nocfi_ebp)
    popl %ebp
    .cfi_def_cfa %esp, 4
    .cfi_restore %ebp
    ret
    .cfi_endproc

// Leaves ebp outside the stack, where a CFA from it finds what may be a return
// address
BEGIN(nocfi_ebp)
    pushl %ebp
    movl $bogus_frame, %ebp
    call SYM(unwind_callback)
    popl %ebp
    ret

    .data
    .p2align 2
bogus_frame:
    .long CLOBBER
    .long SYM(unwind_callback)
    .text

#elif defined(__x86_64__)

BEGIN(unwind_driver)
    .cfi_startproc
    pushq %rbp
    .cfi_adjust_cfa_offset 8
    .cfi_rel_offset %rbp, 0
    pushq %rbx
    .cfi_adjust_cfa_offset 8
    .cfi_rel_offset %rbx, 0
    pushq %rsi
    .cfi_adjust_cfa_offset 8
    .cfi_rel_offset %rsi, 0
    pushq %rdi
    .cfi_adjust_cfa_offset 8
    .cfi_rel_offset %rdi, 0
    pushq %r12
    .cfi_adjust_cfa_offset 8
    .cfi_rel_offset %r12, 0
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    movq %rcx, %rax
    movq $MAGIC_BX, %rbx
    movq $MAGIC_SI, %rsi
    movq $MAGIC_BP, %rbp
    movq $MAGIC_R12, %r12
    // The stack pointer after the call, which is the callee's CFA
    movq %rsp, %rdi
    call *%rax
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %r12
    .cfi_adjust_cfa_offset -8
    .cfi_restore %r12
    popq %rdi
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rdi
    popq %rsi
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rsi
    popq %rbx
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rbx
    popq %rbp
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rbp
    ret
    .cfi_endproc

// rbx: offset(-16)
BEGIN(cfi_offset)
    .cfi_startproc
    pushq %rbx
    .cfi_adjust_cfa_offset 8
    .cfi_offset %rbx, -16
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    movq $CLOBBER, %rbx
    call SYM(unwind_callback)
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %rbx
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rbx
    ret
    .cfi_endproc

// rdi: val_offset(0)
BEGIN(cfi_val_offset)
    .cfi_startproc
    pushq %rdi
    .cfi_adjust_cfa_offset 8
    .cfi_escape 0x14, 0x05, 0x00
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    movq $CLOBBER, %rdi
    call SYM(unwind_callback)
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %rdi
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rdi
    ret
    .cfi_endproc

// rbx: register(rsi)
BEGIN(cfi_register)
    .cfi_startproc
    pushq %rsi
    .cfi_adjust_cfa_offset 8
    .cfi_offset %rsi, -16
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    movq %rbx, %rsi
    .cfi_register %rbx, %rsi
    movq $CLOBBER, %rbx
    call SYM(unwind_callback)
    movq %rsi, %rbx
    .cfi_restore %rbx
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %rsi
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rsi
    ret
    .cfi_endproc

// rbx: same_value
BEGIN(cfi_same_value)
    .cfi_startproc
    .cfi_same_value %rbx
    subq $40, %rsp
    .cfi_adjust_cfa_offset 40
    call SYM(unwind_callback)
    addq $40, %rsp
    .cfi_adjust_cfa_offset -40
    ret
    .cfi_endproc

// rsi: undefined
BEGIN(cfi_undefined)
    .cfi_startproc
    pushq %rsi
    .cfi_adjust_cfa_offset 8
    .cfi_undefined %rsi
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    movq $CLOBBER, %rsi
    call SYM(unwind_callback)
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %rsi
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rsi
    ret
    .cfi_endproc

// rbx: expression(DW_OP_lit16, DW_OP_minus), i.e., at CFA - 16
BEGIN(cfi_expression)
    .cfi_startproc
    pushq %rbx
    .cfi_adjust_cfa_offset 8
    .cfi_escape 0x10, 0x03, 0x02, 0x40, 0x1c
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    movq $CLOBBER, %rbx
    call SYM(unwind_callback)
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %rbx
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rbx
    ret
    .cfi_endproc

// rdi: val_expression(DW_OP_breg7 48), i.e., the CFA
BEGIN(cfi_val_expression)
    .cfi_startproc
    pushq %rdi
    .cfi_adjust_cfa_offset 8
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    .cfi_escape 0x16, 0x05, 0x02, 0x77, 0x30
    movq $CLOBBER, %rdi
    call SYM(unwind_callback)
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %rdi
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rdi
    ret
    .cfi_endproc

// CFA: rbp + 16, with each kind of constant
BEGIN(cfi_cfa_expression)
    .cfi_startproc
    pushq %rbp
    .cfi_adjust_cfa_offset 8
    .cfi_offset %rbp, -16
    movq %rsp, %rbp
    .cfi_escape 0x0f, 0x3f, 0x76, 0x00, 0x08, 0x08, 0x22, 0x09, 0x08, 0x22, 0x0a, 0x00, 0x00, 0x22, 0x0b, 0x00, 0x00, 0x22, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x10, 0x00, 0x22, 0x11, 0x00, 0x22, 0x30, 0x22, 0x11, 0x7f, 0x1a, 0x30, 0x1c, 0x23, 0x00
    pushq %rbx
    .cfi_offset %rbx, -24
    subq $40, %rsp
    movq $CLOBBER, %rbx
    call SYM(unwind_callback)
    addq $40, %rsp
    popq %rbx
    .cfi_restore %rbx
    popq %rbp
    .cfi_def_cfa %rsp, 8
    .cfi_restore %rbp
    ret
    .cfi_endproc

// CFA: DW_OP_bregx 6 -8, DW_OP_deref, i.e., loaded from where it's stored
BEGIN(cfi_deref)
    .cfi_startproc
    pushq %rbp
    .cfi_adjust_cfa_offset 8
    .cfi_offset %rbp, -16
    movq %rsp, %rbp
    .cfi_def_cfa_register %rbp
    leaq 16(%rbp), %rax
    pushq %rax
    .cfi_escape 0x0f, 0x04, 0x92, 0x06, 0x78, 0x06
    pushq %rbx
    .cfi_offset %rbx, -32
    subq $32, %rsp
    movq $CLOBBER, %rbx
    call SYM(unwind_callback)
    addq $32, %rsp
    popq %rbx
    .cfi_restore %rbx
    movq %rbp, %rsp
    popq %rbp
    .cfi_def_cfa %rsp, 8
    .cfi_restore %rbp
    ret
    .cfi_endproc

// CFA: DW_OP_call_frame_cfa, which mgwhelp doesn't evaluate, so DbgHelp
// unwinds it, through .pdata
BEGIN(cfi_unsupported)
    .seh_proc FN(cfi_unsupported)
    .cfi_startproc
    subq $40, %rsp
    .seh_stackalloc 40
    .seh_endprologue
    .cfi_escape 0x0f, 0x01, 0x9c
    call SYM(unwind_callback)
    addq $40, %rsp
    .cfi_def_cfa %rsp, 8
    ret
    .cfi_endproc
    .seh_endproc

// CFA: rsp + 0, below the return address, so DbgHelp unwinds it
BEGIN(cfi_no_grow)
    .seh_proc FN(cfi_no_grow)
    .cfi_startproc
    subq $40, %rsp
    .seh_stackalloc 40
    .seh_endprologue
    .cfi_def_cfa %rsp, 0
    call SYM(unwind_callback)
    addq $40, %rsp
    .cfi_def_cfa %rsp, 8
    ret
    .cfi_endproc
    .seh_endproc

// rip: undefined, i.e., the outermost frame.  GNU as makes 32 the return
// address's column for x86_64 Windows.
BEGIN(cfi_end)
    .cfi_startproc
    .cfi_return_column 16
    .cfi_undefined 16
    subq $40, %rsp
    .cfi_adjust_cfa_offset 40
    call SYM(unwind_callback)
    addq $40, %rsp
    .cfi_adjust_cfa_offset -40
    ret
    .cfi_endproc

// Rules that mgwhelp can't use, so DbgHelp unwinds them, through .pdata
#define FALLBACK(x, ...) \
    BEGIN(x) .seh_proc FN(x); .cfi_startproc; subq $40, %rsp; .seh_stackalloc 40; \
    .seh_endprologue; .cfi_adjust_cfa_offset 40; __VA_ARGS__; call SYM(unwind_callback); \
    addq $40, %rsp; .cfi_def_cfa %rsp, 8; ret; .cfi_endproc; .seh_endproc

// CFA: DW_OP_deref, of an empty stack
FALLBACK(cfi_underflow, .cfi_escape 0x0f, 0x01, 0x06)
// CFA: DW_OP_lit0, DW_OP_plus, with one operand
FALLBACK(cfi_binary_underflow, .cfi_escape 0x0f, 0x02, 0x30, 0x22)
// CFA: 17 DW_OP_lit0, more than the evaluator's stack holds
FALLBACK(cfi_overflow, .cfi_escape 0x0f, 0x11, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30)
// CFA: rax + 8, which calls don't preserve, so unknown
FALLBACK(cfi_volatile_cfa, .cfi_def_cfa %rax, 8)
// Return address: register(rax), unknown
FALLBACK(cfi_ra_unknown, .cfi_return_column 16; .cfi_register 16, 0)
// Return address: same_value
FALLBACK(cfi_ra_same, .cfi_return_column 16; .cfi_same_value 16)
// Return address: val_expression(DW_OP_lit4), which is no address
FALLBACK(cfi_ra_bogus, .cfi_return_column 16; .cfi_escape 0x16, 0x10, 0x01, 0x34)

// No call frame information, so DbgHelp unwinds it, through .pdata
BEGIN(nocfi)
    .seh_proc FN(nocfi)
    pushq %rsi
    .seh_pushreg %rsi
    subq $32, %rsp
    .seh_stackalloc 32
    .seh_endprologue
    movq $CLOBBER, %rsi
    call SYM(unwind_callback)
    addq $32, %rsp
    popq %rsi
    ret
    .seh_endproc

// rbx: offset(-16), in the caller of a function that DbgHelp unwinds
BEGIN(cfi_mixed)
    .cfi_startproc
    pushq %rbx
    .cfi_adjust_cfa_offset 8
    .cfi_offset %rbx, -16
    subq $32, %rsp
    .cfi_adjust_cfa_offset 32
    movq $CLOBBER, %rbx
    call FN(nocfi_inner)
    addq $32, %rsp
    .cfi_adjust_cfa_offset -32
    popq %rbx
    .cfi_adjust_cfa_offset -8
    .cfi_restore %rbx
    ret
    .cfi_endproc

BEGIN(nocfi_inner)
    .seh_proc FN(nocfi_inner)
    subq $40, %rsp
    .seh_stackalloc 40
    .seh_endprologue
    call SYM(unwind_callback)
    addq $40, %rsp
    ret
    .seh_endproc

#endif
