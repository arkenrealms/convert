cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID dae
    SOURCES src/xml.cpp src/dae.cpp src/register.cpp
    LINK arken_fmt_mesh_v1
    TESTS tests/dae_tests.cpp
    TEST_LINK arken_fmt_mesh_v1)
