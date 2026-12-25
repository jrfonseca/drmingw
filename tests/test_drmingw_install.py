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


'''Test installing and uninstalling drmingw.exe as the JIT debugger.

Once installed, it also has each child crash, and checks, through
test_drmingw.exe --aedebug, that the system launches drmingw for it.  A 64-bit
drmingw also registers itself for the 32-bit registry view, so the children
can be 32-bit ones too.

As this changes the machine-wide AeDebug registry key, it only runs under Wine
(which is assumed to use a dedicated prefix) or in CI (where the machine is
thrown away), and is skipped otherwise.  The original AeDebug values are
restored afterwards regardless, within --timeout, after which CTest kills the
test.  If drmingw is already the debugger, as a run killed earlier leaves it,
Wine's default is restored instead.

This script runs natively, while the Windows executables it spawns
(drmingw.exe, reg.exe and test_drmingw.exe) are run through the given emulator (e.g., Wine) when
cross-compiling.
'''


import argparse
import ntpath
import os
import re
import subprocess
import sys
import time


# How long to wait for any command to finish, in case a message box shows up.
TIMEOUT = 60

# How long to wait for test_drmingw.exe, which waits up to TIMEOUT for each step.
JIT_TIMEOUT = 5 * TIMEOUT

# How long to leave, of --timeout, for restoring the AeDebug values
RESTORE_TIME = 30

# Exit code telling CTest the test was skipped (see SKIP_RETURN_CODE)
EXIT_SKIP = 77

AEDEBUG_KEY = r'HKLM\Software\Microsoft\Windows NT\CurrentVersion\AeDebug'

VALUE_NAMES = ('Debugger', 'Auto')

WINE_DEBUGGER = 'winedbg --auto %ld %ld'

# The JIT_DEBUG_INFO argument is left out under Wine, which doesn't pass it.
DEBUGGER_RE = re.compile(r'^"(?P<path>[^"]+)" -p %ld -e %ld(?P<jdinfo> -j %p)?(?P<options>.*)$')


class Result:

    def __init__(self, exitCode, stdout, stderr):
        self.exitCode = exitCode
        self.stdout = stdout
        self.stderr = stderr


class Tester:

    def __init__(self, options):
        self.emulator = [arg for arg in options.emulator.split(';') if arg]
        self.drmingw = os.path.abspath(options.drmingw)
        self.testDrMingw = options.test_drmingw
        self.children = options.child or []
        self.wine = bool(self.emulator)
        # The registry views drmingw writes to: a 32-bit drmingw writes only
        # to the 32-bit view, while a 64-bit one writes to both.
        self.views = ['/reg:32'] if options.bits == 32 else ['/reg:64', '/reg:32']
        self.timeout = options.timeout
        self.deadline = None
        self.testNo = 0
        self.failures = 0

    def ok(self, condition, description):
        self.testNo += 1
        if not condition:
            self.failures += 1
        sys.stdout.write('%s %u - %s\n' % ('ok' if condition else 'not ok', self.testNo,
                                            description))
        sys.stdout.flush()
        return condition

    def diagnostic(self, text):
        for line in text.splitlines():
            sys.stdout.write('# %s\n' % line)
        sys.stdout.flush()

    def run(self, args, quiet=False, timeout=TIMEOUT):
        cmd = self.emulator + args
        if not quiet:
            self.diagnostic(' '.join(cmd))
        if self.deadline is not None:
            remaining = self.deadline - time.monotonic()
            if remaining <= 0:
                self.diagnostic('skipped, as there is no time left before restoring')
                return Result(None, '', '')
            timeout = min(timeout, remaining)
        try:
            p = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True,
                               timeout=timeout)
        except subprocess.TimeoutExpired:
            self.diagnostic('time out (%g sec) exceeded' % timeout)
            return Result(None, '', '')
        stdout = p.stdout.decode('utf-8', 'replace')
        stderr = p.stderr.decode('utf-8', 'replace')
        if not quiet:
            self.diagnostic(stdout)
            self.diagnostic(stderr)
        return Result(p.returncode, stdout, stderr)

    def runDrMingw(self, args):
        return self.run([self.drmingw, '--unattended'] + args)

    def regQuery(self, name, view):
        '''Return the value's data, or None if it doesn't exist.'''
        result = self.run(['reg.exe', 'query', AEDEBUG_KEY, '/v', name, view], quiet=True)
        if result.exitCode != 0:
            return None
        for line in result.stdout.splitlines():
            fields = line.split(None, 2)
            if len(fields) >= 2 and fields[0] == name and fields[1].startswith('REG_'):
                return fields[2] if len(fields) > 2 else ''
        raise Exception('failed to parse reg.exe output:\n' + result.stdout)

    def regRestore(self, name, view, data):
        if data is None:
            args = ['delete', AEDEBUG_KEY, '/v', name, '/f', view]
        else:
            args = ['add', AEDEBUG_KEY, '/v', name, '/t', 'REG_SZ', '/d', data, '/f', view]
        result = self.run(['reg.exe'] + args, quiet=True)
        self.ok(result.exitCode == 0, 'restore %s %s' % (name, view))

    def save(self):
        return {(name, view): self.regQuery(name, view)
                for view in self.views for name in VALUE_NAMES}

    def restore(self, saved):
        for (name, view), data in saved.items():
            if self.regQuery(name, view) != data:
                self.regRestore(name, view, data)

    def checkSuccess(self, result, description):
        self.ok(result.exitCode == 0, '%s exit code is 0 (got %r)' % (description,
                                                                     result.exitCode))
        # Wine may write diagnostics of its own (e.g. Fontconfig errors), so
        # only look for drmingw's.
        errors = [line for line in result.stderr.splitlines() if line.startswith('drmingw:')]
        self.ok(not errors, '%s reports no errors (got %r)' % (description, errors))

    @staticmethod
    def matchDrMingw(debugger):
        mo = DEBUGGER_RE.match(debugger or '')
        if mo is None or ntpath.basename(mo.group('path')).lower() != 'drmingw.exe':
            return None
        return mo

    def checkInstalled(self, options, description):
        for view in self.views:
            debugger = self.regQuery('Debugger', view)
            mo = self.matchDrMingw(debugger)
            self.ok(mo is not None
                    and bool(mo.group('jdinfo')) == (not self.wine)
                    and mo.group('options') == options,
                    '%s sets Debugger %s (got %r)' % (description, view, debugger))
            auto = self.regQuery('Auto', view)
            self.ok(auto == '1', '%s sets Auto %s (got %r)' % (description, view, auto))

    def checkUninstalled(self, description):
        for view in self.views:
            debugger = self.regQuery('Debugger', view)
            self.ok(debugger == '', '%s clears Debugger %s (got %r)' % (description, view,
                                                                        debugger))
            # Auto is left as 1, its default (see uninstall() in main.cpp.)
            auto = self.regQuery('Auto', view)
            self.ok(auto == '1', '%s leaves Auto %s (got %r)' % (description, view, auto))

    def testInstall(self):
        self.checkSuccess(self.runDrMingw(['-i']), 'install')
        self.checkInstalled('', 'install')

    def testInstallOptions(self):
        self.checkSuccess(self.runDrMingw(['-i', '-v', '-b', '-d']), 'install with options')
        self.checkInstalled(' -v -b -d', 'install with options')

    def testInstallVerbose(self):
        # Verbose, for drmingw to log the JIT_DEBUG_INFO testJit looks for
        self.checkSuccess(self.runDrMingw(['-i', '-v']), 'install verbose')
        self.checkInstalled(' -v', 'install verbose')

    def testInstallVerbosity(self):
        self.checkSuccess(self.runDrMingw(['-i', '-v', '-v']), 'install extra verbose')
        self.checkInstalled(' -v -v', 'install extra verbose')

    def testJit(self):
        '''Have each child crash, for the system to launch the installed drmingw.'''
        if not self.testDrMingw:
            return
        args = [self.testDrMingw, '--aedebug']
        if not self.wine:
            args.append('--expect-jdinfo')
        for child in self.children:
            result = self.run(args + [child], timeout=JIT_TIMEOUT)
            self.ok(result.exitCode == 0, 'JIT debugging %s exit code is 0 (got %r)' %
                    (child, result.exitCode))

    def testUninstall(self):
        self.checkSuccess(self.runDrMingw(['-u']), 'uninstall')
        self.checkUninstalled('uninstall')

    def testUninstallAgain(self):
        self.checkSuccess(self.runDrMingw(['-u']), 'uninstall again')
        self.checkUninstalled('uninstall again')

    def testConflict(self):
        result = self.runDrMingw(['-i', '-u'])
        self.ok(result.exitCode == 1, 'install and uninstall exit code is 1 (got %r)' %
                result.exitCode)
        self.ok('conflicting options' in result.stderr,
                'install and uninstall reports the conflict on stderr')

    def runTests(self):
        saved = self.save()
        self.diagnostic('saved %r' % saved)
        for view in self.views:
            if self.matchDrMingw(saved[('Debugger', view)]):
                self.diagnostic('drmingw is already the debugger %s, left by an earlier run' % view)
                if self.wine:
                    saved[('Debugger', view)] = WINE_DEBUGGER
        if self.timeout:
            self.deadline = time.monotonic() + self.timeout - RESTORE_TIME
        try:
            self.testInstall()
            self.testInstallVerbose()
            self.testJit()
            self.testInstallOptions()
            self.testUninstall()
            self.testUninstallAgain()
            self.testInstall()
            self.testConflict()
        finally:
            self.deadline = None
            self.restore(saved)
            restored = self.save()
            self.ok(restored == saved, 'original AeDebug values restored (got %r)' % restored)
        sys.stdout.write('1..%u\n' % self.testNo)
        return 1 if self.failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--emulator', default='',
                        help='semicolon separated command to run Windows executables with')
    parser.add_argument('--bits', type=int, choices=(32, 64), default=64,
                        help='whether drmingw.exe is a 32 or 64 bits executable')
    parser.add_argument('--test-drmingw',
                        help='path to test_drmingw.exe, to test JIT debugging once installed')
    parser.add_argument('--timeout', type=int,
                        help='seconds after which the test is killed (CTest\'s TIMEOUT)')
    parser.add_argument('--child', action='append',
                        help='path to test_drmingw_child.exe, for --test-drmingw (repeatable)')
    parser.add_argument('drmingw', help='path to drmingw.exe')
    options = parser.parse_args()
    if options.test_drmingw and not options.child:
        parser.error('--test-drmingw requires --child')

    tester = Tester(options)
    if not tester.wine and not os.environ.get('CI'):
        sys.stdout.write('1..0 # SKIP changes the JIT debugger, so only runs under Wine or CI\n')
        return EXIT_SKIP

    return tester.runTests()


if __name__ == '__main__':
    sys.exit(main())
