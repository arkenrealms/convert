cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID svg
    SOURCES src/svg.cpp src/css.cpp src/sanitize.cpp src/gzip.cpp src/register.cpp
    LINK arken::external_lunasvg_v1 arken::external_stb_image_v1
    TESTS tests/svg_tests.cpp)
