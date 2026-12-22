#include "filters.hpp"
#include <cstdlib>
#include <cstring>
#include <limits>

// Private instantiation of the pinned stb_image inflater. Its output buffer grows through
// the allocator below, whose block header carries the byte bound, so growth past the bound
// fails inside the inflater and no global state is needed.
namespace {
struct alignas(16) Block { std::size_t capacity; bool exceeded; };
void* BoundedGrow(void* old, std::size_t oldSize, std::size_t newSize) {
    auto* block = static_cast<Block*>(old) - 1;
    if (newSize > block->capacity) { block->exceeded = true; return nullptr; }
    auto* grown = static_cast<Block*>(std::realloc(block, sizeof(Block) + newSize));
    if (!grown) return nullptr;
    std::memset(reinterpret_cast<char*>(grown + 1) + oldSize, 0, newSize - oldSize);
    return grown + 1;
}
}
#define STBI_MALLOC(size) std::malloc(size)
#define STBI_REALLOC(pointer, size) std::realloc(pointer, size)
#define STBI_REALLOC_SIZED(pointer, oldSize, newSize) BoundedGrow(pointer, oldSize, newSize)
#define STBI_FREE(pointer) std::free(pointer)
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::pdf::detail {
FilterStatus Inflate(std::string_view input, std::size_t maximum, std::string& output, std::size_t& total) {
    output.clear();
    total = 0;
    maximum = std::min<std::size_t>(maximum, std::size_t(1) << 30);
    // A stream shorter than a zlib header holds nothing; an empty one is an empty result.
    while (!input.empty() && (input.front() == '\r' || input.front() == '\n')) input.remove_prefix(1);
    if (input.empty()) return FilterStatus::ok;
    if (input.size() > std::size_t(std::numeric_limits<int>::max()) - 16) return FilterStatus::overflow;
    bool header = false;
    if (input.size() >= 2) {
        const unsigned cmf = static_cast<unsigned char>(input[0]), flags = static_cast<unsigned char>(input[1]);
        header = (cmf & 15) == 8 && (cmf >> 4) <= 7 && (cmf * 256 + flags) % 31 == 0 && !(flags & 32);
        // Some writers emit a wrong check value; the method nibble is still conclusive.
        if (!header && (cmf & 15) == 8 && !(flags & 32)) header = true;
    }
    if (header) input.remove_prefix(2);
    std::string source(input);
    const std::size_t start = std::max<std::size_t>(4096, std::min(input.size() * 4, maximum));
    auto* block = static_cast<Block*>(std::calloc(1, sizeof(Block) + start));
    if (!block) throw std::bad_alloc();
    block->capacity = std::max(start, maximum * 2);
    stbi__zbuf z{};
    z.zbuffer = reinterpret_cast<stbi_uc*>(source.data());
    z.zbuffer_end = z.zbuffer + source.size();
    const int ok = stbi__do_zlib(&z, reinterpret_cast<char*>(block + 1), int(start), 1, 0);
    block = reinterpret_cast<Block*>(z.zout_start) - 1;
    const auto produced = std::size_t(z.zout - z.zout_start);
    total = std::size_t(z.zout_end - z.zout_start);
    const bool exceeded = block->exceeded || produced > maximum;
    // Some writers omit the end of the deflate data. When every input byte was used the output
    // is complete as far as it was written: the unused tail of the zero-filled buffer is cut.
    const bool unfinished = !ok && !exceeded && z.zbuffer >= z.zbuffer_end;
    std::size_t size = produced;
    if (unfinished) {
        size = std::min(static_cast<std::size_t>(z.zout_end - z.zout_start), maximum);
        while (size > produced && z.zout_start[size - 1] == '\0') --size;
    }
    if ((ok || unfinished) && !exceeded) {
        try { output.assign(z.zout_start, size); }
        catch (...) { std::free(block); throw; }
    }
    std::free(block);
    if (exceeded) return FilterStatus::overflow;
    if (unfinished && size > 0) return FilterStatus::unfinished;
    return ok ? FilterStatus::ok : FilterStatus::corrupt;
}
} // namespace arken::fmt::pdf::detail
