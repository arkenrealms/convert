cmake_minimum_required(VERSION 3.25)
project(ArkenConvert LANGUAGES C CXX)
enable_testing()
set(ARKEN_SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH "Explicit source root for monorepo qualification")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(BUILD_TESTING OFF)
set(ARKEN_SCHEMA_CPP_V1_RUNTIME_ONLY OFF)
set(ARKEN_IMAGE_CODECS_V1_RASTER_TESTS ON)
# Development qualification of the HEIC and still-AVIF wrappers (handoff: native wrapper before any admission).
# They are reachable only through DecodeImage/EncodeImage(Format::heif/avif); no MCP tool admits them.
set(ARKEN_IMAGE_CODECS_V1_HEIF ON)
include("${ARKEN_SOURCE_ROOT}/capsule/cmake/arken_native_defaults.cmake")
include("${ARKEN_SOURCE_ROOT}/sdk/arken_sdk_dev/cmake/ArkenPinnedNlohmannJson.cmake")
arken_configure_pinned_nlohmann_json()
set(ARKEN_NLOHMANN_TARGET arken_nlohmann_json_header_only)
set(ARKEN_NATIVE_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
include("${ARKEN_SOURCE_ROOT}/sdk/arken_sdk_dev/cmake/ArkenModuleGraph.cmake")
# Every capsule/arken_fmt_*_v1 joins the build, the server and the tests by existing.
include("${ARKEN_SOURCE_ROOT}/sdk/arken_sdk_dev/cmake/ArkenFormatDiscovery.cmake")
arken_discover_format_capsules(root_manifest ROOT_MANIFEST "${CMAKE_CURRENT_LIST_DIR}/lib.manifest.json"
 CAPSULE_ROOT "${ARKEN_SOURCE_ROOT}/capsule" OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/lib.manifest.json")
# Each format capsule's own tests are built and registered unless the caller switches them off
# (-DARKEN_FORMAT_CAPSULE_TESTS=OFF builds the server and its registry-level proofs only).
if(NOT DEFINED ARKEN_FORMAT_CAPSULE_TESTS)
 set(ARKEN_FORMAT_CAPSULE_TESTS ON)
endif()
arken_resolve_enabled_capsules(modules ROOT_MANIFEST "${root_manifest}"
 CAPSULE_ROOT "${ARKEN_SOURCE_ROOT}/capsule" LIB_ROOT "${ARKEN_SOURCE_ROOT}/lib")
foreach(module IN LISTS modules)
 if(module MATCHES "^arken_paid_|cloudflare|^arken_x402_|^arken_codecast_|^arken_file_conversion_service_|^arken_canvas_|^arken_clang_browser_|^arken_live_machine_" OR
    (module MATCHES "^arken_mcp_" AND NOT module STREQUAL "arken_mcp_protocol_v1"))
  message(FATAL_ERROR "Capability-only Convert cannot depend on ${module}")
 endif()
endforeach()
arken_get_resolved_module_manifests(manifests)
include("${ARKEN_SOURCE_ROOT}/sdk/arken_sdk_dev/cmake/ArkenExternalPackageGraph.cmake")
arken_resolve_external_packages(ROOT_MANIFEST "${root_manifest}"
 MODULE_MANIFESTS ${manifests} WORKSPACE_ROOT "${ARKEN_SOURCE_ROOT}")
arken_add_resolved_module_targets(BINARY_ROOT "${CMAKE_CURRENT_BINARY_DIR}/capsules")
arken_add_format_registrations(arken_convert_format_registrations OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(arken_file_conversion_commands_v1 PRIVATE arken_convert_format_registrations)
set_target_properties(arken-convert-commands PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
arken_add_mcp_stdio_checks()
arken_add_native_files_checks()
include("${ARKEN_SOURCE_ROOT}/capsule/arken_file_conversion_v1/cmake/ArkenFileConversionImages.cmake")
arken_add_file_conversion_image_tests()
add_subdirectory("${ARKEN_SOURCE_ROOT}/capsule/arken_file_conversion_commands_v1/tests" "command-tests")
