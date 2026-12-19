#!/bin/sh
# Replace the demangler sources with those of a GCC release.
#
#   thirdparty/libiberty/update.sh 16.2.0

set -eu

if [ $# -ne 1 ]; then
	echo "usage: $0 <gcc-version>" >&2
	exit 1
fi

version=$1
url=https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-$version
dir=$(cd "$(dirname "$0")" && pwd)

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

for path in \
	libiberty/cp-demangle.c \
	libiberty/cp-demangle.h \
	libiberty/COPYING.LIB \
	include/demangle.h
do
	curl -fsSL -o "$tmp/${path##*/}" "$url/$path"
done

# Not VERSION, which <version> finds on case-insensitive file systems, as
# this directory is on the include path
echo "gcc-$version" > "$tmp/VERSION.txt"

mv "$tmp"/* "$dir"/
