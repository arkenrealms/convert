cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID epubw
    SOURCES src/epubw.cpp src/text.cpp src/register.cpp
    LINK arken::document_extraction_v1
    TESTS tests/epubw_tests.cpp
    TEST_LINK arken::document_extraction_v1)
# Independent oracle with the Python standard library only (zipfile, ElementTree).
if(ARKEN_FORMAT_CAPSULE_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME Fmt.epubw.oracle COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/epubw_oracle.py" "$<TARGET_FILE:arken-fmt-epubw-epubw_tests>")
        set_tests_properties(Fmt.epubw.oracle PROPERTIES TIMEOUT 600)
    endif()
endif()
