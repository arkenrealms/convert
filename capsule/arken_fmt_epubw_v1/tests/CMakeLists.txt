cmake_minimum_required(VERSION 3.25)
project(ArkenFmtEpubwQualification LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule_standalone()
# Independent oracle: Python's zipfile, expat and html.parser over books the test executable writes.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME Fmt.epubw.Oracle COMMAND Python3::Interpreter -I
        "${CMAKE_CURRENT_LIST_DIR}/epub_oracle.py" $<TARGET_FILE:arken-fmt-epubw-epubw_tests> "${CMAKE_CURRENT_BINARY_DIR}/oracle")
    set_tests_properties(Fmt.epubw.Oracle PROPERTIES TIMEOUT 600)
endif()
