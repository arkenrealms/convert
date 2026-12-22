#include "detail.hpp"
#include <cstdlib>
#include <cstring>

namespace {
// stb_image_write only asserts on a failed reallocation; report it as bad_alloc instead.
void* CheckedAllocate(std::size_t bytes) {
    void* memory = std::malloc(bytes);
    if (!memory) throw std::bad_alloc();
    return memory;
}
void* CheckedReallocate(void* old, std::size_t bytes) {
    void* memory = std::realloc(old, bytes);
    if (!memory) throw std::bad_alloc();
    return memory;
}
}
// Private instantiation: only the zlib compressor is used.
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_MALLOC(size) CheckedAllocate(size)
#define STBIW_REALLOC(memory, size) CheckedReallocate(memory, size)
#define STBIW_FREE(memory) std::free(memory)
#define STBIW_ASSERT(condition) ((void)(condition))
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::pdfw::detail {
std::string Deflate(std::string_view data) {
    if (data.size() >= (std::size_t{1} << 30)) Stop(Error::output_limit);
    // The compressor's stored fallback writes no block at all for empty input; use the
    // canonical empty stream (one fixed-Huffman block holding only the end code).
    if (data.empty()) return std::string("\x78\x9c\x03\x00\x00\x00\x00\x01", 8);
    std::string source(data); // the compressor takes a mutable pointer
    int size = 0;
    const std::unique_ptr<unsigned char, void (*)(void*)> compressed(
        stbi_zlib_compress(reinterpret_cast<unsigned char*>(source.data()), static_cast<int>(source.size()), &size, 8), std::free);
    if (!compressed || size <= 0) throw std::bad_alloc();
    return std::string(reinterpret_cast<const char*>(compressed.get()), static_cast<std::size_t>(size));
}
} // namespace arken::fmt::pdfw::detail
