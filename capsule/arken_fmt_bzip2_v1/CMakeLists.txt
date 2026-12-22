cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID bzip2
    SOURCES src/bzip2.cpp src/register.cpp
    LINK arken_fmt_tar_v1 arken::external_bzip2_v1
    TESTS tests/bzip2_tests.cpp)
