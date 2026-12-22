cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID ini
    SOURCES src/text.cpp src/ini.cpp src/properties.cpp src/env.cpp src/write.cpp src/register.cpp
    TESTS tests/ini_tests.cpp)
