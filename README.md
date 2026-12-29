# Dr. Mingw

[![Build status](https://github.com/jrfonseca/drmingw/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/jrfonseca/drmingw/actions/workflows/build.yml)
[![codecov](https://codecov.io/gh/jrfonseca/drmingw/graph/badge.svg?token=nR3cxxP8zB)](https://codecov.io/gh/jrfonseca/drmingw)

## About

Dr. Mingw is a suite of post-mortem debugging tools for Windows programs, particularly those built with MinGW GCC or Clang.  When a program crashes, they tell you where and why, with a stack trace of function names, source files and line numbers:

* **[`drmingw.exe`](#installation), for interactive development**, is a _Just-in-Time (JIT)_ debugger.  Install it once, and whenever a program crashes, it attaches to it and shows the stack trace, without you having to run the program under a debugger.

* **[`exchndl.dll`](#exchndl), for the binaries you ship**, is an exception handler to bundle with your program.  Crashes on your users' machines are written to a report they can send you, with nothing else for them to install.  Ship the debugging information too, in the binaries or in separate files next to them, to get source files and line numbers.

* **[`catchsegv.exe`](#catchsegv), for automated tests**, runs any program, third-party binaries included, and writes the stack trace of any crash to stderr.  It follows child processes, and can keep message boxes and hangs from blocking the tests, by trapping modal dialogs and with a timeout.

They all read debugging information in both _DWARF_ format, which GCC and Clang generate by default for MinGW, and PDB files, which Microsoft Visual C++ and, optionally, Clang generate.  [MgwHelp](#mgwhelp), the DLL that does this for them, can be embedded in your own tools too.

### Why not just use PDBs?

If your toolchain can generate PDBs, as [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) can, then you can use Microsoft's [DbgHelp library](https://learn.microsoft.com/en-us/windows/win32/debug/debug-help-library) directly, and open minidumps with WinDbg or Visual Studio on Windows, or LLDB on Linux.  Dr. Mingw works well alongside them: it reads the same PDBs, and can write minidumps.  But even then, it saves you from some pitfalls:

* **DWARF among the PDBs.**  Libraries built elsewhere, and even the toolchain's own runtime, often come with DWARF, which DbgHelp ignores.  Dr. Mingw reads both, even within the same module.

* **Mangled C++ names.**  DbgHelp doesn't demangle the names that GCC and Clang give C++ functions on MinGW.

* **Missing callers.**  DbgHelp can skip callers in 32-bit code that the PDB has no unwind information for.

* **Crashing while handling a crash.**  A crashed process can't reliably write its own minidump, so ExcHndl has another process do it.

It's also more convenient: you can read the stack trace straight from a bug report or a test log, without having to get hold of a minidump, and the exact binaries and PDBs that match it.

## Download

* [Releases](https://github.com/jrfonseca/drmingw/releases).

* [Git repository](https://github.com/jrfonseca/drmingw).

## Installation

You should download and install the 64 bits binaries for Windows 64 bits (and it will handle both 64 and 32 bits applications), or the 32 bits versions for Windows 32 bits.

To install enter

    drmingw -i

Dr. Mingw will register itself as the JIT debugger by writing into the system registry. Make sure you have Administrator rights. See [this page](https://docs.microsoft.com/en-gb/windows/win32/debug/configuring-automatic-debugging) and [this page](https://docs.microsoft.com/en-us/windows-hardware/drivers/debugger/enabling-postmortem-debugging) for more information on how this works.

If the installation is successful, the following message should appear:

![Install](img/install.png)

To enable other options they must be set them along with the **-i** option. For example,

    drmingw -i -v

## Usage

You can easily try Dr. Mingw by building and running the included sample. Depending of your Windows version, you'll see a familiar dialog:

![Exception](img/exception.png)

If you request to debug the program, Dr. Mingw will attach to the faulting application, collect information about the exception, and display the dialog

![Sample](img/sample.png)

To resolve the addresses it's necessary to compile the application with debugging information. In case of address is in a DLL with no debugging information, it will resolve to the precedent exported symbol.

The faulting application stays suspended until you close Dr. Mingw's window, so you can save a minidump of it, for later inspection with WinDbg or Visual Studio, with **File > Save Minidump As**.  **File > Save Log As** saves the text shown.  **File > Terminate Process** ends the application but keeps the window open, so that you can rebuild the application while reading the log.

## Command Line Options

The following table describes the Dr. Mingw command-line options.  All command-line options are case-sensitive.

| Short          | Long                   | Action |
| -------------- | ---------------------- | ------ |
| **-h**         | **--help**             | Print help and exit |
| **-V**         | **--version**          | Print version and exit |
| **-i**         | **--install**          | Install as the default JIT debugger |
| **-u**         | **--uninstall**        | Uninstall |
|                | **--unattended**       | Don't show dialogs when installing or uninstalling, but report errors on stderr and through the exit code |
| **-p** _pid_   | **--process-id=**_pid_ | Attach to the process with the given identifier |
| **-e** _event_ | **--event=**_event_    | Signal an event after process is attached |
| **-j** _address_ | **--jdinfo=**_address_ | Report the exception of the [`JIT_DEBUG_INFO`](https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/-jdinfo--use-jit-debug-info-) at the given (hexadecimal) address of the process, rather than waiting for the exception to be raised again.  Registered by **-i**, except under Wine, which doesn't pass it. |
| **-b**         | **--breakpoints**      | Treat breakpoints as exceptions |
| **-v**         | **--verbose**          | Verbose output.  Repeat it for more (e.g., each symbol load). |

## MgwHelp

The MgwHelp library aims to be a drop-in replacement for the DbgHelp library, that understand MinGW symbols.  It provides the same interface as DbgHelp library, but it is able to read the debug information produced by MinGW compilers/linkers.

MgwHelp is used by Dr. Mingw and ExcHndl below to lookup symbols.

But the hope is that it will eventually be used by third-party Windows development tools (like debuggers, profilers, etc.) to easily resolve symbol on binaries produced by the MinGW toolchain.

MgwHelp relies on [libdwarf](https://www.prevanders.net/dwarf.html) to read DWARF debugging information.

MinGW symbols are understood when looking up an address's symbol (`SymFromAddr`, `SymGetSymFromAddr64`) or line (`SymGetLineFromAddr64`), and when undecorating names (`UnDecorateSymbolName`, `SymUnDName64`), including the variants of these functions.  Everything else, such as looking up symbols by name, enumerating symbols or source lines, and type information, is left to DbgHelp, which doesn't know of MinGW symbols.

On x86 and x86_64, MgwHelp's `StackWalk64` unwinds frames with their DWARF call frame information (`.eh_frame` or `.debug_frame`), so that stacks walk without frame pointers.  It leaves to DbgHelp the frames that DbgHelp has unwind information for, from a PDB or, on x86_64, `.pdata`, and unwinds the others itself, through the frame pointer, or else by scanning the stack for the return address.  Set the `MGWHELP_UNWIND` environment variable, which MgwHelp reads as it loads, to `false` to leave the whole walk to DbgHelp, or to `debug` to log each step, with the registers, the call frame information rules, the memory it read and the words a stack scan considered, through `OutputDebugString` (which [DebugView](https://learn.microsoft.com/en-us/sysinternals/downloads/debugview) shows, or, under Wine, `WINEDEBUG=+debugstr`).

**NOTE: It's still work in progress, and only exports a limited number of symbols. So it's not a complete solution yet**

## ExcHndl

The `exchndl.dll` is a embeddable exception handler.  It produces the similar output to Dr. Mingw, but it can be bundled into your applications.  The exception handling routine runs in the same process context of the faulting application.

If you deploy ExcHndl together your own programs you can have almost the same exception information that you would get with Dr. Mingw, but with no need for the end user to install Dr. Mingw installed.

### Usage

You can use ExcHndl by:

  * including `exchndl.dll` and `mgwhelp.dll` with your application binaries

  * optionally, also including `dbghelp.dll`, `dbgcore.dll`, `symsrv.dll`, and `symsrv.yes`, all in the same directory, to download symbols for Windows' own DLLs from Microsoft's symbol server when your application crashes.  Without them, ExcHndl uses the `dbghelp.dll` that comes with Windows, which doesn't support symbol servers: your own code's symbols (DWARF, or PDBs found locally) are unaffected, but functions in Windows' DLLs are named after the nearest export, which can be the wrong function, and 32-bit stack traces through those DLLs may be less reliable.

  * then either:

      * pass `-lexchndl` to GNU LD when linking your program and call `ExcHndlInit`

      * or use `LoadLibrary`/`GetProcAddress` like

            // Load the DLL
            HMODULE hModule = LoadLibraryW(L"exchndl.dll");

            if (hModule != NULL) {
                // Get the function pointer
                typedef void (*PFNEXCHNDLINIT)();
                PFNEXCHNDLINIT pfnExcHndlInit = (PFNEXCHNDLINIT)GetProcAddress(hModule, "ExcHndlInit");

                if (pfnExcHndlInit != NULL) {
                    pfnExcHndlInit();
                } else {
                    // Handle the error if GetProcAddress fails
                    // Add your error handling code here
                }

                // Do not free the DLL module
            } else {
                // Handle the error if LoadLibrary fails
            }

  * you can also override the report location by invoking the exported `ExcHndlSetLogFileNameA`/`ExcHndlSetLogFileNameW` entry-point.

  * you can also have a minidump written on each crash, which WinDbg or LLDB can open, by invoking the exported `ExcHndlSetMinidumpFileNameA`/`ExcHndlSetMinidumpFileNameW` entry-point.  As a crashed process can't reliably dump itself, the minidump is written by a helper process (`rundll32.exe` running `exchndl.dll`), and the outcome is logged in the report.

ExcHndl reports unhandled exceptions on every thread of the process, including threads started before `exchndl.dll` was loaded or before `ExcHndlInit` was called ([issue #54](https://github.com/jrfonseca/drmingw/issues/54) said otherwise; `tests/test_exchndl_threads.cpp` checks this).  It doesn't see an exception that the thread's own code catches, such as a framework's thread wrapper, or any after another component replaces the top-level filter with `SetUnhandledExceptionFilter` without chaining to it.  If several threads crash at once, only the first is reported.

### Example

The sample `sample.exe` application uses the second method above.  Copy `exchndl.dll` and `mgwhelp.dll`, and optionally the other files mentioned above, to the executable directory.  When you run it, even before general protection fault dialog box appears, it's written to the `sample.RPT` file a report of the fault.

Here is how `sample.RPT` should look like:

    -------------------

    Error occurred on Tuesday, June 25, 2013 at 08:18:51.

    z:\projects\drmingw\sample\sample.exe caused an Access Violation at location 74D2ECC0 in module C:\Windows\syswow64\msvcrt.dll Writing to location 00000001.

    Registers:
    eax=00003039 ebx=00000064 ecx=00000001 edx=0028fe50 esi=00003039 edi=0000006f
    eip=74d2ecc0 esp=0028fc5c ebp=0028fe30 iopl=0         nv up ei pl nz na pe nc
    cs=0023  ss=002b  ds=002b  es=002b  fs=0053  gs=002b             efl=00010202

    AddrPC   Params
    74D2ECC0 0028FE50 00403064 00000000  msvcrt.dll!_strxfrm_l
    74D2EDC8 74D2E991 00403064 00000000  msvcrt.dll!sscanf
    74D2ED67 00403067 00403064 00000001  msvcrt.dll!sscanf
    004013DE 00000008 60000000 40166666  sample.exe!Function  [z:\projects\drmingw\sample/sample.cpp:12]
    00401D3E 00000004 40B33333 0028FF08  sample.exe!Class::StaticMethod(int, float)  [z:\projects\drmingw\sample/sample.cpp:17]
    00401D5E 00401970 00714458 0000000C  sample.exe!Class::Method()  [z:\projects\drmingw\sample/sample.cpp:21]
    004013F9 00000001 00572F38 00571B38  sample.exe!main  [z:\projects\drmingw\sample/sample.cpp:27]
    004010FD 7EFDE000 F769D382 00000000  sample.exe
    77269F42 00401280 7EFDE000 00000000  ntdll.dll!RtlInitializeExceptionChain
    77269F15 00401280 7EFDE000 00000000  ntdll.dll!RtlInitializeExceptionChain

## CatchSegv

Dr. Mingw also includes a Windows replica of GLIBC's `catchsegv` utility, which enables you to run a program, dumping a stack backtrace on any fatal exception.  Dr. Mingw's CatchSegv has additional features:

* will collect and dump all `OutputDebugString` messages to stderr

* will trap if the application creates a modal dialog (e.g. `MessageBox`)

* will follow all child processes

* allows to specify a time out

All the above make Dr. Mingw's CatchSegv ideally suited for test automation.

Here's the how to use it:

    usage: catchsegv [options] -- <command-line>

    options:
      -?|-h, --help    displays command line help text
      -v, --verbose    enables verbose output from the debugger (repeat for more)
      -q, --quiet      no progress, nor messages from OutputDebugString
      -d, --debug      enables debugging output (for debugging catchsegv itself)
      -t SECONDS       specifies a timeout in seconds
      -1               dump stack on first chance exceptions
      -m               ignore modal dialogs
      -z               write minidumps
      -Z DIRECTORY     write minidumps to specified directory
      -H               use debug heap

## Frequently Asked Questions

### Why do I get a different stack trace from your example?

Make sure you don't use Dr. Mingw and ExcHndl at the same time -- the latter seems to interfere with the former by some obscure reason.

### Which options should I pass to GCC/Clang when compiling?

This option is _essential_ to produce suitable results:

 * **`-g`** : produce debugging information

`-fno-omit-frame-pointer` is no longer necessary: Dr. Mingw walks the call stack with the unwind information that GCC and Clang emit by default.  It still helps with code built without that information (e.g., with `-fno-asynchronous-unwind-tables -fno-unwind-tables`), where Dr. Mingw may otherwise have to guess the callers by scanning the stack.  Dr. Mingw 0.9.14 and earlier do need it.

You can choose more detailed debug info, e.g., `-g3`, `-ggdb`. But so far I have seen no evidence this will lead to better results, at least as far as Dr. Mingw is concerned.

### Why are the reported source lines always after the call?

Callers put the _return_ IP address on the stack. Therefore the source lines we get when looking the address is not the line of the call, but instead the line of the instruction immediately succeeding the call.

### Where should I put the `*.PDB` files?

Dr. Mingw uses DbgHelp to handle .PDB files so it has the same behavior.

If you test on the machine you built, you typically need to do nothing. Otherwise you'll need to tell where your .PDBs are through the [`_NT_SYMBOL_PATH` environment variable](https://docs.microsoft.com/en-us/windows-hardware/drivers/debugger/symbol-path).

### How can I get a stack trace from a process that is hung?

    drmingw -b -p 12345

or

    drmingw -b -p application.exe

## Links

### Related tools

 * [binutil's addr2line](https://sourceware.org/binutils/docs/binutils/addr2line.html) (included in MinGW)
 * [cv2pdb](https://github.com/rainers/cv2pdb) - DWARF to PDB converter
 * [Breakpad](https://chromium.googlesource.com/breakpad/breakpad/)
 * [Crashpad](https://crashpad.chromium.org/)
 * [dwarfstack](https://github.com/ssbssa/dwarfstack)
 * [libbacktrace](https://github.com/ianlancetaylor/libbacktrace)
 * [boost stacktrace](https://github.com/boostorg/stacktrace)

### Suggested Reading

 * [A Crash Course on the Depths of Win32 Structured Exception Handling, MSJ January 1997](https://web.archive.org/web/20180115191634/https://www.microsoft.com/msj/0197/exception/exception.aspx)
 * [MSJEXHND - Part 1, Under the Hood, MSJ April 1997](https://web.archive.org/web/20170823084417/http://www.microsoft.com/msj/0497/hood/hood0497.aspx)
 * [MSJEXHND - Part 2, Under the Hood, MSJ May 1997](https://web.archive.org/web/20170704142032/https://www.microsoft.com/msj/0597/hood0597.aspx)
 * [Bugslayer, MSJ, August 1998](https://web.archive.org/web/20110304144303/https://www.microsoft.com/msj/0898/bugslayer0898.aspx)
 * [The Win32 Debugging Application Programming Interface](https://web.archive.org/web/20200918010704/https://docs.microsoft.com/en-us/previous-versions/ms809754(v=msdn.10)?redirectedfrom=MSDN)
 * [Using the Windows debugging API on Windows 64](https://web.archive.org/web/20190904090731/http://www.howzatt.demon.co.uk:80/articles/DebuggingInWin64.html)
 * [About Exceptions and Exception Handling](http://crashrpt.sourceforge.net/docs/html/exception_handling.html)
 * [Microsoft PDB format](https://github.com/Microsoft/microsoft-pdb/blob/master/docs/ExternalResources.md)
