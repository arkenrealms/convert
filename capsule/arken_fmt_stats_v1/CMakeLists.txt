cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID stats
    SOURCES src/stats.cpp src/dates.cpp src/samples.cpp src/register.cpp
    LINK arken::external_readstat_v1
    TESTS tests/stats_tests.cpp)
