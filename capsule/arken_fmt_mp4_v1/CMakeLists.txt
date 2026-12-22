cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID mp4
    SOURCES src/demux.cpp src/mux.cpp src/pcm.cpp src/register.cpp
    TESTS tests/mp4_tests.cpp tests/mp4_oracle_tests.cpp)
