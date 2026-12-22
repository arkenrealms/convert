cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID texw
    SOURCES src/common.cpp src/latex.cpp src/typst.cpp src/docbook.cpp src/man.cpp src/register.cpp
    TESTS tests/texw_tests.cpp
    TEST_LINK arken::document_extraction_v1)
