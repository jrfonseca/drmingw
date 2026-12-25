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

#include "notice.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>

#include <windowsx.h>

#include "resource.h"


#define COUNTDOWN_TIMER_ID 1


struct Notice {
    UINT uIcon;
    LPCWSTR szText;
    int nSecondsLeft;
};


static LPCWSTR
getIconId(UINT uIcon)
{
    switch (uIcon) {
    case MB_ICONERROR:
        return IDI_ERROR;
    case MB_ICONWARNING:
        return IDI_WARNING;
    default:
        return IDI_INFORMATION;
    }
}


static void
updateButton(HWND hDlg, int nSecondsLeft)
{
    wchar_t szButton[32];
    _snwprintf(szButton, _countof(szButton), L"OK (%d)", nSecondsLeft);
    szButton[_countof(szButton) - 1] = L'\0';
    SetDlgItemTextW(hDlg, IDOK, szButton);
}


// Size the dialog to fit its text, and center it on the screen.
static void
layoutNotice(HWND hDlg, LPCWSTR szText)
{
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    GetMonitorInfo(MonitorFromWindow(hDlg, MONITOR_DEFAULTTOPRIMARY), &mi);
    const RECT &rcWork = mi.rcWork;

    HWND hText = GetDlgItem(hDlg, IDC_NOTICE_TEXT);
    RECT rcText = {0, 0, (rcWork.right - rcWork.left) * 5 / 8, 0};
    HDC hdc = GetDC(hText);
    HGDIOBJ hFontOld = SelectObject(hdc, GetWindowFont(hText));
    DrawTextW(hdc, szText, -1, &rcText, DT_CALCRECT | DT_EXPANDTABS | DT_NOPREFIX | DT_WORDBREAK);
    SelectObject(hdc, hFontOld);
    ReleaseDC(hText, hdc);

    RECT rcIcon;
    GetWindowRect(GetDlgItem(hDlg, IDC_NOTICE_ICON), &rcIcon);
    int cxIcon = rcIcon.right - rcIcon.left;
    int cyIcon = rcIcon.bottom - rcIcon.top;

    RECT rcButton;
    GetWindowRect(GetDlgItem(hDlg, IDOK), &rcButton);
    int cxButton = rcButton.right - rcButton.left;
    int cyButton = rcButton.bottom - rcButton.top;

    RECT rcMargin = {0, 0, 7, 7};
    MapDialogRect(hDlg, &rcMargin);
    int cxMargin = rcMargin.right;
    int cyMargin = rcMargin.bottom;

    int cyBody = std::max<int>(cyIcon, rcText.bottom);
    int cx = cxMargin + cxIcon + cxMargin + std::max<int>(rcText.right, cxButton) + cxMargin;
    int cy = cyMargin + cyBody + cyMargin + cyButton + cyMargin;

    MoveWindow(GetDlgItem(hDlg, IDC_NOTICE_ICON), cxMargin, cyMargin, cxIcon, cyIcon, FALSE);
    MoveWindow(hText, cxMargin + cxIcon + cxMargin, cyMargin + (cyBody - rcText.bottom) / 2,
               rcText.right, rcText.bottom, FALSE);
    MoveWindow(GetDlgItem(hDlg, IDOK), (cx - cxButton) / 2, cy - cyMargin - cyButton, cxButton,
               cyButton, FALSE);

    RECT rc = {0, 0, cx, cy};
    AdjustWindowRectEx(&rc, GetWindowStyle(hDlg), FALSE, GetWindowExStyle(hDlg));
    cx = rc.right - rc.left;
    cy = rc.bottom - rc.top;
    MoveWindow(hDlg, (rcWork.left + rcWork.right - cx) / 2, (rcWork.top + rcWork.bottom - cy) / 2,
               cx, cy, FALSE);
}


static INT_PTR CALLBACK
NoticeDlgProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    switch (Message) {
    case WM_INITDIALOG: {
        SetWindowLongPtr(hDlg, DWLP_USER, lParam);
        const Notice *pNotice = reinterpret_cast<const Notice *>(lParam);
        SendDlgItemMessage(hDlg, IDC_NOTICE_ICON, STM_SETICON,
                           (WPARAM)LoadIconW(NULL, getIconId(pNotice->uIcon)), 0);
        SetDlgItemTextW(hDlg, IDC_NOTICE_TEXT, pNotice->szText);
        layoutNotice(hDlg, pNotice->szText);
        if (pNotice->nSecondsLeft > 0) {
            updateButton(hDlg, pNotice->nSecondsLeft);
            SetTimer(hDlg, COUNTDOWN_TIMER_ID, 1000, NULL);
        }
        return TRUE;
    }
    case WM_TIMER: {
        Notice *pNotice = reinterpret_cast<Notice *>(GetWindowLongPtr(hDlg, DWLP_USER));
        if (--pNotice->nSecondsLeft > 0) {
            updateButton(hDlg, pNotice->nSecondsLeft);
        } else {
            DestroyWindow(hDlg);
        }
        return TRUE;
    }
    case WM_COMMAND:
        // Esc and the close button send IDCANCEL
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(hDlg);
            return TRUE;
        }
        break;
    }
    return FALSE;
}


void
showNotice(UINT uIcon, LPCWSTR szText, int nTimeout)
{
    if (nTimeout != NOTICE_NO_TIMEOUT) {
        const wchar_t *szTimeout = _wgetenv(L"DRMINGW_NOTICE_TIMEOUT");
        if (szTimeout) {
            nTimeout = _wtoi(szTimeout);
        }
    }

    Notice notice = {uIcon, szText, nTimeout};
    HWND hDlg = CreateDialogParamW(GetModuleHandle(NULL), MAKEINTRESOURCEW(IDD_NOTICE), NULL,
                                   NoticeDlgProc, reinterpret_cast<LPARAM>(&notice));
    assert(hDlg);

    MessageBeep(uIcon);
    ShowWindow(hDlg, SW_SHOWNORMAL);
    SetForegroundWindow(hDlg);

    MSG Msg;
    while (IsWindow(hDlg) && GetMessage(&Msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessage(hDlg, &Msg)) {
            TranslateMessage(&Msg);
            DispatchMessage(&Msg);
        }
    }
}
