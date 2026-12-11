param (
    [ValidateSet('mingw64','mingw32')][string]$target = 'mingw64',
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


. .\ci\dependencies.ps1


#
# Download and extract MinGW-w64 toolchain
#
New-Item -ItemType Directory -Force -Path downloads | Out-Null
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
if (!(Test-Path $MINGW_ARCHIVE -PathType Leaf)) {
    Write-Host "Downloading $MINGW_URL ..."
    Invoke-WebRequest -Uri $MINGW_URL -OutFile $MINGW_ARCHIVE -UserAgent NativeHost
    $hash = (Get-FileHash $MINGW_ARCHIVE -Algorithm SHA256).Hash
    if ($hash -ne $MINGW_SUM) {
        echo "error: ${MINGW_ARCHIVE}: wrong hash: ${hash}"
        exit 1
    }
}
New-Item -ItemType Directory -Force -Path $buildRoot | Out-Null
$buildRoot = Convert-Path $buildRoot
New-Item -ItemType Directory -Force -Path "$buildRoot\toolchain" | Out-Null
$toolchain = "$buildRoot\toolchain\$target"
if (!(Test-Path $toolchain -PathType Container)) {
    Write-Host "Extracting $MINGW_ARCHIVE to $toolchain ..."
    Exec { 7z x -y "-o$buildRoot\toolchain" $MINGW_ARCHIVE | Out-Null }
}
$Env:Path = "$toolchain\bin;$Env:Path"
(Get-Command 'g++.exe').Source
Exec { g++ --version }

$DBGHELP_ARCHIVE = "downloads\dbghelp-$target.7z"
$DBGHELP_DIR = "downloads\dbghelp\$target"
if (!(Test-Path $DBGHELP_DIR -PathType Container)) {
    if (!(Test-Path $DBGHELP_ARCHIVE -PathType Leaf)) {
        Invoke-WebRequest -Uri $DBGHELP_URL -OutFile $DBGHELP_ARCHIVE -UserAgent NativeHost
        $hash = (Get-FileHash $DBGHELP_ARCHIVE -Algorithm SHA256).Hash
        if ($hash -ne $DBGHELP_SUM) {
            echo "error: ${DBGHELP_ARCHIVE}: wrong hash: ${hash}"
            exit 1
        }
    }
    Exec { 7z x -y "-o$DBGHELP_DIR" $DBGHELP_ARCHIVE | Out-Null }
}

$NINJA_ARCHIVE = 'downloads\ninja-win.zip'
$NINJA_DIR = 'downloads\ninja'
New-Item -ItemType Directory -Force -Path "$NINJA_DIR" | Out-Null
$NINJA_DIR = Convert-Path $NINJA_DIR
if (!(Test-Path "$NINJA_DIR\ninja.exe" -PathType Leaf)) {
    if (!(Test-Path $NINJA_ARCHIVE -PathType Leaf)) {
        Invoke-WebRequest -Uri $NINJA_URL -OutFile $NINJA_ARCHIVE -UserAgent NativeHost
        $hash = (Get-FileHash $NINJA_ARCHIVE -Algorithm SHA256).Hash
        if ($hash -ne $NINJA_SUM) {
            echo "error: ${NINJA_ARCHIVE}: wrong hash: ${hash}"
            exit 1
        }
    }
    Expand-Archive -Path $NINJA_ARCHIVE -DestinationPath $NINJA_DIR -Force
}
$Env:Path = "$NINJA_DIR;$Env:Path"

$NSIS_ARCHIVE = Split-Path -leaf $NSIS_URL
$NSIS_ARCHIVE = "downloads\$NSIS_ARCHIVE"
$NSIS_DIR = "downloads\$(Split-Path -LeafBase $NSIS_ARCHIVE)"
New-Item -ItemType Directory -Force -Path "$NSIS_DIR" | Out-Null
$NSIS_DIR = Convert-Path $NSIS_DIR
if (!(Test-Path "$NSIS_DIR\makensis.exe" -PathType Leaf)) {
    if (!(Test-Path $NSIS_ARCHIVE -PathType Leaf)) {
        Invoke-WebRequest -Uri $NSIS_URL -OutFile $NSIS_ARCHIVE -UserAgent NativeHost
        $hash = (Get-FileHash $NSIS_ARCHIVE -Algorithm SHA256).Hash
        if ($hash -ne $NSIS_SUM) {
            echo "error: ${NSIS_ARCHIVE}: wrong hash: ${hash}"
            exit 1
        }
    }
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

(Get-Item "$DBGHELP_DIR\dbghelp.dll").VersionInfo.FileVersion

#
# Build the test apps, which the main build's tests run
#

if ($stage -ne 'main') {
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
    # https://github.com/microsoft/vswhere/wiki/Find-VC#powershell
    $product = & "${Env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json | Select-Object -First 1
    $productVersion = [System.Version]$product.installationVersion
    if ($product.DisplayName -notmatch '^.* (?<year>\d\d\d\d)$') {
    	throw
    }
    $msvcYear = $Matches.year
    $generator = "Visual Studio $($productVersion.Major) $msvcYear"
    Write-Host "Using $generator"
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
if ($Env:GITHUB_EVENT_NAME -eq "push" -And $Env:GITHUB_REF.StartsWith('refs/tags/')) {
    $CMAKE_BUILD_TYPE = 'Release'
    $coverage = $false
}
if ($config) {
    $CMAKE_BUILD_TYPE = $config
}
$buildDir = "$buildRoot\$target"
Exec { cmake "-S." "-B$buildDir" -G "Ninja" "-DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE" "-DENABLE_COVERAGE=$coverage" "-DWINDBG_DIR=$DBGHELP_DIR" "-DTEST_APPS=$($testApps -join ';')" }

#
# Build
#
Exec { cmake --build $buildDir --use-stderr --target all }

#
# Test
#
$Env:Path = "$DBGHELP_DIR;$Env:Path"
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
        Exec { python -m gcovr --exclude-unreachable-branches --exclude-throw-branches --object-directory $buildDir --xml -o "cobertura.xml" }
    } else {
        Exec { python -m gcovr --exclude-unreachable-branches --exclude-throw-branches --object-directory $buildDir --html-details -o "$buildDir\coverage.html" }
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
