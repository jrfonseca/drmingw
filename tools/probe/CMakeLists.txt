include (TargetArch)
target_arch (TARGET_ARCH)

# mgwhelp leaves aarch64 walks to DbgHelp
if (TARGET_ARCH MATCHES "^x86")
    add_executable (walkprobe walkprobe.cpp)
    target_include_directories (walkprobe PRIVATE ${CMAKE_SOURCE_DIR}/src/mgwhelp)
    target_link_options (walkprobe PRIVATE -municode)
    target_link_libraries (walkprobe mgwhelp_implib)
endif ()
