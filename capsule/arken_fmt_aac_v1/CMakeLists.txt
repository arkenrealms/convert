cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID aac
    SOURCES src/decode.cpp src/encode.cpp src/text.cpp src/register.cpp
    LINK arken_fmt_mp4_v1 arken::external_fdk_aac_v1
    TESTS tests/aac_tests.cpp tests/aac_oracle_tests.cpp
    TEST_LINK arken_fmt_mp4_v1 arken::external_fdk_aac_v1)
