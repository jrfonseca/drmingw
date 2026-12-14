if (ENABLE_COVERAGE)
    add_compile_options (--coverage)
    add_link_options (--coverage)
endif ()

# Only build what mgwhelp uses, i.e., dwstReadCUs, dwstFreeCUs and
# dwstOfDwarfDebugW.  dwarfstack/mgwhelp/dwarf_pe.c is a fork of
# src/mgwhelp/dwarf_pe.cpp, which provides what dwst-file.c needs from it, so it
# is not built either; to that end src/mgwhelp is on the include path, so
# dwst-file.c's #include "dwarf_pe.h" finds mgwhelp's header instead.
add_library (dwarfstack OBJECT
    dwarfstack/src/dwst-file.c
)

target_compile_definitions (dwarfstack PRIVATE
    DW_TSHASHTYPE=uintptr_t
    LIBDWARF_STATIC
    # Report C++ functions by their mangled names, which mgwhelp demangles
    DWST_LINKAGE_NAME
)

target_compile_definitions (dwarfstack
    PUBLIC
        DWST_STATIC
)

target_link_libraries (dwarfstack PRIVATE
    dwarf
)

target_include_directories (dwarfstack
    PRIVATE
        ${PROJECT_SOURCE_DIR}/src/mgwhelp
    PUBLIC
        dwarfstack/include
)

install (
    FILES dwarfstack/LICENSE.txt
    DESTINATION doc
    RENAME LICENSE-dwarfstack.txt
)
