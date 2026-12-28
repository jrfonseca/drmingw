include (TargetArch)
target_arch (TARGET_ARCH)

# Reads .pdata, which only x86_64 has among the architectures mgwhelp unwinds
if (TARGET_ARCH STREQUAL "x86_64")
    add_executable (walkprobe walkprobe.cpp)
    target_link_options (walkprobe PRIVATE -municode)
    target_link_libraries (walkprobe mgwhelp_implib)
endif ()
