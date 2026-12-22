cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID geo
    SOURCES src/json.cpp src/xml.cpp src/geojson.cpp src/flatten.cpp src/kml.cpp src/gpx.cpp src/register.cpp
    TESTS tests/geo_tests.cpp)
