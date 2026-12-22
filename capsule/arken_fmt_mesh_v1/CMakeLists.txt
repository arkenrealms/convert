cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID mesh
    SOURCES src/mesh.cpp src/stl.cpp src/obj.cpp src/ply.cpp src/off.cpp src/register.cpp
    TESTS tests/mesh_tests.cpp)
