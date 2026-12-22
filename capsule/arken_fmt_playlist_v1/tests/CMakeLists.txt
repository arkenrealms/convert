cmake_minimum_required(VERSION 3.25)
project(ArkenFmtPlaylistQualification LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule_standalone()

# Independent reference parsers (Python standard library only). A test tool, never a product
# dependency: the entry exists only when the host has Python.
find_program(ARKEN_PLAYLIST_PYTHON NAMES python3)
if(ARKEN_PLAYLIST_PYTHON)
    add_test(NAME Fmt.playlist.oracle
        COMMAND "${ARKEN_PLAYLIST_PYTHON}" -I "${CMAKE_CURRENT_LIST_DIR}/oracle.py"
                "$<TARGET_FILE:arken-fmt-playlist-playlist_tests>")
    set_tests_properties(Fmt.playlist.oracle PROPERTIES TIMEOUT 600)
endif()
