# shellcheck shell=bash
#
# Shared by the ci/*.sh build scripts, which source it from the repository
# root.  To set up the environment by hand, source ci/setenv.sh instead.
#

cmake_ () {
	set +x
	test "$1" = "-B"
	if test -f "$2/CMakeCache.txt"
	then
		# Reconfigure existing build trees only if ENABLE_COVERAGE,
		# TEST_APPS, WINDBG_DIR, PACKAGE_VERSION or CMAKE_EXPORT_COMPILE_COMMANDS
		# changed
		local arg name value
		for arg in "$@"
		do
			case "$arg" in
			-DENABLE_COVERAGE=*|-DTEST_APPS=*|-DWINDBG_DIR=*|-DPACKAGE_VERSION=*|-DCMAKE_EXPORT_COMPILE_COMMANDS=*)
				name=${arg#-D}
				name=${name%%=*}
				value=${arg#*=}
				if ! grep -qxF -e "$name:BOOL=$value" -e "$name:STRING=$value" -e "$name:PATH=$value" "$2/CMakeCache.txt"
				then
					set -x
					cmake -B "$2" "$arg"
					set +x
				fi
				;;
			esac
		done
	else
		set -x
		cmake "$@"
	fi
	set -x
}

# Major version of the given compiler, to name test app builds with
compiler_major () {
	local version
	version=$("$1" -dumpversion)
	echo "${version%%[!0-9]*}"
}


#
# Build stages (set with CI_STAGE):
#
# - apps: only build the test apps, into $BUILD_DIR/apps
# - main: only build and test the main project, against whatever test app
#   builds are in $BUILD_DIR/apps (e.g., downloaded from another CI job)
# - all: both (the default)
#

CI_STAGE=${CI_STAGE:-all}
case "$CI_STAGE" in
apps|main|all)
	;;
*)
	echo "error: unknown CI_STAGE '$CI_STAGE'" 1>&2
	exit 1
	;;
esac

# The test app builds in the given directory, as a CMake list.  Builds that
# catchsegv can't debug are skipped, so it's safe to pass them all.
test_apps_list () {
	local dir list=
	for dir in "$1"/*/
	do
		if test -f "$dir/apps.json"
		then
			list="$list${list:+;}${dir%/}"
		fi
	done
	echo "$list"
}


#
# Packaging: only when PACKAGE is exactly "true". It defaults to $CI, so local
# builds skip it, and GitHub's CI=true packages.
#

PACKAGE=${PACKAGE:-${CI:-}}


#
# BUILD_DIR, Wine, and llvm-mingw's PATH
#

. "$(dirname "${BASH_SOURCE[0]}")/setenv.sh" || exit 1

xwfb_run() {
	"$(dirname "${BASH_SOURCE[0]}")/headless.sh" "$@"
}


CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE:-Debug}
# shellcheck disable=SC2034
PACKAGE_VERSION=latest
if [ "${GITHUB_EVENT_NAME:-}" = "push" ]
then
	case "${GITHUB_REF:-}" in
	refs/tags/*)
		CMAKE_BUILD_TYPE=Release
		# shellcheck disable=SC2034
		PACKAGE_VERSION=${GITHUB_REF#refs/tags/}
		;;
	esac
fi


#
# Code coverage (enable with COVERAGE=1)
#

COVERAGE=${COVERAGE:-0}
if [ "$CMAKE_BUILD_TYPE" = "Release" ]
then
	COVERAGE=0
fi
if [ "$COVERAGE" -gt 0 ]
then
	gcovr --version
fi

# Discard counters from previous runs
coverage_reset() {
	if [ "$COVERAGE" -gt 0 ]
	then
		find "$1" -name '*.gcda' -delete
	fi
}

# coverage_report <build-dir> <gcov-executable>
#
# The options shared with ci/build.ps1 are in gcovr.cfg.
coverage_report() {
	if [ "$COVERAGE" -gt 0 ]
	then
		rm -f "$1"/coverage*.html "$1"/coverage.css
		gcovr \
			--gcov-executable "$2" \
			--root "$PWD" \
			--exclude-directories '(.*/)?wine$' \
			--exclude-directories '/tmp/claude-[0-9]+(/.*)?$' \
			--object-directory "$1" \
			--html-details -o "$1/coverage.html" \
			--print-summary \
			"$1"
	fi
}
