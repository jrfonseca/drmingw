#!/bin/bash

set -eux

. ci/common.sh


cmake_mingw32() {
	cmake "$@" --toolchain $PWD/ci/toolchain/i686-w64-mingw32-gcc.cmake
}
cmake_mingw64() {
	cmake "$@" --toolchain $PWD/ci/toolchain/x86_64-w64-mingw32-gcc.cmake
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

# Set TARGETS="mingw64 mingw32" to also build and test the 32-bit debugger.
# Only the 64-bit one is by default, which is quicker, and still runs both the
# 32-bit and the 64-bit apps.
targets=${TARGETS:-mingw64}

status=0
for target in $targets
do
	case $target in
	mingw64)
		triplet=x86_64-w64-mingw32
		flavour=win64
		;;
	mingw32)
		triplet=i686-w64-mingw32
		flavour=win32
		;;
	*)
		echo "error: unknown target '$target'" 1>&2
		exit 1
		;;
	esac

	# Microsoft's DbgHelp, only for WINE_NATIVE_DBGHELP=1, as the PDB test
	# apps are tested by ci/build-clang.sh
	windbg_dir=
	if [ "$WINE_NATIVE_DBGHELP" -ne 0 ]
	then
		windbg_dir=$(dbghelp_dir $flavour)
	fi

	cmake_$target -B $BUILD_DIR/$target -S . -G Ninja -DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE "-DPACKAGE_VERSION=$PACKAGE_VERSION" -DCMAKE_CROSSCOMPILING_EMULATOR=$WINE -DENABLE_COVERAGE=$COVERAGE "-DTEST_APPS=$test_apps" ${windbg_dir:+"-DWINDBG_DIR=$windbg_dir"} -DWINE_NATIVE_DBGHELP=$WINE_NATIVE_DBGHELP
	cmake --build $BUILD_DIR/$target --target all
	coverage_reset $BUILD_DIR/$target

	xwfb_run cmake --build $BUILD_DIR/$target --target check || status=1

	coverage_report $BUILD_DIR/$target $triplet-gcov-win32
done

if [ "$status" -ne "0" ]
then
	echo Failed
fi

exit $status
