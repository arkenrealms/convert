cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID gifw
    SOURCES src/gifw.cpp src/quantise.cpp src/register.cpp
    TESTS tests/gifw_tests.cpp tests/oracle_tests.cpp
    TEST_LINK arken::image_codecs_v1)
