cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
if(NOT TARGET arken::external_stb_image_v1)
    message(FATAL_ERROR "arken_fmt_xcf_v1 requires the resolved stb-image-2.30-v1 package (arken::external_stb_image_v1)")
endif()
arken_format_capsule(ID xcf
    SOURCES src/xcf.cpp src/tiles.cpp src/blend.cpp src/inflate.cpp src/sample.cpp src/register.cpp
    LINK arken::external_stb_image_v1
    TESTS tests/xcf_tests.cpp)
