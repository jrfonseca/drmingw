/*
 * Copyright 2026 Jose Fonseca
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


/*
 * Second compilation unit of test_mgwhelp, whose code the linker places in
 * between the code of the first one, as GNU ld sorts .text$* sections by
 * name.  See test_mgwhelp.cpp.
 */


#include "test_mgwhelp.h"


const DWORD interleaved_b_line = __LINE__; __attribute__((section(".text$a2"), noinline)) int interleaved_b(int x) {
    return x * 5;
}
