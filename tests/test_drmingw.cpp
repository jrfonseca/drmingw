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
 * End-to-end test of drmingw.exe acting as a JIT debugger:
 *
 *   test_drmingw.exe [--no-ui] <path/to/test_drmingw_child.exe> <path/to/drmingw.exe>
 *
 * spawns the child (see tests/apps/test_drmingw_child.cpp), which crashes and
 * launches drmingw to attach to itself, then locates drmingw's window, checks
 * the stack trace it shows, and that drmingw holds the child until it exits
 * (File > Exit), whereupon it terminates the child.
 *
 * It also saves a minidump of the held child (File > Save Minidump As), and
 * checks it.  Unless --no-ui is given, it then drives the Select All, Save
 * Log As and About menu commands.  These don't depend on the debuggee, so
 * needn't be tested with children built by every toolchain and for every
 * architecture.
 *
 *   test_drmingw.exe --jdinfo <path/to/test_drmingw_child.exe> <path/to/drmingw.exe>
 *
 * does the same, but the child also passes drmingw a JIT_DEBUG_INFO (`-j`),
 * which drmingw must report the exception from.
 *
 *   test_drmingw.exe --tid <path/to/test_drmingw_child.exe> <path/to/drmingw.exe>
 *
 * does the same, but the child has drmingw resume a suspended thread (`-t`),
 * which crashes.
 *
 *   test_drmingw.exe --name <path/to/test_drmingw_child.exe> <path/to/drmingw.exe>
 *
 * attaches drmingw to a copy of the child by its process name, and checks
 * drmingw reports the attach breakpoint.
 *
 *   test_drmingw.exe --options <path/to/drmingw.exe>
 *
 * checks the dialogs drmingw shows for help, version, and command line
 * errors, and when it fails to attach.
 *
 *   test_drmingw.exe --aedebug [--expect-jdinfo] <path/to/test_drmingw_child.exe>
 *
 * has the child merely crash, for the system to launch drmingw, which must
 * already be registered as the AeDebug debugger (see test_drmingw_install.py),
 * and checks the stack trace drmingw shows.  With --expect-jdinfo, it also
 * checks drmingw, registered with `-v`, reported the system's JIT_DEBUG_INFO.
 */


#include "tap.h"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <string>

#include <windows.h>
#include <tlhelp32.h>
#include <richedit.h>
#include <shellapi.h>
#include <dbghelp.h> // declarations only

#include "resource.h" // drmingw's
#include "package_version.h"
#include "minidump_check.h"


#define TIMEOUT_MS 60000

// How long to wait for a dialog to go away, before pressing OK again.  Under
// Wine, dialogs take about 2 seconds to go away.
#define ATTEMPT_TIMEOUT_MS 5000

// The Save As tests were flaky on native Windows, where the Vista style dialog
// sometimes ignores the file name or OK, so each step is retried, with
// ATTEMPT_TIMEOUT_MS per attempt. Set this to 0 to skip them.
#define TEST_SAVE_AS 1


/*
 * Driver
 */

// Find a process by executable name, whose parent is the given process, or any
// parent if zero.
static DWORD
findChildProcess(DWORD dwParentProcessId, const wchar_t *szExeFile)
{
    DWORD dwProcessId = 0;
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe32;
        pe32.dwSize = sizeof pe32;
        if (Process32FirstW(hSnapshot, &pe32)) {
            do {
                if ((!dwParentProcessId || pe32.th32ParentProcessID == dwParentProcessId) &&
                    _wcsicmp(pe32.szExeFile, szExeFile) == 0) {
                    dwProcessId = pe32.th32ProcessID;
                    break;
                }
            } while (Process32NextW(hSnapshot, &pe32));
        }
        CloseHandle(hSnapshot);
    }
    return dwProcessId;
}


struct FindWindowData {
    DWORD dwProcessId;
    const wchar_t *szClassName;
    const wchar_t *szTitlePrefix; // optional
    HWND hWnd;
};


static BOOL CALLBACK
findWindowProc(HWND hWnd, LPARAM lParam)
{
    FindWindowData *pData = reinterpret_cast<FindWindowData *>(lParam);
    DWORD dwProcessId = 0;
    GetWindowThreadProcessId(hWnd, &dwProcessId);
    if (dwProcessId == pData->dwProcessId) {
        wchar_t szClassName[256];
        if (GetClassNameW(hWnd, szClassName, _countof(szClassName)) &&
            wcscmp(szClassName, pData->szClassName) == 0) {
            wchar_t szTitle[256] = L"";
            GetWindowTextW(hWnd, szTitle, _countof(szTitle));
            if (!pData->szTitlePrefix ||
                wcsncmp(szTitle, pData->szTitlePrefix, wcslen(pData->szTitlePrefix)) == 0) {
                pData->hWnd = hWnd;
                return FALSE;
            }
        }
    }
    return TRUE;
}


// Find a top-level window of the given process and class, and optionally
// title prefix, waiting for it to appear.
static HWND
waitForWindow(DWORD dwProcessId, const wchar_t *szClassName,
              const wchar_t *szTitlePrefix = NULL)
{
    DWORD dwStart = GetTickCount();
    do {
        FindWindowData data = {dwProcessId, szClassName, szTitlePrefix, NULL};
        EnumWindows(findWindowProc, reinterpret_cast<LPARAM>(&data));
        if (data.hWnd) {
            return data.hWnd;
        }
        Sleep(100);
    } while (GetTickCount() - dwStart < TIMEOUT_MS);
    return NULL;
}


// The window may be found while still being created, before its controls are.
static HWND
waitForDlgItem(HWND hWnd, int nId)
{
    HWND hItem;
    DWORD dwStart = GetTickCount();
    while (!(hItem = GetDlgItem(hWnd, nId)) && GetTickCount() - dwStart < TIMEOUT_MS) {
        Sleep(100);
    }
    return hItem;
}


static std::wstring
getWindowText(HWND hWnd)
{
    DWORD_PTR dwLength = 0;
    if (!SendMessageTimeoutW(hWnd, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, TIMEOUT_MS,
                             &dwLength)) {
        return std::wstring();
    }
    std::wstring text(dwLength + 1, L'\0');
    DWORD_PTR dwCopied = 0;
    if (!SendMessageTimeoutW(hWnd, WM_GETTEXT, (WPARAM)text.size(), (LPARAM)&text[0],
                             SMTO_ABORTIFHUNG, TIMEOUT_MS, &dwCopied)) {
        return std::wstring();
    }
    text.resize(dwCopied);
    return text;
}


static size_t
countOccurrences(const std::wstring &haystack, const wchar_t *needle)
{
    size_t count = 0;
    size_t len = wcslen(needle);
    for (size_t pos = haystack.find(needle); pos != std::wstring::npos;
         pos = haystack.find(needle, pos + len)) {
        ++count;
    }
    return count;
}


// The dump is appended asynchronously via posted messages, so poll until it
// contains the expected number of occurrences of the needle and stops growing.
static std::wstring
waitForText(HWND hEdit, const wchar_t *szNeedle, size_t count)
{
    std::wstring text;
    DWORD dwStart = GetTickCount();
    do {
        std::wstring prevText = text;
        text = getWindowText(hEdit);
        if (countOccurrences(text, szNeedle) >= count && text == prevText) {
            break;
        }
        Sleep(250);
    } while (GetTickCount() - dwStart < TIMEOUT_MS);
    return text;
}


// Wait for the status bar's text to start with the given prefix.
static std::wstring
waitForStatus(HWND hStatus, const wchar_t *szPrefix)
{
    std::wstring text;
    DWORD dwStart = GetTickCount();
    do {
        text = getWindowText(hStatus);
        if (text.compare(0, wcslen(szPrefix), szPrefix) == 0) {
            break;
        }
        Sleep(100);
    } while (GetTickCount() - dwStart < TIMEOUT_MS);
    return text;
}


static bool
checkStatus(HWND hWnd, const wchar_t *szPrefix, const char *szDescription)
{
    HWND hStatus = waitForDlgItem(hWnd, IDC_STATUS);
    std::wstring text = hStatus ? waitForStatus(hStatus, szPrefix) : std::wstring();
    bool ok = text.compare(0, wcslen(szPrefix), szPrefix) == 0;
    test_line(ok, "%s status \"%ls\"", szDescription, szPrefix);
    if (!ok) {
        test_diagnostic("got \"%ls\"", text.c_str());
    }
    return ok;
}


// Get a rich edit control's selected text.  EM_GETSELTEXT is not marshalled
// across processes, so the buffer must live in the control's process.
static std::wstring
getSelText(HANDLE hProcess, HWND hEdit)
{
    std::wstring text;

    DWORD_PTR dwLength = 0;
    if (!SendMessageTimeoutW(hEdit, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, TIMEOUT_MS,
                             &dwLength)) {
        return text;
    }
    SIZE_T cbBuffer = (dwLength + 1) * sizeof(wchar_t);

    void *pRemote = VirtualAllocEx(hProcess, NULL, cbBuffer, MEM_COMMIT, PAGE_READWRITE);
    if (!pRemote) {
        return text;
    }

    DWORD_PTR dwCopied = 0;
    if (SendMessageTimeoutW(hEdit, EM_GETSELTEXT, 0, (LPARAM)pRemote, SMTO_ABORTIFHUNG,
                            TIMEOUT_MS, &dwCopied) &&
        dwCopied <= dwLength) {
        text.resize(dwCopied);
        if (!ReadProcessMemory(hProcess, pRemote, &text[0], dwCopied * sizeof(wchar_t), NULL)) {
            text.clear();
        }
    }

    VirtualFreeEx(hProcess, pRemote, 0, MEM_RELEASE);

    return text;
}


static bool
waitForWindowGone(HWND hWnd)
{
    DWORD dwStart = GetTickCount();
    while (IsWindow(hWnd) && GetTickCount() - dwStart < TIMEOUT_MS) {
        Sleep(100);
    }
    return !IsWindow(hWnd);
}


struct FindChildData {
    int nId;
    const wchar_t *szClassName;
    HWND hWnd;
};


static BOOL CALLBACK
findChildProc(HWND hWnd, LPARAM lParam)
{
    FindChildData *pData = reinterpret_cast<FindChildData *>(lParam);
    if (pData->nId && GetDlgCtrlID(hWnd) != pData->nId) {
        return TRUE;
    }
    if (pData->szClassName) {
        wchar_t szClassName[256];
        if (!GetClassNameW(hWnd, szClassName, _countof(szClassName)) ||
            _wcsicmp(szClassName, pData->szClassName) != 0) {
            return TRUE;
        }
    }
    pData->hWnd = hWnd;
    return FALSE;
}


// Find a descendant window by control ID and/or class name.
static HWND
findDescendant(HWND hParent, int nId, const wchar_t *szClassName)
{
    FindChildData data = {nId, szClassName, NULL};
    EnumChildWindows(hParent, findChildProc, reinterpret_cast<LPARAM>(&data));
    return data.hWnd;
}


static std::wstring
getClipboardText(void)
{
    std::wstring text;
    if (OpenClipboard(NULL)) {
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            const wchar_t *pData = static_cast<const wchar_t *>(GlobalLock(hData));
            if (pData) {
                text = pData;
                GlobalUnlock(hData);
            }
        }
        CloseClipboard();
    }
    return text;
}


// Find the file name box of a save as dialog, which is the cmb13 combo box
// (an edit control in older templates, or a differently identified one in the
// Vista style dialog), possibly nested inside other windows.
static HWND
findFileNameBox(HWND hDlg)
{
    const int cmb13 = 0x47c;
    const int edt1 = 0x480;
    HWND hCombo = findDescendant(hDlg, cmb13, NULL);
    if (hCombo) {
        // Prefer its edit control, which may be nested in a ComboBoxEx32
        HWND hEdit = findDescendant(hCombo, 0, L"Edit");
        return hEdit ? hEdit : hCombo;
    }
    HWND hEdit = findDescendant(hDlg, edt1, NULL);
    if (hEdit) {
        return hEdit;
    }
    // The Vista style dialog's file name box is an anonymous combo box wrapping
    // an edit control with ID 0x3e9 (other controls reuse that ID, so match the
    // class too.)
    return findDescendant(hDlg, 0x3e9, L"Edit");
}


static void
dumpWindowTree(HWND hParent, int depth)
{
    for (HWND hChild = GetWindow(hParent, GW_CHILD); hChild;
         hChild = GetWindow(hChild, GW_HWNDNEXT)) {
        wchar_t szClassName[256] = L"";
        GetClassNameW(hChild, szClassName, _countof(szClassName));
        test_diagnostic("%*s%ls id=0x%x%s", depth * 2, "", szClassName, GetDlgCtrlID(hChild),
                        IsWindowVisible(hChild) ? "" : " (hidden)");
        dumpWindowTree(hChild, depth + 1);
    }
}


// Drive the common dialog of one of drmingw's File > Save ... As commands to
// save to the given path.
static bool
saveAs(DWORD dwProcessId, HWND hWnd, WORD wCommand, const wchar_t *szFileName)
{
    // The dialog is modal, so the command must be posted rather than sent.
    PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(wCommand, 0), 0);
    HWND hDlg = waitForWindow(dwProcessId, L"#32770");
    test_line(hDlg != NULL, "save as dialog");
    if (!hDlg) {
        return false;
    }

    // The new style dialog (Windows Vista and later) creates its controls
    // after the dialog window itself, so keep looking for a while.
    HWND hFileName = NULL;
    DWORD dwStart = GetTickCount();
    while (!(hFileName = findFileNameBox(hDlg)) && GetTickCount() - dwStart < TIMEOUT_MS) {
        Sleep(100);
    }
    test_line(hFileName != NULL, "save as file name box");
    if (!hFileName) {
        test_diagnostic("save as dialog windows:");
        dumpWindowTree(hDlg, 1);
        PostMessageW(hDlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        waitForWindowGone(hDlg);
        return false;
    }

    // The new style dialog may still be initializing, and reset the file name
    // box meanwhile, in which case pressing OK does nothing.  So keep setting
    // the file name and pressing OK until the dialog goes away.
    bool ok = false;
    unsigned attempts = 0;
    std::wstring fileNameText;
    dwStart = GetTickCount();
    do {
        ++attempts;
        HWND hCurrent = findFileNameBox(hDlg);
        if (hCurrent) {
            hFileName = hCurrent;
        }
        DWORD_PTR dwResult;
        SendMessageTimeoutW(hFileName, WM_SETTEXT, 0, (LPARAM)szFileName, SMTO_ABORTIFHUNG,
                            TIMEOUT_MS, &dwResult);
        fileNameText = getWindowText(hFileName);
        PostMessageW(hDlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED),
                     (LPARAM)GetDlgItem(hDlg, IDOK));

        DWORD dwAttemptStart = GetTickCount();
        while (IsWindow(hDlg) && GetTickCount() - dwAttemptStart < ATTEMPT_TIMEOUT_MS) {
            Sleep(100);
        }
        ok = !IsWindow(hDlg);
    } while (!ok && GetTickCount() - dwStart < TIMEOUT_MS);
    test_line(ok, "save as dialog dismissed (%u attempts)", attempts);
    if (!ok) {
        test_diagnostic("file name box text: \"%ls\"", fileNameText.c_str());
        test_diagnostic("save as dialog windows:");
        dumpWindowTree(hDlg, 1);
        // Don't leave the dialog behind, as it would be mistaken for others
        PostMessageW(hDlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        waitForWindowGone(hDlg);
        return false;
    }

    return true;
}


// Read a file saved by drmingw, which writes the raw UTF-16 text.
static std::wstring
readUtf16File(const wchar_t *szFileName)
{
    std::wstring text;
    HANDLE hFile = CreateFileW(szFileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD dwSize = GetFileSize(hFile, NULL);
        if (dwSize != INVALID_FILE_SIZE) {
            text.resize(dwSize / sizeof(wchar_t));
            DWORD dwRead = 0;
            const size_t cbText = text.size() * sizeof(wchar_t);
            if (!ReadFile(hFile, &text[0], DWORD(cbText), &dwRead, NULL)) {
                dwRead = 0;
            }
            text.resize(dwRead / sizeof(wchar_t));
        }
        CloseHandle(hFile);
    }
    return text;
}


// Rich edit controls use CR as paragraph separator internally, but CRLF in
// WM_GETTEXT, so normalize line endings to LF before comparing.
static std::wstring
normalizeNewlines(const std::wstring &text)
{
    std::wstring result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n') {
                ++i;
            }
            result += L'\n';
        } else {
            result += text[i];
        }
    }
    return result;
}


// Concatenate the text of a dialog's static controls, e.g., a notice's
// message.
static BOOL CALLBACK
appendStaticTextProc(HWND hWnd, LPARAM lParam)
{
    wchar_t szClassName[256];
    if (GetClassNameW(hWnd, szClassName, _countof(szClassName)) &&
        _wcsicmp(szClassName, L"Static") == 0) {
        std::wstring *pText = reinterpret_cast<std::wstring *>(lParam);
        *pText += getWindowText(hWnd);
        *pText += L'\n';
    }
    return TRUE;
}


// The dialog window may be found before its controls are created or given
// their text, so poll until there's some.
static std::wstring
getDialogText(HWND hDlg)
{
    std::wstring text;
    DWORD dwStart = GetTickCount();
    do {
        text.clear();
        EnumChildWindows(hDlg, appendStaticTextProc, reinterpret_cast<LPARAM>(&text));
        if (text.find_first_not_of(L"\n") != std::wstring::npos) {
            break;
        }
        Sleep(100);
    } while (GetTickCount() - dwStart < TIMEOUT_MS);
    return text;
}


// Press a dialog's button, again and again, in case the dialog isn't ready to
// process it yet, until it goes away.
static bool
dismissDialog(HWND hDlg, int nId, unsigned *pAttempts = NULL)
{
    bool ok = false;
    unsigned attempts = 0;
    DWORD dwStart = GetTickCount();
    do {
        ++attempts;
        PostMessageW(hDlg, WM_COMMAND, MAKEWPARAM(nId, BN_CLICKED), 0);
        DWORD dwAttemptStart = GetTickCount();
        while (IsWindow(hDlg) && GetTickCount() - dwAttemptStart < ATTEMPT_TIMEOUT_MS) {
            Sleep(100);
        }
        ok = !IsWindow(hDlg);
    } while (!ok && GetTickCount() - dwStart < TIMEOUT_MS);
    if (pAttempts) {
        *pAttempts = attempts;
    }
    return ok;
}


static void
testMenus(DWORD dwDrMingwProcessId,
          HANDLE hDrMingwProcess,
          HWND hWnd,
          HWND hEdit,
          const std::wstring &text);


// Check drmingw's window shows the given number of dumps of the child's
// exception, then exit it.
static void
testWindow(DWORD dwDrMingwProcessId,
           HANDLE hDrMingwProcess,
           HANDLE hChildProcess,
           bool bUi,
           size_t nExceptions,
           bool bJitDebugInfo,
           bool bVerboseJitDebugInfo)
{
    bool ok;

    HWND hWnd = waitForWindow(dwDrMingwProcessId, L"DrMingw");
    test_line(hWnd != NULL, "drmingw window");
    if (!hWnd) {
        return;
    }

    wchar_t szTitle[256] = L"";
    GetWindowTextW(hWnd, szTitle, _countof(szTitle));
    test_line(wcscmp(szTitle, L"Dr. Mingw") == 0, "window title \"%ls\"", szTitle);

    HWND hEdit = waitForDlgItem(hWnd, IDC_MESSAGE);
    test_line(hEdit != NULL, "GetDlgItem(IDC_MESSAGE)");
    if (!hEdit) {
        return;
    }

    static const wchar_t szException[] = L"test_drmingw_child.exe caused an Access Violation";
    std::wstring text = waitForText(hEdit, L"Modules:", nExceptions);
    fprintf(stdout, "%ls\n", text.c_str());
    fflush(stdout);

    ok = countOccurrences(text, szException) == nExceptions;
    test_line(ok, "exception description");

    ok = countOccurrences(text, L"test_drmingw_child.exe!FaultingFunction") == nExceptions;
    test_line(ok, "faulting function in stack trace");

    ok = text.find(L"test_drmingw_child.cpp") != std::wstring::npos;
    test_line(ok, "source file in stack trace");

    if (bVerboseJitDebugInfo) {
        // Show which layout the system uses, e.g., for WOW64 processes
        size_t pos = text.find(L"JIT_DEBUG_INFO ");
        ok = pos != std::wstring::npos;
        test_line(ok, "JIT debug info logged");
        if (ok) {
            size_t end = text.find_first_of(L"\r\n", pos);
            test_diagnostic("%ls", text.substr(pos, end - pos).c_str());
        }
    }

    if (bJitDebugInfo || bVerboseJitDebugInfo) {
        ok = text.find(L"ignoring invalid JIT debug info") == std::wstring::npos;
        test_line(ok, "JIT debug info accepted");

    }

    if (bJitDebugInfo) {
        // The stack trace starts from the exception's context, rather than the
        // thread's, which is waiting in the child's exception filter.
        ok = text.find(L"test_drmingw_child.exe!jitFilter") == std::wstring::npos;
        test_line(ok, "stack trace from the JIT debug info's context");
    }

    // The child is held, rather than terminated, until drmingw exits
    ok = WaitForSingleObject(hChildProcess, 0) == WAIT_TIMEOUT;
    test_line(ok, "child held");

    checkStatus(hWnd, L"Done.", "report");

    if (bUi) {
        testMenus(dwDrMingwProcessId, hDrMingwProcess, hWnd, hEdit, text);
    }

    // File > Save Minidump As, whose result depends on the debuggee, so
    // unlike the other commands is tested with every child.  It's done last,
    // as it logs to the window, whose text Select All checks.
    if (TEST_SAVE_AS) {
        wchar_t szTempPath[MAX_PATH];
        GetTempPathW(_countof(szTempPath), szTempPath);
        wchar_t szFileName[MAX_PATH];
        _snwprintf(szFileName, _countof(szFileName), L"%lstest_drmingw_%lu.dmp", szTempPath,
                   GetCurrentProcessId());
        szFileName[_countof(szFileName) - 1] = L'\0';
        DeleteFileW(szFileName);
        if (saveAs(dwDrMingwProcessId, hWnd, CM_FILE_SAVE_MINIDUMP_AS, szFileName)) {
            // As with the log, the file is written after the dialog is gone
            DWORD dwStart = GetTickCount();
            while (!checkMinidump(szFileName, false) && GetTickCount() - dwStart < TIMEOUT_MS) {
                Sleep(100);
            }
            checkMinidump(szFileName, true);
            checkStatus(hWnd, L"Minidump saved to ", "Save Minidump As");
        }
        DeleteFileW(szFileName);
    } else {
        test_diagnostic("skipping Save Minidump As, as it is flaky");
    }

    // File > Exit
    PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_FILE_EXIT, 0), 0);
    ok = WaitForSingleObject(hDrMingwProcess, TIMEOUT_MS) == WAIT_OBJECT_0;
    test_line(ok, "drmingw exited");
    if (ok) {
        DWORD dwExitCode = STILL_ACTIVE;
        GetExitCodeProcess(hDrMingwProcess, &dwExitCode);
        test_line(dwExitCode == 0, "drmingw exit code 0x%lx", dwExitCode);
    }
}


// Drive the menu commands which don't depend on the debuggee
static void
testMenus(DWORD dwDrMingwProcessId,
          HANDLE hDrMingwProcess,
          HWND hWnd,
          HWND hEdit,
          const std::wstring &text)
{
    bool ok;

    // Edit > Select All
    SendMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_EDIT_SELECTALL, 0), 0);
    std::wstring selection = normalizeNewlines(getSelText(hDrMingwProcess, hEdit));
    ok = !selection.empty() && selection == normalizeNewlines(text);
    test_line(ok, "selection after Select All (%u characters)", (unsigned)selection.size());

    // Edit > Copy.  This clobbers the clipboard, so only do it on CI.
    const char *szGitHubActions = getenv("GITHUB_ACTIONS");
    if (szGitHubActions && strcmp(szGitHubActions, "true") == 0) {
        if (OpenClipboard(NULL)) {
            EmptyClipboard();
            CloseClipboard();
        }
        SendMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_EDIT_COPY, 0), 0);
        std::wstring clipboard = normalizeNewlines(getClipboardText());
        ok = !clipboard.empty() && clipboard == selection;
        test_line(ok, "clipboard after Copy matches selection (%u characters)",
                  (unsigned)clipboard.size());
    } else {
        test_diagnostic("skipping Copy, as GITHUB_ACTIONS is not \"true\"");
    }

    // File > Save Log As
    if (TEST_SAVE_AS) {
        wchar_t szTempPath[MAX_PATH];
        GetTempPathW(_countof(szTempPath), szTempPath);
        wchar_t szFileName[MAX_PATH];
        _snwprintf(szFileName, _countof(szFileName), L"%lstest_drmingw_%lu.txt", szTempPath,
                   GetCurrentProcessId());
        szFileName[_countof(szFileName) - 1] = L'\0';
        DeleteFileW(szFileName);
        if (saveAs(dwDrMingwProcessId, hWnd, CM_FILE_SAVE_LOG_AS, szFileName)) {
            // drmingw writes the file only after the dialog is gone (and, with
            // the Vista style dialog, possibly well after its window is
            // destroyed), and opens it without sharing meanwhile, so keep reading
            // until it matches.
            std::wstring saved;
            DWORD dwStart = GetTickCount();
            do {
                saved = normalizeNewlines(readUtf16File(szFileName));
                if (!saved.empty() && saved == selection) {
                    break;
                }
                Sleep(100);
            } while (GetTickCount() - dwStart < TIMEOUT_MS);
            ok = !saved.empty() && saved == selection;
            test_line(ok, "saved file \"%ls\" matches selection (%u characters)", szFileName,
                      (unsigned)saved.size());
            checkStatus(hWnd, L"Log saved to ", "Save Log As");
        }
        DeleteFileW(szFileName);
    } else {
        test_diagnostic("skipping Save Log As, as it is flaky");
    }

    // Help > About, which is modal so must be posted rather than sent.  Match
    // the title too, so that a dialog left behind (e.g., by a failed Save As)
    // isn't mistaken for it.
    PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_HELP_ABOUT, 0), 0);
    HWND hAbout = waitForWindow(dwDrMingwProcessId, L"#32770", L"About");
    test_line(hAbout != NULL, "about dialog");
    if (hAbout) {
        std::wstring about = waitForText(waitForDlgItem(hAbout, IDC_ABOUT_TEXT), L"Copyright ", 1);
        ok = about.find(L" version " L"" PACKAGE_VERSION) != std::wstring::npos &&
             about.find(L"Copyright ") != std::wstring::npos;
        test_line(ok, "about dialog's version and copyright");
        if (!ok) {
            test_diagnostic("about dialog's text: \"%ls\"", about.c_str());
        }

        unsigned attempts = 0;
        ok = dismissDialog(hAbout, IDOK, &attempts);
        test_line(ok, "about dialog dismissed (%u attempts)", attempts);
    }
}


static bool
spawn(const wchar_t *szExe, const wchar_t *szArgs, PROCESS_INFORMATION *pPi)
{
    wchar_t szCommand[MAX_PATH + 512];
    _snwprintf(szCommand, _countof(szCommand), L"\"%ls\" %ls", szExe, szArgs);
    szCommand[_countof(szCommand) - 1] = L'\0';

    STARTUPINFOW si = {};
    si.cb = sizeof si;
    *pPi = {};
    bool ok = CreateProcessW(NULL, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, pPi) != FALSE;
    test_line(ok, "CreateProcessW(\"%ls\")", szCommand);
    if (!ok) {
        test_diagnostic_last_error();
        return false;
    }
    CloseHandle(pPi->hThread);
    return true;
}


static void
checkExit(HANDLE hProcess, DWORD dwExpectedExitCode, const wchar_t *szArgs)
{
    bool ok = WaitForSingleObject(hProcess, TIMEOUT_MS) == WAIT_OBJECT_0;
    test_line(ok, "drmingw %ls exited", szArgs);
    if (!ok) {
        TerminateProcess(hProcess, EXIT_FAILURE);
        return;
    }
    DWORD dwExitCode = STILL_ACTIVE;
    GetExitCodeProcess(hProcess, &dwExitCode);
    test_line(dwExitCode == dwExpectedExitCode, "drmingw %ls exit code %lu", szArgs, dwExitCode);
}


// Run drmingw with options which make it show a notice and exit.
static void
testNotice(const wchar_t *szDrMingw,
           const wchar_t *szArgs,
           const wchar_t *szExpected,
           DWORD dwExpectedExitCode)
{
    PROCESS_INFORMATION pi;
    if (!spawn(szDrMingw, szArgs, &pi)) {
        return;
    }

    HWND hDlg = waitForWindow(pi.dwProcessId, L"#32770");
    test_line(hDlg != NULL, "drmingw %ls notice", szArgs);
    if (hDlg) {
        std::wstring text = getDialogText(hDlg);
        bool ok = text.find(szExpected) != std::wstring::npos;
        test_line(ok, "drmingw %ls message \"%ls\"", szArgs, szExpected);
        if (!ok) {
            test_diagnostic("got \"%ls\"", text.c_str());
        }
        test_line(dismissDialog(hDlg, IDOK), "drmingw %ls notice dismissed", szArgs);
    }

    checkExit(pi.hProcess, dwExpectedExitCode, szArgs);
    CloseHandle(pi.hProcess);
}


// Attach to a process which doesn't exist, which reports the error in the
// status bar, rather than in a notice.
static void
testAttachFailure(const wchar_t *szDrMingw)
{
    // Process IDs are multiples of 4, and this one is too high to be in use.
    const wchar_t *szArgs = L"-p 2147483644";
    PROCESS_INFORMATION pi;
    if (!spawn(szDrMingw, szArgs, &pi)) {
        return;
    }

    // drmingw remains, waiting for the user to close its window
    HWND hWnd = waitForWindow(pi.dwProcessId, L"DrMingw");
    test_line(hWnd != NULL, "drmingw window");
    if (hWnd) {
        checkStatus(hWnd, L"Failed to attach to process 2147483644: ", "drmingw -p 2147483644");

        // File > Save Minidump As, which is disabled, with nothing to dump
        PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_FILE_SAVE_MINIDUMP_AS, 0), 0);
        checkStatus(hWnd, L"No crashed process to dump.", "Save Minidump As without a process");

        FindWindowData data = {pi.dwProcessId, L"#32770", NULL, NULL};
        EnumWindows(findWindowProc, reinterpret_cast<LPARAM>(&data));
        HWND hDlg = data.hWnd;
        test_line(hDlg == NULL, "drmingw %ls shows no notice", szArgs);
        if (hDlg) {
            test_diagnostic("%ls", getDialogText(hDlg).c_str());
            dismissDialog(hDlg, IDOK);
        }

        PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_FILE_EXIT, 0), 0);
    }

    checkExit(pi.hProcess, 0, szArgs);
    CloseHandle(pi.hProcess);
}


// Notices close by themselves, except the usage.
static void
testNoticeTimeout(const wchar_t *szDrMingw)
{
    SetEnvironmentVariableW(L"DRMINGW_NOTICE_TIMEOUT", L"1");

    PROCESS_INFORMATION pi;
    if (spawn(szDrMingw, L"-V", &pi)) {
        checkExit(pi.hProcess, 0, L"-V");
        CloseHandle(pi.hProcess);
    }
    if (spawn(szDrMingw, L"-x", &pi)) {
        checkExit(pi.hProcess, 1, L"-x");
        CloseHandle(pi.hProcess);
    }

    if (spawn(szDrMingw, L"-h", &pi)) {
        HWND hDlg = waitForWindow(pi.dwProcessId, L"#32770");
        test_line(hDlg != NULL, "drmingw -h notice");
        if (hDlg) {
            bool ok = WaitForSingleObject(pi.hProcess, 3000) == WAIT_TIMEOUT;
            test_line(ok, "drmingw -h notice stays open");
            dismissDialog(hDlg, IDOK);
        }
        checkExit(pi.hProcess, 0, L"-h");
        CloseHandle(pi.hProcess);
    }
}


static void
testOptions(const wchar_t *szDrMingw)
{
    // Don't let notices close before they are checked
    SetEnvironmentVariableW(L"DRMINGW_NOTICE_TIMEOUT", L"0");

    testNotice(szDrMingw, L"", L"Usage: drmingw [OPTIONS]", 0);
    testNotice(szDrMingw, L"-h", L"Usage: drmingw [OPTIONS]", 0);
    testNotice(szDrMingw, L"-V", L"DrMingw ", 0);
    testNotice(szDrMingw, L"-x", L"Invalid option '-x'", 1);
    testNotice(szDrMingw, L"--bogus", L"Invalid option '--bogus'", 1);
    testNotice(szDrMingw, L"-p 1 -p 2", L"`--process-id' (`-p') option redeclared", 1);
    testNotice(szDrMingw, L"-e 1 -e 2", L"`--event' (`-e') option redeclared", 1);
    testNotice(szDrMingw, L"-j 1 -j 2", L"`--jdinfo' (`-j') option redeclared", 1);
    testNotice(szDrMingw, L"-p test_drmingw_does_not_exist.exe", L"Invalid process", 1);
    testNotice(szDrMingw, L"-i -u", L"conflicting options", 1);
    testAttachFailure(szDrMingw);
    testNoticeTimeout(szDrMingw);
}


// Copy the child to a uniquely named file alongside the original, so that it
// finds the same DLLs.
static bool
copyChild(const wchar_t *szChild, std::wstring &copy, wchar_t szName[64])
{
    copy = szChild;
    size_t pos = copy.find_last_of(L"\\/");
    copy.resize(pos == std::wstring::npos ? 0 : pos + 1);
    _snwprintf(szName, 64, L"test_drmingw_child_%lu.exe", GetCurrentProcessId());
    szName[63] = L'\0';
    copy += szName;
    bool ok = CopyFileW(szChild, copy.c_str(), FALSE) != FALSE;
    test_line(ok, "CopyFileW(\"%ls\")", copy.c_str());
    if (!ok) {
        test_diagnostic_last_error();
    }
    return ok;
}


// Attach drmingw by name to a uniquely named copy of the child, and check it
// reports the attach breakpoint.
static void
testAttachByName(const wchar_t *szChild, const wchar_t *szDrMingw)
{
    std::wstring copy;
    wchar_t szName[64];
    if (!copyChild(szChild, copy, szName)) {
        return;
    }
    bool ok;

    PROCESS_INFORMATION piChild;
    if (spawn(copy.c_str(), L"--wait", &piChild)) {
        wchar_t szArgs[128];
        _snwprintf(szArgs, _countof(szArgs), L"-p %ls", szName);
        szArgs[_countof(szArgs) - 1] = L'\0';
        PROCESS_INFORMATION pi;
        if (spawn(szDrMingw, szArgs, &pi)) {
            HWND hWnd = waitForWindow(pi.dwProcessId, L"DrMingw");
            test_line(hWnd != NULL, "drmingw window");
            HWND hEdit = NULL;
            if (hWnd) {
                hEdit = waitForDlgItem(hWnd, IDC_MESSAGE);
                test_line(hEdit != NULL, "GetDlgItem(IDC_MESSAGE)");
            }
            if (hEdit) {
                std::wstring text = waitForText(hEdit, L"Modules:", 1);
                fprintf(stdout, "%ls\n", text.c_str());
                fflush(stdout);
                std::wstring expected(szName);
                expected += L" caused a Breakpoint";
                ok = text.find(expected) != std::wstring::npos;
                test_line(ok, "breakpoint description");
            }
            if (hWnd) {
                PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_FILE_EXIT, 0), 0);
            }
            if (WaitForSingleObject(pi.hProcess, TIMEOUT_MS) != WAIT_OBJECT_0) {
                TerminateProcess(pi.hProcess, EXIT_FAILURE);
                WaitForSingleObject(pi.hProcess, TIMEOUT_MS);
            }
            CloseHandle(pi.hProcess);
        }
        TerminateProcess(piChild.hProcess, EXIT_FAILURE);
        WaitForSingleObject(piChild.hProcess, TIMEOUT_MS);
        CloseHandle(piChild.hProcess);
    }

    DeleteFileW(copy.c_str());
}


// Whether the copy of the child can be overwritten, as rebuilding it would.
// Windows refuses to while a mapping of it remains, whereas merely opening it
// exclusively succeeds once the mapping's file handle is closed.  Wine allows
// both.
static bool
canOverwrite(const wchar_t *szChild, const wchar_t *szCopy)
{
    return CopyFileW(szChild, szCopy, FALSE) != FALSE;
}


// Crash a uniquely named copy of the child, terminate it with File >
// Terminate Process, and check that drmingw's window stays, without keeping
// the child's executable open, so that it could be rebuilt.
static void
testTerminate(const wchar_t *szChild, const wchar_t *szDrMingw)
{
    std::wstring copy;
    wchar_t szName[64];
    if (!copyChild(szChild, copy, szName)) {
        return;
    }

    wchar_t szArgs[MAX_PATH + 2];
    _snwprintf(szArgs, _countof(szArgs), L"\"%ls\"", szDrMingw);
    szArgs[_countof(szArgs) - 1] = L'\0';
    PROCESS_INFORMATION piChild;
    if (!spawn(copy.c_str(), szArgs, &piChild)) {
        DeleteFileW(copy.c_str());
        return;
    }

    DWORD dwDrMingwProcessId = 0;
    DWORD dwStart = GetTickCount();
    while (!(dwDrMingwProcessId = findChildProcess(piChild.dwProcessId, L"drmingw.exe")) &&
           WaitForSingleObject(piChild.hProcess, 0) == WAIT_TIMEOUT &&
           GetTickCount() - dwStart < TIMEOUT_MS) {
        Sleep(100);
    }
    test_line(dwDrMingwProcessId != 0, "drmingw process");
    HANDLE hDrMingwProcess = NULL;
    if (dwDrMingwProcessId) {
        hDrMingwProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION |
                                          PROCESS_TERMINATE,
                                      FALSE, dwDrMingwProcessId);
        test_line(hDrMingwProcess != NULL, "OpenProcess(drmingw)");
    }

    HWND hWnd = NULL;
    HWND hEdit = NULL;
    if (hDrMingwProcess) {
        hWnd = waitForWindow(dwDrMingwProcessId, L"DrMingw");
        test_line(hWnd != NULL, "drmingw window");
        if (hWnd) {
            hEdit = waitForDlgItem(hWnd, IDC_MESSAGE);
            test_line(hEdit != NULL, "GetDlgItem(IDC_MESSAGE)");
        }
    }

    if (hEdit) {
        // The first and the second chance exceptions
        std::wstring text = waitForText(hEdit, L"Modules:", 2);
        std::wstring expected(szName);
        expected += L" caused an Access Violation";
        test_line(countOccurrences(text, expected.c_str()) == 2, "exception description");
        std::wstring function(szName);
        function += L"!FaultingFunction";
        test_line(countOccurrences(text, function.c_str()) == 2,
                  "faulting function in stack trace");

        bool ok = WaitForSingleObject(piChild.hProcess, 0) == WAIT_TIMEOUT;
        test_line(ok, "child held");

        // File > Terminate Process
        PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_FILE_TERMINATE_PROCESS, 0), 0);
        ok = WaitForSingleObject(piChild.hProcess, TIMEOUT_MS) == WAIT_OBJECT_0;
        test_line(ok, "child terminated");
        if (ok) {
            DWORD dwExitCode = STILL_ACTIVE;
            GetExitCodeProcess(piChild.hProcess, &dwExitCode);
            test_line(dwExitCode == EXCEPTION_ACCESS_VIOLATION, "child exit code 0x%lx",
                      dwExitCode);
        }

        ok = WaitForSingleObject(hDrMingwProcess, 0) == WAIT_TIMEOUT && IsWindow(hWnd);
        test_line(ok, "drmingw window kept");

        // drmingw releases the child's files once it handles its exit
        dwStart = GetTickCount();
        while (!(ok = canOverwrite(szChild, copy.c_str())) &&
               GetTickCount() - dwStart < TIMEOUT_MS) {
            Sleep(100);
        }
        test_line(ok, "child executable released");
        if (!ok) {
            test_diagnostic_last_error();
        }

        // File > Exit
        PostMessageW(hWnd, WM_COMMAND, MAKEWPARAM(CM_FILE_EXIT, 0), 0);
        ok = WaitForSingleObject(hDrMingwProcess, TIMEOUT_MS) == WAIT_OBJECT_0;
        test_line(ok, "drmingw exited");
        if (ok) {
            DWORD dwExitCode = STILL_ACTIVE;
            GetExitCodeProcess(hDrMingwProcess, &dwExitCode);
            test_line(dwExitCode == 0, "drmingw exit code 0x%lx", dwExitCode);
        }
    }

    if (hDrMingwProcess) {
        if (WaitForSingleObject(hDrMingwProcess, 0) != WAIT_OBJECT_0) {
            TerminateProcess(hDrMingwProcess, EXIT_FAILURE);
            WaitForSingleObject(hDrMingwProcess, TIMEOUT_MS);
        }
        CloseHandle(hDrMingwProcess);
    }
    if (WaitForSingleObject(piChild.hProcess, 0) != WAIT_OBJECT_0) {
        TerminateProcess(piChild.hProcess, EXIT_FAILURE);
        WaitForSingleObject(piChild.hProcess, TIMEOUT_MS);
    }
    CloseHandle(piChild.hProcess);

    DeleteFileW(copy.c_str());
}


static void
usage(void)
{
    fprintf(stderr, "usage: test_drmingw.exe [--no-ui|--jdinfo|--tid] "
                    "<path/to/test_drmingw_child.exe> "
                    "<path/to/drmingw.exe>\n"
                    "       test_drmingw.exe --name <path/to/test_drmingw_child.exe> "
                    "<path/to/drmingw.exe>\n"
                    "       test_drmingw.exe --terminate <path/to/test_drmingw_child.exe> "
                    "<path/to/drmingw.exe>\n"
                    "       test_drmingw.exe --options <path/to/drmingw.exe>\n"
                    "       test_drmingw.exe --aedebug [--expect-jdinfo] "
                    "<path/to/test_drmingw_child.exe>\n");
    exit(EXIT_FAILURE);
}


int
main(void)
{
    bool ok;

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        usage();
    }

    if (argc == 3 && wcscmp(argv[1], L"--options") == 0) {
        testOptions(argv[2]);
        test_exit();
    }

    if (argc == 4 && wcscmp(argv[1], L"--name") == 0) {
        testAttachByName(argv[2], argv[3]);
        test_exit();
    }

    if (argc == 4 && wcscmp(argv[1], L"--terminate") == 0) {
        testTerminate(argv[2], argv[3]);
        test_exit();
    }

    bool bUi = true;
    bool bAeDebug = false;
    bool bJitDebugInfo = false;
    bool bExpectJitDebugInfo = false;
    const wchar_t *szChildArgs = L"";
    int i = 1;
    if (i < argc && wcscmp(argv[i], L"--no-ui") == 0) {
        bUi = false;
        ++i;
    } else if (i < argc && wcscmp(argv[i], L"--jdinfo") == 0) {
        // The child passes drmingw a JIT_DEBUG_INFO with `-j`
        bUi = false;
        bJitDebugInfo = true;
        szChildArgs = L"--jdinfo ";
        ++i;
    } else if (i < argc && wcscmp(argv[i], L"--tid") == 0) {
        // The child spawns drmingw with `-t`, for it to resume a thread
        bUi = false;
        szChildArgs = L"--tid ";
        ++i;
    } else if (i < argc && wcscmp(argv[i], L"--aedebug") == 0) {
        // The system spawns drmingw
        bUi = false;
        bAeDebug = true;
        ++i;
        if (i < argc && wcscmp(argv[i], L"--expect-jdinfo") == 0) {
            bExpectJitDebugInfo = true;
            ++i;
        }
    }
    if (argc - i != (bAeDebug ? 1 : 2)) {
        usage();
    }
    const wchar_t *szChild = argv[i];

    wchar_t szCommand[2 * MAX_PATH + 16];
    if (bAeDebug) {
        _snwprintf(szCommand, _countof(szCommand), L"\"%ls\" --crash", szChild);
    } else {
        _snwprintf(szCommand, _countof(szCommand), L"\"%ls\" %ls\"%ls\"", szChild, szChildArgs,
                   argv[i + 1]);
    }
    szCommand[_countof(szCommand) - 1] = L'\0';

    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    ok = CreateProcessW(NULL, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi) != FALSE;
    test_line(ok, "CreateProcessW(\"%ls\")", szCommand);
    if (!ok) {
        test_diagnostic_last_error();
        test_exit();
    }
    CloseHandle(pi.hThread);

    // The system may launch drmingw from another process (e.g., WerFault.exe.)
    DWORD dwDrMingwProcessId = 0;
    DWORD dwStart = GetTickCount();
    while (!(dwDrMingwProcessId =
                 findChildProcess(bAeDebug ? 0 : pi.dwProcessId, L"drmingw.exe")) &&
           WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT &&
           GetTickCount() - dwStart < TIMEOUT_MS) {
        Sleep(100);
    }
    test_line(dwDrMingwProcessId != 0, "drmingw process");
    if (dwDrMingwProcessId) {
        HANDLE hDrMingwProcess =
            OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE |
                            PROCESS_VM_OPERATION | PROCESS_VM_READ,
                        FALSE, dwDrMingwProcessId);
        test_line(hDrMingwProcess != NULL, "OpenProcess(drmingw)");
        if (hDrMingwProcess) {
            // The child dumps both the first and the second chance exceptions
            // when it launches drmingw itself, whereas the system launches it
            // when the exception is unhandled, which leaves only the second
            // chance.  With JIT debug info, drmingw reports the exception
            // once, from it.
            testWindow(dwDrMingwProcessId, hDrMingwProcess, pi.hProcess, bUi,
                       bAeDebug || bJitDebugInfo ? 1 : 2, bJitDebugInfo, bExpectJitDebugInfo);
            if (WaitForSingleObject(hDrMingwProcess, 0) != WAIT_OBJECT_0) {
                TerminateProcess(hDrMingwProcess, EXIT_FAILURE);
                WaitForSingleObject(hDrMingwProcess, TIMEOUT_MS);
            }
            CloseHandle(hDrMingwProcess);
        }
    }

    // drmingw terminates the child, once it exits
    ok = WaitForSingleObject(pi.hProcess, TIMEOUT_MS) == WAIT_OBJECT_0;
    test_line(ok, "child terminated");
    if (!ok) {
        TerminateProcess(pi.hProcess, EXIT_FAILURE);
    }

    DWORD dwExitCode = STILL_ACTIVE;
    GetExitCodeProcess(pi.hProcess, &dwExitCode);
    test_line(dwExitCode == EXCEPTION_ACCESS_VIOLATION, "child exit code 0x%lx", dwExitCode);
    CloseHandle(pi.hProcess);

    test_exit();
}
