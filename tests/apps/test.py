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

A `// CASE: <name>` annotation starts a case: the annotations after it, up to
the next one, apply to that case only, while those before the first apply to
every case.  With --case, the app runs with the case name as its argument.

With `// RUN_WITH: exchndl`, the app runs without catchsegv, with the path of
exchndl.dll (--exchndl) as its next argument, and is expected to load it and
have it report to stderr.  Without --exchndl, the app is skipped.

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


def readAnnotations(testSrc, case):
    """Return the (name, expression) annotations that apply to the case."""

    annotationRe = re.compile(r'^// ([_0-9A-Z]+):\s+(.*)$')
    annotations = []
    cases = []
    currentCase = None
    for line in open(testSrc, 'rt', encoding='utf-8'):
        mo = annotationRe.match(line.rstrip('\n'))
        if not mo:
            continue
        name, expr = mo.group(1), mo.group(2)
        if name == 'CASE':
            expr = expr.strip()
            if expr in cases:
                raise ValueError('%s: duplicate case %s' % (testSrc, expr))
            cases.append(expr)
            currentCase = expr
        elif currentCase is None or currentCase == case:
            annotations.append((name, expr))

    if case is None and cases:
        raise ValueError('%s has cases, so needs --case' % testSrc)
    if case is not None and case not in cases:
        raise ValueError('%s has no case %s' % (testSrc, case))
    return annotations


def findMarker(fileName, marker):
    """Return the line number of the line that contains `@<marker>`, after
    a space, as in a `// @<marker>` comment."""

    markerRe = re.compile(r'(?:^|\s)@' + re.escape(marker) + r'\b')
    lineNos = []
    for lineNo, line in enumerate(open(fileName, 'rt', encoding='utf-8'), 1):
        if markerRe.search(line):
            lineNos.append(lineNo)
    if len(lineNos) != 1:
        raise ValueError('%s: %u lines with @%s, rather than one' % (fileName, len(lineNos), marker))
    return lineNos[0]


# A stack frame, e.g.,
#   00000001400014A0 0000000000000000 ...  app.exe!main+0x12  [/path/app.c:59]
frameRe = re.compile(r'^(?:[0-9A-F]{8,16} )+ (\S+?)!(.*?)(?:  \[(.*):(\d+)\])?$')


def readFrames(stderr):
    """Return the frames of the first stack dump, as (module, symbol, file,
    line) tuples."""

    frames = []
    inStack = False
    for line in stderr.split('\n'):
        if line.startswith('AddrPC '):
            inStack = True
        elif inStack:
            if not line:
                break
            mo = frameRe.match(line)
            if mo:
                frames.append(mo.groups())
    return frames


def checkFrames(checkExprs, stderr, testExe, testSrc):
    """Check the `// CHECK_FRAME: [<module>!]<function> [<file>@<marker>]`
    annotations against the first stack dump's frames, from the top.  Without
    a location, frames match by module and function alone.  `...` skips any
    frames, up to the first that matches the next annotation."""

    frames = readFrames(stderr)
    ok = True
    index = 0
    skip = False
    for checkExpr in checkExprs:
        if checkExpr == '...':
            skip = True
            continue

        fields = checkExpr.split()
        symbol = fields[0]
        if '!' in symbol:
            module, function = symbol.split('!', 1)
        else:
            module, function = os.path.basename(testExe), symbol
        if len(fields) > 1:
            fileName, marker = fields[1].split('@', 1)
            lineNo = findMarker(os.path.join(os.path.dirname(testSrc), fileName), marker)
            expected = '%s!%s+0x...  [.../%s:%u]' % (module, function, fileName, lineNo)
        else:
            fileName, lineNo = None, None
            expected = '%s!%s+0x...' % (module, function)

        def frameMatches(frame):
            frameModule, frameSymbol, frameFile, frameLine = frame
            if frameModule.lower() != module.lower() or \
               re.fullmatch(re.escape(function) + r'\+0x[0-9a-f]+', frameSymbol) is None:
                return False
            if fileName is None:
                return True
            return frameFile is not None and \
                   re.split(r'[/\\]', frameFile)[-1] == fileName and \
                   int(frameLine) == lineNo

        if skip:
            while index < len(frames) and not frameMatches(frames[index]):
                index += 1
            skip = False

        if index >= len(frames):
            writeStdout('# frame %u: expected %s, but there are only %u frames\n' % (index, expected, len(frames)))
            ok = False
            continue
        if not frameMatches(frames[index]):
            frameModule, frameSymbol, frameFile, frameLine = frames[index]
            actual = '%s!%s' % (frameModule, frameSymbol)
            if frameFile is not None:
                actual += '  [%s:%s]' % (frameFile, frameLine)
            writeStdout('# frame %u: expected %s, got %s\n' % (index, expected, actual))
            ok = False
        index += 1
    return ok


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


def test(catchsegvExe, testExe, testSrc, case):
    if sys.platform == 'win32':
        if not sys.stdout.isatty():
            sys.stdout.reconfigure(encoding='utf-8')
        if not sys.stderr.isatty():
            sys.stderr.reconfigure(encoding='utf-8')

    result = True

    annotations = readAnnotations(testSrc, case)

    # Extra catchsegv options, from a `// CATCHSEGV_OPTIONS: ...` annotation
    catchsegvOptions = []
    for name, expr in annotations:
        if name == 'CATCHSEGV_OPTIONS':
            catchsegvOptions += shlex.split(expr)

    runWith = [expr.strip() for name, expr in annotations if name == 'RUN_WITH']
    if runWith == ['exchndl']:
        if not options.exchndl:
            writeStdout('%sok - %s # skip: no --exchndl%s\n' % (GREEN, testExe, NORMAL))
            return None
        cmd = [testExe]
        if case is not None:
            cmd.append(case)
        cmd.append(os.path.abspath(options.exchndl))
    elif runWith:
        raise ValueError('%s: unsupported RUN_WITH %s' % (testSrc, ', '.join(runWith)))
    else:
        cmd = [
            catchsegvExe,
            '-t', '30',
        ] + catchsegvOptions + [
            '--',
            testExe
        ]
        if case is not None:
            cmd.append(case)

    emulator = [arg for arg in options.emulator.split(';') if arg]
    cmd = emulator + cmd
    if emulator and options.verbose:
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
        testName = testExe if case is None else '%s %s' % (testExe, case)
        ok_or_not = [RED + 'not ok', GREEN + 'ok']

        frameExprs = []
        for checkName, checkExpr in annotations:
            if not checkName.startswith('CHECK_'):
                continue
            checkName = checkName[len('CHECK_'):]
            if checkName == 'EXIT_CODE':
                inverse = False
                codesExpr = checkExpr
                if codesExpr.startswith('!'):
                    inverse = True
                    codesExpr = codesExpr[1:]
                checkExitCodes = []
                for codeExpr in codesExpr.split('|'):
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
            elif checkName == 'FRAME':
                # Checked together below, as their order matters
                frameExprs.append(checkExpr)
                continue
            else:
                assert False, checkName

            writeStdout('%s - %s CHECK_%s %s%s\n' % (ok_or_not[int(bool(ok))], testName, checkName, checkExpr, NORMAL))
            if not ok:
                result = False

        if frameExprs:
            ok = checkFrames(frameExprs, stderr, testExe, testSrc)
            writeStdout('%s - %s CHECK_FRAME %s%s\n' % (ok_or_not[int(bool(ok))], testName, '; '.join(frameExprs), NORMAL))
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
    parser.add_argument('--case', default=None,
        help='the `// CASE:` of the source to run')
    parser.add_argument('--exchndl', default=None,
        help='path to exchndl.dll, for `// RUN_WITH: exchndl` apps')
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

    try:
        result = test(options.catchsegv, options.app, options.source, options.case)
    except ValueError as e:
        parser.error(str(e))
    if result is None:
        sys.exit(EXIT_SKIP)
    sys.exit(0 if result else 1)


if __name__ == '__main__':
    main()
