cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID avcontainers
    SOURCES src/common.cpp src/pcm.cpp src/mpeg_audio.cpp src/minimp3.c
        src/avi.cpp src/flv.cpp src/mpegts.cpp src/mpegps.cpp src/register.cpp
    LINK arken::external_minimp3_v1
    TESTS tests/avcontainers_tests.cpp tests/oracle_tests.cpp)
