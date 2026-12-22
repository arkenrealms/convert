#include "large_raster.hpp"
#include <cstdlib>
#include <limits>
#include <memory>

namespace {
// PNG IDAT accumulation and inflater capacity growth can exceed the decoded
// surface extent. Keep the ordinary decoder's smaller guard unchanged.
constexpr std::size_t maximumAllocation=arken::image::v1::detail::maximumLargeRasterAllocation;
// Zeroed: a decoder that leaves samples unwritten must not expose heap bytes.
void* Allocate(std::size_t size){return size<=maximumAllocation?std::calloc(1,size):nullptr;}
void* Reallocate(void* pointer,std::size_t size){return size<=maximumAllocation?std::realloc(pointer,size):nullptr;}
}
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 8192
#define STBI_MALLOC(size) Allocate(size)
#define STBI_REALLOC(pointer,size) Reallocate(pointer,size)
#define STBI_FREE(pointer) std::free(pointer)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__) && !defined(__clang__)
// GCC reports a false maybe-uninitialized read of stbi__context fields when it inlines
// stbi__refill_buffer into memory-only loads; the context is fully assigned by stbi__start_mem.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
#include "jpeg_load.hpp"

namespace arken::image::v1::detail {
DecodeResult DecodeLargeRasterPixels(std::span<const std::byte> bytes,std::uint32_t expectedWidth,std::uint32_t expectedHeight,std::uint64_t maximumPixels){
    DecodeResult result;
    if(bytes.size()>static_cast<std::size_t>(std::numeric_limits<int>::max())
        ||!expectedWidth||!expectedHeight||expectedWidth>8192||expectedHeight>8192
        ||std::uint64_t(expectedWidth)*expectedHeight>maximumPixels || maximumPixels>64ull*1024*1024){
        result.issue.code=DecodeError::resource_limit;return result;
    }
    int width=0,height=0,components=0;
    const auto* data=reinterpret_cast<const unsigned char*>(bytes.data());
    const auto size=static_cast<int>(bytes.size());
    const bool jpeg=size>=2&&data[0]==0xff&&data[1]==0xd8;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> pixels(jpeg?load_jpeg_rgba(data,size,&width,&height,&components)
        :stbi_load_from_memory(data,size,&width,&height,&components,4),stbi_image_free);
    if(!pixels){result.issue.code=DecodeError::invalid_layout;return result;}
    if(width!=static_cast<int>(expectedWidth)||height!=static_cast<int>(expectedHeight)){
        result.issue.code=DecodeError::invalid_dimensions;return result;
    }
    result.image.width=expectedWidth;result.image.height=expectedHeight;
    result.image.rgba8.assign(pixels.get(),pixels.get()+std::size_t(expectedWidth)*expectedHeight*4);
    return result;
}
}
