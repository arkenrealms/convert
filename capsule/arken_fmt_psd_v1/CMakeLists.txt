cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID psd
    SOURCES src/psd.cpp src/container.cpp src/colour.cpp src/skcms_profile.cpp src/skcms_transform.cpp src/register.cpp
    LINK arken::external_skcms_v1
    TESTS tests/psd_tests.cpp)
