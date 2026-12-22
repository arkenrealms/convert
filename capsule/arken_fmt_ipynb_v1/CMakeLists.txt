cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID ipynb
    SOURCES src/notebook.cpp src/markdown.cpp src/convert.cpp src/register.cpp
    TESTS tests/ipynb_tests.cpp)
