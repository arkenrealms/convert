cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID subtitle
    SOURCES src/common.cpp src/encoding.cpp src/lines.cpp src/ass.cpp src/ttml.cpp src/xml.cpp
        src/lrc.cpp src/microdvd.cpp src/subtitle.cpp src/register.cpp
    TESTS tests/subtitle_tests.cpp)
