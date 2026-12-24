force_debug ()

# Fail tests which hang, instead of stalling the whole build (see the end).
set (TEST_TIMEOUT 300)


#
# test_debugger
#

add_executable (test_debugger
    test_debugger.cpp
)
target_include_directories (test_debugger PRIVATE
    ${CMAKE_SOURCE_DIR}/src/common
)
target_link_libraries (test_debugger
    debugger
    common
    mgwhelp_implib
    shell32
)
# The libraries are instrumented for coverage, so must link its runtime
if (ENABLE_COVERAGE)
    target_link_options (test_debugger PRIVATE --coverage)
endif ()
if (ENABLE_ASAN)
    target_link_options (test_debugger PRIVATE -fsanitize=address)
endif ()
add_dependencies (check test_debugger)
add_test (
    NAME test_debugger
    COMMAND test_debugger
)


#
# test_mgwhelp
#

add_executable (test_mgwhelp
    test_mgwhelp.cpp
    test_mgwhelp_b.cpp
)
target_link_libraries (test_mgwhelp
    mgwhelp_implib
    shlwapi
)
add_dependencies (check test_mgwhelp)

# A DLL without symbols, which test_mgwhelp loads at runtime
add_library (test_mgwhelp_export MODULE test_mgwhelp_export.c test_mgwhelp_export_cxx.cpp)
set_target_properties (test_mgwhelp_export PROPERTIES
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)
target_link_options (test_mgwhelp_export PRIVATE -s)
add_dependencies (test_mgwhelp test_mgwhelp_export)
add_test (
    NAME test_mgwhelp
    COMMAND test_mgwhelp
)

#
# test_mgwhelp_unwind
#
# Stack walks through frames with each kind of call frame information rule,
# through frames that DbgHelp unwinds, and through frames without unwind
# information, on x86 and x86_64.
#

if (NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64.*|AARCH64.*|arm64.*|ARM64.*)")
    enable_language (ASM)

    # Without DWARF call frame information, and on x86_64 with .pdata only
    add_library (test_mgwhelp_unwind_dll SHARED test_mgwhelp_unwind_dll.c)
    set_target_properties (test_mgwhelp_unwind_dll PROPERTIES PREFIX "")
    target_compile_options (test_mgwhelp_unwind_dll PRIVATE -g0 -fno-omit-frame-pointer)
    if (CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_compile_options (test_mgwhelp_unwind_dll PRIVATE
            -fno-asynchronous-unwind-tables -fno-unwind-tables)
    endif ()

    add_executable (test_mgwhelp_unwind
        test_mgwhelp_unwind.cpp
        test_mgwhelp_unwind_nofp.c
        test_mgwhelp_unwind_asm.S
        test_mgwhelp_unwind_df.S
        test_mgwhelp_unwind_scan.S
    )
    set_source_files_properties (test_mgwhelp_unwind_nofp.c PROPERTIES
        COMPILE_OPTIONS "-O2;-fomit-frame-pointer;-fno-optimize-sibling-calls")
    target_link_libraries (test_mgwhelp_unwind
        mgwhelp_implib
        test_mgwhelp_unwind_dll
        psapi
    )
    add_dependencies (check test_mgwhelp_unwind)
    add_test (
        NAME test_mgwhelp_unwind
        COMMAND test_mgwhelp_unwind
    )
    add_test (
        NAME test_mgwhelp_unwind_false
        COMMAND test_mgwhelp_unwind
    )
    set_tests_properties (test_mgwhelp_unwind_false PROPERTIES ENVIRONMENT MGWHELP_UNWIND=false)
    add_test (
        NAME test_mgwhelp_unwind_debug
        COMMAND test_mgwhelp_unwind
    )
    set_tests_properties (test_mgwhelp_unwind_debug PROPERTIES ENVIRONMENT MGWHELP_UNWIND=debug)
endif ()


#
# test_mgwhelp_split
#
# https://sourceware.org/gdb/onlinedocs/gdb/Separate-Debug-Files.html
#
# Use --strip-all to also strip the PE symbol table.
#

add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.debug
    COMMAND ${CMAKE_OBJCOPY} --only-keep-debug $<TARGET_FILE:test_mgwhelp> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.debug
    DEPENDS test_mgwhelp
    VERBATIM
)
add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.exe
    COMMAND ${CMAKE_OBJCOPY} --strip-all $<TARGET_FILE:test_mgwhelp> --add-gnu-debuglink=test_mgwhelp_split.debug ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.exe
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    DEPENDS ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.debug
    VERBATIM
)
add_custom_target (test_mgwhelp_split ALL
    DEPENDS
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.exe
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.debug
)
add_dependencies (check test_mgwhelp_split)
add_test (
    NAME test_mgwhelp_split
    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split.exe
)


#
# test_mgwhelp_split_subdir
#
# Same as test_mgwhelp_split, but on a .debug subdir
#

add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug
)
add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug/test_mgwhelp_split_subdir.debug
    COMMAND ${CMAKE_OBJCOPY} --only-keep-debug $<TARGET_FILE:test_mgwhelp> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug/test_mgwhelp_split_subdir.debug
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    DEPENDS test_mgwhelp ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug
    VERBATIM
)
add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split_subdir.exe
    COMMAND ${CMAKE_OBJCOPY} --strip-all $<TARGET_FILE:test_mgwhelp> --add-gnu-debuglink=test_mgwhelp_split_subdir.debug ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split_subdir.exe
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug
    DEPENDS ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug/test_mgwhelp_split_subdir.debug
    VERBATIM
)
add_custom_target (test_mgwhelp_split_subdir ALL
    DEPENDS
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split_subdir.exe
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/.debug/test_mgwhelp_split_subdir.debug
)
add_dependencies (check test_mgwhelp_split_subdir)
add_test (
    NAME test_mgwhelp_split_subdir
    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_split_subdir.exe
)


#
# test_mgwhelp_stripped
#
# Use --strip-debug instead of --strip-all to keep PE symbol table.
#

add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_stripped.exe
    COMMAND ${CMAKE_OBJCOPY} --strip-debug $<TARGET_FILE:test_mgwhelp> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_stripped.exe
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    DEPENDS test_mgwhelp
    VERBATIM
)
add_custom_target (test_mgwhelp_stripped ALL
    DEPENDS
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_stripped.exe
)
add_dependencies (check test_mgwhelp_stripped)
add_test (
    NAME test_mgwhelp_stripped
    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_stripped.exe
)


#
# test_mgwhelp_noaranges
#
# Clang doesn't emit .debug_aranges by default, so ensure symbols and lines
# are found without it.
#
# Rename the section rather than removing it, as removing it leaves a hole in
# the image's address space, which Windows (unlike Wine) refuses to load.
# llvm-objcopy can't rename COFF sections, but then Clang emits no
# .debug_aranges, so test_mgwhelp itself covers this.
#
# https://github.com/jrfonseca/drmingw/issues/42
#

add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_noaranges.exe
    COMMAND ${CMAKE_OBJCOPY} --rename-section .debug_aranges=.unused_aranges $<TARGET_FILE:test_mgwhelp> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_noaranges.exe
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    DEPENDS test_mgwhelp
    VERBATIM
)
add_custom_target (test_mgwhelp_noaranges ALL
    DEPENDS
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_noaranges.exe
)
add_test (
    NAME test_mgwhelp_noaranges
    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_noaranges.exe
)


#
# test_mgwhelp_zdebug
#

add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.debug
    COMMAND ${CMAKE_OBJCOPY} --only-keep-debug --compress-debug-sections $<TARGET_FILE:test_mgwhelp> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.debug
    DEPENDS test_mgwhelp
    VERBATIM
)
add_custom_command (
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.exe
    COMMAND ${CMAKE_OBJCOPY} --strip-all $<TARGET_FILE:test_mgwhelp> --add-gnu-debuglink=test_mgwhelp_zdebug.debug ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.exe
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    DEPENDS ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.debug
    VERBATIM
)
add_custom_target (test_mgwhelp_zdebug ALL
    DEPENDS
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.exe
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.debug
)
add_test (
    NAME test_mgwhelp_zdebug
    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_mgwhelp_zdebug.exe
)

# XXX: MinGW support for objcopy --compress-debug-sections flag is very flaky,
# depending on the exact toolchain:
#
# - some (e.g, the x86_64-4.9.2-release-win32-seh-rt_v4-rev4 used in Appveyor)
#   just works
#
# - others (e.g the ppa:tobydox/mingw-x-trusty used in Travis) fail when
#   compressing the debug sections with:
#
#     BFD: test_mgwhelp.exe: unable to initialize compress status for section .debug_aranges
#
# - others (e.g, Ubuntu 15.10's) appear to work but cause libdwarf to fail with
#   DW_DLE_ARANGE_OFFSET_BAD
#
# See also:
# - https://bugs.kde.org/show_bug.cgi?id=303877
# - https://sourceware.org/bugzilla/show_bug.cgi?id=14067
# - https://bugzilla.redhat.com/show_bug.cgi?id=679777
#
if (NOT DEFINED OBJCOPY_VERSION)
    execute_process (
        COMMAND ${CMAKE_OBJCOPY} --version
        OUTPUT_VARIABLE OBJCOPY_VERSION_OUTPUT
        RESULT_VARIABLE OBJCOPY_VERSION_RESULT
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if (NOT ${OBJCOPY_VERSION_RESULT} EQUAL 0)
        message (SEND_ERROR "Command \"${CMAKE_OBJCOPY} --version\" failed")
    else ()
        # e.g., "GNU objcopy (GNU Binutils) 2.34"
        if ("${OBJCOPY_VERSION_OUTPUT}" MATCHES "^GNU objcopy \\([^)]+\\) ([^\n]+)")
            set (OBJCOPY_VERSION "${CMAKE_MATCH_1}" CACHE STRING "" FORCE)
            message (STATUS "objcopy version: ${OBJCOPY_VERSION}")
        elseif ("${OBJCOPY_VERSION_OUTPUT}" MATCHES "^llvm-objcopy, compatible with GNU objcopy")
            # --compress-debug-sections does not work if LLVM was compiled
            # without LLVM_ENABLE_ZLIB
            set (OBJCOPY_VERSION "llvm-objcopy" CACHE STRING "" FORCE)
            message (STATUS "objcopy version: llvm-objcopy")
        else ()
            message (SEND_ERROR "Failed to parse ${CMAKE_OBJCOPY} version")
        endif ()
    endif ()
endif ()
if (OBJCOPY_VERSION STREQUAL "llvm-objcopy")
    set_target_properties (test_mgwhelp_zdebug PROPERTIES EXCLUDE_FROM_ALL ON)
    set_target_properties (test_mgwhelp_noaranges PROPERTIES EXCLUDE_FROM_ALL ON)
    set_tests_properties (test_mgwhelp_noaranges PROPERTIES DISABLED ON)
else ()
    add_dependencies (check test_mgwhelp_zdebug)
    add_dependencies (check test_mgwhelp_noaranges)
endif ()
if (OBJCOPY_VERSION STREQUAL "llvm-objcopy" OR OBJCOPY_VERSION VERSION_LESS "2.34")
    set_tests_properties (test_mgwhelp_zdebug PROPERTIES DISABLED ON)
endif ()


#
# test_exchndl_static_unicode
#

include_directories (
    ${CMAKE_CURRENT_SOURCE_DIR}/apps
)
add_executable (test_exchndl_static_unicode
    test_exchndl_static_unicode.cpp
)
target_link_libraries (test_exchndl_static_unicode exchndl_implib shlwapi)
add_dependencies (check test_exchndl_static_unicode)
add_test (
    NAME test_exchndl_static_unicode
    COMMAND test_exchndl_static_unicode
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)


#
# test_exchndl_static_ansi
#

include_directories (
    ${CMAKE_CURRENT_SOURCE_DIR}/apps
)
add_executable (test_exchndl_static_ansi
    test_exchndl_static_ansi.cpp
)
target_link_libraries (test_exchndl_static_ansi exchndl_implib shlwapi)
add_dependencies (check test_exchndl_static_ansi)
add_test (
    NAME test_exchndl_static_ansi
    COMMAND test_exchndl_static_ansi
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)


#
# test_exchndl_dynamic_unicode
#

include_directories (
    ${CMAKE_CURRENT_SOURCE_DIR}/apps
)
add_executable (test_exchndl_dynamic_unicode
    test_exchndl_dynamic_unicode.cpp
)
target_link_libraries (test_exchndl_dynamic_unicode shlwapi)
if (ENABLE_ASAN)
    # Load the ASan runtime at startup, as loading it with exchndl.dll later
    # drops the unhandled exception filter set before.
    target_link_options (test_exchndl_dynamic_unicode PRIVATE -fsanitize=address)
endif ()
add_dependencies (test_exchndl_dynamic_unicode exchndl)
add_dependencies (check test_exchndl_dynamic_unicode)
add_test (
    NAME test_exchndl_dynamic_unicode
    COMMAND test_exchndl_dynamic_unicode
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)


#
# test_exchndl_dynamic_ansi
#

include_directories (
    ${CMAKE_CURRENT_SOURCE_DIR}/apps
)
add_executable (test_exchndl_dynamic_ansi
    test_exchndl_dynamic_ansi.cpp
)
target_link_libraries (test_exchndl_dynamic_ansi shlwapi)
if (ENABLE_ASAN)
    # Load the ASan runtime at startup, as loading it with exchndl.dll later
    # drops the unhandled exception filter set before.
    target_link_options (test_exchndl_dynamic_ansi PRIVATE -fsanitize=address)
endif ()
add_dependencies (test_exchndl_dynamic_ansi exchndl)
add_dependencies (check test_exchndl_dynamic_ansi)
add_test (
    NAME test_exchndl_dynamic_ansi
    COMMAND test_exchndl_dynamic_ansi
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)


#
# test_exchndl_threads_{dynamic,static}
#

foreach (LINKAGE dynamic static)
    set (TEST_NAME test_exchndl_threads_${LINKAGE})
    add_executable (${TEST_NAME} test_exchndl_threads.cpp)
    target_compile_definitions (${TEST_NAME} PRIVATE PROG_NAME="${TEST_NAME}")
    if (LINKAGE STREQUAL dynamic)
        target_compile_definitions (${TEST_NAME} PRIVATE DYNAMIC=1)
        if (ENABLE_ASAN)
            target_link_options (${TEST_NAME} PRIVATE -fsanitize=address)
        endif ()
        add_dependencies (${TEST_NAME} exchndl)
    else ()
        target_compile_definitions (${TEST_NAME} PRIVATE DYNAMIC=0)
        target_link_libraries (${TEST_NAME} exchndl_implib)
    endif ()
    add_dependencies (check ${TEST_NAME})
    add_test (
        NAME ${TEST_NAME}
        COMMAND ${TEST_NAME}
        WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    )
endforeach ()


#
# test_addr2line
#

add_executable (test_addr2line
    test_addr2line.cpp
)
add_dependencies (test_addr2line addr2line)
add_dependencies (check test_addr2line)
add_test (
    NAME test_addr2line
    COMMAND test_addr2line
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)


#
# test_drmingw
#

add_executable (test_drmingw
    test_drmingw.cpp
)
target_include_directories (test_drmingw PRIVATE
    ${CMAKE_SOURCE_DIR}/src/drmingw
)
target_link_libraries (test_drmingw PRIVATE shell32)

# The debuggee, which is also built as a test app helper (see apps.cmake)
add_executable (test_drmingw_child
    apps/test_drmingw_child.cpp
)
target_include_directories (test_drmingw_child PRIVATE apps)
target_link_libraries (test_drmingw_child PRIVATE shell32)

add_dependencies (test_drmingw drmingw test_drmingw_child)
add_dependencies (check test_drmingw)
add_test (
    NAME test_drmingw
    COMMAND test_drmingw $<TARGET_FILE:test_drmingw_child> $<TARGET_FILE:drmingw>
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)
add_test (
    NAME test_drmingw_jdinfo
    COMMAND test_drmingw --jdinfo $<TARGET_FILE:test_drmingw_child> $<TARGET_FILE:drmingw>
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)
add_test (
    NAME test_drmingw_terminate
    COMMAND test_drmingw --terminate $<TARGET_FILE:test_drmingw_child> $<TARGET_FILE:drmingw>
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)
add_test (
    NAME test_drmingw_options
    COMMAND test_drmingw --options $<TARGET_FILE:drmingw>
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
)


#
# test_catchsegv
#
# The driver is a Python script, which must run natively, and run the
# Windows executables through CMAKE_CROSSCOMPILING_EMULATOR itself.
#

# The debuggee, which is also built as a test app helper (see apps.cmake)
add_executable (test_catchsegv_app
    apps/test_catchsegv_app.cpp
)
target_include_directories (test_catchsegv_app PRIVATE apps)

add_executable (test_catchsegv_dmp
    test_catchsegv_dmp.cpp
)
target_link_libraries (test_catchsegv_dmp
    mgwhelp_implib
)

# Each test is run by a separate invocation of the driver, so CTest can run
# them in parallel.
set (CATCHSEGV_TESTS
    usage
    no_command_line
    create_process_failure
    argument_quoting
    debug
    first_chance
    quiet
    verbosity
    debug_heap
    minidump
    minidump_dir
    minidump_dir_missing
    modal_dialog_ignore
    time_out_child
    time_out_orphan
    process_tree_exit
    process_tree_time_out
)

add_dependencies (check catchsegv test_catchsegv_app test_catchsegv_dmp)
foreach (CATCHSEGV_TEST IN LISTS CATCHSEGV_TESTS)
    add_test (
        NAME test_catchsegv_${CATCHSEGV_TEST}
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test_catchsegv.py
            "--emulator=${CMAKE_CROSSCOMPILING_EMULATOR}"
            $<TARGET_FILE:catchsegv>
            $<TARGET_FILE:test_catchsegv_app>
            $<TARGET_FILE:test_catchsegv_dmp>
            ${CATCHSEGV_TEST}
    )
    set_tests_properties (test_catchsegv_${CATCHSEGV_TEST} PROPERTIES SKIP_RETURN_CODE 77)
endforeach ()

#
# test_dynamic_linkage
#
# Checks the imports and exports of the shipped binaries, and of the test
# executables linked against their import libraries, which, for 32-bit
# mgwhelp, are generated separately.
#

set (DYNAMIC_LINKAGE_TARGETS
    mgwhelp
    exchndl
    drmingw
    catchsegv
    addr2line
    sample
    test_mgwhelp
    test_exchndl_static_unicode
    test_exchndl_static_ansi
    test_exchndl_threads_static
    test_catchsegv_dmp
)
set (DYNAMIC_LINKAGE_FILES)
foreach (DYNAMIC_LINKAGE_TARGET IN LISTS DYNAMIC_LINKAGE_TARGETS)
    list (APPEND DYNAMIC_LINKAGE_FILES $<TARGET_FILE:${DYNAMIC_LINKAGE_TARGET}>)
endforeach ()
add_dependencies (check ${DYNAMIC_LINKAGE_TARGETS})
add_test (
    NAME test_dynamic_linkage
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/check_dynamic_linkage.py
        --objdump=${CMAKE_OBJDUMP}
        --validate
        ${DYNAMIC_LINKAGE_FILES}
)

# mgwhelp leaves to DbgHelp the frames that .pdata covers, so every x86_64
# function that calls must have it
if (CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64.*|AARCH64.*|arm64.*|ARM64.*)")
    add_test (
        NAME test_pdata
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_pdata.py
            --objdump=${CMAKE_OBJDUMP}
            ${DYNAMIC_LINKAGE_FILES}
    )
endif ()

include (apps.cmake)


#
# test_drmingw_install
#
# Changes the machine-wide JIT debugger, so it only runs under Wine or in
# CI, and serially, lest a crash in another test lands on it.  Once
# installed, it checks the system launches drmingw for a crashing child of the
# same architecture, and, as a 64-bit drmingw also registers itself for the
# 32-bit registry view, for the 32-bit children of the test apps (see
# TEST_APPS_AEDEBUG_CHILDREN in apps.cmake).
#

set (TEST_DRMINGW_INSTALL_CHILDREN)
foreach (TEST_DRMINGW_INSTALL_CHILD IN LISTS TEST_APPS_AEDEBUG_CHILDREN)
    list (APPEND TEST_DRMINGW_INSTALL_CHILDREN "--child=${TEST_DRMINGW_INSTALL_CHILD}")
endforeach ()
math (EXPR DRMINGW_BITS "${CMAKE_SIZEOF_VOID_P} * 8")
add_dependencies (check drmingw test_drmingw test_drmingw_child)
add_test (
    NAME test_drmingw_install
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_drmingw_install.py
        "--emulator=${CMAKE_CROSSCOMPILING_EMULATOR}"
        --bits=${DRMINGW_BITS}
        --timeout=${TEST_TIMEOUT}
        --test-drmingw=$<TARGET_FILE:test_drmingw>
        --child=$<TARGET_FILE:test_drmingw_child>
        ${TEST_DRMINGW_INSTALL_CHILDREN}
        $<TARGET_FILE:drmingw>
)
set_tests_properties (test_drmingw_install PROPERTIES
    SKIP_RETURN_CODE 77
    RUN_SERIAL TRUE
)


#
# With WINE_NATIVE_DBGHELP, all tests under Wine use Microsoft's DbgHelp, which
# the build copies next to the binaries (see src/mgwhelp), as the test apps with
# PDBs do anyway (see apps.cmake).
#

if (WINE_NATIVE_DBGHELP AND CMAKE_CROSSCOMPILING_EMULATOR)
    get_property (WINDBG_TESTS DIRECTORY PROPERTY TESTS)
    set_tests_properties (${WINDBG_TESTS} PROPERTIES
        ENVIRONMENT_MODIFICATION "WINEDLLOVERRIDES=string_append:\;dbghelp,dbgcore=n"
    )
    # exchndl.dll writes minidumps from rundll32.exe, which finds Wine's DbgHelp
    # in System32 first, as it does Windows' own on Windows, and fails to load
    # it unless builtin DLLs are allowed too.
    list (FILTER WINDBG_TESTS INCLUDE REGEX "^test_exchndl_")
    set_tests_properties (${WINDBG_TESTS} PROPERTIES
        ENVIRONMENT_MODIFICATION "WINEDLLOVERRIDES=string_append:\;dbghelp,dbgcore=n,b"
    )
endif ()


#
# Keep a Wine server running for the duration of the tests.
#
# Otherwise Wine starts and stops its server, along with its services, for
# each test, and, as the services inherit the test's standard handles, CTest
# also waits for them to exit, which makes each test take several seconds
# longer.
#

if (CMAKE_CROSSCOMPILING_EMULATOR)
    list (GET CMAKE_CROSSCOMPILING_EMULATOR 0 WINE_PROGRAM)
    get_filename_component (WINE_NAME "${WINE_PROGRAM}" NAME)
    if (WINE_NAME MATCHES "^wine(64)?$")
        get_filename_component (WINE_DIR "${WINE_PROGRAM}" REALPATH)
        get_filename_component (WINE_DIR "${WINE_DIR}" DIRECTORY)
        # Next to wine for WineHQ packages, in server/ for source build trees,
        # but Debian and Ubuntu packages put it in a private multiarch
        # directory, with the native one preferred.
        find_program (WINESERVER_PROGRAM wineserver
            HINTS "${WINE_DIR}" "${WINE_DIR}/server"
            PATHS
                /usr/lib/${CMAKE_HOST_SYSTEM_PROCESSOR}-linux-gnu/wine
                /usr/lib/x86_64-linux-gnu/wine
                /usr/lib/i386-linux-gnu/wine
                /usr/lib/wine
            NO_DEFAULT_PATH
        )
        if (NOT WINESERVER_PROGRAM)
            find_program (WINESERVER_PROGRAM wineserver)
        endif ()
    endif ()
endif ()

if (WINESERVER_PROGRAM)
    get_property (WINE_TESTS DIRECTORY PROPERTY TESTS)

    # Start a persistent server, and run a process, to start Wine's services,
    # with standard handles redirected, so that CTest doesn't wait for them.
    add_test (
        NAME wineserver_start
        COMMAND sh -c "{ \"$0\" -p && \"$1\" cmd.exe /c exit ; } </dev/null >/dev/null 2>&1 ; true"
            ${WINESERVER_PROGRAM} ${WINE_PROGRAM}
    )
    set_tests_properties (wineserver_start PROPERTIES FIXTURES_SETUP wineserver)

    add_test (
        NAME wineserver_stop
        COMMAND sh -c "\"$0\" -k ; true" ${WINESERVER_PROGRAM}
    )
    set_tests_properties (wineserver_stop PROPERTIES FIXTURES_CLEANUP wineserver)

    set_tests_properties (${WINE_TESTS} PROPERTIES FIXTURES_REQUIRED wineserver)
endif ()


#
# Fail tests which hang, instead of stalling the whole build.  Tests take a few
# seconds at most, but they wait up to a minute for each step.
#

get_property (ALL_TESTS DIRECTORY PROPERTY TESTS)
set_tests_properties (${ALL_TESTS} PROPERTIES TIMEOUT ${TEST_TIMEOUT})
