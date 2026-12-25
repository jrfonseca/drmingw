add_library (debugger STATIC
    debugger.cpp
)

target_include_directories (debugger PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries (debugger PRIVATE
    common
    psapi
)
