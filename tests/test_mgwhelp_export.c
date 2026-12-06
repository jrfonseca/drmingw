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
 * A DLL without symbols (it's linked stripped), which test_mgwhelp loads
 * without telling DbgHelp, so that addresses within it can only be named
 * after its exports, by mgwhelp's own fallback (pe_find_export), on Windows
 * too, where DbgHelp otherwise names them itself.
 */


__declspec(dllexport) int test_mgwhelp_export_a(int x);
__declspec(dllexport) int test_mgwhelp_export_b(int x);


__declspec(dllexport) int
test_mgwhelp_export_a(int x)
{
    return x * 3 + 1;
}


__declspec(dllexport) int
test_mgwhelp_export_b(int x)
{
    return x * 5 + 2;
}
