cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID zstd
    SOURCES src/zstd.cpp src/register.cpp
    LINK arken_fmt_tar_v1 arken::external_zstd_v1
    TESTS tests/zstd_tests.cpp)
