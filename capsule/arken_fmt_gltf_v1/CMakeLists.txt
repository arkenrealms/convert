cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID gltf
    SOURCES src/json.cpp src/read.cpp src/write.cpp src/normals.cpp src/register.cpp
    LINK arken::fmt_mesh_v1
    TESTS tests/gltf_tests.cpp
    TEST_LINK arken::fmt_mesh_v1)
