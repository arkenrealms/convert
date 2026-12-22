cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
foreach(required arken::external_brotli_common_v1 arken::external_brotli_dec_v1 arken::external_brotli_enc_v1)
    if(NOT TARGET ${required})
        message(FATAL_ERROR "arken_fmt_brotli_v1 requires ${required} (recipe brotli-1.1.0-v1).")
    endif()
endforeach()
arken_format_capsule(ID brotli
    SOURCES src/brotli.cpp src/register.cpp
    LINK arken::external_brotli_dec_v1 arken::external_brotli_enc_v1
    TESTS tests/brotli_tests.cpp)
