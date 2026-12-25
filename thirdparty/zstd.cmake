# zstd is the thirdparty/zstd submodule, pinned to the release tag named in
# .gitmodules. Its CMake build is used as the README suggests for FetchContent:
# https://github.com/facebook/zstd/blob/dev/build/cmake/README.md#how-to-use-it-with-cmake-fetchcontent

if (NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/zstd/build/cmake/CMakeLists.txt)
    message (FATAL_ERROR "thirdparty/zstd is missing: run 'git submodule update --init thirdparty/zstd'")
endif ()

# zstd's cmake_minimum_required predates CMP0077, so without this its
# option()s would clear these variables on a fresh configure
set (CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set (ZSTD_BUILD_STATIC ON)
set (ZSTD_BUILD_SHARED OFF)
set (ZSTD_BUILD_COMPRESSION OFF)
set (ZSTD_LEGACY_SUPPORT OFF)
set (ZSTD_MULTITHREAD_SUPPORT ON)

add_subdirectory (zstd/build/cmake zstd EXCLUDE_FROM_ALL)

install (
    FILES zstd/LICENSE
    DESTINATION doc
    RENAME LICENSE-zstd.txt
)
