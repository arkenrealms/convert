cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
foreach(required arken::external_woff2_common_v1 arken::external_woff2_dec_v1 arken::external_woff2_enc_v1)
    if(NOT TARGET ${required})
        message(FATAL_ERROR "arken_fmt_woff2_v1 requires ${required} (recipe woff2-1.0.2-v1).")
    endif()
endforeach()
arken_format_capsule(ID woff2
    SOURCES src/woff2.cpp src/sfnt.cpp src/samples.cpp src/register.cpp
    LINK arken::external_woff2_dec_v1 arken::external_woff2_enc_v1
    TESTS tests/woff2_tests.cpp)
