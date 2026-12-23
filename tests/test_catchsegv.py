#!/usr/bin/env python3
#
# Copyright 2026 Jose Fonseca
#
# This library is free software; you can redistribute it and/or
# modify it under the terms of the GNU Lesser General Public
# License as published by the Free Software Foundation; either
# version 2.1 of the License.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public
# License along with this library; if not, write to the Free Software
# Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
#


'''Test catchsegv.exe command line options not exercised by tests/apps/test.py.

The tests which reach inside the debuggee (minidumps, dialogs, child
processes) also run with the test_catchsegv_app.exe built along with each
test app build, for other toolchains and architectures (see tests/apps.cmake.)

This script runs natively, while the Windows executables it spawns are run
through the given emulator (e.g., Wine) when cross-compiling.

Each test is named on the command line (e.g., `time_out_child` runs
testTimeOutChild), so that CTest can run them as separate tests, in parallel.
Without any test names, all tests are run, one after the other.
'''


import argparse
import os
import re
import subprocess
import sys
import tempfile
import traceback


EXCEPTION_ACCESS_VIOLATION = 0xC0000005

PROCESSOR_ARCHITECTURE_INTEL = 0

# How long to wait for any command to finish.
TIMEOUT = 300

# Time out for tests which rely on catchsegv timing out.  Short, as these
# tests wait for it in full, and hold a CTest slot meanwhile.  Slow machines
# (Wine, coverage builds, loaded machines) can't make them pass vacuously, as
# they check that the debuggee got far enough before timing out (e.g., spawned
# its child, or showed its message box.)
CATCHSEGV_TIME_OUT = 5

# Time out for tests which rely on catchsegv not timing out.
CATCHSEGV_NO_TIME_OUT = 120

# Exit code telling CTest all tests were skipped (see SKIP_RETURN_CODE)
EXIT_SKIP = 77

TIME_OUT_LINE = r'^catchsegv: time out \(%u sec\) exceeded$' % CATCHSEGV_TIME_OUT

class Result:

    def __init__(self, exitCode, stdout, stderr):
        self.exitCode = exitCode
        self.stdout = stdout
        self.stderr = stderr


class Tester:

    def __init__(self, options):
        self.emulator = [arg for arg in options.emulator.split(';') if arg]
        self.catchsegvExe = os.path.abspath(options.catchsegv)
        self.app = os.path.abspath(options.app)
        self.dmp = os.path.abspath(options.dmp)
        self.wine = bool(self.emulator)
        self.verbose = options.verbose
        self.testNo = 0
        self.failures = 0
        self.skips = 0

    def ok(self, condition, description):
        self.testNo += 1
        if not condition:
            self.failures += 1
        sys.stdout.write('%s %u - %s\n' % ('ok' if condition else 'not ok', self.testNo,
                                            description))
        sys.stdout.flush()
        return condition

    def skip(self, description, reason):
        self.skips += 1
        self.ok(True, '%s # SKIP %s' % (description, reason))

    def diagnostic(self, text):
        for line in text.splitlines():
            sys.stdout.write('# %s\n' % line)
        sys.stdout.flush()

    def run(self, args, cwd):
        cmd = self.emulator + args
        self.diagnostic(' '.join(cmd))
        try:
            p = subprocess.run(cmd, cwd=cwd, stdin=subprocess.DEVNULL, capture_output=True,
                               timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            return Result(None, '', '')

        stdout = p.stdout.replace(b'\r\n', b'\n').decode('utf-8', errors='replace')
        stderr = p.stderr.replace(b'\r\n', b'\n').decode('utf-8', errors='replace')

        exitCode = p.returncode
        if exitCode < 0:
            exitCode += 1 << 32

        result = Result(exitCode, stdout, stderr)
        if self.verbose:
            self.diagnostic(stdout)
            self.diagnostic(stderr)
        return result

    def catchsegv(self, options, appArgs, cwd):
        return self.run([self.catchsegvExe] + options + ['--', self.app] + appArgs, cwd)

    def checkExitCode(self, result, expected, description):
        exitCode = result.exitCode
        if exitCode is not None and sys.platform != 'win32':
            # Only the low byte survives on Unix
            expected %= 256
        ok = self.ok(exitCode == expected, '%s: exit code' % description)
        if not ok:
            if exitCode is None:
                self.diagnostic('timed out')
            else:
                self.diagnostic('exit code was 0x%08x, expected 0x%08x' % (exitCode, expected))
            self.diagnostic(result.stdout)
            self.diagnostic(result.stderr)
        return ok

    def checkLine(self, result, pattern, description, stream='stderr', present=True):
        text = getattr(result, stream)
        found = re.search(pattern, text, re.MULTILINE) is not None
        verb = 'has' if present else 'lacks'
        ok = self.ok(found == present, '%s: %s %s /%s/' % (description, stream, verb, pattern))
        if not ok and not self.verbose:
            self.diagnostic(text)
        return ok

    def parseValues(self, text):
        values = {}
        for line in text.splitlines():
            name, sep, value = line.partition('=')
            if sep:
                values[name.strip()] = value.strip()
        return values

    def testUsage(self, cwd):
        for option in ('-h', '-?', '--help'):
            description = 'catchsegv %s' % option
            result = self.run([self.catchsegvExe, option], cwd)
            self.checkExitCode(result, 0, description)
            self.checkLine(result, r'^usage: catchsegv ', description)

    def testNoCommandLine(self, cwd):
        description = 'catchsegv without command line'
        result = self.run([self.catchsegvExe], cwd)
        self.checkExitCode(result, 1, description)
        self.checkLine(result, r'^catchsegv: error: no command line given$', description)
        self.checkLine(result, r'^usage: catchsegv ', description)

    def testCreateProcessFailure(self, cwd):
        description = 'catchsegv with non-existent program'
        result = self.run([self.catchsegvExe, '--', 'test_catchsegv_does_not_exist.exe'], cwd)
        self.checkExitCode(result, 1, description)
        self.checkLine(result, r'^catchsegv: error: failed to create the process ', description)

    def testArgumentQuoting(self, cwd):
        description = 'argument quoting'
        args = [
            'plain',
            'with space',
            'with\ttab',
            'with"quote',
            'back\\slash',
            'back\\"slash quote',
        ]
        result = self.catchsegv([], ['args'] + args, cwd)
        self.checkExitCode(result, 0, description)
        echoed = re.findall(r'^arg=<(.*)>$', result.stdout, re.MULTILINE)
        ok = self.ok(echoed == args, description)
        if not ok:
            self.diagnostic('expected %r' % args)
            self.diagnostic('got      %r' % echoed)

    def testDebug(self, cwd):
        description = 'catchsegv -d'
        result = self.catchsegv(['-d'], ['crash'], cwd)
        self.checkExitCode(result, EXCEPTION_ACCESS_VIOLATION, description)
        self.checkLine(result, r'!FaultingFunction\+0x', description)

    def testFirstChance(self, cwd):
        # tests/apps/first_chance.c checks the stack is dumped with -1
        description = 'catchsegv without -1'
        result = self.catchsegv([], ['first_chance'], cwd)
        self.checkExitCode(result, 0, description)
        self.checkLine(result, r'!RaiseFirstChanceException\+0x', description, present=False)

    def testQuiet(self, cwd):
        pattern = r'^test_catchsegv_app: OutputDebugString marker$'

        description = 'catchsegv without -q'
        result = self.catchsegv([], ['output_debug_string'], cwd)
        self.checkExitCode(result, 0, description)
        self.checkLine(result, pattern, description)

        for option in ('-q', '--quiet'):
            description = 'catchsegv %s' % option
            result = self.catchsegv([option], ['output_debug_string'], cwd)
            self.checkExitCode(result, 0, description)
            self.checkLine(result, pattern, description, present=False)

    def testVerbosity(self, cwd):
        # Under Wine, mgwhelp resolves every frame without DbgHelp loading
        # the module's symbols, so there are no deferred symbol loads.
        pattern = r'^Completed deferred symbol load of .*\.dll$'

        description = 'catchsegv -v'
        result = self.catchsegv(['-v'], ['crash'], cwd)
        self.checkExitCode(result, EXCEPTION_ACCESS_VIOLATION, description)
        self.checkLine(result, r'^EXCEPTION PID=', description)
        self.checkLine(result, pattern, description, present=False)

        for options in (['-v', '-v'], ['-vv'], ['--verbose', '--verbose']):
            description = 'catchsegv %s' % ' '.join(options)
            result = self.catchsegv(options, ['crash'], cwd)
            self.checkExitCode(result, EXCEPTION_ACCESS_VIOLATION, description)
            if not self.wine:
                self.checkLine(result, pattern, description)
            self.checkLine(result, r'!FaultingFunction\+0x', description)

    def testDebugHeap(self, cwd):
        description = 'catchsegv without -H'
        result = self.catchsegv([], ['env'], cwd)
        self.checkExitCode(result, 0, description)
        self.checkLine(result, r'^_NO_DEBUG_HEAP=1$', description, stream='stdout')

        description = 'catchsegv -H'
        result = self.catchsegv(['-H'], ['env'], cwd)
        self.checkExitCode(result, 0, description)
        self.checkLine(result, r'^_NO_DEBUG_HEAP=\(unset\)$', description, stream='stdout')

    def checkMinidump(self, result, dumpDir, cwd, description):
        if not self.checkExitCode(result, EXCEPTION_ACCESS_VIOLATION, description):
            return

        app = self.parseValues(result.stdout)
        if not self.ok('pid' in app and 'tid' in app and 'func' in app,
                       '%s: app printed its IDs' % description):
            return

        dumpName = app['pid'] + '.dmp'
        dumpPath = os.path.join(dumpDir, dumpName)
        self.checkLine(result, r'^info: minidump written to .*%s$' % re.escape(dumpName),
                       description)
        if not self.ok(os.path.isfile(dumpPath), '%s: %s exists' % (description, dumpPath)):
            return

        dmpResult = self.run([self.dmp, dumpPath], cwd)
        if not self.checkExitCode(dmpResult, 0, '%s: test_catchsegv_dmp' % description):
            return

        dmp = self.parseValues(dmpResult.stdout)
        self.diagnostic(dmpResult.stdout)

        self.ok(dmp.get('ExceptionCode') == '0x%08x' % EXCEPTION_ACCESS_VIOLATION,
                '%s: minidump exception code' % description)
        self.ok(dmp.get('ThreadId') == app['tid'],
                '%s: minidump exception thread' % description)

        func = int(app['func'], 16)
        address = int(dmp.get('ExceptionAddress', '0'), 16)
        self.ok(func <= address < func + 0x100,
                '%s: minidump exception address inside FaultingFunction' % description)

        pc = int(dmp.get('ContextPC', '0'), 16)
        threadListPc = int(dmp.get('ThreadListPC', '0'), 16)
        self.ok(pc != 0 and pc == threadListPc,
                '%s: minidump exception context matches the thread list' % description)

        # A 64-bit debugger writes 64-bit minidumps even of 32-bit processes,
        # with their threads' native contexts, inside the WOW64 layer.
        dumpPtrSize = 4 if dmp.get('ProcessorArchitecture') == str(PROCESSOR_ARCHITECTURE_INTEL) else 8
        if dumpPtrSize == int(app.get('ptr_size', '0')):
            self.ok(pc == address,
                    '%s: minidump exception context matches exception address' % description)
        else:
            self.ok('.effmach x86' in dmp.get('Comment2', ''),
                    '%s: minidump comment explains how to debug WOW64' % description)

        self.ok(dmp.get('Comment') == 'Dump generated with DrMingw',
                '%s: minidump comment' % description)

    def testMinidump(self, cwd):
        description = 'catchsegv -z'
        result = self.catchsegv(['-z'], ['crash'], cwd)
        self.checkMinidump(result, cwd, cwd, description)

    def testMinidumpDir(self, cwd):
        description = 'catchsegv -Z'
        dumpDir = os.path.join(cwd, 'dumps')
        os.mkdir(dumpDir)
        # Use a relative path, as Wine doesn't understand Unix absolute paths
        result = self.catchsegv(['-Z', 'dumps'], ['crash'], cwd)
        self.checkMinidump(result, dumpDir, cwd, description)

    def testMinidumpDirMissing(self, cwd):
        description = 'catchsegv -Z with non-existent directory'
        result = self.catchsegv(['-Z', 'missing'], ['crash'], cwd)
        self.checkExitCode(result, EXCEPTION_ACCESS_VIOLATION, description)
        self.checkLine(result, r'^error: failed to create minidump file ', description)
        self.checkLine(result, r'!FaultingFunction\+0x', description)

    def checkChildExited(self, result, cwd, description):
        app = self.parseValues(result.stdout)
        if not self.ok('child_pid' in app, '%s: app printed child process ID' % description):
            return
        # Process IDs are only meaningful while the emulator's server (e.g.,
        # wineserver) is alive, which spawning another process ensures.
        check = self.run([self.app, 'check_pid', app['child_pid']], cwd)
        self.ok(check.stdout.strip() == 'exited',
                '%s: child process %s exited' % (description, app['child_pid']))

    def testTimeOutChild(self, cwd):
        # The debuggee and its child both run forever, so both must be
        # terminated on time out.
        description = 'catchsegv -t with child process'
        result = self.catchsegv(['-t', str(CATCHSEGV_TIME_OUT)], ['spawn_child', 'sleep'], cwd)
        self.checkExitCode(result, 3, description)
        self.checkLine(result, TIME_OUT_LINE, description)
        self.checkChildExited(result, cwd, description)

    def testTimeOutOrphan(self, cwd):
        # The debuggee exits, but its child runs forever, and is still being
        # debugged, so it must be terminated on time out.
        description = 'catchsegv -t with orphaned child process'
        result = self.catchsegv(['-t', str(CATCHSEGV_TIME_OUT)], ['spawn_child', 'exit'], cwd)
        self.checkExitCode(result, 0, description)
        self.checkLine(result, TIME_OUT_LINE, description)
        self.checkChildExited(result, cwd, description)

    def checkTree(self, result, cwd, depth, width, description):
        leafPids = re.findall(r'^leaf_pid=(\d+)$', result.stdout, re.MULTILINE)
        expected = width ** depth
        if not self.ok(len(leafPids) == expected,
                       '%s: %u leaf processes reported' % (description, expected)):
            self.diagnostic('%u leaf processes reported' % len(leafPids))
            return
        check = self.run([self.app, 'check_pid'] + leafPids, cwd)
        running = [pid for pid, state in zip(leafPids, check.stdout.split()) if state != 'exited']
        if not self.ok(len(check.stdout.split()) == expected and not running,
                       '%s: leaf processes exited' % description):
            self.diagnostic('leaf processes still running: %s' % ' '.join(running))

    def skipProcessTree(self, description):
        # Only run on Windows, as Wine doesn't exhibit the race these tests
        # stress, and they are slow there, plus each debuggee costs catchsegv
        # tens of MB of address space, so a 32-bit catchsegv runs out of it
        # with a few dozen.
        if self.wine:
            self.skip(description, 'only run on Windows')
            return True
        return False

    def testProcessTreeExit(self, cwd):
        # Every process but the leaves exits as soon as it spawned its
        # children, often before the debugger is told about them, so catchsegv
        # must keep waiting for them, and yet exit once they all exited.
        # Repeat, to stress the race between the processes exiting and their
        # children being reported.
        description = 'catchsegv with process tree exiting'
        if self.skipProcessTree(description):
            return
        depth, width = 3, 3
        for i in range(5):
            description = 'catchsegv with process tree exiting (round %u)' % (i + 1)
            result = self.catchsegv(['-t', str(CATCHSEGV_NO_TIME_OUT)],
                                    ['spawn_tree', str(depth), str(width), 'exit'], cwd)
            self.checkExitCode(result, 0, description)
            self.checkLine(result, r'^catchsegv: time out', description, present=False)
            self.checkTree(result, cwd, depth, width, description)

    def testProcessTreeTimeOut(self, cwd):
        # Likewise, but the leaves run forever, and are all orphans by then, so
        # they must all be terminated on time out.
        depth, width = 3, 2
        description = 'catchsegv -t with orphaned process tree'
        if self.skipProcessTree(description):
            return
        result = self.catchsegv(['-t', str(CATCHSEGV_TIME_OUT)],
                                ['spawn_tree', str(depth), str(width), 'sleep'], cwd)
        self.checkExitCode(result, 0, description)
        self.checkLine(result, TIME_OUT_LINE, description)
        self.checkTree(result, cwd, depth, width, description)

    def startWineDesktop(self, cwd):
        '''Start the emulator's desktop outside catchsegv.

        Wine starts its desktop process (explorer.exe) on demand, as a child
        of the first process to create a window.  Were that the debuggee,
        catchsegv would debug it too, and terminate it on time out, disrupting
        any other process using the desktop meanwhile (e.g., tests running in
        parallel.)

        So create a window from a process outside catchsegv, which the caller
        must kill once done.
        '''
        # Not needed natively.
        if not self.wine:
            return None
        cmd = self.emulator + [self.app, 'window']
        self.diagnostic(' '.join(cmd))
        p = subprocess.Popen(cmd, cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL)
        line = p.stdout.readline()
        self.ok(line.strip() == b'ready', 'Wine desktop started')
        return p

    def testModalDialogIgnore(self, cwd):
        desktop = self.startWineDesktop(cwd)
        try:
            description = 'catchsegv -m'
            result = self.catchsegv(['-m', '-t', str(CATCHSEGV_TIME_OUT)], ['message_box'], cwd)
            self.checkExitCode(result, 3, description)
            self.checkLine(result, TIME_OUT_LINE, description)
            self.checkLine(result, r'^message_box_shown$', description, stream='stdout')
            self.checkLine(result, r'message dialog detected', description, present=False)
        finally:
            if desktop is not None:
                desktop.kill()
                desktop.wait()

    @staticmethod
    def testNames():
        '''Return the names of all tests, as given on the command line.'''
        names = []
        for attr in dir(Tester):
            if attr.startswith('test') and attr != 'testNames':
                words = re.findall(r'[A-Z][a-z0-9]*', attr[len('test'):])
                names.append('_'.join(word.lower() for word in words))
        return names

    def runTest(self, name):
        method = 'test' + ''.join(word.capitalize() for word in name.split('_'))
        test = getattr(self, method)
        try:
            # Run each test in a fresh directory, where minidumps get written
            with tempfile.TemporaryDirectory(prefix='test_catchsegv_') as cwd:
                test(cwd)
        except Exception:
            self.ok(False, '%s: unexpected exception' % name)
            self.diagnostic(traceback.format_exc())

    def runTests(self, names):
        for name in names:
            self.runTest(name)
        sys.stdout.write('1..%u\n' % self.testNo)
        sys.stdout.flush()
        if self.failures:
            return 1
        if self.skips == self.testNo:
            return EXIT_SKIP
        return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--emulator', default='',
                        help='semicolon separated command to run Windows executables with')
    parser.add_argument('-v', '--verbose', action='store_true')
    parser.add_argument('catchsegv', help='path to catchsegv.exe')
    parser.add_argument('app', help='path to test_catchsegv_app.exe')
    parser.add_argument('dmp', help='path to test_catchsegv_dmp.exe')
    parser.add_argument('tests', nargs='*', metavar='test',
                        help='tests to run (default: all), out of: %s' %
                        ', '.join(Tester.testNames()))
    options = parser.parse_args()
    for name in options.tests:
        if name not in Tester.testNames():
            parser.error('unknown test %r' % name)

    if sys.platform == 'win32':
        import ctypes
        SEM_FAILCRITICALERRORS = 0x0001
        SEM_NOGPFAULTERRORBOX = 0x0002
        SEM_NOOPENFILEERRORBOX = 0x8000
        ctypes.windll.kernel32.SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                                            SEM_NOOPENFILEERRORBOX)

    tester = Tester(options)
    sys.exit(tester.runTests(options.tests or Tester.testNames()))


if __name__ == '__main__':
    main()
