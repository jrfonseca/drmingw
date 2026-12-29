# addr2line probe

`probe.py` looks up random addresses in real binaries with our `addr2line.exe`, under Wine, and with llvm-mingw's `llvm-symbolizer` as the reference, then classifies how the answers differ. It finds what tests built from our own sources don't: debug info from other compilers and versions, big compilation units, PDBs, long or unusual names, and slow lookups. It found the issues fixed in December 2026 by probing GIMP and Krita, and can probe any folder of x86_64 or i686 PE binaries.

## Setup

- **addr2line:** the Clang builds, `build/x86_64-w64-mingw32-clang` and `build/i686-w64-mingw32-clang`, as `ci/build-clang.sh` makes them (`TARGETS="x86_64-w64-mingw32-clang i686-w64-mingw32-clang"`). It also copies Microsoft's `dbghelp.dll` next to `addr2line.exe`, which the probe uses (`WINEDLLOVERRIDES=dbghelp,dbgcore=n`), as Wine's can't read PDBs. Other builds: `--addr2line-x86_64` and `--addr2line-i686`. aarch64 binaries are skipped, as Wine can't run our aarch64 build.
- **Reference:** `downloads/llvm-mingw/bin/llvm-symbolizer`, which `ci/build-clang.sh` downloads. It reads DWARF, follows `.gnu_debuglink` to separate debug files, and reads PDBs. Another: `--symbolizer`.
- **Wine prefix:** `$WINEPREFIX`, or `--wineprefix`. `. ci/setenv.sh` sets up `build/wine`. A separate prefix keeps installed programs out of the tests' prefix:

  ```sh
  export WINEPREFIX=$PWD/build/probe/wine
  wineboot --init
  ```

- **Binaries:** any folder, inside the prefix's `drive_c` or anywhere else (Wine sees the latter through `Z:`). Install Windows programs into the prefix, with their debug info:

  ```sh
  wine gimp-3.2.8-setup.exe /VERYSILENT /TYPE=full /DIR='C:\gimp-3.2.8'   # Inno Setup
  wine krita-x86-4.4.3-setup.exe /S /D=C:\\krita-4.4.3                     # NSIS: /D= last, unquoted
  unzip -q program.zip -d $WINEPREFIX/drive_c/                            # zips
  unzip -qo program-dbg.zip -d $WINEPREFIX/drive_c/                        # separate debug files, over the install
  ```

  Check that each program's debug info is where it expects it, such as `.debug/*.debug` files next to the binaries, or `.pdb` files next to them.

## Running

```sh
tools/probe/probe.py run $WINEPREFIX/drive_c/krita-4.4.3 build/probe/krita-4.4.3
tools/probe/probe.py summary build/probe/krita-4.4.3 > build/probe/krita-4.4.3/summary.txt
tools/probe/probe.py recheck build/probe/krita-4.4.3 > build/probe/krita-4.4.3/recheck.txt
```

- **`run`** searches the folder for `.exe`, `.dll` and `.pyd` files (skipping `.debug` folders), and gives each a share of `--avg` addresses (512 by default) in proportion to its file size, at random within its executable sections, with a fixed `--seed`. Our side runs `addr2line.exe -f -C` in chunks of 1,000 addresses, with a 300 s timeout each, `--jobs` binaries at a time (8). `_NT_SYMBOL_PATH` is empty, unless `--sympath` sets it to each binary's folder. The reference gets image base + address, with `--no-inlines`. Krita 4.4.3 (346 binaries, 177,153 addresses) takes about 2 minutes. Use `--limit` for a quick first look.
- **`summary`** counts the classes below, and lists failed runs, slow runs, the worst files, and examples of each class, each with a command to reproduce it.
- **`recheck`** asks the reference again for each answer that differs, with its inline frames, and says how the difference is explained (below). It writes `recheck.jsonl`.
- **`compare old new`** compares two runs over the same addresses, such as before and after a fix: how many answers changed, between which classes, with examples. Both runs need the same binaries, `--avg` and `--seed`. It exits with 1 if any answer that matched no longer does.

Output, in the folder given to `run`: `meta.json` (the configuration), `results.jsonl` (one line per binary, with each address's answers), and `skipped.txt` (files that aren't PE, of another machine type, or without executable sections).

## Classes

Functions are compared without parameters or leading underscores; lines by file name (without its folder, case ignored) and line number.

| Class | Meaning |
|---|---|
| `ok` | Same function and line |
| `crash` | No answer: `addr2line` crashed, timed out or printed too little; see the failed runs |
| `func_missing`, `line_missing` | The reference has a function or line, and we don't |
| `func_extra`, `line_extra` | We have one, and the reference doesn't |
| `func_mismatch`, `line_mismatch`, `line_file_mismatch` | Different function, line, or file |
| `expected:export_only` | We name the nearest preceding DLL export, without a line, where the reference has nothing |
| `expected:ref_line0` | The reference's line is 0, and ours isn't |

`recheck`'s explanations, after the class (e.g. `line_mismatch -> outermost_frame`):

| Explanation | Meaning |
|---|---|
| `outermost_frame` | Ours is the reference's outermost inline frame: by design, as we name the function the address is in, and the line of the outermost call |
| `some_frame`, `outer_func_inner_line`, `func_in_frames_line_other` | Ours matches another of the reference's frames, or partly |
| `outermost_frame_by_base_name`, `some_frame_by_base_name` | Same, comparing names without return type, template arguments, parameters or scope: the same function, spelled differently by libiberty, DbgHelp and LLVM |
| `no_line_either` | Neither gives a line (the reference's line 0 counts as none), and the names differ: usually aliases or identical code folding |
| `ours_mangled`, `ref_mangled` | One side couldn't demangle the name |
| `same_line_as_a_frame` | Different name, same line as one of the reference's frames |
| `ref_empty` | The reference has nothing for the address |
| `unexplained` | None of the above: look at these first |

## Caveats

- **Times** include Wine starting up. With `--jobs` above 1, some runs take about 100 s whatever their size, for reasons not looked into; the median per address is the reliable figure.
- **Random addresses** land anywhere in executable sections, including padding, import thunks and data the linker puts there (MinGW's constructor and destructor lists are in `.text`), so neither side's answer is always meaningful there.
- **The reference isn't always right:** it leaves names mangled that libiberty demangles, names local labels in hand-written assembly where we name the function (`..@1229.end`), and puts its line 0 where we give the nearest line.
- **Duplicate addresses:** a binary can get the same address twice; `compare` counts distinct addresses.

# Stack walk probe

`walkprobe.exe` runs a program under a debugger, suspends its threads at random moments, walks each stack with mgwhelp's `StackWalk64`, and compares the callers it finds with other ways of finding them. A walk that skips a caller usually still reaches the thread's start, so only a comparison finds it.

The x86_64 builds make it, in `bin/`, for x86_64 and i686 programs, and packages don't include it. There is no i686 build of it, as the debug information of a big program, such as Krita, doesn't fit in an i686 process. Any program will do, preferably one busy in its own code for a while:

```sh
export WINEPREFIX=$PWD/build/probe/wine WINEDEBUG=-all
wine build/x86_64-w64-mingw32-clang/bin/walkprobe.exe -t 45 -i 5 'C:\program\program.exe' arguments > walks.txt
```

With `-d <folder>`, it writes a minidump for the first example of each mismatch, up to 40 (see lldb below). It stops the program after `-t` seconds (60), or `-n` rounds of samples if given. `-i` is the average time between rounds, in milliseconds (10), and `-s` the seed for the times. Runs still differ from each other, as the program's own timing does. To use Microsoft's DbgHelp, set `WINEDLLOVERRIDES=dbghelp,dbgcore=n,b`: with only `n`, a program without its own `dbghelp.dll` doesn't start. Use it for i686 programs with PDBs, as Wine's `StackWalk64` can crash the probe on those without frame data.

The report counts each class, groups those that aren't `ok` by the function whose caller is in question, and gives an example of each.

## x86_64 programs

The reference is `RtlVirtualUnwind`, which unwinds with `.pdata` alone, as exception handling does. Each walk is of one class:

| Class | Meaning |
|---|---|
| `ok` | Same frames, up to the thread's start |
| `differs` | Different callers: look at these first |
| `short` | Ours ended before the reference |
| `long` | Ours went on past the thread's start |
| `ref_lost` | The reference had no `.pdata` to go on with, and ours went on: Wine's Unix side, or assembly |
| `both_lost` | Same frames, and both ended before the thread's start |

To see why a walk differs, run it again with `MGWHELP_UNWIND=debug WINEDEBUG=-all,+debugstr`, and search the log for the example's program counter and stack pointer.

- **The reference isn't always right:** it takes a function without `.pdata` for a leaf, whose return address is at the stack pointer, which isn't so in assembly such as `___chkstk_ms`.
- **Threads that hadn't moved** since their last sample are skipped, so idle ones don't drown the others.

## i686 programs

There is no `.pdata`, so no reference. Instead, each frame of the walk is unwound again from the same registers by each of mgwhelp's ways alone (`MgwSetUnwindMode`): `cfi` (DWARF call frame information), `scan` (the frame pointer, or a stack scan) and `dbghelp`. The classes count frames: `scan/cfi differs` are those where the scan finds another caller than call frame information does.

- **`scan/cfi`** tests the scan, which mgwhelp only uses where there's no call frame information, so these aren't wrong walks. The same frame counts again in each walk it's in.
- **`dbghelp/cfi`** says how DbgHelp does without mgwhelp.
- **`dbghelp/scan`** is for frames without call frame information. Each example's `mgwhelp` line says which of the two mgwhelp took: look at these first.
- **`ok, other sp`** is the same caller with another stack pointer: functions that realign the stack, such as `main`, have a copy of their return address, and DbgHelp's stack pointer may be past the arguments.
- **`walk short`** ended before the thread's start.

Neither side is always right: call frame information can be wrong, notably in Wine's system call thunks.

## lldb, as another opinion

```sh
tools/probe/walkdumps.py dumps $WINEPREFIX/drive_c/program
```

For i686 programs, `walkprobe` writes the minidumps itself, with only the thread in question, as `MiniDumpWriteDump` describes them as x86_64 ones when an x86_64 program calls it.

`walkdumps.py` walks the minidumps that `-d` wrote with llvm-mingw's lldb, and prints the frames from the one in question on, and the code up to it. lldb reads instructions where there's no unwind information, but it isn't a reference: without the function's start, as in stripped modules and in PDBs without debug information, it follows the frame pointer, and it takes some registers for frame pointers that aren't. Give it the program's folders, or it won't find the code. It takes about 40 s for 40 minidumps of Krita.
