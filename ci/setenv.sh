# shellcheck shell=bash
#
# Set up the environment that the build scripts build and test with, so that
# cmake and ctest can also be run by hand, e.g.:
#
#   . ci/setenv.sh
#   ci/headless.sh ctest --test-dir build/mingw64 --output-on-failure
#
# It can be sourced from any directory, and more than once.  It sets:
#
# - BUILD_DIR (default: build/ in the repository), and creates it
# - CTEST_PARALLEL_LEVEL (default: the number of CPUs)
# - WINE (default: wine in PATH), and Wine's environment, with WINEPREFIX in
#   $BUILD_DIR/wine, which it creates on first use (not with CI_STAGE=apps)
# - PATH, to include the llvm-mingw that ci/build-clang.sh downloads, if there
#
# It doesn't exit the shell on errors, but returns non-zero.
#

_drmingw_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd) || return 1

BUILD_DIR=${BUILD_DIR:-$_drmingw_dir/build}
mkdir -p "$BUILD_DIR" || return 1
BUILD_DIR=$(cd "$BUILD_DIR" && pwd) || return 1
export BUILD_DIR

# Run tests in parallel, unless told otherwise
export CTEST_PARALLEL_LEVEL=${CTEST_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN)}


#
# llvm-mingw
#

if test -d "$_drmingw_dir/downloads/llvm-mingw/bin"
then
	case ":$PATH:" in
	*":$_drmingw_dir/downloads/llvm-mingw/bin:"*)
		;;
	*)
		export PATH="$_drmingw_dir/downloads/llvm-mingw/bin:$PATH"
		;;
	esac
fi


#
# Wine
#

if [ "${CI_STAGE:-}" = apps ]
then
	# Not needed to build the test apps
	WINE=
else
	WINE=${WINE:-$(command -v wine)}
	if [ -z "$WINE" ]
	then
		echo "error: wine not found: set WINE to its path" 1>&2
		return 1
	fi
fi
export WINE

if [ -n "$WINE" ]
then
	"$WINE" --version || return 1

	# Prevent Gecko/Mono installation dialogues
	# https://forum.winehq.org/viewtopic.php?f=2&t=16320#p78458
	export WINEDLLOVERRIDES="mscoree,mshtml="

	export WINEPREFIX=$BUILD_DIR/wine
	if ! test -d "$WINEPREFIX"
	then
		"$_drmingw_dir/ci/headless.sh" "$WINE" wineboot.exe --init || return 1
		"$WINE" reg.exe ADD 'HKCU\Software\Wine\winedbg' /v ShowCrashDialog /t REG_DWORD /d 0 /f || return 1
	fi

	export WINEDEBUG="${WINEDEBUG:--all,+debugstr}"
fi

unset _drmingw_dir
