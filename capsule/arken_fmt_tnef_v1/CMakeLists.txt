cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID tnef
    SOURCES src/stream.cpp src/text.cpp src/code_pages.cpp src/lzfu.cpp src/html_blocks.cpp
            src/tnef.cpp src/emlx.cpp src/register.cpp
    LINK arken::document_extraction_v1 arken::markup_conversion_v1
    TESTS tests/tnef_tests.cpp)
