cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID libarchive
    SOURCES src/errors.cpp src/scan.cpp src/read.cpp src/samples.cpp src/register.cpp
    LINK arken_fmt_tar_v1 arken::external_libarchive_v1
    TESTS tests/libarchive_tests.cpp)
# The pinned upstream source tree carries uuencoded archives written by the original tools;
# the tests decode a selection of them in memory.
if(TARGET arken-fmt-libarchive-libarchive_tests)
    get_target_property(_arken_libarchive_source archive_static SOURCE_DIR)
    target_compile_definitions(arken-fmt-libarchive-libarchive_tests PRIVATE
        ARKEN_LIBARCHIVE_TEST_DATA="${_arken_libarchive_source}/libarchive/test")
endif()
