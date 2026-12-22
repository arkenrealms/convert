cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID shapefile
    SOURCES src/dbf.cpp src/encoding.cpp src/geometry.cpp src/inflate.cpp src/register.cpp src/shapefile.cpp src/zip.cpp
    LINK arken::external_stb_image_v1
    TESTS tests/shapefile_tests.cpp)
