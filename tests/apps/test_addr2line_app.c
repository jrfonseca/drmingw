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
 * Module for tests/test_addr2line.cpp to look addresses up in, built with
 * each app build's debug information (DWARF or PDB):
 *
 *   test_addr2line_app.exe
 *
 * prints the offset, from the image base, of an address in main.
 */


#include <stdio.h>

#include <windows.h>

#ifdef _MSC_VER
#include <intrin.h>
#define NOINLINE __declspec(noinline)
#define RETURN_ADDRESS() _ReturnAddress()
#else
#define NOINLINE __attribute__((noinline))
#define RETURN_ADDRESS() __builtin_return_address(0)
#endif


// Initialized data, so that the file extends well past the debug directory.
// DbgHelp misread such modules when addr2line mapped them as data files.
static volatile char padding[65536] = {1};


static NOINLINE void
report(void)
{
    printf("0x%lx\n", (unsigned long)((UINT_PTR)RETURN_ADDRESS() -
                                      (UINT_PTR)GetModuleHandleA(NULL)));
}


int
main(int argc, char **argv)
{
    report();
    return padding[argc - 1] - 1;
}
