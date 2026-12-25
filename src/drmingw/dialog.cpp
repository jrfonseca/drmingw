/*
 * Copyright 2002-2013 Jose Fonseca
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

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <richedit.h>

#include "debugger.h"
#include "resource.h"
#include "dialog.h"
#include "version.h"

static HINSTANCE g_hInstance = NULL;

static HWND g_hWnd = NULL;
static HWND g_hStatus = NULL;


#define WM_USER_APPEND_TEXT (WM_USER + 1)
#define WM_USER_SET_STATUS (WM_USER + 2)


/*
 * Status bar
 *
 * A window of our own, rather than a status bar control, whose owner-drawn
 * parts lose their text, so that the text can still be read with WM_GETTEXT.
 */

#define STATUS_TIMER_ID 1
#define STATUS_TIMER_MS 30

static const COLORREF g_crStatusFill = RGB(0xCC, 0xE4, 0xF7);
static const COLORREF g_crStatusError = RGB(0xC0, 0x00, 0x00);

static HFONT g_hStatusFont = NULL;
static int g_cyStatus = 0;
static int g_nStatusPercent = STATUS_NO_PROGRESS;
static BOOL g_bStatusError = FALSE;
static unsigned g_uStatusTick = 0;


static void
paintStatus(HWND hwnd, HDC hdc)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cx = rc.right - rc.left;
    int cy = rc.bottom - rc.top;
    if (cx <= 0 || cy <= 0) {
        return;
    }

    // Draw off screen, so that the moving band doesn't flicker
    HDC hdcMem = CreateCompatibleDC(hdc);
    HBITMAP hbm = CreateCompatibleBitmap(hdc, cx, cy);
    HGDIOBJ hbmOld = SelectObject(hdcMem, hbm);

    FillRect(hdcMem, &rc, GetSysColorBrush(COLOR_3DFACE));

    wchar_t szText[1024];
    int cchText = GetWindowTextW(hwnd, szText, _countof(szText));

    if (cchText > 0 && !g_bStatusError && g_nStatusPercent != STATUS_NO_PROGRESS) {
        RECT rcFill = rc;
        if (g_nStatusPercent >= 0) {
            rcFill.right = rc.left + MulDiv(cx, std::min(g_nStatusPercent, 100), 100);
        } else {
            int cxBand = std::max(cx / 4, 1);
            int nStep = std::max(cx / 50, 1);
            rcFill.left = rc.left + (int)((g_uStatusTick * nStep) % (unsigned)(cx + cxBand)) - cxBand;
            rcFill.right = rcFill.left + cxBand;
        }
        HBRUSH hbrFill = CreateSolidBrush(g_crStatusFill);
        FillRect(hdcMem, &rcFill, hbrFill);
        DeleteObject(hbrFill);
    }

    DrawEdge(hdcMem, &rc, BDR_SUNKENOUTER, BF_TOP);

    if (cchText > 0) {
        HGDIOBJ hFontOld = SelectObject(hdcMem, g_hStatusFont ? g_hStatusFont : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(hdcMem, TRANSPARENT);
        SetTextColor(hdcMem, g_bStatusError ? g_crStatusError : RGB(0x20, 0x20, 0x20));
        RECT rcText = rc;
        InflateRect(&rcText, -cy / 3, 0);
        DrawTextW(hdcMem, szText, cchText, &rcText,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(hdcMem, hFontOld);
    }

    BitBlt(hdc, 0, 0, cx, cy, hdcMem, 0, 0, SRCCOPY);

    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
}


static LRESULT CALLBACK
StatusWndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    switch (Message) {
    case WM_CREATE: {
        NONCLIENTMETRICSW ncm;
        ZeroMemory(&ncm, sizeof ncm);
        ncm.cbSize = sizeof ncm;
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) {
            g_hStatusFont = CreateFontIndirectW(&ncm.lfStatusFont);
        }
        HDC hdc = GetDC(hwnd);
        HGDIOBJ hFontOld = SelectObject(hdc, g_hStatusFont ? g_hStatusFont : GetStockObject(DEFAULT_GUI_FONT));
        TEXTMETRICW tm;
        int cyText = GetTextMetricsW(hdc, &tm) ? tm.tmHeight : 16;
        SelectObject(hdc, hFontOld);
        ReleaseDC(hwnd, hdc);
        g_cyStatus = cyText + cyText / 2;
        return 0;
    }
    case WM_USER_SET_STATUS: {
        LPWSTR szText = (LPWSTR)lParam;
        g_nStatusPercent = (short)LOWORD(wParam);
        g_bStatusError = HIWORD(wParam) != 0;
        SetWindowTextW(hwnd, szText ? szText : L"");
        if (szText && !g_bStatusError && g_nStatusPercent < 0 &&
            g_nStatusPercent != STATUS_NO_PROGRESS) {
            SetTimer(hwnd, STATUS_TIMER_ID, STATUS_TIMER_MS, NULL);
        } else {
            KillTimer(hwnd, STATUS_TIMER_ID);
        }
        free(szText);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_TIMER:
        if (wParam == STATUS_TIMER_ID) {
            ++g_uStatusTick;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paintStatus(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, STATUS_TIMER_ID);
        if (g_hStatusFont) {
            DeleteObject(g_hStatusFont);
            g_hStatusFont = NULL;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, Message, wParam, lParam);
}


// The window procedure frees szBuf
// NOLINTBEGIN(clang-analyzer-unix.Malloc)
void
setStatus(LPCWSTR szText, int nPercent, BOOL bError)
{
    wchar_t *szBuf = szText ? wcsdup(szText) : nullptr;
    WPARAM wParam = MAKEWPARAM((WORD)(short)nPercent, bError ? 1 : 0);
    if (!PostMessage(g_hStatus, WM_USER_SET_STATUS, wParam, (LPARAM)szBuf)) {
        free(szBuf);
    }
}
// NOLINTEND(clang-analyzer-unix.Malloc)

static INT_PTR CALLBACK
AboutDlgProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    switch (Message) {
    case WM_INITDIALOG:
        SetDlgItemTextW(hwnd, IDC_ABOUT_TEXT,
                        L"A JIT debugger that collects debugging information about unhandled "
                        L"exceptions.\r\n"
                        L"\r\n"
                        L"" VER_PRODUCTNAME_STR L" version " VER_PRODUCTVERSION_STR L"\r\n"
                        L"\r\n"
                        L"" VER_LEGALCOPYRIGHT_STR);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDOK:
            EndDialog(hwnd, IDOK);
            return TRUE;
        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}


void
appendText(LPCWSTR szText)
{
    wchar_t *szBuf = wcsdup(szText);
    PostMessage(g_hWnd, WM_USER_APPEND_TEXT, (WPARAM)0, (LPARAM)szBuf);
} // NOLINT(clang-analyzer-unix.Malloc): szBuf is freed in WndProc


static void
setSavedStatus(LPCWSTR szWhat, LPCWSTR szFileName)
{
    wchar_t szStatus[MAX_PATH + 64];
    _snwprintf(szStatus, _countof(szStatus), L"%ls saved to %ls.", szWhat, szFileName);
    szStatus[_countof(szStatus) - 1] = L'\0';
    setStatus(szStatus, STATUS_NO_PROGRESS, FALSE);
}


static BOOL
promptSaveFileName(HWND hwnd,
                   LPCWSTR lpstrFilter,
                   LPCWSTR lpstrDefExt,
                   wchar_t szFileName[MAX_PATH])
{
    OPENFILENAMEW ofn;

    ZeroMemory(&ofn, sizeof(ofn));
    szFileName[0] = 0;

    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = lpstrFilter;
    ofn.lpstrFile = szFileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = lpstrDefExt;

    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;

    return GetSaveFileNameW(&ofn);
}


static LRESULT CALLBACK
WndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    switch (Message) {
    case WM_CREATE: {
        // Newer rich edit controls are much faster
        // http://blogs.msdn.com/b/murrays/archive/2006/10/14/richedit-versions.aspx
        // https://msdn.microsoft.com/en-us/library/windows/desktop/hh298375.aspx
        LoadLibraryW(L"riched20.dll");
        CreateWindowW(RICHEDIT_CLASSW, L"",
                      WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                      CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd,
                      (HMENU)IDC_MESSAGE, g_hInstance, NULL);

        // Set the background color to match the disabled edit control
        DWORD dwColor = GetSysColor(COLOR_3DFACE);
        SendDlgItemMessage(hwnd, IDC_MESSAGE, EM_SETBKGNDCOLOR, FALSE, dwColor);

        // We used to use GetStockObject(ANSI_FIXED_FONT), but it's known
        // to lead to unreliable results, particularly on Russian locales
        // or high-DPI displays, so now we match Notepad's default font.
        LOGFONTW lf = {
            10,                      // lfHeight
            0,                       // lfWidth
            0,                       // lfEscapement
            0,                       // lfOrientation
            FW_NORMAL,               // lfWeight
            FALSE,                   // lfItalic
            FALSE,                   // lfUnderline
            FALSE,                   // lfStrikeOut
            ANSI_CHARSET,            // lfCharSet
            0,                       // lfOutPrecision
            0,                       // lfClipPrecision
            DEFAULT_QUALITY,         // lfQuality
            FIXED_PITCH | FF_MODERN, // lfPitchAndFamily
            L"Lucida Console"         // lfFaceName
        };

        // Apply the DPI scale factor
        // https://msdn.microsoft.com/en-us/library/windows/desktop/dn469266.aspx
        if (lf.lfHeight > 0) {
            HDC hdc = GetDC(NULL);
            int dpiY = GetDeviceCaps(hdc, LOGPIXELSY);
            ReleaseDC(NULL, hdc);

            lf.lfHeight = -MulDiv(lf.lfHeight, dpiY, 72);
        }

        HFONT hFont;
        hFont = CreateFontIndirectW(&lf);

        SetWindowFont(GetDlgItem(hwnd, IDC_MESSAGE), hFont, TRUE);

        Edit_LimitText(GetDlgItem(hwnd, IDC_MESSAGE), ~0);

        g_hStatus = CreateWindowExW(0, L"DrMingwStatus", L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0,
                                    hwnd, (HMENU)IDC_STATUS, g_hInstance, NULL);
        break;
    }
    case WM_USER_APPEND_TEXT: {
        // http://support.microsoft.com/kb/109550
        HWND hEdit = GetDlgItem(hwnd, IDC_MESSAGE);
        int ndx = GetWindowTextLengthW(hEdit);
        SetFocus(hEdit);
        Edit_SetSel(hEdit, ndx, ndx);
        Edit_ReplaceSel(hEdit, lParam);
        free((void *)lParam);
        break;
    }
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            int cx = LOWORD(lParam);
            int cy = HIWORD(lParam);
            int cyStatus = std::min(g_cyStatus, cy);
            MoveWindow(GetDlgItem(hwnd, IDC_MESSAGE), 0, 0, cx, cy - cyStatus, TRUE);
            MoveWindow(g_hStatus, 0, cy - cyStatus, cx, cyStatus, TRUE);
        }
        break;
    case WM_INITMENUPOPUP: {
        UINT uEnable = MF_BYCOMMAND | (DebugIsHolding() ? MF_ENABLED : MF_GRAYED);
        EnableMenuItem((HMENU)wParam, CM_FILE_SAVE_MINIDUMP_AS, uEnable);
        EnableMenuItem((HMENU)wParam, CM_FILE_TERMINATE_PROCESS, uEnable);
        break;
    }
    case WM_SETFOCUS:
        SetFocus(GetDlgItem(hwnd, IDC_MESSAGE));
        break;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case CM_FILE_SAVE_LOG_AS: {
            wchar_t szFileName[MAX_PATH];
            if (promptSaveFileName(hwnd, L"Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0\0",
                                   L"txt", szFileName)) {
                HANDLE hFile;
                BOOL bSuccess = FALSE;

                if ((hFile = CreateFileW(szFileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                                         FILE_ATTRIBUTE_NORMAL, NULL)) != INVALID_HANDLE_VALUE) {
                    HWND hEdit = GetDlgItem(hwnd, IDC_MESSAGE);
                    DWORD dwTextLength = GetWindowTextLength(hEdit);
                    if (dwTextLength > 0) // No need to bother if there's no text.
                    {
                        LPWSTR pszText;

                        if ((pszText = (LPWSTR)GlobalAlloc(GPTR, (dwTextLength + 1) * sizeof(WCHAR))) != NULL) {
                            if (GetWindowTextW(hEdit, pszText, dwTextLength + 1)) {
                                DWORD dwWritten;
                                if (WriteFile(hFile, pszText, dwTextLength * sizeof(WCHAR), &dwWritten, NULL))
                                    bSuccess = TRUE;
                            }
                            GlobalFree(pszText);
                        }
                    }
                    CloseHandle(hFile);
                }

                if (bSuccess) {
                    setSavedStatus(L"Log", szFileName);
                } else {
                    setStatus(L"Save log failed.", STATUS_NO_PROGRESS, TRUE);
                }
            }
            break;
        }
        case CM_FILE_SAVE_MINIDUMP_AS: {
            if (!DebugIsHolding()) {
                setStatus(L"No crashed process to dump.", STATUS_NO_PROGRESS, TRUE);
                break;
            }
            wchar_t szFileName[MAX_PATH];
            if (promptSaveFileName(hwnd,
                                   L"Minidump Files (*.dmp)\0*.dmp\0All Files (*.*)\0*.*\0\0",
                                   L"dmp", szFileName)) {
                HCURSOR hPrevCursor = SetCursor(LoadCursor(NULL, IDC_WAIT));
                BOOL bSuccess = DebugWriteMinidump(szFileName);
                SetCursor(hPrevCursor);
                if (bSuccess) {
                    setSavedStatus(L"Minidump", szFileName);
                } else {
                    setStatus(L"Save minidump failed.", STATUS_NO_PROGRESS, TRUE);
                }
            }
            break;
        }
        case CM_FILE_TERMINATE_PROCESS:
            // Unlike closing the window, which does so too, keep the log
            DebugReleaseProcess();
            break;

        case CM_FILE_EXIT:
            PostMessage(hwnd, WM_CLOSE, 0, 0);
            break;

        case CM_HELP_ABOUT:
            return DialogBox(g_hInstance, MAKEINTRESOURCE(IDD_ABOUT), hwnd, AboutDlgProc);
        case CM_EDIT_SELECTALL:
            Edit_SetSel(GetDlgItem(hwnd, IDC_MESSAGE), 0, -1);
            break;
        case CM_EDIT_COPY:
            SendDlgItemMessage(hwnd, IDC_MESSAGE, WM_COPY, 0, 0);
            break;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        break;
    default:
        return DefWindowProc(hwnd, Message, wParam, lParam);
    }
    return 0;
}


void
createDialog(void)
{
    STARTUPINFOW startinfo;
    WNDCLASSEXW WndClass;

    g_hInstance = GetModuleHandle(NULL);
    GetStartupInfoW(&startinfo);

    WndClass.cbSize = sizeof WndClass;
    WndClass.style = 0;
    WndClass.lpfnWndProc = WndProc;
    WndClass.cbClsExtra = 0;
    WndClass.cbWndExtra = 0;
    WndClass.hInstance = g_hInstance;
    WndClass.hIcon = LoadIcon(g_hInstance, MAKEINTRESOURCE(IDI_MAINICON));
    WndClass.hCursor = LoadCursor(NULL, IDC_ARROW);
    WndClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    WndClass.lpszMenuName = MAKEINTRESOURCEW(IDM_MAINMENU);
    WndClass.lpszClassName = L"DrMingw";
    WndClass.hIconSm = LoadIcon(g_hInstance, MAKEINTRESOURCE(IDI_MAINICON));

    [[maybe_unused]] ATOM atom = RegisterClassExW(&WndClass);
    assert(atom);

    WNDCLASSEXW StatusClass;
    ZeroMemory(&StatusClass, sizeof StatusClass);
    StatusClass.cbSize = sizeof StatusClass;
    StatusClass.style = CS_HREDRAW | CS_VREDRAW;
    StatusClass.lpfnWndProc = StatusWndProc;
    StatusClass.hInstance = g_hInstance;
    StatusClass.hCursor = LoadCursor(NULL, IDC_ARROW);
    StatusClass.lpszClassName = L"DrMingwStatus";
    [[maybe_unused]] ATOM statusAtom = RegisterClassExW(&StatusClass);
    assert(statusAtom);

    g_hWnd = CreateWindowExW(WS_EX_CLIENTEDGE, WndClass.lpszClassName, L"Dr. Mingw",
                              WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              CW_USEDEFAULT, NULL, NULL, g_hInstance, NULL);
    assert(g_hWnd);

    ShowWindow(g_hWnd,
               (startinfo.dwFlags & STARTF_USESHOWWINDOW) ? startinfo.wShowWindow : SW_SHOWDEFAULT);
    UpdateWindow(g_hWnd);
}


int
mainLoop(void)
{
    MSG Msg;
    BOOL bRet;
    HACCEL hAccel = LoadAccelerators(g_hInstance, MAKEINTRESOURCE(IDM_ACCEL));

    while ((bRet = GetMessage(&Msg, NULL, 0, 0)) > 0) {
        if (!TranslateAccelerator(g_hWnd, hAccel, &Msg)) {
            TranslateMessage(&Msg);
            DispatchMessage(&Msg);
        }
    }
    if (bRet < 0) {
        return EXIT_FAILURE;
    }

    return Msg.wParam;
}
