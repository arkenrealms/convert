cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID audiofx
    SOURCES src/audiofx.cpp src/resampler.cpp src/register.cpp
    TESTS tests/audiofx_tests.cpp tests/oracle_tests.cpp
    TEST_LINK arken::fmt_au_v1)
