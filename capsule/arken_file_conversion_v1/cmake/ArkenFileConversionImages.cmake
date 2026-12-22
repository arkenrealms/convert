function(arken_add_file_conversion_images)
    if(TARGET arken_file_conversion_images_v1)
        return()
    endif()
    get_filename_component(owner "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(arken_file_conversion_images_v1 STATIC "${owner}/src/image.cpp")
    target_compile_features(arken_file_conversion_images_v1 PUBLIC cxx_std_20)
    target_include_directories(arken_file_conversion_images_v1 PUBLIC "${owner}/..")
    target_link_libraries(arken_file_conversion_images_v1 PUBLIC arken_image_codecs_v1)
endfunction()

# Standalone audio, document/table and markup owners. Their codec capsules must already be
# configured (the standalone component lists them as public dependencies).
function(arken_add_file_conversion_standalone_media)
    if(TARGET arken_file_conversion_audio_v1)
        return()
    endif()
    if(NOT TARGET arken_audio_codecs_v1 OR NOT TARGET arken_document_extraction_v1 OR NOT TARGET arken_markup_conversion_v1)
        message(FATAL_ERROR "Standalone conversion requires arken_audio_codecs_v1, arken_document_extraction_v1 and arken_markup_conversion_v1")
    endif()
    get_filename_component(owner "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(arken_file_conversion_audio_v1 STATIC "${owner}/src/audio.cpp")
    target_link_libraries(arken_file_conversion_audio_v1 PUBLIC arken_file_conversion_images_v1 arken_audio_codecs_v1)
    # Documents (DOCX/RTF/PPTX/ODT/ODP/EPUB) and tables (CSV/TSV/JSON/XLSX/ODS) share the
    # document-extraction capsule.
    add_library(arken_file_conversion_documents_v1 STATIC "${owner}/src/document.cpp" "${owner}/src/table.cpp")
    target_link_libraries(arken_file_conversion_documents_v1 PUBLIC arken_file_conversion_images_v1 arken_document_extraction_v1)
    add_library(arken_file_conversion_markup_v1 STATIC "${owner}/src/markup.cpp")
    target_link_libraries(arken_file_conversion_markup_v1 PUBLIC arken_file_conversion_images_v1 arken_markup_conversion_v1)
    # Format registry: the owners above as built-in formats, per-family limits and the
    # validated assembly of built-ins plus format capsules (formats.hpp).
    add_library(arken_file_conversion_formats_v1 STATIC "${owner}/src/formats.cpp" "${owner}/src/format_sniffers.cpp"
        "${owner}/src/format_samples.cpp")
    target_link_libraries(arken_file_conversion_formats_v1 PUBLIC arken_file_conversion_audio_v1
        arken_file_conversion_documents_v1 arken_file_conversion_markup_v1)
    if(ARKEN_IMAGE_CODECS_V1_HEIF) # Without the decoder the heic and avif formats are not registered.
        target_compile_definitions(arken_file_conversion_formats_v1 PRIVATE ARKEN_IMAGE_HEIF_DECODER=1)
    endif()
    foreach(target IN ITEMS arken_file_conversion_audio_v1 arken_file_conversion_documents_v1 arken_file_conversion_markup_v1
            arken_file_conversion_formats_v1)
        target_compile_features(${target} PUBLIC cxx_std_20)
        target_include_directories(${target} PUBLIC "${owner}/..")
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endforeach()
endfunction()

function(arken_add_file_conversion_image_tests)
    get_filename_component(owner "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_executable(arken-file-conversion-tests "${owner}/tests/image_tests.cpp")
    target_link_libraries(arken-file-conversion-tests PRIVATE arken_file_conversion_images_v1
        arken_nlohmann_json_header_only arken::external_stb_image_v1)
    add_test(NAME FileConversion.Native COMMAND arken-file-conversion-tests)
    add_test(NAME FileConversion.Version COMMAND arken-file-conversion-tests --version --invalid)
    set_tests_properties(FileConversion.Native PROPERTIES TIMEOUT 120)
    set_tests_properties(FileConversion.Version PROPERTIES TIMEOUT 5 PASS_REGULAR_EXPRESSION "r4327")
    if(TARGET arken_file_conversion_audio_v1)
        add_executable(arken-file-conversion-media-tests "${owner}/tests/media_tests.cpp")
        target_link_libraries(arken-file-conversion-media-tests PRIVATE arken_file_conversion_audio_v1
            arken_file_conversion_documents_v1 arken_file_conversion_markup_v1)
        target_compile_options(arken-file-conversion-media-tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
        add_test(NAME FileConversion.Media COMMAND arken-file-conversion-media-tests)
        set_tests_properties(FileConversion.Media PROPERTIES TIMEOUT 120)
    endif()
endfunction()

function(arken_add_browser_image_tests)
    get_filename_component(owner "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_executable(arken-browser-image-profile-tests "${owner}/tests/browser_image_tests.cpp")
    target_link_libraries(arken-browser-image-profile-tests PRIVATE arken_file_conversion_images_v1 arken_digest_v1)
    add_test(NAME BrowserImageProfile.Native COMMAND arken-browser-image-profile-tests)
    add_test(NAME BrowserImageProfile.Version COMMAND arken-browser-image-profile-tests --invalid --version)
    set_tests_properties(BrowserImageProfile.Native PROPERTIES TIMEOUT 180)
    set_tests_properties(BrowserImageProfile.Version PROPERTIES TIMEOUT 5 PASS_REGULAR_EXPRESSION "r6160")
endfunction()
