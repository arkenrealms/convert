cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID vcard
    SOURCES src/content_line.cpp src/fields.cpp src/vcard.cpp src/ical.cpp src/register.cpp
    TESTS tests/vcard_tests.cpp)
