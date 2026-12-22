cmake_minimum_required(VERSION 3.25)
project(ArkenFmtMeshQualification LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
arken_format_capsule_standalone()
# Not a test: the command-line bridge that oracle.py drives (see NOTES.md).
add_executable(arken-fmt-mesh-convert EXCLUDE_FROM_ALL mesh_convert.cpp)
target_link_libraries(arken-fmt-mesh-convert PRIVATE arken::fmt_mesh_v1)
target_compile_features(arken-fmt-mesh-convert PRIVATE cxx_std_20)
