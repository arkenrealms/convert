cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID officealias
    SOURCES src/package.cpp src/inflate.cpp src/flat.cpp src/decode.cpp src/samples.cpp src/register.cpp
    LINK arken::document_extraction_v1 arken::external_stb_image_v1
    TESTS tests/officealias_tests.cpp
    TEST_LINK arken::document_extraction_v1)
