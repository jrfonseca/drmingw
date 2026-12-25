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

#pragma once


#include <windows.h>


#define NOTICE_TIMEOUT 5 // seconds
#define NOTICE_NO_TIMEOUT 0


// Show szText in a dialog with the given MB_ICON* icon, and return once it's
// closed, or closes itself after nTimeout seconds.
//
// For tests, the DRMINGW_NOTICE_TIMEOUT environment variable overrides the
// timeout, if there is one, and 0 disables it.
void
showNotice(UINT uIcon, LPCWSTR szText, int nTimeout = NOTICE_TIMEOUT);
