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
 * A compilation unit whose abbreviation has an attribute twice, as GCC 7 emits
 * for DW_AT_object_pointer.  libdwarf rejects such abbreviations unless told
 * not to, and then reads none of the compilation units after it, so it's
 * linked before the others (see CMakeLists.txt).
 */

#if defined(__x86_64__) || defined(__aarch64__)
#  define ADDRESS_SIZE 8
#else
#  define ADDRESS_SIZE 4
#endif

#define DW_TAG_compile_unit 0x11
#define DW_CHILDREN_no 0
#define DW_AT_name 0x03
#define DW_FORM_string 0x08

    .section .debug_abbrev,"dr"
.Labbrev:
    .uleb128 1
    .uleb128 DW_TAG_compile_unit
    .byte DW_CHILDREN_no
    .uleb128 DW_AT_name
    .uleb128 DW_FORM_string
    .uleb128 DW_AT_name
    .uleb128 DW_FORM_string
    .byte 0, 0
    .byte 0

    .section .debug_info,"dr"
    .long .Lcu_end - .Lcu_start
.Lcu_start:
    .short 4
    .secrel32 .Labbrev
    .byte ADDRESS_SIZE
    .uleb128 1
    .asciz "dwarf_dup_attr.S"
    .asciz "dwarf_dup_attr.S"
.Lcu_end:
