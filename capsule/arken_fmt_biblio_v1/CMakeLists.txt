cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID biblio
    SOURCES src/common.cpp src/dates.cpp src/csl.cpp src/json.cpp src/latex.cpp src/bibtex_reader.cpp
            src/bibtex_writer.cpp src/ris.cpp src/medline.cpp src/endnote.cpp src/register.cpp
    TESTS tests/biblio_tests.cpp)
