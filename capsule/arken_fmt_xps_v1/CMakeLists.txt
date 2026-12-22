cmake_minimum_required(VERSION 3.25)
if(NOT TARGET arken::external_stb_image_v1)
    message(FATAL_ERROR "arken_fmt_xps_v1 requires the resolved stb-image-2.30-v1 package (arken::external_stb_image_v1)")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID xps
    SOURCES src/container.cpp src/font.cpp src/inflate.cpp src/layout.cpp src/page.cpp src/register.cpp src/xml.cpp src/xps.cpp
    LINK arken::external_stb_image_v1
    TESTS tests/xps_tests.cpp
    TEST_LINK arken::external_stb_image_v1)
