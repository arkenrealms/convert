cmake_minimum_required(VERSION 3.25)
add_library(arken_format_contract_v1 INTERFACE)
target_compile_features(arken_format_contract_v1 INTERFACE cxx_std_20)
target_include_directories(arken_format_contract_v1 INTERFACE "${CMAKE_CURRENT_LIST_DIR}/..")
