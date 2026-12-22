cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID sql
    SOURCES src/text.cpp src/lexer.cpp src/values.cpp src/reader.cpp src/writer.cpp src/register.cpp
    TESTS tests/sql_tests.cpp)
