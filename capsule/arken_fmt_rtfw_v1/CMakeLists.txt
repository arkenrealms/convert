cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
# The library needs only the document model header; the tests re-read every output with
# the built-in extractors of arken_document_extraction_v1.
arken_format_capsule(ID rtfw
    SOURCES src/rtfw.cpp src/register.cpp
    TESTS tests/rtfw_tests.cpp
    TEST_LINK arken::document_extraction_v1)
