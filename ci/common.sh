# shellcheck shell=bash
# Run tests in parallel, unless told otherwise
export CTEST_PARALLEL_LEVEL=${CTEST_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN)}

cmake_ () {
	set +x
	test "$1" = "-B"
	if test -f "$2/CMakeCache.txt"
	then
		# Reconfigure existing build trees only if ENABLE_COVERAGE,
		# TEST_APPS or CMAKE_EXPORT_COMPILE_COMMANDS changed
		local arg name value
		for arg in "$@"
		do
			case "$arg" in
			-DENABLE_COVERAGE=*|-DTEST_APPS=*|-DCMAKE_EXPORT_COMPILE_COMMANDS=*)
				name=${arg#-D}
				name=${name%%=*}
				value=${arg#*=}
				if ! grep -qxF -e "$name:BOOL=$value" -e "$name:STRING=$value" "$2/CMakeCache.txt"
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
# Setup WINE
#

if [ "$CI_STAGE" = apps ]
then
	# Not needed to build the test apps
	WINE=
else
	WINE=${WINE:-$(which wine)}
fi

xwfb_run() {
	"$(dirname "${BASH_SOURCE[0]}")/headless.sh" "$@"
}

BUILD_DIR=${BUILD_DIR:-$PWD/build}

mkdir -p $BUILD_DIR

if [ -n "$WINE" ]
then
	$WINE --version

	# Prevent Gecko/Mono installation dialogues
	# https://forum.winehq.org/viewtopic.php?f=2&t=16320#p78458
	export WINEDLLOVERRIDES="mscoree,mshtml="

	export WINEPREFIX=$BUILD_DIR/wine
	if ! test -d $WINEPREFIX
	then
		xwfb_run $WINE wineboot.exe --init
		$WINE reg.exe ADD 'HKCU\Software\Wine\winedbg' /v ShowCrashDialog /t REG_DWORD /d 0 /f
	fi

	export WINEDEBUG="${WINEDEBUG:--all,+debugstr}"
fi


CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE:-Debug}
if [ "${GITHUB_EVENT_NAME:-}" = "push" ]
then
	case "${GITHUB_REF:-}" in
	refs/tags/*)
		CMAKE_BUILD_TYPE=Release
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
coverage_report() {
	if [ "$COVERAGE" -gt 0 ]
	then
		rm -f "$1"/coverage*.html "$1"/coverage.css
		gcovr \
			--gcov-executable "$2" \
			--exclude-unreachable-branches \
			--exclude-throw-branches \
			--root "$PWD" \
			--exclude 'downloads/' \
			--exclude-directories '(.*/)?wine$' \
			--exclude-directories '/tmp/claude-[0-9]+(/.*)?$' \
			--object-directory "$1" \
			--html-details -o "$1/coverage.html" \
			--print-summary \
			"$1"
	fi
}
