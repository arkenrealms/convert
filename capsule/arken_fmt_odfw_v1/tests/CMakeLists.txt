cmake_minimum_required(VERSION 3.25)
project(ArkenFmtOdfwQualification LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule_standalone()

# Independent oracle: files the test executable writes, read back with the Python standard
# library, and with odfpy, xmllint plus the OASIS schema and LibreOffice when asked to.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(NAME Fmt.odfw.oracle COMMAND Python3::Interpreter -I
        "${CMAKE_CURRENT_LIST_DIR}/odfw_oracle.py" $<TARGET_FILE:arken-fmt-odfw-odfw_tests>
        "${CMAKE_CURRENT_BINARY_DIR}/oracle")
    set_tests_properties(Fmt.odfw.oracle PROPERTIES TIMEOUT 600)
endif()
