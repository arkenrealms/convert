cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID matroska
    SOURCES src/matroska.cpp src/codecs.cpp src/vorbis_bounds.cpp src/inflate.cpp src/minimp3.c src/register.cpp
    LINK arken::external_opus_v1 arken::external_ogg_v1 arken::external_vorbis_v1
         arken::external_flac_v1 arken::external_minimp3_v1 arken::external_stb_image_v1
    TESTS tests/matroska_tests.cpp tests/interop_tests.cpp)
