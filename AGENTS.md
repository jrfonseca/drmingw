# AGENTS.md

Guidance for coding agents working in this repository. `CLAUDE.md` imports this file.

## Project overview

Dr. Mingw is a just-in-time debugger and crash reporter for Windows applications built with MinGW/GCC or Clang. On an unhandled exception it attaches to the faulting process, resolves symbols from DWARF or PDB, and produces a readable stack trace. It builds Windows PE binaries (EXE/DLL), and is cross-compiled from Linux or built natively on Windows. Wine runs the Windows binaries during tests.

Supported build targets: `mingw64` (x86_64), `mingw32` (i686), and with Clang/llvm-mingw also `aarch64`.

## Layout

| Path | Contents |
|---|---|
| `src/common/` | Static library: logging, minidumps, symbol lookup wrappers |
| `src/debugger/` | Static library: debugger attach and event loop, used by `drmingw.exe` and `catchsegv.exe` |
| `src/mgwhelp/` | `mgwhelp.dll`: DbgHelp replacement that reads DWARF from MinGW PE binaries, and on x86 and x86_64 walks stacks with DWARF call frame information (`dwarf_unwind.cpp`), leaves to DbgHelp the frames it has unwind information for (a PDB it loaded, on x86 only where it has frame data, or x86_64 `.pdata`), and unwinds the others through the frame pointer or by scanning the stack (`scan_unwind.cpp`) |
| `src/exchndl/` | `exchndl.dll`: embeddable exception handler, writes `.RPT` reports |
| `src/drmingw/` | `drmingw.exe`: the JIT debugger; registers itself to attach on crashes |
| `src/addr2line/` | `addr2line.exe`: address-to-source-line |
| `src/catchsegv/` | `catchsegv.exe`: runs a child process and dumps stack traces; used by the tests |
| `thirdparty/` | libdwarf, zlib and zstd (submodules), and in-tree getoptW, libiberty (GCC's demangler; `thirdparty/libiberty/update.sh <gcc-version>` updates it) and llvm-demangle (LLVM's demangler, for the names libiberty rejects; `thirdparty/llvm-demangle/update.sh <llvm-version>` updates it) |
| `tests/` | Unit tests (`test_*.cpp`), driven by CTest |
| `tests/apps/` | Integration test apps: a separate CMake project, one fault per program |
| `ci/` | Build and test scripts, shared by GitHub Actions and local use |
| `ci/toolchain/` | CMake toolchain files: `{x86_64,i686}-w64-mingw32-gcc.cmake`, `{x86_64,i686,aarch64}-w64-mingw32-clang.cmake` |
| `cmake/` | `CheckDependencies.cmake`, `FindWinDbg.cmake`, `StaticCRT.cmake`, `TargetArch.cmake` |
| `ci/docker/` | Optional local Docker image (`winehq`), for `ci/build-docker.sh` |
| `tools/probe/` | `probe.py`: probes `addr2line.exe` with random addresses in other programs' binaries, against `llvm-symbolizer`; `walkprobe.cpp`: samples other programs' stacks, and compares mgwhelp's walks with `RtlVirtualUnwind`'s on x86_64, and its ways of unwinding with each other on i686; `walkdumps.py`: walks that probe's minidumps with lldb (see its `README.md`) |

## Building

Run the scripts from the repository root. Each one builds the debugger and runs its tests. Clone with submodules, or run `git submodule update --init --recursive` after cloning: the build needs them.

**Linux, GCC cross-compile** (`ci/build.sh`, needs `mingw-w64`, `ninja-build`, `cmake`, `wine`):

```sh
ci/build.sh                          # x86_64 debugger, tests against x86_64 and i686 apps
TARGETS="mingw64 mingw32" ci/build.sh  # also the i686 debugger
```

**Linux, Clang/llvm-mingw** (`ci/build-clang.sh`; downloads a pinned llvm-mingw, checked by SHA256):

```sh
ci/build-clang.sh                    # x86_64 debugger
TARGETS="x86_64-w64-mingw32-clang i686-w64-mingw32-clang aarch64-w64-mingw32-clang" ci/build-clang.sh
```

The aarch64 debugger is tested only natively on Windows on Arm (`ci\build.ps1`, below); `ci/build-clang.sh` builds it but doesn't run its tests. With `COVERAGE=1` there is no aarch64 target at all.

**Native Windows** (`ci\build.ps1`, needs PowerShell; downloads pinned, checksummed toolchains into `downloads\`):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ci\build.ps1 -target mingw64
```

`-target` is `mingw64` or `mingw32` (niXman's MinGW GCC; the apps are built with GCC and MSVC for x86 and x86_64), or, on Windows on Arm hosts, `aarch64-w64-mingw32-clang` (llvm-mingw, of the same release as `ci/build-clang.sh`; the apps are built with llvm-mingw and MSVC for ARM64, and there is no coverage). `-stage` is like `CI_STAGE` below.

**Manual CMake** (single architecture):

```sh
cmake -S . -B build/mingw64 -G Ninja \
    --toolchain ci/toolchain/x86_64-w64-mingw32-gcc.cmake \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CROSSCOMPILING_EMULATOR=$(which wine)
cmake --build build/mingw64
```

`-DUSE_SYSTEM_ZLIB=ON` links the toolchain's static zlib (`libz.a`, found by CMake's `FindZLIB`; e.g. Debian's `libz-mingw-w64-dev` for the GCC toolchains) instead of building `thirdparty/zlib`. CI doesn't use it.

**Docker (optional, local):** `ci/build-docker.sh` builds the `winehq` image and runs `ci/build.sh` in it. Set `build_script=ci/build-clang.sh` to run the Clang build instead. It needs `docker buildx`.

### Environment variables for `ci/*.sh`

| Variable | Effect |
|---|---|
| `CI_STAGE` | `apps` (build test apps only), `main` (build and test the debugger against existing app builds), `all` (default) |
| `TARGETS` | Targets to build and test (see above) |
| `COVERAGE=1` | Enable gcov coverage and write `coverage.html` into the build directory (not for Release builds) |
| `PACKAGE=true` | Build the `package` target (a `.7z`). Defaults to `$CI`. Only `ci/build-clang.sh` and `ci/build.ps1` package; `ci/build.sh` never does. |
| `WINE_NATIVE_DBGHELP=1` | Under Wine, test with Microsoft's DbgHelp throughout, not only the test apps with PDBs (see Test apps) |
| `CLANG_TIDY=false` | Skip clang-tidy in `ci/build-clang.sh`, which otherwise runs it on each build |
| `BUILD_DIR` | Defaults to `$PWD/build` |
| `WINE` | Defaults to `which wine` |
| `CMAKE_BUILD_TYPE` | Defaults to `Debug`. `Release` for a tag push in GitHub Actions. |
| `CTEST_PARALLEL_LEVEL` | Defaults to the number of CPUs |

## Testing

### Running the tests

The build scripts run the tests. To run them again, first source `ci/setenv.sh` in your shell, which sets the environment the scripts use (`BUILD_DIR`, Wine's `WINEPREFIX` and others, and llvm-mingw in `PATH`):

```sh
. ci/setenv.sh
ci/headless.sh cmake --build build/mingw64 --target check     # unit tests, preferred
ci/headless.sh ctest --test-dir build/mingw64 --output-on-failure
ci/headless.sh ctest --test-dir build/mingw64 -L apps -R stack_overflow --output-on-failure   # integration tests, filtered
```

- Run tests that create windows or message boxes under `ci/headless.sh`. It starts an Xwayland/Weston display (needs `xwayland-run`) for the command, so each invocation gets its own display.
- `ci/setenv.sh` creates a Wine prefix at `$BUILD_DIR/wine` (runs `wineboot --init` on first use, and sets `ShowCrashDialog=0`). Use that prefix; don't use `~/.wine`, which is what Wine falls back to without it. It can be sourced from any directory, more than once, and returns rather than exits on errors. `ci/common.sh` (sourced by the build scripts, from the repository root) sources it.
- The Clang toolchain files refer to `downloads/llvm-mingw`'s tools by absolute path, so Clang build trees don't need it in `PATH`. Build trees configured before that change do: delete them, or reconfigure with `cmake --fresh`.
- `tests/test_catchsegv.py` runs natively and runs Windows executables through `CMAKE_CROSSCOMPILING_EMULATOR` itself.
- On Windows, CTest's `apps` label runs through `ci\spawndesk.py`, which launches on a hidden desktop.

### AddressSanitizer (manual runs)

`-DENABLE_ASAN=ON` builds `src/` with ASan (Clang only; tried on x86_64), and copies the ASan runtime DLLs from llvm-mingw into `bin/`. The tests and `thirdparty/` aren't instrumented. CI doesn't run it.

```sh
. ci/setenv.sh
cmake -S . -B build/asan-x86_64 -G Ninja --toolchain ci/toolchain/x86_64-w64-mingw32-clang.cmake \
    -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CROSSCOMPILING_EMULATOR=$WINE -DENABLE_ASAN=ON "-DTEST_APPS=..."
cmake --build build/asan-x86_64
export ASAN_OPTIONS=handle_segv=0 WINEDEBUG=-all CTEST_PARALLEL_LEVEL=1
systemd-run --user --scope -p MemoryMax=20G -p MemorySwapMax=0 --setenv=ASAN_OPTIONS --setenv=WINEDEBUG \
    --setenv=WINEPREFIX --setenv=CTEST_PARALLEL_LEVEL ci/headless.sh ctest --test-dir build/asan-x86_64 -j1
```

- **Memory:** each ASan process takes about 4.2 GB under Wine, and the JIT tests run two or three at once, so run one test at a time, inside a memory cap so that an overshoot kills only the tests. On 2026-12-13, `-j8` used up the machine's 31 GB, and the out-of-memory killer brought down the desktop session; `-j3` went past 20 GB.
- **`handle_segv=0`:** otherwise ASan, rather than exchndl or the debugger, handles the test helpers' deliberate crashes. ASan still reports memory errors.
- **`WINEDEBUG=-all`:** with `ci/setenv.sh`'s default `+debugstr`, ASan binaries overflow the stack at startup.
- **Linked with ASan:** test programs that link an instrumented static library (`test_debugger`), or that `LoadLibrary` an instrumented DLL (`test_exchndl_dynamic_*`). Loading the ASan runtime after startup drops the unhandled exception filter the program set before.

### Test apps (integration tests)

The apps in `tests/apps/` are built separately and tested by the main build:

1. Build them into `build/apps/<name>`. The `ci/*.sh` scripts use `gcc-<major>-<arch>-linux` (GCC) and `clang-<major>-<arch>-linux` (Clang; also `clang-pdb-<major>-<arch>-linux`, see below), and each build writes an `apps.json` manifest.
2. The main build takes them through `TEST_APPS` (a CMake list). The scripts collect every directory that has an `apps.json`.
3. Each app runs through catchsegv as a test named `apps/<build>/<app>`, labelled `apps`. Builds the debugger can't handle (e.g., x86_64 apps for a 32-bit catchsegv) are skipped, so it's safe to pass all of them.
4. Tests that look inside the debuggee (minidumps, modal dialogs, child processes, JIT attachment) run against each app build's helpers, as `apps/<build>/test_catchsegv_<name>` and `apps/<build>/test_drmingw`. So does `apps/<build>/test_addr2line`, which looks up an address in `test_addr2line_app`, with its DWARF or PDB. Debugger-only and UI tests use the main project's own helpers.

Manual form:

```sh
cmake -S tests/apps -B build/apps/gcc-13-x86_64-linux -G Ninja \
    --toolchain $PWD/ci/toolchain/x86_64-w64-mingw32-gcc.cmake -DCMAKE_BUILD_TYPE=Debug
cmake --build build/apps/gcc-13-x86_64-linux
cmake build/mingw64 "-DTEST_APPS=$PWD/build/apps/gcc-13-x86_64-linux;$PWD/build/apps/gcc-13-i686-linux"
```

`tests/apps/test.py catchsegv.exe app.exe app.c` runs one app and checks it against its source's annotations. It exits with 125 when the app skips itself. Annotations:

- `// CHECK_EXIT_CODE:`, `// CHECK_STDOUT:`, `// CHECK_STDERR:`, and `// CATCHSEGV_OPTIONS: <options>`.
- `// CHECK_FRAME: [<module>!]<function> [<file>@<marker>]`: the first stack dump's frames, in order from the top, must have that function, at the line of `<file>` (relative to the source) that has a `// @<marker>` comment, or anywhere without one (for code without line information). `// CHECK_FRAME: ...` skips any frames, up to the first that matches the next `CHECK_FRAME`. Prefer it to `CHECK_STDERR` regexes for frames.
- `// RUN_WITH: exchndl`: run the app without catchsegv, passing it the path of `exchndl.dll` (`test.py --exchndl`), which it loads and has report to stderr. The main build passes it only for apps of its own architecture; the others skip.
- `// CASE: <name>`: the annotations after it, up to the next `CASE`, apply only to that case; those before the first apply to every case. Each case is a test of its own, `apps/<build>/<app>/<case>`, which runs the app with the case name as its argument (`test.py --case=<name>`).

Known failures are marked `WILL_FAIL` in `tests/apps.cmake`, by app or by `<app>/<case>`: with GCC (`TEST_APPS_GCC_XFAIL`), and with GCC for i686 with Microsoft's DbgHelp, on Windows or under Wine with `WINE_NATIVE_DBGHELP` (`TEST_APPS_GCC_X86_DBGHELP_XFAIL`). Each test has a 300 s timeout.

The `dwarf*` apps build the same sources (`tests/apps/dwarf*.{c,cpp,h}`) with different DWARF: versions 3 to 5, `-O2`, line tables only, LTO, `--gc-sections`, and with GCC also `-g3` and `-gdwarf64`. Two more are built for where they load: `dwarf_relocated`, which the loader must relocate even under Wine, and `dwarf_fixed`, built without ASLR, which loads at its preferred base even on Windows (neither is built for aarch64). Each case crashes in one kind of code (other compilation units, inline functions, cold paths, clones, macros, C++ names) and checks the frames. To cover another kind of code, add a case; to cover another kind of DWARF, add an `add_dwarf_app` in `tests/apps/CMakeLists.txt`. mgwhelp doesn't fall back to DbgHelp for modules with DWARF debug information, unless they have a PDB too, so Wine's DbgHelp, which reads DWARF too, can't hide its failures.

Stack walks without frame pointers: `unwind_nofp` (no debug information, so `CHECK_FRAME` without locations); `unwind_noinfo`, its code without unwind information either, so that walks scan the stack (tested on x86 only: on x86_64, code without `.pdata` can't dispatch its own exception); in the PDB builds only, `unwind_pdb_noinfo`, the same with a PDB, which has no frame data for that code, so that walks scan there too, rather than let DbgHelp guess; and, also in the PDB builds only, `unwind_mixed`, whose DLLs with DWARF, with PDBs, and with a PDB that's missing call each other in the order each case's name gives, so that walks switch between mgwhelp's call frame information, DbgHelp and mgwhelp's scan. `tests/test_mgwhelp_unwind.cpp` walks its own stack through `tests/test_mgwhelp_unwind_asm.S`, with a function per kind of call frame information rule, built for `.eh_frame` and, through `test_mgwhelp_unwind_df.S`, for `.debug_frame`, and through `tests/test_mgwhelp_unwind_scan.S`, functions without unwind information, each built so that only the step meant for it gets its caller right (a scan past return addresses that earlier calls left, a frame pointer chain that skips a frame, and on x86_64 a function that only `.pdata` unwinds). `tests/check_pdata.py` (`test_pdata`, and `apps/<build>/check_pdata` for the x86_64 app builds) checks that each x86_64 function that calls has `.pdata`, which mgwhelp relies on to leave frames to DbgHelp: GCC, Clang and MSVC give them one, except with `-fno-asynchronous-unwind-tables -fno-unwind-tables` (`unwind_noinfo`, which `check_pdata_noinfo` expects without), and runtime assembly such as `___chkstk_ms` has none but calls nothing. Wine's DbgHelp reads call frame information too, so where mgwhelp leaves a frame to it after failing, it fails too: test with Microsoft's DbgHelp as well (`WINE_NATIVE_DBGHELP`). To tell whether a failing walk is mgwhelp's, run it again with `MGWHELP_UNWIND=false`, which leaves the whole walk to DbgHelp. `MGWHELP_UNWIND=debug` logs each step through `OutputDebugString` (`WINEDEBUG=+debugstr` under Wine, as `ci/setenv.sh` sets): the registers, the module, whether it has a PDB, the FDE, the rules and their values, each memory read, what DbgHelp returned, and each word a scan considered and why it took it or not, enough to replay a step.

**Apps with PDBs.** `ci/build-clang.sh` also builds the x86_64 and i686 apps with `-DAPPS_PDB=ON` (Clang only), into `clang-pdb-<major>-<arch>-linux`: CodeView in a `.pdb` next to each binary, which embeds only the PDB's name, and no DWARF (`-Wl,-S`), so symbols come only from the PDB, through DbgHelp. Of the `dwarf*` apps, only the plain `dwarf` is built, and `dwarf_pdb`, which has DWARF for one source, and for llvm-mingw's CRT, and a PDB for the others. `apps.json` records `"debug_info": "pdb"` (or `"dwarf"`; MSVC builds are `pdb`). Wine's DbgHelp can't read PDBs, so under Wine `tests/apps.cmake` runs these builds only when `WINDBG_DIR` is set (Microsoft's dbghelp.dll, which `ci/build-clang.sh` downloads into `downloads/dbghelp/{win64,win32}` and the build copies next to catchsegv, without symsrv.dll, so that tests don't query Microsoft's symbol server), with `WINEDLLOVERRIDES=dbghelp,dbgcore=n`. MSVC app builds are still not tested under Wine.

**Microsoft's DbgHelp throughout, under Wine.** To look into bugs specific to Microsoft's DbgHelp without Windows, configure with `-DWINE_NATIVE_DBGHELP=ON` and `WINDBG_DIR` (or run `WINE_NATIVE_DBGHELP=1 ci/build.sh` or `ci/build-clang.sh`, which download it). Then all tests under Wine use it, and `TEST_APPS_GCC_X86_DBGHELP_XFAIL` applies, as on Windows. The exception is the `rundll32.exe` helper from which exchndl writes minidumps, which uses Wine's, as it uses the system's on Windows. CI doesn't use it.

### Checks that don't run tests

```sh
python3 tests/check_dynamic_linkage.py --objdump=x86_64-w64-mingw32-objdump --validate build/mingw64/bin/*.dll build/mingw64/bin/*.exe
```

## CI (GitHub Actions)

Workflows:

- `build.yml`: lint, build and test, release. Described below.
- `codeql.yml`: CodeQL on the same pushes and pull requests as `build.yml`, and weekly. C/C++ is analyzed from a traced x86_64 MinGW GCC build, with `thirdparty/` built before tracing starts so that only our code is analyzed; Python and Actions need no build. It replaces the repository's default setup, which must stay off.
- `renovate.yml`: monthly, opens PRs for new release tags of zlib, libdwarf and zstd (`renovate.json`). It also updates the niXman MinGW, llvm-mingw and Ninja releases that `ci/dependencies.ps1` and `ci/dependencies-clang.sh` pin, with their checksums, by regular expressions that match those files' lines: change both together. NSIS and DbgHelp are updated by hand. Its submodule updater needs every submodule to stay `shallow = true` in `.gitmodules`.
  - `RENOVATE_TOKEN` is a fine-grained token for this repository only, with Contents, Issues, Pull requests and Commit statuses read and write, and Dependabot alerts read-only. Not `GITHUB_TOKEN`, as the PRs it opens don't start CI. It doesn't need Workflows, as Dependabot updates the actions. Edit the token to change its permissions, which keeps its value; regenerating it, e.g., when it expires, needs the secret updated too.
  - To try changes to `renovate.json`, push a branch with something pinned to an older version, where `renovate.yml` also runs on pushes to that branch, and sets `RENOVATE_BASE_BRANCH_PATTERNS` to `["<branch>"]` and `RENOVATE_USE_BASE_BRANCH_CONFIG` to `merge`. Otherwise Renovate reads the configuration from `main`, and opens the PRs against it. With `RENOVATE_DRY_RUN=full` it only logs what it would do, including the submodule updates.
- Dependabot (`.github/dependabot.yml`) bumps GitHub Actions and pre-commit hooks monthly. `dependabot-auto-merge.yml` auto-merges its PRs (squash) once the checks required by the `main` ruleset pass, unless one includes a major version update. Repository admins bypass that ruleset, so pushing straight to `main` still works.

`build.yml`:

- **Triggers:** every push (any branch but Dependabot's and Renovate's, whose pull requests already run it), every pull request, and a monthly schedule.
- **Concurrency:** grouped by workflow and ref, with `cancel-in-progress: true`. Tags each get their own group, so a later push can't cancel a release.
- **Jobs:** `checks` runs `pre-commit run --all-files` without the style hooks (see Code style). `apps-native` (Windows x64 and Windows 11 Arm) and `apps-cross-gcc` / `apps-cross-clang` (Ubuntu) build the test apps and upload them. `build-native` (Windows), `build-native-arm64` (Windows 11 Arm, llvm-mingw), `build-cross-gcc` and `build-cross-clang` download every app build and test the debugger against all of them.
- **Coverage:** only `build-native (mingw64)` uploads to Codecov (`codecov.yml`, status checks informational only). gcovr's shared options (branch exclusions, `downloads/`) are in `gcovr.cfg`, which gcovr reads when run from the repository root, as `ci/common.sh` and `ci/build.ps1` do.
- **Release:** a tag push (`refs/tags/*`) makes a Release build, waits for `checks` and every build job, then runs the release job. The builds take their version from the tag (`PACKAGE_VERSION`, which the `ci/` scripts pass to CMake; `latest` without a tag), and that job publishes the GitHub release. Its notes are the commits since the previous tag (`ci/release-notes.sh`), followed by GitHub's list of merged pull requests. Nothing else is needed.

To cut a release, tag the commit with the version, as `X.Y.Z` with no `v` prefix, and push the tag (e.g., `git tag 0.9.14 && git push origin 0.9.14`). CMake fails on a tag of any other form.

## Critical constraints

1. **No `libwinpthread-1.dll`.** Use Win32 threads only. `cmake/CheckDependencies.cmake` fails the build if any binary imports `libwinpthread`, `libgcc`, `libstdc++`, or `libssp`.
2. **No direct `dbghelp.dll` imports.** Code links `mgwhelp_implib` (the `mgwhelp.dll` import library) and includes `<dbghelp.h>` only for declarations. Only `src/mgwhelp` itself links `dbghelp.dll`, from `WINDBG_DIR`.
3. **Static linking.** Binaries use `-static`, plus `-static-libgcc` and `-static-libstdc++` for GCC. No MinGW runtime DLLs in the dependency tree.
4. **`-fno-omit-frame-pointer`** on the test apps' Debug and RelWithDebInfo builds (set in `tests/apps/CMakeLists.txt`), so stack unwinding works in the tests.
5. **32-bit import libraries.** On i686, `src/mgwhelp` (all compilers) and `src/exchndl` (GCC only) generate their import libraries with `dlltool --kill-at`.
6. **No `-gdwarf-aranges`.** mgwhelp finds symbols and lines without `.debug_aranges`, and Clang emits none by default. `test_mgwhelp_noaranges` and the Clang test apps cover this path, so don't add the flag.

## Code style

- **Formatting is not enforced.** `src/.clang-format` (LLVM-based, 100 columns, braces on their own line only after function definitions, `SortIncludes: false`, right-aligned pointers) is there for editors. Format only the lines you change (`git clang-format`), and never reformat whole files or `src/`: much of it doesn't match the config.
- **pre-commit:** `.pre-commit-config.yaml` has style hooks (whitespace/EOF fixers, codespell with exceptions in `.codespell-ignore.txt`) and code hooks (`check-yaml`, `check-merge-conflict`, shellcheck at warning level, actionlint with `.github/actionlint.yaml`). Run `pipx run pre-commit run --all-files` locally, which fixes the style ones. CI's `checks` job skips the style hooks (`SKIP` in `build.yml`), so it only fails on code errors. `thirdparty/` is excluded.
- **Warnings:** `-Wall -Wextra`, minus `unused-parameter`, `missing-field-initializers` and `cast-function-type` (top-level `CMakeLists.txt`; not applied to `thirdparty/`). `ENABLE_WERROR` makes them errors; it defaults to on when `CI` is set, except for Release builds. Fix new warnings rather than silencing them.
- **Static analysis:** clang-tidy, from the pinned llvm-mingw, with the bug-finding checks in `.clang-tidy` (the Clang Static Analyzer and most of `bugprone-*`; findings are errors). `ci/build-clang.sh` runs `ci/run-clang-tidy.sh` on every build, so the `build-cross-clang` job checks x86_64, i686 and aarch64. It takes seconds. Fix real findings. For a false positive, drop the check from `.clang-tidy` if it mostly flags style or Win32 idioms, or else add a `NOLINT(<check>)` on that line.
- **Design comes before linters.** Choose code structure on its own merits, i.e. whichever is cleanest, and don't restructure code to satisfy clang-tidy, shellcheck or any other tool. Then work back from that design, silencing the tool where it disagrees.
- **Indentation:** 4 spaces for C, C++, Python and CMake; tabs in `.def` files. `.editorconfig` is the source of truth.

## Working in this repo

- Keep commits small, one concern each. No mass reformatting.
- Don't commit build output (`build/`, `downloads/`, `*.dll`, `*.exe`, `*.dmp` and `*.RPT` are git-ignored).
- Tests that depend on the desktop, windows, or Wine timing are the flaky ones. The Save As UI checks in `tests/test_drmingw.cpp` (`TEST_SAVE_AS`: Save Log As, and Save Minidump As, which runs with every child) were flaky on native Windows, and were re-enabled in `d6a52e1`, with retries and a 5-second timeout per attempt.
- The `ci/` scripts are the source of truth for how CI builds. If CI and these notes disagree, trust the scripts and fix this file.
