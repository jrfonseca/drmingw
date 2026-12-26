# shellcheck shell=bash
# The variables are used by ci/build-clang.sh, which sources this file.
# shellcheck disable=SC2034
# Keep in step with $LLVM_MINGW_ARM64_URL in ci/dependencies.ps1
llvm_release=20261215
llvm_basename=llvm-mingw-$llvm_release-ucrt-ubuntu-22.04-x86_64
llvm_archive=$llvm_basename.tar.xz
llvm_sum=7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be
