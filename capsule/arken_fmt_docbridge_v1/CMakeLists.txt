cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID docbridge
    SOURCES src/api.cpp src/html_reader.cpp src/markdown_reader.cpp src/text_reader.cpp src/html_writer.cpp src/register.cpp
    LINK arken::markup_conversion_v1
    TESTS tests/docbridge_tests.cpp)
