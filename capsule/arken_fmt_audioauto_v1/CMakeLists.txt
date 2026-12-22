cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID audioauto
    SOURCES src/register.cpp
    LINK arken_audio_codecs_v1 arken_fmt_audiofx_v1 arken_fmt_amr_v1
    TESTS tests/audioauto_tests.cpp
    TEST_LINK arken_audio_codecs_v1 arken_fmt_audiofx_v1 arken_fmt_amr_v1)
