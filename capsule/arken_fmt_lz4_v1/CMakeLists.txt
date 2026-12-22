cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID lz4
    SOURCES src/decompress.cpp src/compress.cpp src/errors.cpp src/register.cpp
    LINK arken_fmt_tar_v1 arken::external_lz4_v1
    TESTS tests/lz4_tests.cpp)
