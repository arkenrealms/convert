cmake_minimum_required(VERSION 3.25)
project(ArkenFmtPcmQualification LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule_standalone()
# Independent oracle: FFmpeg in both directions for every variant. Test-only host tools.
find_program(ARKEN_FMT_PCM_PYTHON python3)
find_program(ARKEN_FMT_PCM_FFMPEG ffmpeg)
if(ARKEN_FMT_PCM_PYTHON AND ARKEN_FMT_PCM_FFMPEG)
    add_test(NAME Fmt.pcm.ffmpeg_oracle COMMAND "${ARKEN_FMT_PCM_PYTHON}" -I
        "${CMAKE_CURRENT_LIST_DIR}/ffmpeg_oracle.py" "$<TARGET_FILE:arken-fmt-pcm-pcm_tests>"
        "${ARKEN_FMT_PCM_FFMPEG}" "${CMAKE_CURRENT_BINARY_DIR}/oracle")
    set_tests_properties(Fmt.pcm.ffmpeg_oracle PROPERTIES TIMEOUT 600)
endif()
