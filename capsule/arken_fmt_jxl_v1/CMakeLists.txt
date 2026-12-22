cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
if(NOT TARGET arken::external_jxl_v1)
    message(FATAL_ERROR "arken_fmt_jxl_v1 requires arken::external_jxl_v1 (recipe libjxl-0.11.2-v1).")
endif()
arken_format_capsule(ID jxl
    SOURCES src/jxl_common.cpp src/jxl_container.cpp src/jxl_decode.cpp src/jxl_encode.cpp src/register.cpp
    LINK arken::external_jxl_v1
    TESTS tests/jxl_tests.cpp
    TEST_LINK arken::external_jxl_v1)
