cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../../sdk/arken_sdk_dev/cmake/ArkenFormatCapsule.cmake")
# The pinned DejaVu faces become constant arrays in the library: the capsule never opens a file.
function(_arken_pdfw_embed_font symbol file out_var)
    get_target_property(directories arken::external_dejavu_fonts_v1 INTERFACE_INCLUDE_DIRECTORIES)
    list(GET directories 0 directory)
    set(source "${directory}/${file}")
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/pdfw_fonts/${symbol}.cpp")
    file(SHA256 "${source}" digest)
    set(stamp "")
    if(EXISTS "${generated}")
        file(STRINGS "${generated}" stamp LIMIT_COUNT 1)
    endif()
    if(NOT stamp STREQUAL "// ${digest}")
        file(READ "${source}" bytes HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
        string(REGEX REPLACE "((0x..,)(0x..,)(0x..,)(0x..,)(0x..,)(0x..,)(0x..,)(0x..,))" "\\1\n" bytes "${bytes}")
        file(WRITE "${generated}" "// ${digest}\n#include <cstddef>\n#include <span>\nnamespace arken::fmt::pdfw::detail {\n"
            "namespace { constexpr unsigned char data[] = {\n${bytes}\n}; }\n"
            "std::span<const unsigned char> ${symbol}() noexcept { return data; }\n}\n")
    endif()
    set(${out_var} "${generated}" PARENT_SCOPE)
endfunction()
_arken_pdfw_embed_font(DejaVuSans DejaVuSans.ttf font_sans)
_arken_pdfw_embed_font(DejaVuSansBold DejaVuSans-Bold.ttf font_bold)
_arken_pdfw_embed_font(DejaVuSansMono DejaVuSansMono.ttf font_mono)
arken_format_capsule(ID pdfw
    SOURCES src/deflate.cpp src/fonts.cpp src/writer.cpp src/image.cpp src/document.cpp src/register.cpp
        ${font_sans} ${font_bold} ${font_mono}
    LINK arken::external_stb_image_v1
    TESTS tests/pdfw_tests.cpp tests/oracle_tests.cpp
    TEST_LINK arken::external_stb_image_v1)
