cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID xlsxw
    SOURCES src/xlsxw.cpp src/register.cpp
    LINK arken::document_extraction_v1
    TESTS tests/xlsxw_tests.cpp
    TEST_LINK arken::document_extraction_v1)
# Independent oracle: openpyxl reads what the writer wrote. Skipped (exit 77) without openpyxl.
if(ARKEN_FORMAT_CAPSULE_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME Fmt.xlsxw.Oracle COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tests/xlsxw_oracle.py" "$<TARGET_FILE:arken-fmt-xlsxw-xlsxw_tests>")
        set_tests_properties(Fmt.xlsxw.Oracle PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    endif()
endif()
