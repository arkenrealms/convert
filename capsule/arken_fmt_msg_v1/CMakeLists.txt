cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID msg
    SOURCES src/msg.cpp src/text.cpp src/html.cpp src/rtf.cpp src/compound_writer.cpp src/register.cpp
    LINK arken_fmt_cfb_v1 arken_markup_conversion_v1
    TESTS tests/msg_tests.cpp
    TEST_LINK arken_fmt_cfb_v1)
