if (ENABLE_COVERAGE)
    add_compile_options (--coverage)
    add_link_options (--coverage)
endif ()
if (ENABLE_ASAN)
    add_compile_options (-fsanitize=address)
    add_link_options (-fsanitize=address)

    # The ASan runtime is a DLL, which needs libc++ and libunwind, all in
    # llvm-mingw's <triple>/bin.
    get_filename_component (_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component (_compiler_name "${CMAKE_CXX_COMPILER}" NAME)
    string (REGEX REPLACE "-clang\\+\\+$" "" _triple "${_compiler_name}")
    set (_runtime_dir "${_compiler_dir}/../${_triple}/bin")
    file (GLOB _asan_dlls
        "${_runtime_dir}/libclang_rt.asan_dynamic-*.dll"
        "${_runtime_dir}/libc++.dll"
        "${_runtime_dir}/libunwind.dll"
    )
    list (LENGTH _asan_dlls _count)
    if (NOT _count EQUAL 3)
        message (SEND_ERROR "ASan runtime DLLs not found in ${_runtime_dir}")
    endif ()
    file (COPY ${_asan_dlls} DESTINATION ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
endif ()

include_directories (
    ${CMAKE_CURRENT_SOURCE_DIR}/common
)

add_subdirectory (common)
add_subdirectory (debugger)
add_subdirectory (mgwhelp)
add_subdirectory (drmingw)
add_subdirectory (exchndl)
add_subdirectory (addr2line)
add_subdirectory (catchsegv)
