#!/bin/bash
#
# Run clang-tidy, with the checks in .clang-tidy, over our C and C++ sources
# (not thirdparty/) for each build directory given.  Each one needs a
# compile_commands.json, and run-clang-tidy must be llvm-mingw's, which
# ci/build-clang.sh does for its builds:
#
#   PATH=$PWD/downloads/llvm-mingw/bin:$PATH ci/run-clang-tidy.sh build/x86_64-w64-mingw32-clang
#

set -eu

status=0
for build in "$@"
do
	run-clang-tidy -p "$build" -quiet '^(?!.*/thirdparty/).*\.(c|cpp)$' || status=1
done
exit $status
