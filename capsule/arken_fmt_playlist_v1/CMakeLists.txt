cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID playlist
    SOURCES src/text.cpp src/xml.cpp src/lines.cpp src/markup.cpp src/writers.cpp src/register.cpp
    TESTS tests/playlist_tests.cpp)
