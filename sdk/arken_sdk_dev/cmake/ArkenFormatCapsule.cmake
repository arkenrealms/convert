include_guard(GLOBAL)
# One capsule per file format: capsule/arken_fmt_<id>_v1 (see
# capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md for the contract).
#
#   arken_format_capsule(ID <id> SOURCES <files...> [LINK <targets...>]
#                        [TESTS <tests/x_tests.cpp...>] [TEST_LINK <targets...>])
#
# Defines the static library arken_fmt_<id>_v1 (alias arken::fmt_<id>_v1) and, when
# ARKEN_FORMAT_CAPSULE_TESTS is ON, one executable and one CTest entry Fmt.<id>.<name> per
# test source. A test executable run without arguments must run every check and exit 0.
function(arken_format_capsule)
    cmake_parse_arguments(ARG "" "ID" "SOURCES;LINK;TESTS;TEST_LINK" ${ARGN})
    if(NOT ARG_ID OR NOT ARG_SOURCES)
        message(FATAL_ERROR "arken_format_capsule requires ID and SOURCES")
    endif()
    if(NOT ARG_ID MATCHES "^[a-z][a-z0-9_]*$")
        message(FATAL_ERROR "Format capsule id '${ARG_ID}' must match ^[a-z][a-z0-9_]*$")
    endif()
    set(target "arken_fmt_${ARG_ID}_v1")
    add_library(${target} STATIC ${ARG_SOURCES})
    add_library(arken::fmt_${ARG_ID}_v1 ALIAS ${target})
    target_compile_features(${target} PUBLIC cxx_std_20)
    # The capsule root: "arken_fmt_<id>_v1/<header>.hpp", "arken_file_conversion_v1/registry.hpp"
    # and the model headers of the other capsules all resolve from here.
    target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
    if(ARG_LINK)
        target_link_libraries(${target} PRIVATE ${ARG_LINK})
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror -ffp-contract=off)
    endif()
    set_property(GLOBAL APPEND PROPERTY ARKEN_FORMAT_CAPSULE_IDS "${ARG_ID}")
    set_property(GLOBAL APPEND PROPERTY ARKEN_FORMAT_CAPSULE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
    if(ARKEN_FORMAT_CAPSULE_TESTS)
        foreach(test IN LISTS ARG_TESTS)
            get_filename_component(name "${test}" NAME_WE)
            set(executable "arken-fmt-${ARG_ID}-${name}")
            add_executable(${executable} ${test})
            target_link_libraries(${executable} PRIVATE ${target} ${ARG_TEST_LINK})
            target_compile_definitions(${executable} PRIVATE
                ARKEN_FMT_CAPSULE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
            if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
                target_compile_options(${executable} PRIVATE -Wall -Wextra -Wpedantic -Werror)
            endif()
            add_test(NAME Fmt.${ARG_ID}.${name} COMMAND ${executable})
            # Temporary files stay inside the build tree (std::filesystem::temp_directory_path, tempfile).
            file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tmp")
            set_tests_properties(Fmt.${ARG_ID}.${name} PROPERTIES TIMEOUT 600
                ENVIRONMENT "TMPDIR=${CMAKE_CURRENT_BINARY_DIR}/tmp")
        endforeach()
    endif()
endfunction()

# Standalone qualification of one format capsule. Call from
# capsule/arken_fmt_<id>_v1/tests/CMakeLists.txt right after project(); the directory must
# hold lib.manifest.json naming the capsule in private_dependencies.
macro(arken_format_capsule_standalone)
    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
    get_filename_component(_arken_fmt_workspace "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
    set(ARKEN_FORMAT_CAPSULE_TESTS ON)
    set(BUILD_TESTING OFF)
    enable_testing()
    include("${_arken_fmt_workspace}/sdk/arken_sdk_dev/cmake/ArkenModuleGraph.cmake")
    arken_resolve_enabled_capsules(_arken_fmt_modules
        ROOT_MANIFEST "${CMAKE_CURRENT_LIST_DIR}/lib.manifest.json"
        CAPSULE_ROOT "${_arken_fmt_workspace}/capsule")
    arken_get_resolved_module_manifests(_arken_fmt_manifests)
    include("${_arken_fmt_workspace}/sdk/arken_sdk_dev/cmake/ArkenExternalPackageGraph.cmake")
    arken_resolve_external_packages(ROOT_MANIFEST "${CMAKE_CURRENT_LIST_DIR}/lib.manifest.json"
        MODULE_MANIFESTS ${_arken_fmt_manifests} WORKSPACE_ROOT "${_arken_fmt_workspace}")
    arken_add_resolved_module_targets(BINARY_ROOT "${CMAKE_CURRENT_BINARY_DIR}/capsules")
endmacro()
