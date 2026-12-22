cmake_minimum_required(VERSION 3.25)
project(ArkenFmtXmlQualification LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule_standalone()
# Independent oracle: expat and xml.etree through the Python standard library, plus a
# reference implementation of the mapping. Registered only when the host has Python.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME Fmt.xml.oracle COMMAND "${Python3_EXECUTABLE}" -I
        "${CMAKE_CURRENT_LIST_DIR}/xml_oracle.py" "$<TARGET_FILE:arken-fmt-xml-xml_tests>")
    set_tests_properties(Fmt.xml.oracle PROPERTIES TIMEOUT 600)
endif()
