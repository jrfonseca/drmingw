# Build Instructions


## Dependencies

Required:

 * [MinGW](https://github.com/niXman/mingw-builds-binaries) toolchain

   * _win32_ threads (as opposed to _posix_ threads) is recommended to avoid dependency on `libwinpthread-1.dll`

 * [CMake](http://www.cmake.org/)

Recommended:

 * [Debugging Tools for Windows](https://msdn.microsoft.com/en-us/library/windows/hardware/ff551063.aspx)
   for the latest version of `dbghelp.dll`, `dbgcore.dll`, and `symsrv.dll` DLLs.

 * [Python 3.x](https://www.python.org/downloads/) for running some of the tests.


## Source

Dr. Mingw vendors its third-party libraries as git submodules. Clone with them:

    git clone --recurse-submodules https://github.com/jrfonseca/drmingw

or, in an existing clone:

    git submodule update --init --recursive


## Native toolchain

It is also possible to build with a native MinGW toolchain, by doing:

    powershell -NoProfile -ExecutionPolicy Bypass -File ci\build.ps1

Note that building with MSYS or Cygwin is not necessary nor *supported*.


## Cross-compilation toolchain

I always build DrMinGW from Linux with MinGW cross-compilation toolchain, by
doing:

    ci/build.sh
