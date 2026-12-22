cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID tablemarkup
    SOURCES src/api.cpp src/text.cpp src/html_reader.cpp src/markdown_reader.cpp src/writers.cpp src/register.cpp
    TESTS tests/tablemarkup_tests.cpp)
