#
# Run catchsegv against each test app (see tests/apps) as a separate test.
#
# The apps are built beforehand, as separate projects, possibly with several
# toolchains and for several architectures, and their build directories passed
# in TEST_APPS.  Each build directory has an apps.json manifest describing it.
# Builds that catchsegv can't debug, because of their architecture, are
# skipped, so it's safe to pass every build available.
#

set (TEST_APPS "" CACHE STRING "Semicolon-separated list of test app build directories, from building tests/apps")

include (TargetArch)
target_arch (CATCHSEGV_ARCH)

# Architectures of the processes catchsegv can debug.
if (CATCHSEGV_ARCH STREQUAL "x86_64")
    set (CATCHSEGV_DEBUGGEE_ARCHES x86_64 x86)
else ()
    set (CATCHSEGV_DEBUGGEE_ARCHES ${CATCHSEGV_ARCH})
endif ()

# The tests/test_catchsegv.py tests which reach inside the debuggee
set (CATCHSEGV_APPS_TESTS
    minidump
    minidump_dir
    modal_dialog_ignore
    time_out_child
    time_out_orphan
)

# Whether the tests run under Wine, and which version
set (TEST_APPS_WINE FALSE)
if (CMAKE_CROSSCOMPILING_EMULATOR)
    list (GET CMAKE_CROSSCOMPILING_EMULATOR 0 _emulator)
    get_filename_component (_emulator_name "${_emulator}" NAME)
    if (_emulator_name MATCHES "^wine(64)?$")
        set (TEST_APPS_WINE TRUE)
        execute_process (
            COMMAND "${_emulator}" --version
            OUTPUT_VARIABLE _wine_version
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        if (_wine_version MATCHES "^wine-([0-9]+(\\.[0-9]+)*)")
            set (TEST_APPS_WINE_VERSION ${CMAKE_MATCH_1})
        endif ()
    endif ()
endif ()

# Under Wine 10 (but neither 9.0 nor 11.23), a 64-bit debugger attaching to a
# 32-bit process makes the break-in thread start at a truncated address, so
# drmingw reports that thread's crash rather than the debuggee's.  This is
# marked as an expected failure, so that it's noticed once fixed.
set (TEST_APPS_JIT_CROSS_ARCH_XFAIL FALSE)
if (TEST_APPS_WINE_VERSION AND
    TEST_APPS_WINE_VERSION VERSION_GREATER_EQUAL 10 AND TEST_APPS_WINE_VERSION VERSION_LESS 11)
    set (TEST_APPS_JIT_CROSS_ARCH_XFAIL TRUE)
endif ()

# Wine turns CTRL_BREAK_EVENT into a SIGQUIT to one thread of every process on
# the console, instead of calling their console control handlers.  But Wine
# also uses SIGQUIT internally to abort threads, so this kills catchsegv's main
# (debug loop) thread outright, while its timer queue threads keep the process
# alive, so catchsegv hangs.  (Without a console, as under ctest, the app merely
# skips itself.)
if (CMAKE_HOST_WIN32)
    set (TEST_APPS_DISABLED)
else ()
    set (TEST_APPS_DISABLED ctrl_break)
endif ()

# Under arm64 Wine, the stack walk of exceptions raised by RaiseException stops
# at kernelbase.dll!RaiseException, short of the app's frames.  These are marked
# as expected failures of the aarch64 apps, so that they're noticed once fixed.
set (TEST_APPS_AARCH64_XFAIL)
if (TEST_APPS_WINE)
    set (TEST_APPS_AARCH64_XFAIL first_chance seh_unhandled)
endif ()

# GCC's LTO, on PE targets, loses the DIEs that the DIEs of the code refer to
# for names: clones and inlined functions lack DW_AT_abstract_origin, so mgwhelp
# names clone_me.constprop.0 from its PE symbol, and most C++ functions lack
# DW_AT_linkage_name, so they're named without their namespace and class.
# These are marked as expected failures of the GCC apps, so that they're
# noticed once fixed.
set (TEST_APPS_GCC_XFAIL
    dwarf_lto/clone
    dwarf_lto/cxx_static
    dwarf_lto/cxx_template
    dwarf_lto/cxx_overload
)

# GCC's LTO omits the frame pointer of a_crash and b_crash for i686, despite
# -fno-omit-frame-pointer, and DbgHelp's stack walk on i686 needs it, unlike
# Wine's, which reads DWARF CFI, so their callers' frames are missing.  These
# are marked as expected failures of the GCC i686 apps on Windows, so that
# they're noticed once fixed.
set (TEST_APPS_GCC_X86_WINDOWS_XFAIL
    dwarf_lto/plain_a
    dwarf_lto/plain_b
)

# What mgwhelp's DWARF lookup doesn't do yet:
# - inlined functions: it reports the line inside them, not their call site;
# - C++ functions: it names them by DW_AT_name, without namespace and class;
# - functions with DW_AT_ranges (GCC -O2's main, split in main and main.cold):
#   no line;
# - line tables with sequences out of address order (GCC's
#   -ffunction-sections): the wrong line;
# - addresses without a function DIE (Clang's -gline-tables-only): no line.
set (TEST_APPS_XFAIL)
foreach (TEST_APPS_XFAIL_APP
         dwarf dwarf_dwarf3 dwarf_dwarf4 dwarf_dwarf5 dwarf_dwarf64 dwarf_g3
         dwarf_gc dwarf_lines dwarf_lto dwarf_O2_dwarf4 dwarf_O2_dwarf5)
    foreach (TEST_APPS_XFAIL_CASE
             inline inline_header inline_nested inline_twice1 inline_twice2
             cxx_method cxx_static cxx_template cxx_overload)
        list (APPEND TEST_APPS_XFAIL ${TEST_APPS_XFAIL_APP}/${TEST_APPS_XFAIL_CASE})
    endforeach ()
endforeach ()
list (APPEND TEST_APPS_GCC_XFAIL
    dwarf_O2_dwarf4/cold
    dwarf_O2_dwarf4/in_main
    dwarf_O2_dwarf5/cold
    dwarf_O2_dwarf5/in_main
    dwarf_gc/clone
    dwarf_gc/cold
    dwarf_gc/in_main
    dwarf_gc/macro
    inline_ranges
)
set (TEST_APPS_CLANG_XFAIL
    dwarf_lines/clone
    dwarf_lines/cold
    dwarf_lines/in_main
    dwarf_lines/macro
    dwarf_lines/plain_a
    dwarf_lines/plain_b
    dwarf_lines/static_leaf
)

if (TEST_APPS AND CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    message (STATUS "Test apps: none run, as there's no CMAKE_CROSSCOMPILING_EMULATOR")
    set (TEST_APPS_DIRS)
else ()
    set (TEST_APPS_DIRS ${TEST_APPS})
endif ()

foreach (TEST_APPS_DIR IN LISTS TEST_APPS_DIRS)
    file (TO_CMAKE_PATH "${TEST_APPS_DIR}" TEST_APPS_DIR)
    get_filename_component (TEST_APPS_DIR "${TEST_APPS_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
    get_filename_component (TEST_APPS_BUILD "${TEST_APPS_DIR}" NAME)

    set (TEST_APPS_MANIFEST "${TEST_APPS_DIR}/apps.json")
    if (NOT EXISTS "${TEST_APPS_MANIFEST}")
        message (SEND_ERROR "Test apps: ${TEST_APPS_MANIFEST} not found")
        continue ()
    endif ()
    set_property (DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TEST_APPS_MANIFEST}")
    file (READ "${TEST_APPS_MANIFEST}" TEST_APPS_JSON)

    string (JSON TEST_APPS_ARCH GET "${TEST_APPS_JSON}" arch)
    if (NOT TEST_APPS_ARCH IN_LIST CATCHSEGV_DEBUGGEE_ARCHES)
        message (STATUS "Test apps: skipping ${TEST_APPS_DIR}, as ${CATCHSEGV_ARCH} catchsegv can't debug ${TEST_APPS_ARCH} apps")
        continue ()
    endif ()
    # Wine's DbgHelp can't read PDBs, so MSVC builds' stack traces would lack
    # symbols.
    string (JSON TEST_APPS_COMPILER_ID GET "${TEST_APPS_JSON}" compiler_id)
    if (TEST_APPS_WINE AND TEST_APPS_COMPILER_ID STREQUAL "MSVC")
        message (STATUS "Test apps: skipping ${TEST_APPS_DIR}, as Wine can't read PDBs")
        continue ()
    endif ()

    message (STATUS "Test apps: ${TEST_APPS_DIR}")
    if (TEST_APPS_ARCH STREQUAL CATCHSEGV_ARCH)
        set (TEST_APPS_CROSS_ARCH FALSE)
    else ()
        set (TEST_APPS_CROSS_ARCH TRUE)
    endif ()

    string (JSON TEST_APPS_COUNT LENGTH "${TEST_APPS_JSON}" apps)
    math (EXPR TEST_APPS_LAST "${TEST_APPS_COUNT} - 1")
    foreach (TEST_APPS_INDEX RANGE ${TEST_APPS_LAST})
        string (JSON TEST_APP_NAME GET "${TEST_APPS_JSON}" apps ${TEST_APPS_INDEX} name)
        string (JSON TEST_APP_EXE GET "${TEST_APPS_JSON}" apps ${TEST_APPS_INDEX} exe)
        string (JSON TEST_APP_SOURCE GET "${TEST_APPS_JSON}" apps ${TEST_APPS_INDEX} source)

        # A source with `// CASE: <name>` annotations is run once per case,
        # as the test apps/<build>/<app>/<case>.
        set (TEST_APP_SOURCE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/apps/${TEST_APP_SOURCE}")
        file (STRINGS "${TEST_APP_SOURCE_PATH}" TEST_APP_CASES REGEX "^// CASE: ")
        list (TRANSFORM TEST_APP_CASES REPLACE "^// CASE: +([^ ]+) *$" "\\1")
        if (NOT TEST_APP_CASES)
            # Not a case name, as those are single words
            set (TEST_APP_CASES "<none>")
        endif ()
        set_property (DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TEST_APP_SOURCE_PATH}")

        foreach (TEST_APP_CASE IN LISTS TEST_APP_CASES)
            if (TEST_APP_CASE STREQUAL "<none>")
                set (TEST_APP_ID "${TEST_APP_NAME}")
                set (TEST_APP_CASE_ARGS)
            else ()
                set (TEST_APP_ID "${TEST_APP_NAME}/${TEST_APP_CASE}")
                set (TEST_APP_CASE_ARGS "--case=${TEST_APP_CASE}")
            endif ()
            set (TEST_NAME "apps/${TEST_APPS_BUILD}/${TEST_APP_ID}")
            add_test (
                NAME ${TEST_NAME}
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/apps/test.py
                    "--emulator=${CMAKE_CROSSCOMPILING_EMULATOR}"
                    ${TEST_APP_CASE_ARGS}
                    $<TARGET_FILE:catchsegv>
                    "${TEST_APPS_DIR}/${TEST_APP_EXE}"
                    "${TEST_APP_SOURCE_PATH}"
            )
            set_tests_properties (${TEST_NAME} PROPERTIES
                SKIP_RETURN_CODE 125
                LABELS apps
            )
            # The lists below name either an app, for all its cases, or one
            # case of it, as <app>/<case>.
            if (TEST_APP_NAME IN_LIST TEST_APPS_DISABLED OR TEST_APP_ID IN_LIST TEST_APPS_DISABLED)
                set_tests_properties (${TEST_NAME} PROPERTIES DISABLED TRUE)
            endif ()
            if (TEST_APPS_ARCH STREQUAL "aarch64" AND
                (TEST_APP_NAME IN_LIST TEST_APPS_AARCH64_XFAIL OR TEST_APP_ID IN_LIST TEST_APPS_AARCH64_XFAIL))
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
            if (TEST_APP_ID IN_LIST TEST_APPS_XFAIL)
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
            if (TEST_APPS_COMPILER_ID STREQUAL "GNU" AND
                (TEST_APP_NAME IN_LIST TEST_APPS_GCC_XFAIL OR TEST_APP_ID IN_LIST TEST_APPS_GCC_XFAIL))
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
            if (TEST_APPS_COMPILER_ID STREQUAL "Clang" AND
                (TEST_APP_NAME IN_LIST TEST_APPS_CLANG_XFAIL OR TEST_APP_ID IN_LIST TEST_APPS_CLANG_XFAIL))
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
            if (TEST_APPS_COMPILER_ID STREQUAL "GNU" AND TEST_APPS_ARCH STREQUAL "x86" AND NOT TEST_APPS_WINE AND
                TEST_APP_ID IN_LIST TEST_APPS_GCC_X86_WINDOWS_XFAIL)
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
        endforeach ()
    endforeach ()

    # The main project's tests which reach inside the debuggee, run with the
    # debuggees built along with the test apps.  Tests of the debugger alone
    # (e.g., its command line or user interface) don't need this.

    string (JSON TEST_APPS_CATCHSEGV_APP ERROR_VARIABLE TEST_APPS_ERROR
        GET "${TEST_APPS_JSON}" helpers test_catchsegv_app)
    if (NOT TEST_APPS_ERROR)
        foreach (CATCHSEGV_TEST IN LISTS CATCHSEGV_APPS_TESTS)
            set (TEST_NAME "apps/${TEST_APPS_BUILD}/test_catchsegv_${CATCHSEGV_TEST}")
            add_test (
                NAME ${TEST_NAME}
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/test_catchsegv.py
                    "--emulator=${CMAKE_CROSSCOMPILING_EMULATOR}"
                    $<TARGET_FILE:catchsegv>
                    "${TEST_APPS_DIR}/${TEST_APPS_CATCHSEGV_APP}"
                    $<TARGET_FILE:test_catchsegv_dmp>
                    ${CATCHSEGV_TEST}
            )
            set_tests_properties (${TEST_NAME} PROPERTIES
                SKIP_RETURN_CODE 77
                LABELS apps
            )
        endforeach ()
    endif ()

    string (JSON TEST_APPS_DRMINGW_CHILD ERROR_VARIABLE TEST_APPS_ERROR
        GET "${TEST_APPS_JSON}" helpers test_drmingw_child)
    if (NOT TEST_APPS_ERROR)
        # JIT attachment (--no-ui), resuming a thread on attach (--tid), and
        # attaching by process name (--name)
        foreach (DRMINGW_MODE no-ui tid name)
            if (DRMINGW_MODE STREQUAL "no-ui")
                set (TEST_NAME "apps/${TEST_APPS_BUILD}/test_drmingw")
            else ()
                set (TEST_NAME "apps/${TEST_APPS_BUILD}/test_drmingw_${DRMINGW_MODE}")
            endif ()
            add_test (
                NAME ${TEST_NAME}
                COMMAND test_drmingw --${DRMINGW_MODE}
                    "${TEST_APPS_DIR}/${TEST_APPS_DRMINGW_CHILD}"
                    $<TARGET_FILE:drmingw>
                WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            )
            set_tests_properties (${TEST_NAME} PROPERTIES LABELS apps)
            if (TEST_APPS_CROSS_ARCH AND TEST_APPS_JIT_CROSS_ARCH_XFAIL)
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
        endforeach ()
    endif ()
endforeach ()
