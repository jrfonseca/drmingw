param (
    # aarch64-w64-mingw32-clang: llvm-mingw, on Windows on Arm hosts only
    [ValidateSet('mingw64','mingw32','aarch64-w64-mingw32-clang')][string]$target = 'mingw64',
    [string]$buildRoot = 'build',
    [ValidateSet('', 'Debug', 'Release', 'RelWithDebInfo', 'MinSizeRel')][string]$config = '',
    [switch]$coverage = $false,  # https://stackoverflow.com/q/5079413
    # apps: only build the test apps, into $buildRoot\apps
    # main: only build and test the main project, against whatever test app
    #       builds are in $buildRoot\apps (e.g., downloaded from another job)
    # all: both
    [ValidateSet('all', 'apps', 'main')][string]$stage = 'all'
)

# https://stackoverflow.com/a/48999101
Set-StrictMode -Version latest
$ErrorActionPreference = "Stop"
function Exec {
    param(
        [Parameter(Position=0,Mandatory=1)][scriptblock]$cmd
    )
    Write-Host ("> " + $cmd.ToString().Trim())
    & $cmd
    if ($LastExitCode -ne 0) {
        throw
    }
}

# Download $url to $out, unless already there, and check its SHA256
function Get-Download {
    param([string]$url, [string]$sum, [string]$out)
    if (Test-Path $out -PathType Leaf) {
        return
    }
    Write-Host "Downloading $url ..."
    Invoke-WebRequest -Uri $url -OutFile "$out.tmp" -UserAgent NativeHost
    $hash = (Get-FileHash "$out.tmp" -Algorithm SHA256).Hash
    if ($hash -ne $sum) {
        throw "${url}: wrong hash: ${hash}"
    }
    Move-Item -Force "$out.tmp" $out
}


. .\ci\dependencies.ps1


#
# Download and extract the toolchain
#
New-Item -ItemType Directory -Force -Path downloads | Out-Null
New-Item -ItemType Directory -Force -Path $buildRoot | Out-Null
$buildRoot = Convert-Path $buildRoot
New-Item -ItemType Directory -Force -Path 'downloads\toolchain' | Out-Null
$toolchainRoot = Convert-Path 'downloads\toolchain'
$clang = $target -like '*-clang'
if ($clang) {
    if ($coverage) {
        throw "coverage isn't supported with $target"
    }
    $LLVM_MINGW_ARCHIVE = "downloads\$(Split-Path -leaf $LLVM_MINGW_ARM64_URL)"
    Get-Download $LLVM_MINGW_ARM64_URL $LLVM_MINGW_ARM64_SUM $LLVM_MINGW_ARCHIVE
    $toolchain = "$toolchainRoot\$(Split-Path -LeafBase $LLVM_MINGW_ARCHIVE)"
    if (!(Test-Path $toolchain -PathType Container)) {
        Write-Host "Extracting $LLVM_MINGW_ARCHIVE to $toolchainRoot ..."
        Exec { 7z x -y "-o$toolchainRoot" $LLVM_MINGW_ARCHIVE | Out-Null }
    }
    $Env:Path = "$toolchain\bin;$Env:Path"
    (Get-Command 'clang.exe').Source
    Exec { clang --version }
    # Name the tools, as CMake could otherwise find others in PATH (e.g., the
    # runners' LLVM or MSVC)
    $compilerArgs = @('-DCMAKE_C_COMPILER=clang', '-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_RC_COMPILER=windres')

    # No DbgHelp of our own for arm64: use the Windows SDK's, if installed,
    # else the system's
    $DBGHELP_DIR = "${Env:ProgramFiles(x86)}\Windows Kits\10\Debuggers\arm64"
    $dbghelpFiles = 'dbghelp.dll', 'symsrv.dll', 'symsrv.yes' | ForEach-Object { "$DBGHELP_DIR\$_" }
    if (@(Test-Path $dbghelpFiles -PathType Leaf) -contains $false) {
        $DBGHELP_DIR = ''
    }
} else {
    if ($target -eq 'mingw64') {
        $MINGW_URL = $MINGW_64_URL
        $MINGW_SUM = $MINGW_64_SUM
        $DBGHELP_URL = $DBGHELP_64_URL
        $DBGHELP_SUM = $DBGHELP_64_SUM
    } else {
        $MINGW_URL = $MINGW_32_URL
        $MINGW_SUM = $MINGW_32_SUM
        $DBGHELP_URL = $DBGHELP_32_URL
        $DBGHELP_SUM = $DBGHELP_32_SUM
    }
    $MINGW_ARCHIVE = Split-Path -leaf $MINGW_URL
    $MINGW_ARCHIVE = "downloads\$MINGW_ARCHIVE"
    Get-Download $MINGW_URL $MINGW_SUM $MINGW_ARCHIVE
    $toolchain = "$toolchainRoot\$target"
    if (!(Test-Path $toolchain -PathType Container)) {
        Write-Host "Extracting $MINGW_ARCHIVE to $toolchain ..."
        Exec { 7z x -y "-o$toolchainRoot" $MINGW_ARCHIVE | Out-Null }
    }
    $Env:Path = "$toolchain\bin;$Env:Path"
    (Get-Command 'g++.exe').Source
    Exec { g++ --version }
    $compilerArgs = @()

    $DBGHELP_ARCHIVE = "downloads\dbghelp-$target.7z"
    $DBGHELP_DIR = "downloads\dbghelp\$target"
    if (!(Test-Path $DBGHELP_DIR -PathType Container)) {
        Get-Download $DBGHELP_URL $DBGHELP_SUM $DBGHELP_ARCHIVE
        Exec { 7z x -y "-o$DBGHELP_DIR" $DBGHELP_ARCHIVE | Out-Null }
    }
}

$NINJA_ARCHIVE = 'downloads\ninja-win.zip'
$NINJA_DIR = 'downloads\ninja'
New-Item -ItemType Directory -Force -Path "$NINJA_DIR" | Out-Null
$NINJA_DIR = Convert-Path $NINJA_DIR
if (!(Test-Path "$NINJA_DIR\ninja.exe" -PathType Leaf)) {
    Get-Download $NINJA_URL $NINJA_SUM $NINJA_ARCHIVE
    Expand-Archive -Path $NINJA_ARCHIVE -DestinationPath $NINJA_DIR -Force
}
$Env:Path = "$NINJA_DIR;$Env:Path"

$NSIS_ARCHIVE = Split-Path -leaf $NSIS_URL
$NSIS_ARCHIVE = "downloads\$NSIS_ARCHIVE"
$NSIS_DIR = "downloads\$(Split-Path -LeafBase $NSIS_ARCHIVE)"
New-Item -ItemType Directory -Force -Path "$NSIS_DIR" | Out-Null
$NSIS_DIR = Convert-Path $NSIS_DIR
if (!(Test-Path "$NSIS_DIR\makensis.exe" -PathType Leaf)) {
    Get-Download $NSIS_URL $NSIS_SUM $NSIS_ARCHIVE
    Expand-Archive -Path $NSIS_ARCHIVE -DestinationPath 'downloads' -Force
}
$Env:Path = "$NSIS_DIR;$Env:Path"


#
# Setup environment
#
$cwd = Get-Location
try {
    Get-Command python.exe -CommandType Application | Out-Null
} catch [System.Management.Automation.CommandNotFoundException] {
    $Env:Path = "${Env:ProgramFiles(x86)}\Microsoft Visual Studio\Shared\Python37_64;$Env:Path"
}
Exec { python --version }

Exec { ninja --version }

Exec { makensis /version }
Write-Host

Exec { cmake --version }

if ($DBGHELP_DIR) {
    (Get-Item "$DBGHELP_DIR\dbghelp.dll").VersionInfo.FileVersion
}

#
# Build the test apps, which the main build's tests run
#

# The Visual Studio generator for the given MSVC component
# https://github.com/microsoft/vswhere/wiki/Find-VC#powershell
function Get-MsvcGenerator {
    param([string]$component)
    $product = & "${Env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products '*' -requires $component -format json | ConvertFrom-Json | Select-Object -First 1
    if (!$product) {
        throw "$component not found"
    }
    $productVersion = [System.Version]$product.installationVersion
    if ($product.DisplayName -notmatch '^.* (?<year>\d\d\d\d)$') {
        throw
    }
    $script:msvcYear = $Matches.year
    $generator = "Visual Studio $($productVersion.Major) $script:msvcYear"
    Write-Host "Using $generator"
    return $generator
}

if ($stage -ne 'main' -and $clang) {
    # llvm-mingw Clang
    $clangVersion = (clang -dumpversion) -replace '[^0-9].*$', ''
    $clangApps = "$buildRoot\apps\clang-$clangVersion-aarch64-windows"
    Exec { cmake "-S" tests\apps "-B" $clangApps -G "Ninja" "-DCMAKE_BUILD_TYPE=Debug" @compilerArgs }
    Exec { cmake --build $clangApps }
    # MSVC ARM64
    $generator = Get-MsvcGenerator Microsoft.VisualStudio.Component.VC.Tools.ARM64
    $msvcArm64Apps = "$buildRoot\apps\msvc-$msvcYear-aarch64-windows"
    Exec { cmake "-S" tests\apps "-B" $msvcArm64Apps -G "$generator" -A ARM64 }
    Exec { cmake --build $msvcArm64Apps --config Debug "--" /verbosity:minimal /maxcpucount }
} elseif ($stage -ne 'main') {
    # MinGW GCC
    $gccVersion = (gcc -dumpversion) -replace '[^0-9].*$', ''
    if ($target -eq "mingw64") {
        $gccApps = "$buildRoot\apps\gcc-$gccVersion-x86_64-windows"
    } else {
        $gccApps = "$buildRoot\apps\gcc-$gccVersion-i686-windows"
    }
    Exec { cmake "-S" tests\apps "-B" $gccApps -G "Ninja" "-DCMAKE_BUILD_TYPE=Debug" }
    Exec { cmake --build $gccApps }
    # MSVC 32-bits, which only one CI apps job needs to build
    $generator = Get-MsvcGenerator Microsoft.VisualStudio.Component.VC.Tools.x86.x64
    if ($target -eq "mingw64" -or $stage -eq "all") {
        $msvc32Apps = "$buildRoot\apps\msvc-$msvcYear-x86-windows"
        Exec { cmake "-S" tests\apps "-B" $msvc32Apps -G "$generator" -A Win32 }
        Exec { cmake --build $msvc32Apps --config Debug "--" /verbosity:minimal /maxcpucount }
    }
    if ($target -eq "mingw64") {
        # MSVC 64-bits
        $msvc64Apps = "$buildRoot\apps\msvc-$msvcYear-x86_64-windows"
        Exec { cmake "-S" tests\apps "-B" $msvc64Apps -G "$generator" -A x64 }
        Exec { cmake --build $msvc64Apps --config Debug "--" /verbosity:minimal /maxcpucount }
    }
}

if ($stage -eq 'apps') {
    exit 0
}

# Builds that catchsegv can't debug are skipped, so pass them all
$testApps = @(Get-ChildItem -Path "$buildRoot\apps\*\apps.json" -ErrorAction SilentlyContinue | ForEach-Object { $_.Directory.FullName })

#
# Configure
#
$CMAKE_BUILD_TYPE = 'Debug'
$packageVersion = 'latest'
if ($Env:GITHUB_EVENT_NAME -eq "push" -And $Env:GITHUB_REF.StartsWith('refs/tags/')) {
    $CMAKE_BUILD_TYPE = 'Release'
    $packageVersion = $Env:GITHUB_REF.Substring('refs/tags/'.Length)
    $coverage = $false
}
if ($config) {
    $CMAKE_BUILD_TYPE = $config
}
$buildDir = "$buildRoot\$target"
$configureArgs = $compilerArgs
if ($DBGHELP_DIR) {
    $configureArgs += "-DWINDBG_DIR=$DBGHELP_DIR"
}
Exec { cmake "-S." "-B$buildDir" -G "Ninja" "-DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE" "-DPACKAGE_VERSION=$packageVersion" "-DENABLE_COVERAGE=$coverage" "-DTEST_APPS=$($testApps -join ';')" @configureArgs }

#
# Build
#
Exec { cmake --build $buildDir --use-stderr --target all }

#
# Test
#
if ($DBGHELP_DIR) {
    $Env:Path = "$DBGHELP_DIR;$Env:Path"
}
$Env:CTEST_OUTPUT_ON_FAILURE = '1'
if (!$Env:CTEST_PARALLEL_LEVEL) {
    $Env:CTEST_PARALLEL_LEVEL = [Environment]::ProcessorCount
}
Exec { ctest --test-dir $buildDir --label-exclude apps }
# Run the test apps on a background desktop, so the windows they create are
# invisible.
Exec { python ci\spawndesk.py ctest --test-dir $buildDir --label-regex apps }

#
# Code coverage
#
if ($coverage) {
    Exec { gcov --version }
    if ($Env:GITHUB_ACTIONS -eq "true") {
        Exec { python -m gcovr --object-directory $buildDir --xml -o "cobertura.xml" }
    } else {
        Exec { python -m gcovr --object-directory $buildDir --html-details -o "$buildDir\coverage.html" }
    }
}

#
# Package: only when PACKAGE is exactly "true". It defaults to $CI, so local
# builds skip it, and GitHub's CI=true packages.
#
$package = if ($Env:PACKAGE) { $Env:PACKAGE } else { $Env:CI }
if ($package -ceq "true") {
    Exec { cmake --build $buildDir --use-stderr --target package }
}
