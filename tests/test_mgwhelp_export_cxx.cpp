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
 * A C++ export of test_mgwhelp_export.dll, whose name is mangled, as
 * _ZN15test_mgwhelp_ns8export_cEi, for mgwhelp to demangle.
 */


namespace test_mgwhelp_ns {

__declspec(dllexport) int
export_c(int x);

__declspec(dllexport) int
export_c(int x)
{
    return x * 7 + 3;
}

} // namespace test_mgwhelp_ns
