cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID tar
    SOURCES src/archive_rules.cpp src/read.cpp src/write.cpp src/stream.cpp src/errors.cpp src/register.cpp
    TESTS tests/tar_tests.cpp)
