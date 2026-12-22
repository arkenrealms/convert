cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID pcm
    SOURCES src/core.cpp src/adpcm.cpp src/wave.cpp src/aiff.cpp src/caf.cpp src/raw.cpp src/register.cpp
    TESTS tests/pcm_tests.cpp)
