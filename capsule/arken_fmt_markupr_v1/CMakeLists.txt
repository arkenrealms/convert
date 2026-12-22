cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID markupr
    SOURCES src/markupr.cpp src/common.cpp src/rst.cpp src/rst_inline.cpp src/org.cpp src/mediawiki.cpp
            src/asciidoc.cpp src/asciidoc_inline.cpp src/textile.cpp src/register.cpp
    TESTS tests/markupr_tests.cpp
    TEST_LINK arken::fmt_markupw_v1)
