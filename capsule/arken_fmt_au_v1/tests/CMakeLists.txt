cmake_minimum_required(VERSION 3.25)
project(ArkenFmtAuQualification LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule_standalone()
# Independent oracle: FFmpeg writes every admitted encoding. Test-only host tools.
find_program(ARKEN_FMT_AU_PYTHON python3)
find_program(ARKEN_FMT_AU_FFMPEG ffmpeg)
if(ARKEN_FMT_AU_PYTHON AND ARKEN_FMT_AU_FFMPEG)
    add_test(NAME Fmt.au.ffmpeg_oracle COMMAND "${ARKEN_FMT_AU_PYTHON}" -I
        "${CMAKE_CURRENT_LIST_DIR}/ffmpeg_oracle.py" "$<TARGET_FILE:arken-fmt-au-au_tests>"
        "${ARKEN_FMT_AU_FFMPEG}" "${CMAKE_CURRENT_BINARY_DIR}/oracle")
    set_tests_properties(Fmt.au.ffmpeg_oracle PROPERTIES TIMEOUT 600)
endif()
