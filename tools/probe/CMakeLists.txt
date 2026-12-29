include (TargetArch)
target_arch (TARGET_ARCH)

# Walks i686 programs too, whose symbols may not fit an i686 process
if (TARGET_ARCH STREQUAL "x86_64")
    add_executable (walkprobe walkprobe.cpp)
    target_include_directories (walkprobe PRIVATE ${CMAKE_SOURCE_DIR}/src/mgwhelp)
    target_link_options (walkprobe PRIVATE -municode)
    target_link_libraries (walkprobe mgwhelp_implib)
endif ()
