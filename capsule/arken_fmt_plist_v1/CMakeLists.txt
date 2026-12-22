cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID plist
    SOURCES src/common.cpp src/read_xml.cpp src/read_binary.cpp src/write.cpp src/register.cpp
    TESTS tests/plist_tests.cpp)
