cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID amr
    SOURCES src/amr.cpp src/narrowband.cpp src/wideband.cpp src/register.cpp
    LINK arken::external_opencore_amrnb_v1 arken::external_opencore_amrwb_v1
    TESTS tests/amr_tests.cpp)
