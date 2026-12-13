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

# Again, now that there is a downloads/llvm-mingw to add to PATH
. ci/setenv.sh || exit 1


#
# Build
#

all_targets="x86_64-w64-mingw32-clang i686-w64-mingw32-clang"
if [ "$COVERAGE" -eq 0 ]
then
	# llvm-mingw ships no libclang_rt.profile for aarch64, and there is no
	# emulator to gather coverage data with anyway
	all_targets="$all_targets aarch64-w64-mingw32-clang"
fi

# Set TARGETS to the targets in $all_targets to build and test the debugger
# for.  Only the x86_64 one is by default, which is quicker, and still runs
# both the i686 and the x86_64 apps.  The aarch64 one is tested only on
# aarch64 hosts, with arm64 Wine (e.g., on GitHub's arm64 runners.)
targets=${TARGETS:-x86_64-w64-mingw32-clang}

# Run clang-tidy on each build, unless CLANG_TIDY=false.  It uses the pinned
# llvm-mingw, so it finds the same as CI.
CLANG_TIDY=${CLANG_TIDY:-true}
for target in $targets
do
	case " $all_targets " in
	*" $target "*)
		;;
	*)
		echo "error: unknown or unsupported target '$target'" 1>&2
		exit 1
		;;
	esac
done

#
# Build the test apps, which the main builds' tests run
#

if [ "$CI_STAGE" != main ]
then
	for target in $all_targets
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
	aarch64-w64-mingw32-clang)
		if [ "$(uname -m)" = aarch64 ]
		then
			CMAKE_CROSSCOMPILING_EMULATOR=$WINE
		else
			CMAKE_CROSSCOMPILING_EMULATOR=
		fi
		;;
	*)
		CMAKE_CROSSCOMPILING_EMULATOR=
		;;
	esac

	cmake_ -B $BUILD_DIR/$target -S . -G Ninja --toolchain $toolchain -DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE -DCMAKE_CROSSCOMPILING_EMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR} -DENABLE_COVERAGE=$COVERAGE "-DTEST_APPS=$test_apps" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
	coverage_reset $BUILD_DIR/$target
	build_targets="--target all --target check"
	if [ "$PACKAGE" = true ]
	then
		build_targets="$build_targets --target package"
	fi
	# Tests that create windows need a display
	xwfb_run cmake --build $BUILD_DIR/$target $build_targets || status=1

	coverage_report $BUILD_DIR/$target "llvm-cov gcov"

	if [ "$CLANG_TIDY" = true ]
	then
		ci/run-clang-tidy.sh $BUILD_DIR/$target || status=1
	fi
done

if [ "$status" -ne "0" ]
then
	echo Failed
fi

exit $status
