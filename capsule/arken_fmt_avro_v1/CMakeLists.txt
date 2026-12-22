cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID avro
    SOURCES src/avro.cpp src/schema.cpp src/codec.cpp src/register.cpp
    LINK arken::external_stb_image_v1
    TESTS tests/avro_tests.cpp tests/oracle_tests.cpp)
