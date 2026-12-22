cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule(ID wavpack
    SOURCES src/wavpack.cpp src/container.cpp src/md5.cpp src/register.cpp
    LINK arken::external_wavpack_v1
    TESTS tests/wavpack_tests.cpp)
if(ARKEN_FORMAT_CAPSULE_TESTS)
    # Manual oracle tool (not a CTest entry): WavPack <-> raw little-endian PCM for tests/oracle.py.
    add_executable(arken-fmt-wavpack-oracle tests/oracle_tool.cpp)
    target_link_libraries(arken-fmt-wavpack-oracle PRIVATE arken_fmt_wavpack_v1)
    target_compile_options(arken-fmt-wavpack-oracle PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
