cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID binser
    SOURCES src/common.cpp src/msgpack.cpp src/cbor.cpp src/bson.cpp src/register.cpp
    TESTS tests/binser_tests.cpp)
