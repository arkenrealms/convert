cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID gzip
    SOURCES src/gzip.cpp src/register.cpp
    LINK arken_fmt_tar_v1 arken::external_zlib_v1
    TESTS tests/gzip_tests.cpp)
