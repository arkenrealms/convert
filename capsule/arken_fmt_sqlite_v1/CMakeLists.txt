cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
if(NOT TARGET arken::external_sqlite_v1)
    message(FATAL_ERROR "arken_fmt_sqlite_v1 requires the resolved sqlite-3.50.3-v1 package (arken::external_sqlite_v1)")
endif()
arken_format_capsule(ID sqlite
    SOURCES src/sqlite.cpp src/engine.cpp src/register.cpp
    LINK arken::external_sqlite_v1
    TESTS tests/sqlite_tests.cpp)
