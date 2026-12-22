#include "photographic_raster.hpp"
#include <cerrno>
#include <cstdlib>
#include <limits>

// A private stb_image instantiation whose allocation policy fits 64M pixels, like large_raster.cpp:
// the ordinary decoder's smaller guard stays unchanged and there is no mutable allocator state.
namespace {
constexpr std::size_t maximumAllocation=arken::image::v1::detail::maximumPhotographicAllocation;
void* Allocate(std::size_t size){
    if(size>maximumAllocation){errno=EOVERFLOW;return nullptr;}
    auto* value=std::malloc(size);if(!value&&size)errno=ENOMEM;return value;
}
void* Reallocate(void* pointer,std::size_t size){
    if(size>maximumAllocation){errno=EOVERFLOW;return nullptr;}
    auto* value=std::realloc(pointer,size);if(!value&&size)errno=ENOMEM;return value;
}
}
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 16384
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

namespace arken::image::v1::detail {
static_assert(photographicMaximumDimension==STBI_MAX_DIMENSIONS);
std::uint8_t* LoadPhotographic8(std::span<const std::byte> bytes,int& width,int& height){
    if(bytes.size()>static_cast<std::size_t>(std::numeric_limits<int>::max()))return nullptr;
    int components=0;
    return stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),static_cast<int>(bytes.size()),&width,&height,&components,4);
}
std::uint16_t* LoadPhotographic16(std::span<const std::byte> bytes,int& width,int& height){
    if(bytes.size()>static_cast<std::size_t>(std::numeric_limits<int>::max()))return nullptr;
    int components=0;
    return stbi_load_16_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),static_cast<int>(bytes.size()),&width,&height,&components,4);
}
}
