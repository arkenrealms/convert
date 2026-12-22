cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID ora
    SOURCES src/ora.cpp src/package.cpp src/inflate.cpp src/xml.cpp src/gray_profile.cpp src/register.cpp
    LINK arken_image_codecs_v1 arken::external_stb_image_v1
    TESTS tests/ora_tests.cpp tests/oracle_tests.cpp
    TEST_LINK arken_image_codecs_v1)
