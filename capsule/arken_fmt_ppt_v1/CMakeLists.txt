cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID ppt
    SOURCES src/ppt.cpp src/sample.cpp src/register.cpp
    LINK arken_fmt_cfb_v1
    TESTS tests/ppt_tests.cpp)
