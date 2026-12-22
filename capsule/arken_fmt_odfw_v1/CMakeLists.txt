cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID odfw
    SOURCES src/package.cpp src/odt.cpp src/ods.cpp src/register.cpp
    LINK arken_document_extraction_v1
    TESTS tests/odfw_tests.cpp
    TEST_LINK arken_document_extraction_v1)
