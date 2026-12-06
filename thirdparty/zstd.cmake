# https://github.com/facebook/zstd/blob/dev/build/cmake/README.md#how-to-use-it-with-cmake-fetchcontent

include (FetchContent)

set (ZSTD_BUILD_STATIC ON)
set (ZSTD_BUILD_SHARED OFF)
set (ZSTD_BUILD_COMPRESSION OFF)
set (ZSTD_LEGACY_SUPPORT OFF)
set (ZSTD_MULTITHREAD_SUPPORT ON)

FetchContent_Declare (
    zstd
    URL "https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz"
    URL_HASH SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR build/cmake
    EXCLUDE_FROM_ALL
)

FetchContent_MakeAvailable (zstd)
