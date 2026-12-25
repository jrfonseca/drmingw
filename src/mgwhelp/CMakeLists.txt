if (CMAKE_SIZEOF_VOID_P EQUAL 4 AND CMAKE_C_COMPILER_ID STREQUAL GNU)
    # Build import library separately, to deal with MinGW issues

    add_library (mgwhelp MODULE mgwhelp32exp.def)

    set (MGWHELP_IMPLIB ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libmgwhelp.dll.a)
    add_custom_command (
        OUTPUT ${MGWHELP_IMPLIB}
        COMMAND ${CMAKE_DLLTOOL} --output-lib ${MGWHELP_IMPLIB} --dllname mgwhelp.dll --kill-at --input-def ${CMAKE_CURRENT_SOURCE_DIR}/mgwhelp32imp.def
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/mgwhelp32imp.def
    )
    add_custom_target (libmgwhelp_implib DEPENDS mgwhelp ${MGWHELP_IMPLIB})
    add_library (mgwhelp_implib INTERFACE IMPORTED GLOBAL)
    target_link_libraries (mgwhelp_implib INTERFACE ${MGWHELP_IMPLIB})
    install (FILES ${MGWHELP_IMPLIB} DESTINATION lib)
else ()
    add_library (mgwhelp SHARED mgwhelp64.def)
    add_library (mgwhelp_implib ALIAS mgwhelp)
endif ()

target_sources (mgwhelp PRIVATE
    dwarf_find.cpp
    dwarf_pe.cpp
    dwarf_unwind.cpp
    scan_unwind.cpp
    mgwhelp.cpp
    version.rc
)

target_link_libraries (mgwhelp PRIVATE
    common
    dwarf
    libiberty
    llvm_demangle
    dbghelp
)

set_target_properties (mgwhelp PROPERTIES
    PREFIX ""
)


add_custom_command (
    TARGET mgwhelp
    POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DCMAKE_OBJDUMP=${CMAKE_OBJDUMP} -DTARGET=$<TARGET_FILE:mgwhelp> -P ${CMAKE_SOURCE_DIR}/cmake/CheckDependencies.cmake
    VERBATIM
)


install (TARGETS mgwhelp LIBRARY DESTINATION bin)


# Bundle DbgHelp and SymSrv DLLs
if (WINDBG_FOUND)
    install (
        FILES
            "${WINDBG_DIR}/dbghelp.dll"
            "${WINDBG_DIR}/symsrv.dll"
            "${WINDBG_DIR}/symsrv.yes"
        DESTINATION bin
    )
    if (EXISTS "${WINDBG_DIR}/dbgcore.dll")
        install (
            FILES
                "${WINDBG_DIR}/dbgcore.dll"
            DESTINATION bin
        )
    endif ()

    # Also next to the built binaries, for the tests of test apps with PDBs
    # under Wine (see tests/apps.cmake).  Wine still prefers its builtin
    # DbgHelp, unless WINEDLLOVERRIDES tells it otherwise.  Not symsrv.dll,
    # without which DbgHelp skips the symbol server in the default search path
    # (see InitializeSym), as Wine's DLLs aren't there, and asking for each made
    # every test 0.5 s slower.
    if (CMAKE_CROSSCOMPILING_EMULATOR)
        set (WINDBG_FILES dbghelp.dll)
        if (EXISTS "${WINDBG_DIR}/dbgcore.dll")
            list (APPEND WINDBG_FILES dbgcore.dll)
        endif ()
        set (WINDBG_OUTPUTS)
        foreach (WINDBG_FILE IN LISTS WINDBG_FILES)
            add_custom_command (
                OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${WINDBG_FILE}
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${WINDBG_DIR}/${WINDBG_FILE}" ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${WINDBG_FILE}
                DEPENDS "${WINDBG_DIR}/${WINDBG_FILE}"
                VERBATIM
            )
            list (APPEND WINDBG_OUTPUTS ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${WINDBG_FILE})
        endforeach ()
        add_custom_target (windbg_dlls ALL DEPENDS ${WINDBG_OUTPUTS})
    endif ()
endif ()
