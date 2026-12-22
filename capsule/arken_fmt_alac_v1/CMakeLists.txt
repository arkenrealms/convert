cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID alac
    SOURCES src/decode.cpp src/encode.cpp src/register.cpp
    LINK arken_fmt_mp4_v1 arken::external_alac_v1
    TESTS tests/alac_tests.cpp tests/alac_oracle_tests.cpp
    TEST_LINK arken_fmt_mp4_v1)
