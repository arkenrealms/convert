cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID markupw
    SOURCES src/markupw.cpp src/model.cpp src/rst.cpp src/asciidoc.cpp src/org.cpp src/mediawiki.cpp
            src/textile.cpp src/dokuwiki.cpp src/jira.cpp src/bbcode.cpp src/register.cpp
    TESTS tests/markupw_tests.cpp)
