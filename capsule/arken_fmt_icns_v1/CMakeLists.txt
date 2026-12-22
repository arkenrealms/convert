cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID icns
    SOURCES src/icns.cpp src/register.cpp
    LINK arken::image_codecs_v1
    TESTS tests/icns_tests.cpp
    TEST_LINK arken::image_codecs_v1)
