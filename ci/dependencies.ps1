# Renovate updates the MinGW, Ninja and llvm-mingw pins (see renovate.json), and
# expects each _SUM right after its _URL.
$MINGW_64_URL = 'https://github.com/niXman/mingw-builds-binaries/releases/download/16.2.0-rt_v14-rev1/x86_64-16.2.0-release-win32-seh-msvcrt-rt_v14-rev1.7z'
$MINGW_64_SUM = '8c649411ac9a77c5312cabd0c7d7d255887b74d7f03a15b2d8cfaedee2d32480'
$MINGW_32_URL = 'https://github.com/niXman/mingw-builds-binaries/releases/download/16.2.0-rt_v14-rev1/i686-16.2.0-release-win32-dwarf-msvcrt-rt_v14-rev1.7z'
$MINGW_32_SUM = '067d23294bcc8a16624e9f7a9eb7f7d8ceb16a248aa7b9f0bfd928fb5a3cd6b4'

$DBGHELP_64_URL = 'https://gist.githubusercontent.com/jrfonseca/55a9a0e0e228ad841032df1624da5e27/raw/8b5f0a1578be701128f09f886f9636389ae60268/dbghelp-win64.7z'
$DBGHELP_32_URL = 'https://gist.githubusercontent.com/jrfonseca/55a9a0e0e228ad841032df1624da5e27/raw/8b5f0a1578be701128f09f886f9636389ae60268/dbghelp-win32.7z'
$DBGHELP_64_SUM = '9bdc77e09a9ebdc8f810c46ed2b1171c048d6ebbe1b9ea1f927bfac66220dae5'
$DBGHELP_32_SUM = 'dfdf39857b76533adb0bffd9ef9d1bc7516280f810ecea6dd5c1b5ca97809706'

$NINJA_URL = 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip'
$NINJA_SUM = '07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65'

$NSIS_URL = 'https://prdownloads.sourceforge.net/nsis/nsis-3.12.zip'
$NSIS_SUM = '56581f90db321581c5381193d796fffcf2d24b2f8fed2160a6c6a3baa67f2c4f'

# llvm-mingw for Windows on Arm hosts.  Keep the release in step with
# ci/dependencies-clang.sh.
$LLVM_MINGW_ARM64_URL = 'https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/llvm-mingw-20261215-ucrt-aarch64.zip'
$LLVM_MINGW_ARM64_SUM = '229e7ee3a76c1a8a1814691508bbd1671976262f7b63b9c260aeac3bad047bc6'
