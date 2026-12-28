cmake_minimum_required (VERSION 3.28)

cmake_policy (SET CMP0091 NEW)  # Enable CMAKE_MSVC_RUNTIME_LIBRARY
if (POLICY CMP0207)
	cmake_policy (SET CMP0207 NEW)  # file(GET_RUNTIME_DEPENDENCIES) normalizes paths
endif ()


project (drmingw
    LANGUAGES C CXX
)

# The release tag, which the ci/ scripts pass for tag pushes
set (PACKAGE_VERSION "latest" CACHE STRING "Version: X.Y.Z, or latest")
if (PACKAGE_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
    set (PACKAGE_VERSION_MAJOR ${CMAKE_MATCH_1})
    set (PACKAGE_VERSION_MINOR ${CMAKE_MATCH_2})
    set (PACKAGE_VERSION_PATCH ${CMAKE_MATCH_3})
elseif (PACKAGE_VERSION STREQUAL "latest")
    set (PACKAGE_VERSION_MAJOR 0)
    set (PACKAGE_VERSION_MINOR 0)
    set (PACKAGE_VERSION_PATCH 0)
else ()
    message (FATAL_ERROR "PACKAGE_VERSION must be X.Y.Z or latest, not ${PACKAGE_VERSION}")
endif ()


option (ENABLE_COVERAGE "Enable code coverage." OFF)
option (ENABLE_ASAN "Build src/ with AddressSanitizer (Clang)." OFF)
option (USE_SYSTEM_ZLIB "Use the system's static zlib instead of thirdparty/zlib." OFF)


##############################################################################
# Dependencies

if (NOT MINGW OR CYGWIN)
    message (FATAL_ERROR "MinGW toolchain required")
endif ()

# objdump checks the binaries' dependencies.  CMake usually finds it along
# with the compiler, but otherwise it must be set explicitly.
if (NOT CMAKE_OBJDUMP)
    message (FATAL_ERROR "objdump not found: set CMAKE_OBJDUMP to its path")
endif ()

set (CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)

find_package (WinDbg)

# Under Wine, the tests use Microsoft's DbgHelp, from WINDBG_DIR, only for the
# test apps with PDBs, which Wine's can't read.  This makes them use it for all
# (see tests/CMakeLists.txt), to look into bugs specific to it.
option (WINE_NATIVE_DBGHELP "Under Wine, test with Microsoft's DbgHelp from WINDBG_DIR throughout" OFF)
if (WINE_NATIVE_DBGHELP AND CMAKE_CROSSCOMPILING_EMULATOR AND NOT WINDBG_FOUND)
    message (FATAL_ERROR "WINE_NATIVE_DBGHELP needs WINDBG_DIR")
endif ()

include_directories (
    ${CMAKE_SOURCE_DIR}/thirdparty/libiberty
)

add_subdirectory (thirdparty)


##############################################################################
# Set global build options

set (CMAKE_C_STANDARD 11)
set (CXX_STANDARD_REQUIRED ON)
set (CMAKE_CXX_STANDARD 17)
set (CXX_STANDARD_REQUIRED ON)

include (CheckCSourceCompiles)
include (CheckCXXCompilerFlag)

# Adjust warnings
add_compile_options (
    -Wall
    -Wextra
    # Win32 callbacks often ignore parameters, libdwarf adds struct members
    # over time, and GetProcAddress results must be cast, so these would be
    # noise.
    -Wno-unused-parameter
    -Wno-missing-field-initializers
    -Wno-cast-function-type
    $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>
    $<$<COMPILE_LANGUAGE:C>:-Werror=missing-prototypes>
)

# Treat warnings as errors in CI, but not locally, where compilers vary, nor
# in Release builds (tag pushes), so a new warning can't block a release.
if (DEFINED ENV{CI} AND NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    set (_werror_default ON)
else ()
    set (_werror_default OFF)
endif ()
option (ENABLE_WERROR "Treat compiler warnings as errors" ${_werror_default})
if (ENABLE_WERROR)
    add_compile_options (-Werror)
endif ()

# Disable strict aliasing rules
add_compile_options (-fno-strict-aliasing)

include (StaticCRT)

# Avoid Posix threads.  Posix threads is required for support of certain C++11
# multi-threading features, but it introduces a new DLL dependency and we don't
# use those features.
# https://github.com/jrfonseca/drmingw/issues/82#issuecomment-1360081041
execute_process (
    COMMAND "${CMAKE_COMMAND}" -E echo "#include <thread>\n#ifdef _GLIBCXX_GCC_GTHR_POSIX_H\n#error _GLIBCXX_GCC_GTHR_POSIX_H\n#endif"
    COMMAND "${CMAKE_CXX_COMPILER}" -x c++ -E -
    RESULT_VARIABLE STATUS_CXX11_THREADS
    OUTPUT_QUIET
    ERROR_QUIET
)
if (NOT STATUS_CXX11_THREADS EQUAL 0)
    message (SEND_ERROR "Win32 threads required.")
endif ()

# Enable stack protection
# XXX: Broken on https://gcc.gnu.org/bugzilla/show_bug.cgi?id=86832
if (CMAKE_CXX_COMPILER_VERSION VERSION_LESS "8.0" OR
    CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL "8.3")
    add_compile_options (-fstack-protector-all)
    # mingw-w64 v11 and newer provide the stack protector runtime in
    # libmingwex.  Older versions need GCC's libssp, which isn't linked
    # automatically.
    set (CMAKE_REQUIRED_FLAGS -fstack-protector-all)
    check_c_source_compiles ("int main(void) { return 0; }" HAVE_BUILTIN_SSP)
    unset (CMAKE_REQUIRED_FLAGS)
    if (NOT HAVE_BUILTIN_SSP)
        link_libraries (ssp)
    endif ()
endif ()

if (CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_compile_definitions (HAVE_WIN64=1)
else ()
    add_compile_definitions (HAVE_WIN64=0)
endif ()

# Require Windows 10 for Windows on ARM, Windows 7 for all else
if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64.*|AARCH64.*|arm64.*|ARM64.*)")
    set(WINNT 0x0A00)
else()
    set(WINNT 0x0601)
endif()

# Put all executables into top-level bin subdirectory
set (CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set (CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set (CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

add_compile_definitions (
    UNICODE
    # https://learn.microsoft.com/en-us/windows/win32/winprog/using-the-windows-headers
    WIN32_LEAN_AND_MEAN
    # http://msdn.microsoft.com/en-us/library/aa383745.aspx
    _WIN32_WINNT=${WINNT}
    WINVER=${WINNT}
    # https://msdn.microsoft.com/en-gb/library/windows/desktop/ms683198.aspx
    PSAPI_VERSION=2
    __USE_MINGW_ANSI_STDIO=0
)

# A header rather than definitions, as windres drops the quotes from string ones
file (CONFIGURE
    OUTPUT ${CMAKE_BINARY_DIR}/include/package_version.h
    CONTENT "#define PACKAGE_VERSION \"@PACKAGE_VERSION@\"
#define PACKAGE_VERSION_MAJOR @PACKAGE_VERSION_MAJOR@
#define PACKAGE_VERSION_MINOR @PACKAGE_VERSION_MINOR@
#define PACKAGE_VERSION_PATCH @PACKAGE_VERSION_PATCH@
"
    @ONLY
)
include_directories (${CMAKE_BINARY_DIR}/include)

# Macro to force using debug flags, regardless of the current build type
macro (force_debug)
    set (CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_DEBUG}")
    set (CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_DEBUG}")
    set (CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${CMAKE_EXE_LINKER_FLAGS_DEBUG}")
    set (CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} ${CMAKE_MODULE_LINKER_FLAGS_DEBUG}")
    set (CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} ${CMAKE_SHARED_LINKER_FLAGS_DEBUG}")
    foreach (build_type DEBUG RELEASE MINSIZEREL RELWITHDEBINFO)
        set (CMAKE_C_FLAGS_${build_type} "")
        set (CMAKE_CXX_FLAGS_${build_type} "")
        set (CMAKE_EXE_LINKER_FLAGS_${build_type} "")
        set (CMAKE_MODULE_LINKER_FLAGS_${build_type} "")
        set (CMAKE_SHARED_LINKER_FLAGS_${build_type} "")
    endforeach ()
endmacro ()


##############################################################################
# Targets

enable_testing ()

# Many tests, and the test apps, are driven by Python scripts.
find_package (Python3 COMPONENTS Interpreter REQUIRED)

if (CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    add_custom_target (check)
elseif (DEFINED CMAKE_BUILD_TYPE)
    # Single configuration
    add_custom_target (check COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure USES_TERMINAL)
else ()
    # Multiple configuration
    add_custom_target (check COMMAND ${CMAKE_CTEST_COMMAND} -C "$<CONFIG>" --output-on-failure USES_TERMINAL)
endif ()

include_directories (${CMAKE_CURRENT_SOURCE_DIR}/include)
install (FILES include/exchndl.h DESTINATION include)

add_subdirectory (src)
add_subdirectory (sample)
add_subdirectory (tests)
add_subdirectory (tools/probe)


##############################################################################
# Packaging

install (
    FILES
        LICENSE.txt
        README.md
    DESTINATION doc
)

# cpack mistakenly detects Mingw-w64 as win32
if (CMAKE_SIZEOF_VOID_P EQUAL 8)
    set (CPACK_SYSTEM_NAME win64)
endif ()

if (CMAKE_SYSTEM_PROCESSOR STREQUAL ARM)
    set (CPACK_SYSTEM_NAME win32-arm)
endif ()
if (CMAKE_SYSTEM_PROCESSOR STREQUAL ARM64)
    set (CPACK_SYSTEM_NAME win64-arm)
endif ()

set (CPACK_GENERATOR "7Z;NSIS")

set (CPACK_PACKAGE_VERSION ${PACKAGE_VERSION})
set (CPACK_PACKAGE_VERSION_MAJOR ${PACKAGE_VERSION_MAJOR})
set (CPACK_PACKAGE_VERSION_MINOR ${PACKAGE_VERSION_MINOR})
set (CPACK_PACKAGE_VERSION_PATCH ${PACKAGE_VERSION_PATCH})

set (CPACK_STRIP_FILES ON)

# NSIS installer settings
set (CPACK_NSIS_DISPLAY_NAME "Dr. Mingw")
set (CPACK_NSIS_PACKAGE_NAME "Dr. Mingw")
set (CPACK_NSIS_MANUFACTURER "Jose Fonseca")
set (CPACK_NSIS_INSTALL_ROOT "$PROGRAMFILES64")
set (CPACK_PACKAGE_INSTALL_DIRECTORY "drmingw-${PACKAGE_VERSION}-win64")
set (CPACK_NSIS_CONTACT "jose.fonseca@gmail.com")
set (CPACK_NSIS_URL_INFO_ABOUT "https://github.com/jrfonseca/drmingw")
set (CPACK_NSIS_HELP_LINK "https://github.com/jrfonseca/drmingw")
set (CPACK_NSIS_MENU_LINKS
    "https://github.com/jrfonseca/drmingw" "Dr. Mingw Homepage"
)
set (CPACK_NSIS_CREATE_ICONS_EXTRA
    "CreateShortCut '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\Dr. Mingw.lnk' '$INSTDIR\\\\bin\\\\drmingw.exe'"
)
set (CPACK_NSIS_DELETE_ICONS_EXTRA
    "Delete '$SMPROGRAMS\\\\$MUI_TEMP\\\\Dr. Mingw.lnk'"
)
# Register drmingw as the default JIT debugger after installation, and
# unregister before uninstallation.  Run it unattended, so that it doesn't
# show a message box of its own, and so that silent (/S) installs don't block,
# and tell about failures from the installer instead, which /SD skips when
# silent.  Separate the commands with newlines, as `;` starts an NSIS comment.
string (CONCAT CPACK_NSIS_EXTRA_INSTALL_COMMANDS
    "ExecWait '$\\\"$INSTDIR/bin/drmingw.exe$\\\" --unattended -i' $0\n"
    "IntCmp $0 0 +2\n"
    "MessageBox MB_OK|MB_ICONEXCLAMATION 'Failed to install Dr. Mingw as the default application debugger.' /SD IDOK"
)
string (CONCAT CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS
    "ExecWait '$\\\"$INSTDIR/bin/drmingw.exe$\\\" --unattended -u' $0\n"
    "IntCmp $0 0 +2\n"
    "MessageBox MB_OK|MB_ICONEXCLAMATION 'Failed to uninstall Dr. Mingw as the default application debugger.' /SD IDOK"
)
set (CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE.txt")
set (CPACK_NSIS_MUI_ICON "${CMAKE_SOURCE_DIR}/src/drmingw/icon.ico")
set (CPACK_NSIS_MUI_UNIICON "${CMAKE_SOURCE_DIR}/src/drmingw/icon.ico")

# Embed version info into the installer .exe (visible in File Explorer -> Details).
# CPACK_NSIS_DEFINES is injected into the generated .nsi script.  We build a
# single string with real newlines via configure_file + file(READ) to avoid
# CMake's ";" list-join (NSIS treats ";" as a comment character).
# CPACK_VERBATIM_VARIABLES prevents CPack from re-encoding the value as a list.
file(WRITE "${CMAKE_BINARY_DIR}/NSIS.defines.in"
    "VIProductVersion \"@PACKAGE_VERSION_MAJOR@.@PACKAGE_VERSION_MINOR@.@PACKAGE_VERSION_PATCH@.0\"\n"
    "VIAddVersionKey \"ProductName\" \"Dr. Mingw\"\n"
    "VIAddVersionKey \"CompanyName\" \"Jose Fonseca\"\n"
    "VIAddVersionKey \"FileDescription\" \"Dr. Mingw Installer\"\n"
    "VIAddVersionKey \"FileVersion\" \"@PACKAGE_VERSION@\"\n"
    "VIAddVersionKey \"ProductVersion\" \"@PACKAGE_VERSION@\"\n"
    "VIAddVersionKey \"LegalCopyright\" \"Jose Fonseca\"\n"
)
configure_file("${CMAKE_BINARY_DIR}/NSIS.defines.in" "${CMAKE_BINARY_DIR}/NSIS.defines" @ONLY)
file(READ "${CMAKE_BINARY_DIR}/NSIS.defines" CPACK_NSIS_DEFINES)
set(CPACK_VERBATIM_VARIABLES TRUE)

set (CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
set (CPACK_NSIS_MODIFY_PATH OFF)

include(CPack)
