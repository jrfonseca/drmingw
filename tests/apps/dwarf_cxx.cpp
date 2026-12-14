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
 * The C++ compilation unit of the dwarf apps (see dwarf.c), whose functions'
 * names must be reported qualified.
 */

#include "dwarf_app.h"


namespace dwarf_ns {

struct Klass
{
    NO_INLINE void method(int which);
    NO_INLINE static void static_method(int which);
};

NO_INLINE void
Klass::method(int which)
{
    if (which) {
        CRASH(); // @cxx_method
    }
}

NO_INLINE void
Klass::static_method(int which)
{
    if (which) {
        CRASH(); // @cxx_static
    }
}

template <typename T>
NO_INLINE void
templ(T which)
{
    if (which) {
        CRASH(); // @cxx_template
    }
}

NO_INLINE void
overload(int which)
{
    if (which) {
        CRASH();
    }
}

NO_INLINE void
overload(double which)
{
    if (which) {
        CRASH(); // @cxx_overload
    }
}

} // namespace dwarf_ns


extern "C" void
cxx_method(int which)
{
    dwarf_ns::Klass k;
    k.method(which); LINE_BARRIER
}

extern "C" void
cxx_static(int which)
{
    dwarf_ns::Klass::static_method(which); LINE_BARRIER
}

extern "C" void
cxx_template(int which)
{
    dwarf_ns::templ<int>(which); LINE_BARRIER
}

extern "C" void
cxx_overload(int which)
{
    dwarf_ns::overload(0);
    dwarf_ns::overload((double)which); LINE_BARRIER
}
