cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID toml
    SOURCES src/read.cpp src/write.cpp src/text.cpp src/errors.cpp src/register.cpp
    TESTS tests/toml_tests.cpp)
