# shellcheck shell=bash
# The variables are used by ci/build-clang.sh, which sources this file.
# shellcheck disable=SC2034
# Keep in step with $LLVM_MINGW_ARM64_URL in ci/dependencies.ps1
llvm_release=20261202
llvm_basename=llvm-mingw-$llvm_release-ucrt-ubuntu-22.04-x86_64
llvm_archive=$llvm_basename.tar.xz
llvm_sum=a6e2251b0e80035795726afe6b8f5be7c095826ff28434188ce18c4b82f0802b

# Microsoft's DbgHelp, which Wine lacks a PDB reader for (see tests/apps.cmake),
# as in ci/dependencies.ps1
dbghelp_url=https://gist.githubusercontent.com/jrfonseca/55a9a0e0e228ad841032df1624da5e27/raw/8b5f0a1578be701128f09f886f9636389ae60268
dbghelp_win64_sum=9bdc77e09a9ebdc8f810c46ed2b1171c048d6ebbe1b9ea1f927bfac66220dae5
dbghelp_win32_sum=dfdf39857b76533adb0bffd9ef9d1bc7516280f810ecea6dd5c1b5ca97809706
