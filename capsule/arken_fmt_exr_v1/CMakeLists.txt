cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID exr
    SOURCES src/header.cpp src/chunk.cpp src/inflate.cpp src/exr.cpp src/register.cpp
    LINK arken::external_tinyexr_v1 arken::external_stb_image_v1
    TESTS tests/exr_tests.cpp)
