cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID sevenzip
    SOURCES src/errors.cpp src/header.cpp src/graph.cpp src/read.cpp src/write.cpp src/register.cpp
    LINK arken_fmt_tar_v1 arken::external_lzma_sdk_v1
    TESTS tests/sevenzip_tests.cpp)
