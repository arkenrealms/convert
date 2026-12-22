cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID subtitle2
    SOURCES src/common.cpp src/html.cpp src/cea608.cpp src/sami.cpp src/ebustl.cpp
            src/youtube.cpp src/subviewer.cpp src/register.cpp
    TESTS tests/subtitle2_tests.cpp)
