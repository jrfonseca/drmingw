cmake_minimum_required (VERSION 3.16)

cmake_policy (SET CMP0091 NEW)  # Enable CMAKE_MSVC_RUNTIME_LIBRARY
if (POLICY CMP0184)
	cmake_policy (SET CMP0184 NEW)  # Enable MSVC_RUNTIME_CHECKS
endif ()
if (POLICY CMP0207)
	cmake_policy (SET CMP0207 NEW)  # file(GET_RUNTIME_DEPENDENCIES) normalizes paths
endif ()

project (drmingw-test-apps)

include (CheckCSourceCompiles)
include (CheckCXXSourceCompiles)

# Put the executables directly in the build directory.  The generator
# expression stops multi-config generators from appending a per-config
# subdirectory.
set (CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<0:>)
unset (CMAKE_LIBRARY_OUTPUT_DIRECTORY)

set (CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/../../cmake)

include (TargetArch)

if (MINGW)
    # Unlike the shipping binaries, the test apps don't need to link the
    # toolchain's runtime libraries (libgcc, libstdc++, libc++, etc.)
    # statically, and linking them dynamically exercises unwinding across, and
    # looking up symbols in, DLLs without debug info, as MinGW apps usually
    # ship them.  So copy the runtime DLLs next to the apps, stripped, so that
    # the apps run on machines without the toolchain, e.g., when downloaded
    # from another CI job.  Copying any which the apps don't need is harmless.
    execute_process (
        COMMAND ${CMAKE_C_COMPILER} -dumpmachine
        OUTPUT_VARIABLE _triple
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    get_filename_component (_compiler_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    # The target prefix of the compiler's name (e.g., x86_64-w64-mingw32),
    # which llvm-mingw names its per-target directories after, whereas
    # -dumpmachine gives x86_64-w64-windows-gnu
    get_filename_component (_compiler_name "${CMAKE_C_COMPILER}" NAME)
    string (REGEX REPLACE "-(gcc|clang|cc)(-.*)?(\\.exe)?$" "" _prefix "${_compiler_name}")
    set (_runtime_dlls)
    foreach (_dll IN ITEMS
        libgcc_s_seh-1.dll libgcc_s_dw2-1.dll libgcc_s_sjlj-1.dll
        libstdc++-6.dll libssp-0.dll libwinpthread-1.dll
        libc++.dll libunwind.dll libomp.dll
    )
        # GCC finds its own runtime DLLs in its library directories, but
        # others ship them in bin directories.
        execute_process (
            COMMAND ${CMAKE_C_COMPILER} -print-file-name=${_dll}
            OUTPUT_VARIABLE _path
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        if (NOT IS_ABSOLUTE "${_path}" OR NOT EXISTS "${_path}")
            foreach (_dir IN ITEMS
                "${_compiler_dir}"
                "${_compiler_dir}/../${_triple}/bin"
                "${_compiler_dir}/../${_prefix}/bin"
            )
                if (EXISTS "${_dir}/${_dll}")
                    set (_path "${_dir}/${_dll}")
                    break ()
                endif ()
            endforeach ()
        endif ()
        if (IS_ABSOLUTE "${_path}" AND EXISTS "${_path}")
            list (APPEND _runtime_dlls "${_path}")
        endif ()
    endforeach ()
    message (STATUS "Runtime DLLs: ${_runtime_dlls}")
    if (NOT CMAKE_STRIP)
        message (SEND_ERROR "strip not found")
    endif ()
    foreach (_path IN LISTS _runtime_dlls)
        # Some toolchains (e.g., Ubuntu's mingw-w64) ship their runtime DLLs
        # with full DWARF, others stripped
        get_filename_component (_dll "${_path}" NAME)
        execute_process (
            COMMAND ${CMAKE_STRIP} --strip-unneeded -o ${CMAKE_BINARY_DIR}/${_dll} ${_path}
            RESULT_VARIABLE _result
        )
        if (NOT _result EQUAL 0)
            message (SEND_ERROR "failed to strip ${_path}")
        endif ()
    endforeach ()
endif ()

if (MSVC)
    # Unlike the shipping binaries, the test apps don't need the static CRT,
    # which makes each app's PDB several MB larger.  So use the CRT DLLs,
    # copied next to the apps, so that they run on machines without Visual
    # Studio, e.g., when downloaded from another CI job.
    set (CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    if (NOT CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "Debug")
        # The test apps are only ever built for Debug
        set (CMAKE_INSTALL_DEBUG_LIBRARIES TRUE)
        set (CMAKE_INSTALL_DEBUG_LIBRARIES_ONLY TRUE)
    endif ()
    set (CMAKE_INSTALL_UCRT_LIBRARIES TRUE)
    set (CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
    include (InstallRequiredSystemLibraries)
    if (NOT CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
        message (SEND_ERROR "CRT DLLs not found")
    endif ()
    file (COPY ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} DESTINATION ${CMAKE_BINARY_DIR})
endif ()

if (MINGW)
    check_c_source_compiles ("#include <windows.h>\nstruct _EXCEPTION_REGISTRATION_RECORD r; int main() { return 0; }" HAVE_EXCEPTION_REGISTRATION_RECORD)
    if (HAVE_EXCEPTION_REGISTRATION_RECORD)
        add_definitions (-DHAVE_EXCEPTION_REGISTRATION_RECORD=1)
    endif ()

    # Adjust warnings
    set (CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Werror=implicit-function-declaration -Werror=missing-prototypes")
    set (CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall")

    # Disable strict aliasing rules
    set (CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fno-strict-aliasing")
    set (CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fno-strict-aliasing")

    # Match MSVC default stack size of 1MB
    # https://msdn.microsoft.com/en-us/library/8cxs58a6.aspx
    set (CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--stack,1048576")

    # Ensure frame-pointer is never omitted on debug builds
    set (CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -fno-omit-frame-pointer")
    set (CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fno-omit-frame-pointer")
    set (CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO} -fno-omit-frame-pointer")
    set (CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} -fno-omit-frame-pointer")
endif ()

# Debug info in PDB files, like MSVC, rather than DWARF, which llvm-mingw can
# also generate.  The apps embed only their PDB's name, not the path it was
# built at, as when apps are moved elsewhere, so DbgHelp must find the PDB next
# to them (https://github.com/jrfonseca/drmingw/issues/91.)  -S strips any
# DWARF, e.g., from the CRT's objects, so that it's not used instead.
option (APPS_PDB "Generate PDB files instead of DWARF (Clang only)" OFF)
if (MSVC)
    set (APPS_DEBUG_INFO pdb)
elseif (APPS_PDB)
    if (NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
        message (FATAL_ERROR "APPS_PDB requires Clang")
    endif ()
    add_compile_options (-gcodeview)
    add_link_options (-Wl,--pdb= -Wl,-S "SHELL:-Xlinker -Xlink=-pdbaltpath:%_PDB%")
    set (APPS_DEBUG_INFO pdb)
else ()
    set (APPS_DEBUG_INFO dwarf)
endif ()

if (MSVC)
    if (CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
        message (STATUS "Using Windows SDK ${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
    endif ()

    # Allows expansion only of functions marked inline, __inline, or
    # __forceinline, or in a C++ member function defined in a class
    # declaration.
    string (REGEX REPLACE "/Ob0" "/Ob1" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
    string (REGEX REPLACE "/Ob0" "/Ob1" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")

    # Adjust warnings
    add_definitions (-D_CRT_SECURE_NO_DEPRECATE -D_CRT_SECURE_NO_WARNINGS)
    add_definitions (-D_SCL_SECURE_NO_DEPRECATE -D_SCL_SECURE_NO_WARNINGS)
    set (CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -W3")
    set (CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -W3")
endif ()

# Enable Data Execution Prevention and Address Space Layout Randomization
if (MSVC)
    set (CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /NXCOMPAT /DYNAMICBASE")
else ()
    set (CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--nxcompat")

    # `--dynamicbase` causes ld segmentation fault with Ubuntu 20.04 MinGW
    # cross compilation toolchain, unless it's paired with
    # `--export-all-symbols`
    set (CMAKE_REQUIRED_LINK_OPTIONS "-Wl,--dynamicbase")
    check_cxx_source_compiles("int main() { return 0; }" HAVE_DYNAMICBASE)
    unset (CMAKE_REQUIRED_LINK_OPTIONS)
    if (HAVE_DYNAMICBASE)
        set (CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--dynamicbase")
    endif ()
endif ()

add_definitions (-DEXIT_SKIP=125)

# The apps, as `<target>:<source>` pairs, for the manifest.
set (APPS)

macro (add_test_executable TARGET)
    add_executable (${ARGV})
    foreach (_source IN ITEMS ${ARGN})
        if (_source MATCHES "\\.(c|cpp)$")
            list (APPEND APPS "${TARGET}:${_source}")
            break ()
        endif ()
    endforeach ()
endmacro ()

add_test_executable (_exit3 _exit3.c)
add_test_executable (abort_console abort_console.c)
add_test_executable (abort_gui WIN32 abort_gui.c)
add_test_executable (access_violation access_violation.c)
add_test_executable (access_violation_cxx access_violation_cxx.cpp)
add_test_executable (assert_console assert_console.c)
add_test_executable (assert_gui WIN32 assert_gui.c)
add_test_executable (ctrl_break ctrl_break.c)
add_test_executable (ctrl_c ctrl_c.c)
add_test_executable (crt_dbg_report_assert_debug crt_dbg_report_assert_debug.c)
add_test_executable (crt_dbg_report_assert_stderr crt_dbg_report_assert_stderr.c)
add_test_executable (crt_dbg_report_assert_wndw crt_dbg_report_assert_wndw.c)
add_test_executable (cxx_exception_handled cxx_exception_handled.cpp)
add_test_executable (cxx_exception_unhandled cxx_exception_unhandled.cpp)
add_test_executable (cxx_inline cxx_inline.cpp)
add_test_executable (debug_break debug_break.c)
add_test_executable (debug_events debug_events.c)
add_test_executable (dialog_box WIN32 dialog_box.c dialog_box_rc.rc)
add_test_executable (dll_relocated dll_relocated.c)
add_test_executable (false false.c)
add_test_executable (fast_fail fast_fail.c)
add_test_executable (first_chance first_chance.c)
add_test_executable (first_chance_cxx first_chance_cxx.cpp)
add_test_executable (infinite_loop infinite_loop.c)
add_test_executable (inline_caller inline_caller.c)
add_test_executable (inline_ranges inline_ranges.c)
add_test_executable (int3 int3.c)
add_test_executable (int_divide_by_zero int_divide_by_zero.c)
add_test_executable (int_overflow int_overflow.c)
add_test_executable (invalid_parameter invalid_parameter.c)
add_test_executable (invoke_watson invoke_watson.c)
add_test_executable (is_debugger_present is_debugger_present.c)
add_test_executable (long_strings long_strings.c)
add_test_executable (message_box WIN32 message_box.c)
add_test_executable (new_handler new_handler.cpp)
add_test_executable (noreturn_end noreturn_end.c)
add_test_executable (nt_assert nt_assert.c)
add_test_executable (output_debug_string_a WIN32 output_debug_string_a.c)
add_test_executable (output_debug_string_w WIN32 output_debug_string_w.c)
add_test_executable (raise_fail_fast_exception raise_fail_fast_exception.c)
add_test_executable (seh_handled seh_handled.c)
add_test_executable (seh_unhandled WIN32 seh_unhandled.c)
add_test_executable (set_thread_description set_thread_description.c)
add_test_executable (set_thread_name set_thread_name.c)
add_test_executable (stack_overflow stack_overflow.c)
add_test_executable (stack_buffer_overflow stack_buffer_overflow.c)
add_test_executable (std_terminate std_terminate.cpp)
add_test_executable (true true.c)
add_test_executable (ud2 ud2.c)
add_test_executable (unicode "unicØde.c")

set_target_properties (unicode PROPERTIES OUTPUT_NAME "unicØde")

# Debuggees for the main project's tests, which drive them themselves, rather
# than run them as test apps.  The main project builds them too.
set (HELPERS
    test_addr2line_app
    test_catchsegv_app
    test_drmingw_child
)
add_executable (test_addr2line_app test_addr2line_app.c)
add_executable (test_catchsegv_app test_catchsegv_app.cpp)
add_executable (test_drmingw_child test_drmingw_child.cpp)
target_link_libraries (test_drmingw_child PRIVATE shell32)

if (MINGW)
    target_compile_options (stack_buffer_overflow PRIVATE -fstack-protector-all)
    target_link_options (stack_buffer_overflow PRIVATE -fstack-protector-all)
    # mingw-w64 v11 and newer provide the stack protector runtime in
    # libmingwex.  Older versions need GCC's libssp, which isn't linked
    # automatically.
    set (CMAKE_REQUIRED_FLAGS -fstack-protector-all)
    check_c_source_compiles ("int main(void) { return 0; }" HAVE_BUILTIN_SSP)
    unset (CMAKE_REQUIRED_FLAGS)
    if (NOT HAVE_BUILTIN_SSP)
        target_link_libraries (stack_buffer_overflow PRIVATE ssp)
    endif ()
endif ()
if (MSVC)
    target_compile_options (stack_buffer_overflow PRIVATE /GS)
endif ()

# MSVC describes inlined calls in PDBs only when optimizing, which runtime
# checks don't allow, and only MSVC_RUNTIME_CHECKS turns them off for one
# target
if (MSVC AND POLICY CMP0184)
    set_target_properties (inline_caller PROPERTIES MSVC_RUNTIME_CHECKS "")
    target_compile_options (inline_caller PRIVATE /O2)
endif ()

# Clang's names for OpenMP tasks, whose DWARF has only a linkage name
if (MINGW AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
    add_test_executable (omp_task omp_task.c)
    target_compile_options (omp_task PRIVATE -fopenmp)
    target_link_options (omp_task PRIVATE -fopenmp)
endif ()

if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options (inline_ranges PRIVATE -O2 -gdwarf-4 -freorder-blocks-and-partition)
endif ()

# Two copies of a DLL with the same preferred base, so that the second gets
# relocated.  ARM64 images can't have bases below 4 GB.
if (CMAKE_SIZEOF_VOID_P EQUAL 8)
    set (DLL_RELOCATED_DLL_BASE 0x180000000)
else ()
    set (DLL_RELOCATED_DLL_BASE 0x10000000)
endif ()
add_library (dll_relocated_dll SHARED dll_relocated_dll.c)
set_target_properties (dll_relocated_dll PROPERTIES PREFIX "")
if (MSVC)
    target_link_options (dll_relocated_dll PRIVATE /BASE:${DLL_RELOCATED_DLL_BASE})
else ()
    target_link_options (dll_relocated_dll PRIVATE -Wl,--image-base,${DLL_RELOCATED_DLL_BASE})
endif ()
target_compile_definitions (dll_relocated PRIVATE DLL_RELOCATED_DLL_BASE=${DLL_RELOCATED_DLL_BASE})
add_custom_command (TARGET dll_relocated_dll POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:dll_relocated_dll> ${CMAKE_BINARY_DIR}/dll_relocated_dll2.dll
    VERBATIM
)
add_dependencies (dll_relocated dll_relocated_dll)

# An executable and two DLLs, one in a subdirectory, whose PDBs are moved next
# to them after linking, so that the paths recorded in them no longer exist,
# and DbgHelp must find them in each module's directory
# (https://github.com/jrfonseca/drmingw/issues/91.)
if (APPS_DEBUG_INFO STREQUAL "pdb")
    add_library (pdb_moved_dll SHARED pdb_moved_dll.c)
    add_library (pdb_moved_sub SHARED pdb_moved_sub.c)
    set_target_properties (pdb_moved_dll pdb_moved_sub PROPERTIES PREFIX "")
    set_target_properties (pdb_moved_sub PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/pdb_moved_sub/$<0:>
    )
    add_test_executable (pdb_moved pdb_moved.c)
    target_link_libraries (pdb_moved PRIVATE pdb_moved_dll)
    add_dependencies (pdb_moved pdb_moved_sub)
    set (_pdb_dir ${CMAKE_BINARY_DIR}/pdb_moved.tmp)
    file (MAKE_DIRECTORY ${_pdb_dir})
    foreach (_target IN ITEMS pdb_moved pdb_moved_dll pdb_moved_sub)
        if (MSVC)
            set_target_properties (${_target} PROPERTIES
                PDB_OUTPUT_DIRECTORY ${_pdb_dir}
                PDB_OUTPUT_DIRECTORY_DEBUG ${_pdb_dir}
            )
        else ()
            # The full path, rather than APPS_PDB's name only
            target_link_options (${_target} PRIVATE
                -Wl,--pdb=${_pdb_dir}/${_target}.pdb
                "SHELL:-Xlinker -Xlink=-pdbaltpath:${_pdb_dir}/${_target}.pdb"
            )
        endif ()
        add_custom_command (TARGET ${_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rename ${_pdb_dir}/${_target}.pdb $<TARGET_FILE_DIR:${_target}>/${_target}.pdb
            VERBATIM
        )
    endforeach ()
endif ()

#
# The dwarf apps: the same sources (see dwarf.c), built with different debug
# information and optimization flags, each of which the toolchain supports.
#

target_arch (TARGET_ARCH)

if (MINGW)
    set (DWARF_SOURCES dwarf.c dwarf_b.c dwarf_cxx.cpp)

    macro (add_dwarf_app SUFFIX)
        string (MAKE_C_IDENTIFIER "HAVE_DWARF${SUFFIX}" _have)
        set (CMAKE_REQUIRED_FLAGS "${ARGN}")
        string (REPLACE ";" " " CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS}")
        check_c_source_compiles ("int main(void) { return 0; }" ${_have})
        unset (CMAKE_REQUIRED_FLAGS)
        if (${_have})
            add_test_executable (dwarf${SUFFIX} ${DWARF_SOURCES})
            set (_flags ${ARGN})
            set (_compile_flags ${_flags})
            list (FILTER _compile_flags EXCLUDE REGEX "^-Wl,")
            target_compile_options (dwarf${SUFFIX} PRIVATE ${_compile_flags})
            target_link_options (dwarf${SUFFIX} PRIVATE ${_flags})
        endif ()
    endmacro ()

    if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
        set (DWARF_O2_FLAGS -O2 -freorder-blocks-and-partition)
    else ()
        set (DWARF_O2_FLAGS -O2)
    endif ()

    add_dwarf_app ("")

    # DWARF for one source and a PDB for the others, as when linking objects
    # that were built elsewhere, such as llvm-mingw's CRT
    if (APPS_PDB)
        add_library (dwarf_pdb_b OBJECT dwarf_b.c)
        set_property (TARGET dwarf_pdb_b PROPERTY COMPILE_OPTIONS "")
        add_test_executable (dwarf_pdb dwarf.c dwarf_cxx.cpp $<TARGET_OBJECTS:dwarf_pdb_b>)
        get_target_property (_link_options dwarf_pdb LINK_OPTIONS)
        list (REMOVE_ITEM _link_options -Wl,-S)
        set_property (TARGET dwarf_pdb PROPERTY LINK_OPTIONS ${_link_options})
    endif ()
endif ()

# The variants differ only in their DWARF, which -Wl,-S strips from PDB builds
if (MINGW AND NOT APPS_PDB)
    add_dwarf_app (_dwarf3 -gdwarf-3)
    add_dwarf_app (_dwarf4 -gdwarf-4)
    add_dwarf_app (_dwarf5 -gdwarf-5)
    add_dwarf_app (_O2_dwarf4 ${DWARF_O2_FLAGS} -gdwarf-4)
    add_dwarf_app (_O2_dwarf5 ${DWARF_O2_FLAGS} -gdwarf-5)
    # Line tables, with only the DIEs inline functions need (Clang) or no
    # local variables (GCC)
    if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_dwarf_app (_lines -g1)
    else ()
        add_dwarf_app (_lines -gline-tables-only)
    endif ()
    # Inlining across compilation units
    add_dwarf_app (_lto -O2 -flto)
    # Discards b_unused(), leaving debug information for code at address 0
    add_dwarf_app (_gc -ffunction-sections -Wl,--gc-sections)
    # The loader must relocate an executable whose preferred base is where
    # KUSER_SHARED_DATA always is, even under Wine, which otherwise loads
    # executables at their preferred base.  Windows relocates all others, as
    # they're built for ASLR, but not those built without it.  dwarf.c checks
    # which of these it got.  Neither is built for arm64: Windows doesn't load
    # arm64 images based below 4 GB, and relocates all of them anyway.
    if (NOT TARGET_ARCH STREQUAL "aarch64")
        add_dwarf_app (_relocated -Wl,--image-base,0x7ffe0000
            -DDWARF_IMAGE_BASE=0x7ffe0000 -DDWARF_RELOCATED=1)
        add_dwarf_app (_fixed -Wl,--disable-dynamicbase -Wl,--image-base,0x10000000
            -DDWARF_IMAGE_BASE=0x10000000 -DDWARF_RELOCATED=0)
    endif ()
    # A compilation unit before the others whose abbreviation has an attribute
    # twice, as GCC 7 emits.  -g0 stops the assembler from describing the
    # file with debug information of its own.
    enable_language (ASM)
    set_source_files_properties (dwarf_dup_attr.S PROPERTIES COMPILE_OPTIONS -g0)
    add_test_executable (dwarf_dup_attr dwarf_dup_attr.S ${DWARF_SOURCES})
    if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # Macro information, which Clang doesn't emit for PE targets
        add_dwarf_app (_g3 -g3)
        if (CMAKE_SIZEOF_VOID_P EQUAL 8)
            add_dwarf_app (_dwarf64 -gdwarf64)
        endif ()
    endif ()
endif ()


#
# Stack walks without frame pointers
#

if (MINGW)
    # Without debug information either, but with the symbol table, for names
    set (UNWIND_NOFP_FLAGS -O2 -fomit-frame-pointer -fno-optimize-sibling-calls
        -fasynchronous-unwind-tables -g0)
    add_test_executable (unwind_nofp unwind_nofp.c)
    target_compile_options (unwind_nofp PRIVATE ${UNWIND_NOFP_FLAGS})
    target_link_options (unwind_nofp PRIVATE -Wl,-S)

    # Nor unwind information, nor a PDB, so walks have to scan the stack
    add_test_executable (unwind_noinfo unwind_nofp.c)
    set_property (TARGET unwind_noinfo PROPERTY COMPILE_OPTIONS -O2 -fomit-frame-pointer
        -fno-optimize-sibling-calls -fno-asynchronous-unwind-tables -fno-unwind-tables -g0)
    set_property (TARGET unwind_noinfo PROPERTY LINK_OPTIONS -Wl,-S)

    # The same with a PDB, which has names, but no frame data for this code
    if (APPS_PDB)
        add_test_executable (unwind_pdb_noinfo unwind_nofp.c)
        set_property (TARGET unwind_pdb_noinfo PROPERTY COMPILE_OPTIONS -O2 -fomit-frame-pointer
            -fno-optimize-sibling-calls -fno-asynchronous-unwind-tables -fno-unwind-tables -g0)
    endif ()
endif ()

# Modules with DWARF and modules with PDBs, whose frames unwind_mixed.c
# interleaves, so in the PDB builds only, where the DWARF ones override the
# directory's options for PDBs
if (APPS_PDB)
    set (UNWIND_MIXED_FLAGS -O2 -fomit-frame-pointer -fno-optimize-sibling-calls)

    macro (unwind_mixed_dwarf TARGET)
        set_property (TARGET ${TARGET} PROPERTY COMPILE_OPTIONS ${UNWIND_MIXED_FLAGS} ${ARGN})
        set_property (TARGET ${TARGET} PROPERTY LINK_OPTIONS "")
    endmacro ()

    add_test_executable (unwind_mixed unwind_mixed.c)
    unwind_mixed_dwarf (unwind_mixed)
    foreach (_dll IN ITEMS dwarf_a dwarf_b pdb_a pdb_b nopdb)
        add_library (unwind_mixed_${_dll} SHARED unwind_mixed_dll.c)
        set_target_properties (unwind_mixed_${_dll} PROPERTIES PREFIX "")
        add_dependencies (unwind_mixed unwind_mixed_${_dll})
    endforeach ()
    # .eh_frame, and only .debug_frame (with .pdata on x86_64)
    unwind_mixed_dwarf (unwind_mixed_dwarf_a -fasynchronous-unwind-tables)
    unwind_mixed_dwarf (unwind_mixed_dwarf_b)
    target_compile_options (unwind_mixed_pdb_a PRIVATE ${UNWIND_MIXED_FLAGS})
    target_compile_options (unwind_mixed_pdb_b PRIVATE ${UNWIND_MIXED_FLAGS})
    # Its debug directory names a PDB, which isn't there
    target_compile_options (unwind_mixed_nopdb PRIVATE ${UNWIND_MIXED_FLAGS})
    add_custom_command (TARGET unwind_mixed_nopdb POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:unwind_mixed_nopdb>/unwind_mixed_nopdb.pdb
        VERBATIM
    )
endif ()


#
# Write a manifest describing these apps, which the main project reads (see
# tests/apps.cmake) to run each app as a test.  Paths are relative (sources to
# this directory, executables to the build directory), so that the build can
# be moved or downloaded elsewhere.
#

set (MANIFEST_APPS "")
foreach (_app IN LISTS APPS)
    string (FIND "${_app}" ":" _pos)
    string (SUBSTRING "${_app}" 0 ${_pos} _target)
    math (EXPR _pos "${_pos} + 1")
    string (SUBSTRING "${_app}" ${_pos} -1 _source)
    get_target_property (_output_name ${_target} OUTPUT_NAME)
    if (NOT _output_name)
        set (_output_name ${_target})
    endif ()
    if (MANIFEST_APPS)
        string (APPEND MANIFEST_APPS ",")
    endif ()
    string (APPEND MANIFEST_APPS "\n    {\"name\": \"${_target}\", \"exe\": \"${_output_name}${CMAKE_EXECUTABLE_SUFFIX}\", \"source\": \"${_source}\"}")
endforeach ()

set (MANIFEST_HELPERS "")
foreach (_target IN LISTS HELPERS)
    if (MANIFEST_HELPERS)
        string (APPEND MANIFEST_HELPERS ",")
    endif ()
    string (APPEND MANIFEST_HELPERS "\n    \"${_target}\": \"${_target}${CMAKE_EXECUTABLE_SUFFIX}\"")
endforeach ()

file (WRITE ${CMAKE_BINARY_DIR}/apps.json.tmp "{
  \"version\": 1,
  \"arch\": \"${TARGET_ARCH}\",
  \"compiler_id\": \"${CMAKE_C_COMPILER_ID}\",
  \"compiler_version\": \"${CMAKE_C_COMPILER_VERSION}\",
  \"build_type\": \"${CMAKE_BUILD_TYPE}\",
  \"debug_info\": \"${APPS_DEBUG_INFO}\",
  \"apps\": [${MANIFEST_APPS}
  ],
  \"helpers\": {${MANIFEST_HELPERS}
  }
}
")
# Only touch the manifest when it changes, as the main project reconfigures
# whenever it does.
configure_file (${CMAKE_BINARY_DIR}/apps.json.tmp ${CMAKE_BINARY_DIR}/apps.json COPYONLY)
