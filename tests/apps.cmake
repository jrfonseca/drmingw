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

# GCC's LTO, on PE targets, loses the DIEs that the DIEs of the code refer to
# for names: clones and inlined functions lack DW_AT_abstract_origin, so mgwhelp
# names clone_me.constprop.0 from its PE symbol, and most C++ functions lack
# DW_AT_linkage_name, so they're named without their namespace and class.  So
# are static functions with -g1, which leaves out the DIEs of namespaces.
# These are marked as expected failures of the GCC apps, so that they're
# noticed once fixed.
set (TEST_APPS_GCC_XFAIL
    dwarf_lines/cxx_internal
    dwarf_lto/clone
    dwarf_lto/cxx_static
    dwarf_lto/cxx_template
    dwarf_lto/cxx_overload
    dwarf_lto/cxx_internal
)

# Expected failures of the GCC i686 apps with Microsoft's DbgHelp (on Windows,
# or under Wine with WINE_NATIVE_DBGHELP), so that they're noticed once fixed
set (TEST_APPS_GCC_X86_DBGHELP_XFAIL)

# Before Wine 11.16 (4ac0555e), on hosts with 5-level paging, Wine leaves the top
# of the address space free, and MapViewOfFileEx of a view at a base address
# that ends past it returns that address, with nothing mapped.  Microsoft's
# DbgHelp maps parts of PDBs this way, so it faults reading them and drops the
# module, and walks through x86_64 PDB DLLs go wrong.
set (TEST_APPS_WINE_LA57 FALSE)
if (TEST_APPS_WINE_VERSION AND TEST_APPS_WINE_VERSION VERSION_LESS 11.16 AND
    EXISTS /proc/cpuinfo)
    file (STRINGS /proc/cpuinfo _cpu_flags REGEX "^flags.* la57( |$)" LIMIT_COUNT 1)
    if (_cpu_flags)
        set (TEST_APPS_WINE_LA57 TRUE)
    endif ()
endif ()
set (TEST_APPS_WINE_LA57_PDB_X86_64_DISABLED unwind_mixed)

# Only on x86: on x86_64, unwind_noinfo has no .pdata for its own functions,
# so can't dispatch its own exception, as ntdll faults unwinding it before any
# debugger sees the crash; and on ARM64, mgwhelp leaves walks to DbgHelp.
set (TEST_APPS_X86_ONLY unwind_noinfo)

set (TEST_APPS_AEDEBUG_CHILDREN)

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
    # Wine's DbgHelp can't read PDBs, so builds with PDBs need Microsoft's
    # DbgHelp, from WINDBG_DIR, which is copied next to catchsegv, but which
    # Wine only loads when told to.  MSVC builds are still skipped under Wine,
    # as Microsoft's CRT DLLs bring problems of their own there.
    string (JSON TEST_APPS_COMPILER_ID GET "${TEST_APPS_JSON}" compiler_id)
    string (JSON TEST_APPS_DEBUG_INFO ERROR_VARIABLE TEST_APPS_ERROR
        GET "${TEST_APPS_JSON}" debug_info)
    if (TEST_APPS_ERROR)
        # Manifests from before debug_info was added
        if (TEST_APPS_COMPILER_ID STREQUAL "MSVC")
            set (TEST_APPS_DEBUG_INFO pdb)
        else ()
            set (TEST_APPS_DEBUG_INFO dwarf)
        endif ()
    endif ()
    set (TEST_APPS_ENVIRONMENT)
    if (TEST_APPS_WINE AND TEST_APPS_DEBUG_INFO STREQUAL "pdb")
        if (TEST_APPS_COMPILER_ID STREQUAL "MSVC")
            message (STATUS "Test apps: skipping ${TEST_APPS_DIR}, as MSVC apps aren't tested under Wine")
            continue ()
        endif ()
        if (NOT WINDBG_FOUND)
            message (STATUS "Test apps: skipping ${TEST_APPS_DIR}, as Wine's DbgHelp can't read PDBs, and WINDBG_DIR isn't set")
            continue ()
        endif ()
        set (TEST_APPS_ENVIRONMENT "WINEDLLOVERRIDES=string_append:\;dbghelp,dbgcore=n")
    endif ()

    message (STATUS "Test apps: ${TEST_APPS_DIR}")

    # Every x86_64 function that calls has .pdata, but those of unwind_noinfo,
    # which -fno-asynchronous-unwind-tables leaves without
    if (TEST_APPS_ARCH STREQUAL "x86_64")
        file (GLOB TEST_APPS_PE_FILES "${TEST_APPS_DIR}/*.exe" "${TEST_APPS_DIR}/*.dll")
        set (TEST_APPS_NOINFO_FILES ${TEST_APPS_PE_FILES})
        list (FILTER TEST_APPS_PE_FILES EXCLUDE REGEX "/unwind_noinfo\\.exe$")
        list (FILTER TEST_APPS_NOINFO_FILES INCLUDE REGEX "/unwind_noinfo\\.exe$")
        add_test (
            NAME apps/${TEST_APPS_BUILD}/check_pdata
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/check_pdata.py
                --objdump=${CMAKE_OBJDUMP} ${TEST_APPS_PE_FILES}
        )
        set_tests_properties (apps/${TEST_APPS_BUILD}/check_pdata PROPERTIES LABELS apps)
        if (TEST_APPS_NOINFO_FILES)
            add_test (
                NAME apps/${TEST_APPS_BUILD}/check_pdata_noinfo
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/check_pdata.py
                    --objdump=${CMAKE_OBJDUMP} --expect-missing ${TEST_APPS_NOINFO_FILES}
            )
            set_tests_properties (apps/${TEST_APPS_BUILD}/check_pdata_noinfo PROPERTIES
                LABELS apps)
        endif ()
    endif ()
    # The tests of this build
    set (TEST_APPS_BUILD_TESTS)
    if (TEST_APPS_ARCH STREQUAL CATCHSEGV_ARCH)
        set (TEST_APPS_CROSS_ARCH FALSE)
        # exchndl.dll runs inside the app, so only for apps of its own arch
        set (TEST_APPS_EXCHNDL_ARGS "--exchndl=$<TARGET_FILE:exchndl>")
    else ()
        set (TEST_APPS_CROSS_ARCH TRUE)
        set (TEST_APPS_EXCHNDL_ARGS)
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
                    ${TEST_APPS_EXCHNDL_ARGS}
                    $<TARGET_FILE:catchsegv>
                    "${TEST_APPS_DIR}/${TEST_APP_EXE}"
                    "${TEST_APP_SOURCE_PATH}"
            )
            set_tests_properties (${TEST_NAME} PROPERTIES
                SKIP_RETURN_CODE 125
                LABELS apps
            )
            list (APPEND TEST_APPS_BUILD_TESTS ${TEST_NAME})
            # The lists below name either an app, for all its cases, or one
            # case of it, as <app>/<case>.
            if (TEST_APP_NAME IN_LIST TEST_APPS_DISABLED OR TEST_APP_ID IN_LIST TEST_APPS_DISABLED)
                set_tests_properties (${TEST_NAME} PROPERTIES DISABLED TRUE)
            endif ()
            if (NOT TEST_APPS_ARCH STREQUAL "x86" AND TEST_APP_NAME IN_LIST TEST_APPS_X86_ONLY)
                set_tests_properties (${TEST_NAME} PROPERTIES DISABLED TRUE)
            endif ()
            if (TEST_APPS_WINE_LA57 AND TEST_APPS_DEBUG_INFO STREQUAL "pdb" AND
                TEST_APPS_ARCH STREQUAL "x86_64" AND
                TEST_APP_NAME IN_LIST TEST_APPS_WINE_LA57_PDB_X86_64_DISABLED)
                set_tests_properties (${TEST_NAME} PROPERTIES DISABLED TRUE)
            endif ()
            if (TEST_APPS_COMPILER_ID STREQUAL "GNU" AND
                (TEST_APP_NAME IN_LIST TEST_APPS_GCC_XFAIL OR TEST_APP_ID IN_LIST TEST_APPS_GCC_XFAIL))
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
            if (TEST_APPS_COMPILER_ID STREQUAL "GNU" AND TEST_APPS_ARCH STREQUAL "x86" AND
                (NOT TEST_APPS_WINE OR WINE_NATIVE_DBGHELP) AND
                TEST_APP_ID IN_LIST TEST_APPS_GCC_X86_DBGHELP_XFAIL)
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
            list (APPEND TEST_APPS_BUILD_TESTS ${TEST_NAME})
        endforeach ()
    endif ()

    string (JSON TEST_APPS_ADDR2LINE_APP ERROR_VARIABLE TEST_APPS_ERROR
        GET "${TEST_APPS_JSON}" helpers test_addr2line_app)
    if (NOT TEST_APPS_ERROR)
        set (TEST_NAME "apps/${TEST_APPS_BUILD}/test_addr2line")
        add_test (
            NAME ${TEST_NAME}
            COMMAND test_addr2line "${TEST_APPS_DIR}/${TEST_APPS_ADDR2LINE_APP}"
            WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        )
        set_tests_properties (${TEST_NAME} PROPERTIES LABELS apps)
        list (APPEND TEST_APPS_BUILD_TESTS ${TEST_NAME})
    endif ()

    string (JSON TEST_APPS_DRMINGW_CHILD ERROR_VARIABLE TEST_APPS_ERROR
        GET "${TEST_APPS_JSON}" helpers test_drmingw_child)
    if (NOT TEST_APPS_ERROR)
        # Children of another architecture (i.e., x86 under an x86_64 drmingw)
        # for test_drmingw_install to crash with drmingw registered as the
        # AeDebug debugger of the 32-bit registry view.  Not those that need an
        # environment, which a drmingw launched by the system wouldn't get.
        if (TEST_APPS_CROSS_ARCH AND NOT TEST_APPS_JIT_CROSS_ARCH_XFAIL AND
            NOT TEST_APPS_ENVIRONMENT)
            list (APPEND TEST_APPS_AEDEBUG_CHILDREN
                "${TEST_APPS_DIR}/${TEST_APPS_DRMINGW_CHILD}")
        endif ()

        # JIT attachment (--no-ui), with JIT debug info (--jdinfo), resuming a
        # thread on attach (--tid), attaching by process name (--name), and
        # File > Terminate Process (--terminate)
        foreach (DRMINGW_MODE no-ui jdinfo tid name terminate)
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
            list (APPEND TEST_APPS_BUILD_TESTS ${TEST_NAME})
            if (TEST_APPS_CROSS_ARCH AND TEST_APPS_JIT_CROSS_ARCH_XFAIL)
                set_tests_properties (${TEST_NAME} PROPERTIES WILL_FAIL TRUE)
            endif ()
        endforeach ()
    endif ()

    if (TEST_APPS_ENVIRONMENT AND TEST_APPS_BUILD_TESTS)
        set_tests_properties (${TEST_APPS_BUILD_TESTS} PROPERTIES
            ENVIRONMENT_MODIFICATION "${TEST_APPS_ENVIRONMENT}"
        )
    endif ()
endforeach ()
