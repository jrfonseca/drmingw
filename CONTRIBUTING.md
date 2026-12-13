# Contributing to Dr. Mingw

Thanks for helping. This file covers how to report a problem, how to propose a change, and what a change needs before it is sent.

## Reporting a bug

Use the **Bug report** issue form. It asks for what is needed to reproduce the problem:

- The Dr. Mingw version, from `drmingw -V`.
- The Windows version and architecture.
- The architecture of the crashing application (x86_64, i686 or aarch64).
- The compiler and toolchain that built the application, and whether it has DWARF or PDB debug info. Without debug info, the stack trace has no source lines.
- Steps to reproduce, ideally with a small program. The fewer moving parts, the faster it gets fixed.
- What you expected, and what you got. Attach the `.RPT` file or paste the trace text.

Please search the existing issues first.

## Proposing a feature

Use the **Feature request** form. For a large change, open the issue before writing code, so the design can be agreed first.

## Building and testing

- Build and test instructions: [BUILD.md](BUILD.md) for the build itself, and the **Testing** section of [AGENTS.md](AGENTS.md) for the test commands and the test apps.
- On Linux, `ci/build.sh` builds and runs the tests the way CI does. On Windows, `ci\build.ps1` does the same.
- Tests that open windows need `ci/headless.sh` on Linux. See [AGENTS.md](AGENTS.md).

## Before sending a pull request

- Build and run the tests on at least one platform. A green run of the **build** workflow on your branch is the bar.
- Optionally, run the checks in [.pre-commit-config.yaml](.pre-commit-config.yaml): `pipx run pre-commit run --all-files`. It fixes whitespace and spelling for you. CI only fails on errors in shell scripts and workflows.
- CI treats compiler warnings and clang-tidy findings as errors. `ci/build-clang.sh` runs the same clang-tidy, so you can reproduce them on Linux.
- Formatting isn't checked. If your editor uses `src/.clang-format`, or you run `git clang-format`, keep it to the lines you change: don't reformat whole files.
- Keep each commit to one concern, with a message in the project's style: `area: summary`, for example `tests: cover drmingw's command line` or `ci: publish releases on tag push`.
- Keep the constraints in [AGENTS.md](AGENTS.md) (no `libwinpthread`, no direct `dbghelp.dll` imports, static linking, no `-gdwarf-aranges`). Reviewers check them.

Contributions are under the license in [LICENSE.txt](LICENSE.txt).
