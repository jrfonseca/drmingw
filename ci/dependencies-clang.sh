# shellcheck shell=bash
# The variables are used by ci/build-clang.sh, which sources this file.
# shellcheck disable=SC2034
# Keep in step with $LLVM_MINGW_ARM64_URL in ci/dependencies.ps1
llvm_release=20261202
llvm_basename=llvm-mingw-$llvm_release-ucrt-ubuntu-22.04-x86_64
llvm_archive=$llvm_basename.tar.xz
llvm_sum=a6e2251b0e80035795726afe6b8f5be7c095826ff28434188ce18c4b82f0802b
