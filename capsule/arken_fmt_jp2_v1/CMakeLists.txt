cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID jp2
    SOURCES src/container.cpp src/codestream.cpp src/decode.cpp src/encode.cpp src/colour.cpp src/register.cpp
    LINK arken::external_openjpeg_v1 arken::external_skcms_v1
    TESTS tests/jp2_tests.cpp
    TEST_LINK arken::external_openjpeg_v1)
