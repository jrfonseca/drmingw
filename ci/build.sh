#!/bin/bash

set -eux

. ci/common.sh


cmake_mingw32() {
	cmake_ "$@" --toolchain $PWD/ci/toolchain/i686-w64-mingw32-gcc.cmake
}
cmake_mingw64() {
	cmake_ "$@" --toolchain $PWD/ci/toolchain/x86_64-w64-mingw32-gcc.cmake
}

test ! -d /usr/lib/ccache || export PATH="/usr/lib/ccache:$PATH"


x86_64-w64-mingw32-g++-win32 --version
i686-w64-mingw32-g++-win32 --version
ninja --version
cmake --version
python3 --version


#
# Build the test apps, which the main builds' tests run
#

if [ "$CI_STAGE" != main ]
then
	gcc_version=$(compiler_major x86_64-w64-mingw32-gcc-win32)
	apps64=$BUILD_DIR/apps/gcc-$gcc_version-x86_64-linux
	apps32=$BUILD_DIR/apps/gcc-$gcc_version-i686-linux
	cmake_mingw64 -B $apps64 -S tests/apps -G Ninja -DCMAKE_BUILD_TYPE=Debug
	cmake --build $apps64 --target all
	cmake_mingw32 -B $apps32 -S tests/apps -G Ninja -DCMAKE_BUILD_TYPE=Debug
	cmake --build $apps32 --target all
fi

if [ "$CI_STAGE" = apps ]
then
	exit 0
fi

test_apps=$(test_apps_list $BUILD_DIR/apps)


#
# Build
#

cmake_mingw64 -B $BUILD_DIR/mingw64 -S . -G Ninja -DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE -DCMAKE_CROSSCOMPILING_EMULATOR=$WINE -DENABLE_COVERAGE=$COVERAGE "-DTEST_APPS=$test_apps"
cmake_mingw32 -B $BUILD_DIR/mingw32 -S . -G Ninja -DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE -DCMAKE_CROSSCOMPILING_EMULATOR=$WINE -DENABLE_COVERAGE=$COVERAGE "-DTEST_APPS=$test_apps"
cmake --build $BUILD_DIR/mingw64 --target all
cmake --build $BUILD_DIR/mingw32 --target all
python3 tests/check_dynamic_linkage.py --objdump=x86_64-w64-mingw32-objdump --validate $BUILD_DIR/mingw64/bin/*.dll $BUILD_DIR/mingw64/bin/*.exe
python3 tests/check_dynamic_linkage.py --objdump=i686-w64-mingw32-objdump --validate $BUILD_DIR/mingw32/bin/*.dll $BUILD_DIR/mingw32/bin/*.exe
coverage_reset $BUILD_DIR/mingw64
coverage_reset $BUILD_DIR/mingw32

status=0
xwfb_run cmake --build $BUILD_DIR/mingw64 --target check || status=1
xwfb_run cmake --build $BUILD_DIR/mingw32 --target check || status=1

coverage_report $BUILD_DIR/mingw64 x86_64-w64-mingw32-gcov-win32
coverage_report $BUILD_DIR/mingw32 i686-w64-mingw32-gcov-win32

if [ "$status" -ne "0" ]
then
	echo Failed
fi

exit $status
