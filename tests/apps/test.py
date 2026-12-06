#!/usr/bin/env python3
###########################################################################
#
# Copyright 2015-2018 Jose Fonseca
# All Rights Reserved.
#
# Permission is hereby granted, free of charge, to any person obtaining a
# copy of this software and associated documentation files (the
# "Software"), to deal in the Software without restriction, including
# without limitation the rights to use, copy, modify, merge, publish,
# distribute, sub license, and/or sell copies of the Software, and to
# permit persons to whom the Software is furnished to do so, subject to
# the following conditions:
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. NO EVENT SHALL
# THE COPYRIGHT HOLDERS, AUTHORS AND/OR ITS SUPPLIERS BE LIABLE FOR ANY CLAIM,
# DAMAGES OR OTHER LIABILITY, WHETHER AN ACTION OF CONTRACT, TORT OR
# OTHERWISE, ARISING FROM, OF OR CONNECTION WITH THE SOFTWARE OR THE
# USE OR OTHER DEALINGS THE SOFTWARE.
#
# The above copyright notice and this permission notice (including the
# next paragraph) shall be included in all copies or substantial portions
# of the Software.
#
###########################################################################


"""Run a test app through catchsegv, and check the result against the
`// CHECK_...` annotations in the app's source.

Exits with 0 on success, 1 on failure, and 125 if the app skipped itself.
"""


import argparse
import sys
import subprocess
import os.path
import re
import shlex
import tempfile
import threading


assert sys.version_info.major >= 3


EXIT_SKIP = 125


stdoutLock = threading.Lock()

def writeStdout(s):
    with stdoutLock:
        sys.stdout.write(s)
        sys.stdout.flush()


def checkString(needle, haystack):
    if needle.startswith('/'):
        assert needle.endswith('/')
        needle = needle[1:-1]
    else:
        needle = '^' + re.escape(needle) + '$'
    needleRe = re.compile(needle, re.MULTILINE)
    return needleRe.search(haystack) is not None


def haveAnsiEscapes():
    if sys.platform != 'win32':
        return True

    # Set output mode to handle virtual terminal sequences
    # https://msdn.microsoft.com/en-us/library/windows/desktop/mt638032.aspx
    import ctypes.wintypes
    STD_OUTPUT_HANDLE = -11
    hConsoleHandle = ctypes.windll.kernel32.GetStdHandle(STD_OUTPUT_HANDLE)
    if hConsoleHandle:
        dwMode = ctypes.wintypes.DWORD()
        if ctypes.windll.kernel32.GetConsoleMode(hConsoleHandle, ctypes.byref(dwMode)):
            ENABLE_VIRTUAL_TERMINAL_PROCESSING = 0x0004
            dwMode = ctypes.wintypes.DWORD(dwMode.value | ENABLE_VIRTUAL_TERMINAL_PROCESSING)
            if ctypes.windll.kernel32.SetConsoleMode(hConsoleHandle, dwMode):
                return True

    if os.environ.get('GITHUB_ACTIONS', 'false') == 'true':
        return True;

    return False


if haveAnsiEscapes():
    _csi = '\33['
    NORMAL = _csi + '0m'
    RED = _csi + '31m'
    GREEN = _csi + '32m'
else:
    NORMAL = ''
    RED = ''
    GREEN = ''


def test(catchsegvExe, testExe, testSrc):
    if sys.platform == 'win32':
        if not sys.stdout.isatty():
            sys.stdout.reconfigure(encoding='utf-8')
        if not sys.stderr.isatty():
            sys.stderr.reconfigure(encoding='utf-8')

    result = True

    # Extra catchsegv options, from a `// CATCHSEGV_OPTIONS: ...` annotation
    catchsegvOptions = []
    optionsRe = re.compile(r'^// CATCHSEGV_OPTIONS:\s+(.*)$')
    for line in open(testSrc, 'rt', encoding='utf-8'):
        mo = optionsRe.match(line.rstrip('\n'))
        if mo:
            catchsegvOptions += shlex.split(mo.group(1))

    cmd = [
        catchsegvExe,
        '-t', '30',
    ] + catchsegvOptions + [
        '--',
        testExe
    ]

    emulator = [arg for arg in options.emulator.split(';') if arg]
    cmd = emulator + cmd
    # On WSL the emulator merely forwards to Windows.
    if emulator and options.verbose and 'WSL_DISTRO_NAME' not in os.environ:
        os.environ.setdefault('WINEDEBUG', '-all,+debugstr')

    writeStdout('# ' + ' '.join(cmd) + '\n')

    # XXX: Popen.communicate takes a lot of time with wine, so avoid it
    stdout = tempfile.TemporaryFile()
    stderr = tempfile.TemporaryFile()

    # Isolate this python script from console events
    creationflags = 0
    kwargs = {}
    if sys.platform == 'win32':
        testName, _ = os.path.splitext(os.path.basename(testSrc))
        if testName.startswith('ctrl_'):
            creationflags |= subprocess.CREATE_NEW_CONSOLE
            # Keep the new console hidden.
            startupinfo = subprocess.STARTUPINFO()
            startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startupinfo.wShowWindow = subprocess.SW_HIDE
            kwargs['startupinfo'] = startupinfo

    p = subprocess.Popen(cmd, stdout=stdout, stderr=stderr, creationflags=creationflags, **kwargs)
    p.wait()

    stdout.seek(0)
    stderr.seek(0)

    stdout = stdout.read()
    stderr = stderr.read()

    stdout = stdout.replace(b'\r\n', b'\n')
    stderr = stderr.replace(b'\r\n', b'\n')

    stdout = stdout.decode(errors='replace')
    stderr = stderr.decode(errors='replace')

    if options.verbose:
        with stdoutLock:
            sys.stdout.write(stderr)
            sys.stdout.write(stdout)
            sys.stdout.flush()

    # Adjust return code
    exitCode = p.returncode
    if exitCode < 0:
        exitCode += (1 << 32)

    if exitCode == EXIT_SKIP:
        writeStdout('%sok - %s # skip%s\n' % (GREEN, testExe, NORMAL))
        result = None
    else:
        # Search the source file for '// CHECK_...' annotations and process
        # them.

        checkCommentRe = re.compile(r'^// CHECK_([_0-9A-Z]+):\s+(.*)$')
        for line in open(testSrc, 'rt', encoding='utf-8'):
            line = line.rstrip('\n')
            mo = checkCommentRe.match(line)
            if mo:
                checkName = mo.group(1)
                checkExpr = mo.group(2)
                if checkName == 'EXIT_CODE':
                    inverse = False
                    if checkExpr.startswith('!'):
                        inverse = True
                        checkExpr = checkExpr[1:]
                    checkExitCodes = []
                    for codeExpr in checkExpr.split('|'):
                        if codeExpr.startswith('0x'):
                            checkExitCode = int(codeExpr, 16)
                        else:
                            checkExitCode = int(codeExpr)
                        if sys.platform != 'win32':
                            checkExitCode = checkExitCode % 256
                        checkExitCodes.append(checkExitCode)
                    ok = exitCode in checkExitCodes
                    if inverse:
                        ok = not ok
                    if not ok:
                        writeStdout('# exit code was 0x%08x\n' % exitCode)
                elif checkName == 'STDOUT':
                    ok = checkString(checkExpr, stdout)
                elif checkName == 'STDERR':
                    ok = checkString(checkExpr, stderr)
                else:
                    assert False

                ok_or_not = [RED + 'not ok', GREEN + 'ok']
                checkExpr = mo.group(2)
                writeStdout('%s - %s %s %s%s\n' % (ok_or_not[int(bool(ok))], testExe, 'CHECK_' + checkName, checkExpr, NORMAL))
                if not ok:
                    result = False

    if not result and not options.verbose:
        sys.stdout.write(stderr)
        sys.stdout.write(stdout)
        sys.stdout.flush()

    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--emulator', default='',
        help='semicolon-separated command to run Windows executables with (e.g., wine)')
    parser.add_argument('-v', '--verbose', action='store_true',
        help='always show the output')
    parser.add_argument('catchsegv', help='path to catchsegv.exe')
    parser.add_argument('app', help='path to the test app executable')
    parser.add_argument('source', help='path to the test app source')

    global options
    options = parser.parse_args()

    for path in (options.catchsegv, options.app, options.source):
        if not os.path.isfile(path):
            parser.error('%s does not exist' % path)

    if sys.platform == 'win32':
        import ctypes
        SEM_FAILCRITICALERRORS     = 0x0001
        SEM_NOALIGNMENTFAULTEXCEPT = 0x0004
        SEM_NOGPFAULTERRORBOX      = 0x0002
        SEM_NOOPENFILEERRORBOX     = 0x8000
        uMode = ctypes.windll.kernel32.SetErrorMode(0)
        uMode |= SEM_FAILCRITICALERRORS \
              |  SEM_NOALIGNMENTFAULTEXCEPT \
              |  SEM_NOGPFAULTERRORBOX \
              |  SEM_NOOPENFILEERRORBOX
        ctypes.windll.kernel32.SetErrorMode(uMode)

    result = test(options.catchsegv, options.app, options.source)
    if result is None:
        sys.exit(EXIT_SKIP)
    sys.exit(0 if result else 1)


if __name__ == '__main__':
    main()
