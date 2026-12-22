cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID comic
    SOURCES src/container.cpp src/tar.cpp src/stb.cpp src/jpeg.cpp src/metadata.cpp src/names.cpp src/raster.cpp
        src/pdf.cpp src/cbz_writer.cpp src/register.cpp
    LINK arken::image_codecs_v1 arken::external_stb_image_v1
    TESTS tests/comic_tests.cpp)
