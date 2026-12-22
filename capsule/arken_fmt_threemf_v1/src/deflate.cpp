#include "zip.hpp"
#include <array>
#include <cstdlib>
#include <cstring>

// Private instantiations of stb_image's zlib inflater, always with a caller-owned output buffer, and of
// stb_image_write's zlib compressor (the same technique as arken_document_extraction_v1/src).
namespace {
// stb_image_write neither checks nor reports a failed allocation. Its blocks are linked into the list
// of the scope that called it: a failure throws and the scope frees every block. The thread-local
// pointer is set only while one compression runs, so no state outlives a call.
struct alignas(std::max_align_t) Block { Block *previous, *next; };
class Scope {
public:
    Scope() : outer_(current) {
        head_.previous = head_.next = &head_;
        current = this;
    }
    ~Scope() {
        while (head_.next != &head_) Free(head_.next + 1);
        current = outer_;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    static void* Resize(void* old, std::size_t size) {
        auto* block = old ? static_cast<Block*>(old) - 1 : nullptr;
        if (block) Unlink(block);
        auto* resized = static_cast<Block*>(std::realloc(block, sizeof(Block) + size));
        if (!resized) {
            if (block) Link(block);
            throw std::bad_alloc();
        }
        Link(resized);
        return resized + 1;
    }
    static void Free(void* old) {
        if (!old) return;
        auto* block = static_cast<Block*>(old) - 1;
        Unlink(block);
        std::free(block);
    }

private:
    static void Link(Block* block) {
        auto& head = current->head_;
        block->previous = &head;
        block->next = head.next;
        head.next->previous = block;
        head.next = block;
    }
    static void Unlink(Block* block) {
        block->previous->next = block->next;
        block->next->previous = block->previous;
    }
    static thread_local Scope* current;
    Block head_{};
    Scope* outer_;
};
thread_local Scope* Scope::current = nullptr;
} // namespace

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
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_MALLOC(size) Scope::Resize(nullptr, std::size_t(size))
#define STBIW_REALLOC(pointer, size) Scope::Resize(pointer, std::size_t(size))
#define STBIW_FREE(pointer) Scope::Free(pointer)
#define STBIW_ASSERT(condition) ((void)0)
#if defined(__GNUC__)
// Vendored code: unused static functions, C-style aggregate initialization and the GCC false positive
// described in arken_image_codecs_v1/src/raster.cpp.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include <stb_image.h>
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::threemf::detail {
std::uint32_t Crc32(std::string_view text) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            auto c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xffffffffu;
    for (const char b : text) c = table[(c ^ static_cast<unsigned char>(b)) & 0xff] ^ (c >> 8);
    return ~c;
}
std::string Inflate(std::string_view compressed, std::size_t expected) {
    const auto corrupt = [] { return Fail("corrupt_package", "A part of the package cannot be decompressed."); };
    // Deflate expands at most 1032:1, so an absurd declared size fails before its allocation.
    if (expected > maximumMemberBytes || expected / 1032 > compressed.size() || compressed.size() > maximumMemberBytes) throw corrupt();
    // The inflater substitutes zero bytes at the end of input; the guard keeps its read-ahead inside
    // real memory. The slack (one maximal match) makes output beyond the declared size visible.
    constexpr std::size_t guard = 8, slack = 259;
    std::vector<stbi_uc> source(compressed.size() + guard, 0);
    if (!compressed.empty()) std::memcpy(source.data(), compressed.data(), compressed.size());
    std::string output(expected + slack, '\0');
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    if (!stbi__do_zlib(&z, output.data(), static_cast<int>(output.size()), 0, 0)
        || static_cast<std::size_t>(z.zout - z.zout_start) != expected || z.hit_zeof_once)
        throw corrupt();
    output.resize(expected);
    return output;
}
std::string Deflate(std::string_view text) {
    if (text.size() > maximumMemberBytes / 2) throw Fail("output_limit", "The converted model is larger than this conversion admits.");
    if (text.empty()) return std::string("\x03\x00", 2);
    // Candidate matches kept per hash bucket. Part of the output format: changing it changes the bytes.
    constexpr int effort = 16;
    const Scope scope;
    int size = 0;
    // The input is only read; stb's signature lacks const.
    auto* data = const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(text.data()));
    const auto* framed = stbi_zlib_compress(data, static_cast<int>(text.size()), &size, effort);
    constexpr int header = 2, trailer = 4; // zlib CMF/FLG and Adler-32
    if (!framed || size <= header + trailer) throw std::bad_alloc();
    return {reinterpret_cast<const char*>(framed) + header, static_cast<std::size_t>(size - header - trailer)};
}
} // namespace arken::fmt::threemf::detail
