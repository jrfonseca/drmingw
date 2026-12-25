add_library (common STATIC
    log.cpp
    minidump.cpp
    symbols.cpp
)

target_link_libraries (common PRIVATE
    psapi
    version
)
