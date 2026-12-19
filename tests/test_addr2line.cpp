/*
 * Copyright 2015 Jose Fonseca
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


#include "tap.h"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <string>

#include <windows.h>


// External and in a namespace, so that every compiler gives it a mangled
// linkage name in DWARF
namespace test_addr2line {
void Foo(void);
__attribute__((noinline)) void
Foo(void)
{
}
} // namespace test_addr2line

#define FOO_MANGLED "_ZN14test_addr2line3FooEv"


#define CAT(a, b) a##b
#define XCAT(a, b) CAT(a, b)
#define DOUBLE(x) XCAT(x, x)
#define ID240(c) DOUBLE(DOUBLE(DOUBLE(DOUBLE(c##_long_name_xxx))))
#define ID960(c) DOUBLE(DOUBLE(ID240(c)))
#define STR(x) #x
#define XSTR(x) STR(x)

namespace test_addr2line {

// A mangled name of over 5000 characters.  libiberty doesn't demangle names
// of over 1024, so it's printed mangled, but whole.
struct ID960(A);
struct ID960(B);
struct ID960(C);
struct ID960(D);
struct ID960(E);
struct ID960(F);
void LongName(ID960(A) *, ID960(B) *, ID960(C) *, ID960(D) *, ID960(E) *, ID960(F) *);
__attribute__((noinline)) void
LongName(ID960(A) *, ID960(B) *, ID960(C) *, ID960(D) *, ID960(E) *, ID960(F) *)
{
}

// A mangled name of under 300 characters, which demangles to over 1500, as
// the mangled name refers back to the type rather than repeat it
struct ID240(R);
void RepeatedName(ID240(R) *, ID240(R) *, ID240(R) *, ID240(R) *, ID240(R) *, ID240(R) *);
__attribute__((noinline)) void
RepeatedName(ID240(R) *, ID240(R) *, ID240(R) *, ID240(R) *, ID240(R) *, ID240(R) *)
{
}

} // namespace test_addr2line

#define LONG_NAME_MANGLED_START "\n_ZN14test_addr2line8LongNameEPNS_960"
#define LONG_NAME_MANGLED_END XSTR(ID960(F)) "E\n"
#define REPEATED_NAME_PARAMETER "test_addr2line::" XSTR(ID240(R)) "*"
#define REPEATED_NAME_DEMANGLED                                                                   \
    "\ntest_addr2line::RepeatedName(" REPEATED_NAME_PARAMETER ", " REPEATED_NAME_PARAMETER       \
    ", " REPEATED_NAME_PARAMETER ", " REPEATED_NAME_PARAMETER ", " REPEATED_NAME_PARAMETER     \
    ", " REPEATED_NAME_PARAMETER ")\n"


// Run a command, and capture its output, both stdout and stderr.
static bool
run(const char *szCommandLine, std::string &output, DWORD &dwExitCode)
{
    output.clear();
    dwExitCode = (DWORD)-1;

    char szCommand[1024];
    _snprintf(szCommand, _countof(szCommand), "%s", szCommandLine);
    szCommand[_countof(szCommand) - 1] = '\0';

    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE hReadPipe = NULL, hWritePipe = NULL;
    if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) {
        test_line(false, "CreatePipe");
        return false;
    }
    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hWritePipe;
    si.hStdError = hWritePipe;

    PROCESS_INFORMATION pi = {};
    bool ok = CreateProcessA(NULL, szCommand, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi) != FALSE;
    CloseHandle(hWritePipe);
    if (!ok) {
        test_line(false, "CreateProcessA(\"%s\")", szCommand);
        test_diagnostic_last_error();
        CloseHandle(hReadPipe);
        return false;
    }

    char szBuffer[4096];
    DWORD dwRead;
    while (ReadFile(hReadPipe, szBuffer, sizeof szBuffer, &dwRead, NULL) && dwRead) {
        output.append(szBuffer, dwRead);
    }
    CloseHandle(hReadPipe);

    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &dwExitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    fprintf(stdout, "%s", output.c_str());
    fflush(stdout);
    return true;
}


static void
check(const char *szArgs, DWORD dwExpectedExitCode, const char *szExpected)
{
    char szCommand[1024];
    _snprintf(szCommand, _countof(szCommand), "addr2line.exe %s", szArgs);
    szCommand[_countof(szCommand) - 1] = '\0';

    std::string output;
    DWORD dwExitCode;
    if (!run(szCommand, output, dwExitCode)) {
        return;
    }

    // Normalize line endings, and start with one, so that whole lines can be
    // matched as "\n<line>\n"
    std::string normalized("\n");
    for (char c : output) {
        if (c != '\r') {
            normalized += c;
        }
    }

    test_line(dwExitCode == dwExpectedExitCode, "addr2line %s exit code %lu", szArgs, dwExitCode);
    test_line(normalized.find(szExpected) != std::string::npos, "addr2line %s outputs \"%s\"",
              szArgs, szExpected);
}


// Look up an address in main of test_addr2line_app.exe, from an app build,
// which prints it.  Not from the app's directory, so that DbgHelp must find a
// PDB next to the app by itself.
static void
check_app(const char *szApp)
{
    char szCommand[1024];
    _snprintf(szCommand, _countof(szCommand), "\"%s\"", szApp);
    szCommand[_countof(szCommand) - 1] = '\0';

    std::string output;
    DWORD dwExitCode;
    if (!run(szCommand, output, dwExitCode)) {
        return;
    }
    unsigned long long ullOffset = strtoull(output.c_str(), nullptr, 16);
    bool ok = dwExitCode == 0 && ullOffset != 0;
    test_line(ok, "%s prints an offset", szApp);
    if (!ok) {
        return;
    }

    char szArgs[1024];
    _snprintf(szArgs, _countof(szArgs), "-e \"%s\" -f 0x%llx", szApp, ullOffset);
    check(szArgs, EXIT_SUCCESS, "\nmain\n");
    check(szArgs, EXIT_SUCCESS, "test_addr2line_app.c:");
}


int
main(int argc, char **argv)
{
    if (argc > 1) {
        check_app(argv[1]);
        test_exit();
    }

    HMODULE hModule = GetModuleHandleA(NULL);
    assert(hModule != NULL);

    unsigned long long ullOffset = (UINT_PTR)&test_addr2line::Foo - (UINT_PTR)hModule;

    char szArgs[1024];

    // Function names, as is (mangled), demangled, and pretty printed
    _snprintf(szArgs, _countof(szArgs), "-e %s -f 0x%llx", argv[0], ullOffset);
    check(szArgs, EXIT_SUCCESS, "\n" FOO_MANGLED "\n");
    _snprintf(szArgs, _countof(szArgs), "-e %s -f -C 0x%llx", argv[0], ullOffset);
    check(szArgs, EXIT_SUCCESS, "\ntest_addr2line::Foo()\n");
    _snprintf(szArgs, _countof(szArgs), "-e %s -f -p 0x%llx", argv[0], ullOffset);
    check(szArgs, EXIT_SUCCESS, "\n" FOO_MANGLED " at ");

    // Names longer than any fixed buffer
    unsigned long long ullLongNameOffset =
        (UINT_PTR)&test_addr2line::LongName - (UINT_PTR)hModule;
    _snprintf(szArgs, _countof(szArgs), "-e %s -f 0x%llx", argv[0], ullLongNameOffset);
    check(szArgs, EXIT_SUCCESS, LONG_NAME_MANGLED_START);
    check(szArgs, EXIT_SUCCESS, LONG_NAME_MANGLED_END);
    _snprintf(szArgs, _countof(szArgs), "-e %s -f -C 0x%llx", argv[0], ullLongNameOffset);
    check(szArgs, EXIT_SUCCESS, LONG_NAME_MANGLED_START);
    check(szArgs, EXIT_SUCCESS, LONG_NAME_MANGLED_END);
    unsigned long long ullRepeatedNameOffset =
        (UINT_PTR)&test_addr2line::RepeatedName - (UINT_PTR)hModule;
    _snprintf(szArgs, _countof(szArgs), "-e %s -f -C 0x%llx", argv[0], ullRepeatedNameOffset);
    check(szArgs, EXIT_SUCCESS, REPEATED_NAME_DEMANGLED);

    // Source lines, with hexadecimal and decimal addresses
    _snprintf(szArgs, _countof(szArgs), "-e %s 0x%llx", argv[0], ullOffset);
    check(szArgs, EXIT_SUCCESS, "test_addr2line.cpp:");
    _snprintf(szArgs, _countof(szArgs), "-e %s %llu", argv[0], ullOffset);
    check(szArgs, EXIT_SUCCESS, "test_addr2line.cpp:");

    // An address without source line, i.e., the image header
    _snprintf(szArgs, _countof(szArgs), "-e %s 0", argv[0]);
    check(szArgs, EXIT_SUCCESS, "??:?");

    // Debugging output, which only native DbgHelp emits, so merely check it
    // still works
    _snprintf(szArgs, _countof(szArgs), "-e %s -D 0x%llx", argv[0], ullOffset);
    check(szArgs, EXIT_SUCCESS, "test_addr2line.cpp:");

    // Errors
    check("-H", EXIT_SUCCESS, "usage: ");
    check("-z", EXIT_FAILURE, "error: invalid option `z`");
    check("0x0", EXIT_FAILURE, "usage: ");
    check("-e test_addr2line_does_not_exist.exe 0x0", EXIT_FAILURE,
          "error: failed to load test_addr2line_does_not_exist.exe");

    test_exit();
}
