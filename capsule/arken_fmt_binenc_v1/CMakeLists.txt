cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID binenc
    SOURCES src/radix.cpp src/ascii85.cpp src/uue.cpp src/pem.cpp src/register.cpp
    TESTS tests/binenc_tests.cpp tests/oracle_tests.cpp)
