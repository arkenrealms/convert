cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID geo2
    SOURCES src/tracks.cpp src/tcx.cpp src/fit.cpp src/zip.cpp src/kmz.cpp src/topojson.cpp src/wkt.cpp src/register.cpp
    LINK arken_fmt_geo_v1 arken::external_stb_image_v1
    TESTS tests/geo2_tests.cpp)
