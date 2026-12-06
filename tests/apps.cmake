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

# These need a real Windows console.
if (CMAKE_HOST_WIN32)
    set (TEST_APPS_DISABLED)
else ()
    set (TEST_APPS_DISABLED ctrl_break ctrl_c unicode)
endif ()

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
    message (STATUS "Test apps: ${TEST_APPS_DIR}")

    string (JSON TEST_APPS_COUNT LENGTH "${TEST_APPS_JSON}" apps)
    math (EXPR TEST_APPS_LAST "${TEST_APPS_COUNT} - 1")
    foreach (TEST_APPS_INDEX RANGE ${TEST_APPS_LAST})
        string (JSON TEST_APP_NAME GET "${TEST_APPS_JSON}" apps ${TEST_APPS_INDEX} name)
        string (JSON TEST_APP_EXE GET "${TEST_APPS_JSON}" apps ${TEST_APPS_INDEX} exe)
        string (JSON TEST_APP_SOURCE GET "${TEST_APPS_JSON}" apps ${TEST_APPS_INDEX} source)

        set (TEST_NAME "apps/${TEST_APPS_BUILD}/${TEST_APP_NAME}")
        add_test (
            NAME ${TEST_NAME}
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/apps/test.py
                "--emulator=${CMAKE_CROSSCOMPILING_EMULATOR}"
                $<TARGET_FILE:catchsegv>
                "${TEST_APPS_DIR}/${TEST_APP_EXE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/apps/${TEST_APP_SOURCE}"
        )
        set_tests_properties (${TEST_NAME} PROPERTIES
            SKIP_RETURN_CODE 125
            LABELS apps
        )
        if (TEST_APP_NAME IN_LIST TEST_APPS_DISABLED)
            set_tests_properties (${TEST_NAME} PROPERTIES DISABLED TRUE)
        endif ()
    endforeach ()
endforeach ()
