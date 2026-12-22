cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID mpa
    SOURCES src/mpa.cpp src/minimp3_l12.c src/register.cpp
    LINK arken::external_minimp3_v1
    TESTS tests/mpa_tests.cpp)
