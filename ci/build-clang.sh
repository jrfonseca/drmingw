#!/bin/bash

set -eux

. ci/common.sh
. ci/dependencies-clang.sh


#
# Download and setup llvm-mingw
#

mkdir -p downloads
if ! test -f downloads/$llvm_archive
then
	wget -q -O downloads/$llvm_archive.tmp https://github.com/mstorsjo/llvm-mingw/releases/download/$llvm_release/$llvm_archive
	echo "$llvm_sum  downloads/$llvm_archive.tmp" | sha256sum --check --quiet
	mv downloads/$llvm_archive.tmp downloads/$llvm_archive
fi
test -d downloads/$llvm_basename || tar -xJf downloads/$llvm_archive -C downloads

rm -f downloads/llvm-mingw
ln -sf $llvm_basename downloads/llvm-mingw

export PATH="$PWD/downloads/llvm-mingw/bin:$PATH"


#
# Build
#

targets="x86_64-w64-mingw32-clang i686-w64-mingw32-clang"
if [ "$COVERAGE" -eq 0 ]
then
	# llvm-mingw ships no libclang_rt.profile for aarch64, and there is no
	# emulator to gather coverage data with anyway
	targets="$targets aarch64-w64-mingw32-clang"
fi

#
# Build the test apps, which the main builds' tests run
#

if [ "$CI_STAGE" != main ]
then
	for target in $targets
	do
		apps=$BUILD_DIR/apps/clang-$(compiler_major $target)-${target%%-*}-linux
		cmake_ -B $apps -S tests/apps -G Ninja --toolchain $PWD/ci/toolchain/$target.cmake -DCMAKE_BUILD_TYPE=Debug
		cmake --build $apps --target all
	done
fi

if [ "$CI_STAGE" = apps ]
then
	exit 0
fi

test_apps=$(test_apps_list $BUILD_DIR/apps)


#
# Build
#

status=0
for target in $targets
do
	toolchain=$PWD/ci/toolchain/$target.cmake

	case $target in
	x86_64-w64-mingw32-clang|i686-w64-mingw32-clang)
		CMAKE_CROSSCOMPILING_EMULATOR=$WINE
		;;
	*)
		CMAKE_CROSSCOMPILING_EMULATOR=
		;;
	esac

	cmake_ -B $BUILD_DIR/$target -S . -G Ninja --toolchain $toolchain -DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE -DCMAKE_CROSSCOMPILING_EMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR} -DENABLE_COVERAGE=$COVERAGE "-DTEST_APPS=$test_apps"
	coverage_reset $BUILD_DIR/$target
	# Tests that create windows need a display
	xwfb_run cmake --build $BUILD_DIR/$target --target all --target check --target package || status=1

	python3 tests/check_dynamic_linkage.py --objdump="${target%%clang}objdump" --validate $BUILD_DIR/$target/bin/*.dll $BUILD_DIR/$target/bin/*.exe
done

coverage_report $BUILD_DIR/x86_64-w64-mingw32-clang "llvm-cov gcov"
coverage_report $BUILD_DIR/i686-w64-mingw32-clang "llvm-cov gcov"

if [ "$status" -ne "0" ]
then
	echo Failed
fi

exit $status
