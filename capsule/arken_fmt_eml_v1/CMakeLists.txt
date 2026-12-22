cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID eml
    SOURCES src/text.cpp src/mime.cpp src/html.cpp src/eml.cpp src/mbox.cpp src/register.cpp
    TESTS tests/eml_tests.cpp)
