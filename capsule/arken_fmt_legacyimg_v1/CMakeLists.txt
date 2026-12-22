cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID legacyimg
    SOURCES src/legacyimg.cpp src/xbm.cpp src/xpm.cpp src/sgi.cpp src/ras.cpp src/wbmp.cpp src/farbfeld.cpp src/register.cpp
    TESTS tests/legacyimg_tests.cpp)
