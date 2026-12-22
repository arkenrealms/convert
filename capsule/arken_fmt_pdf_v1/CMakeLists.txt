cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID pdf
    SOURCES src/pdf.cpp src/object.cpp src/filters.cpp src/inflate.cpp src/crypto.cpp
        src/font.cpp src/content.cpp src/layout.cpp src/register.cpp
    LINK arken::external_stb_image_v1
    TESTS tests/pdf_tests.cpp)
