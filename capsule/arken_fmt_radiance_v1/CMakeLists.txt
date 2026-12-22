cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID radiance
    SOURCES src/decode.cpp src/encode.cpp src/messages.cpp src/register.cpp
    TESTS tests/radiance_tests.cpp)
