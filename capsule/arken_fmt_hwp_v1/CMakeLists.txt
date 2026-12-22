cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID hwp
    SOURCES src/story.cpp src/inflate.cpp src/hwp5.cpp src/zip.cpp src/xml.cpp src/hwpx.cpp src/samples.cpp src/register.cpp
    LINK arken::fmt_cfb_v1 arken::external_stb_image_v1
    TESTS tests/hwp_tests.cpp)
