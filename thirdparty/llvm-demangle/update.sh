#!/bin/sh
# Replace the demangler sources with those of an LLVM release.
#
#   thirdparty/llvm-demangle/update.sh 23.1.7

set -eu

if [ $# -ne 1 ]; then
	echo "usage: $0 <llvm-version>" >&2
	exit 1
fi

version=$1
url=https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-$version/llvm
dir=$(cd "$(dirname "$0")" && pwd)

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

for path in \
	LICENSE.TXT \
	include/llvm/Demangle/Demangle.h \
	include/llvm/Demangle/DemangleConfig.h \
	include/llvm/Demangle/ItaniumDemangle.h \
	include/llvm/Demangle/ItaniumNodes.def \
	include/llvm/Demangle/StringViewExtras.h \
	include/llvm/Demangle/Utility.h \
	lib/Demangle/ItaniumDemangle.cpp
do
	mkdir -p "$tmp/$(dirname "$path")"
	curl -fsSL -o "$tmp/$path" "$url/$path"
done

echo "llvm-$version" > "$tmp/VERSION.txt"

cp -R "$tmp"/* "$dir"/
