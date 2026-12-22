cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID pptxw
    SOURCES src/pptxw.cpp src/parts.cpp src/text.cpp src/register.cpp
    LINK arken::document_extraction_v1
    TESTS tests/pptxw_tests.cpp
    TEST_LINK arken::document_extraction_v1)
# Independent oracle: package structure with the Python standard library, content with
# python-pptx when it is installed. Skipped (exit 77) only without python-pptx.
if(ARKEN_FORMAT_CAPSULE_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME Fmt.pptxw.oracle COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/pptxw_oracle.py" "$<TARGET_FILE:arken-fmt-pptxw-pptxw_tests>")
        set_tests_properties(Fmt.pptxw.oracle PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
    endif()
endif()
