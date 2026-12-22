cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
# The including project resolves this capsule's external_dependencies first.
if(NOT TARGET arken::external_stb_image_v1)
    message(FATAL_ERROR "arken_fmt_woff_v1 requires the resolved stb-image-2.30-v1 package (arken::external_stb_image_v1)")
endif()
arken_format_capsule(ID woff
    SOURCES src/sfnt.cpp src/woff.cpp src/zlib.cpp src/errors.cpp src/register.cpp
    LINK arken::external_stb_image_v1
    TESTS tests/woff_tests.cpp)
