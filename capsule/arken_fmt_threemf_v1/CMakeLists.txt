cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID threemf
    SOURCES src/xml.cpp src/deflate.cpp src/zip.cpp src/scene.cpp src/threemf.cpp src/amf.cpp src/register.cpp
    LINK arken::fmt_mesh_v1 arken::external_stb_image_v1
    TESTS tests/threemf_tests.cpp
    TEST_LINK arken::fmt_mesh_v1)
