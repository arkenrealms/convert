#pragma once
#include "arken_image_codecs_v1/encode.hpp"
#include <vector>
namespace arken::image::v1::detail {
DecodeResult DecodeTiff(std::span<const std::byte>,const DecodeOptions&);
EncodeResult EncodeTiff(std::uint32_t,std::uint32_t,std::span<const std::uint8_t>,std::uint64_t,bool deflate=false);
// What a JPEG interchange stream's own markers say (tiff_jpeg.cpp), found by a
// linear walk that decodes nothing. `rgb`: the three components are RGB-coded
// (no YCbCr transform). `end`: one past EOI, or 0 when the stream has none.
struct TiffJpegInfo {std::uint32_t width=0,height=0;unsigned components=0,scans=0;bool rgb=false;std::size_t end=0;};
DecodeError ScanTiffJpeg(std::span<const std::byte> jpeg,TiffJpegInfo& info);
// Reduces a JPEGTables stream (tag 347, up to 64 KiB) to SOI plus the last
// definition of each table slot (under 3 KiB, no EOI), so that the work repeated
// for every strip or tile does not grow with the declared tables.
DecodeError CompactTiffJpegTables(std::span<const std::byte> tables,std::vector<std::byte>& prefix);
// Private JPEG-only stb_image instantiation (tiff_jpeg.cpp). Decodes one complete
// JPEG interchange stream of exactly width x height with `components` source
// components (1 gray, 3 YCbCr/RGB) into tightly packed 8-bit samples. With three
// components, `rgb` states whether the stream must be RGB-coded (Photometric 2)
// rather than YCbCr-coded (Photometric 6). A stream without EOI is truncated.
DecodeError DecodeTiffJpeg(std::span<const std::byte> jpeg,std::uint32_t width,std::uint32_t height,
    unsigned components,bool rgb,std::vector<std::uint8_t>& samples);
// CCITT Modified Huffman (2), Group 3 (3) and Group 4 (4) in MSB-first bit order
// (tiff_ccitt.cpp): fills height rows of (width+7)/8 bytes, black 1. Throws DecodeError.
void DecodeTiffFax(std::span<const std::byte> encoded,unsigned compression,bool two_dimensional,
    std::uint32_t width,std::uint32_t height,std::span<std::byte> output);
// Private stb_image_write zlib instantiation (tiff_deflate.cpp). Deterministic.
bool CompressTiffZlib(std::span<const std::uint8_t> data,std::vector<std::byte>& output);
}
