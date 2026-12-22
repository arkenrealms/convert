#include "detail.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>

// Only stb_image's memory-only inflater is used, with a caller-owned output buffer of a
// fixed size (z_expandable = 0), so it never allocates. Everything else is compiled out.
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
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#elif defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace arken::fmt::avro::detail {
namespace {
constexpr std::array<std::uint32_t, 256> crcTable = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    return table;
}();
std::uint32_t Crc32(Bytes bytes) {
    std::uint32_t c = 0xffffffffu;
    for (const auto b : bytes) c = crcTable[(c ^ std::to_integer<std::uint32_t>(b)) & 0xffu] ^ (c >> 8);
    return c ^ 0xffffffffu;
}
// Python writers strip a zlib stream with data[2:-1], which leaves the first three bytes of
// its Adler-32 after the deflate stream. That trailer (or all four bytes) is accepted when it
// matches the output; any other trailing data is corruption.
bool AdlerTrailer(Bytes trailer, Bytes output) {
    if (trailer.size() != 3 && trailer.size() != 4) return false;
    std::uint32_t a = 1, b = 0;
    for (std::size_t i = 0; i < output.size();) {
        const auto stop = std::min(output.size(), i + 5552); // no 32-bit overflow within 5552 bytes
        for (; i < stop; ++i) { a += std::to_integer<std::uint32_t>(output[i]); b += a; }
        a %= 65'521;
        b %= 65'521;
    }
    const std::uint32_t sum = (b << 16) | a;
    for (std::size_t i = 0; i < trailer.size(); ++i)
        if (std::to_integer<std::uint32_t>(trailer[i]) != ((sum >> (24 - 8 * i)) & 0xff)) return false;
    return true;
}
}

void Decompressor::grow(std::size_t capacity) {
    if (capacity <= capacity_) return;
    output_.reset();
    capacity_ = 0;
    output_ = std::make_unique_for_overwrite<std::byte[]>(capacity);
    capacity_ = capacity;
}

Bytes Decompressor::deflate(Bytes input, std::uint64_t maximum) {
    // The container does not store the decompressed size, so the buffer grows by a factor of
    // four until the stream fits or the bound is reached. One operation writes at most 65535
    // bytes, so a failure further than that from the end of the buffer is corruption.
    constexpr std::size_t slack = 65'536, first = 262'144;
    // The inflater reads ahead and substitutes zero bits at the end of input: eight guard
    // bytes keep that observable (see arken_document_extraction_v1/src/inflate.cpp).
    constexpr std::size_t guard = 8;
    const std::uint64_t bound = std::min<std::uint64_t>(maximum, 1ull << 30);
    input_.assign(input.size() + guard, std::byte{0});
    if (!input.empty()) std::memcpy(input_.data(), input.data(), input.size());
    const std::size_t largest = static_cast<std::size_t>(bound) + 2 * slack;
    grow(std::min(first, largest));
    for (;;) {
        stbi__zbuf z{};
        const auto* begin = reinterpret_cast<const stbi_uc*>(input_.data());
        z.zbuffer = const_cast<stbi_uc*>(begin);
        z.zbuffer_end = z.zbuffer + input_.size();
        const bool ok = stbi__do_zlib(&z, reinterpret_cast<char*>(output_.get()), static_cast<int>(capacity_), 0, 0) != 0;
        const auto produced = static_cast<std::size_t>(z.zout - z.zout_start);
        if (!ok) {
            if (produced + slack < capacity_) Fail(Error::corrupt_data);
            if (capacity_ >= largest) Fail(Error::expansion_limit);
            grow(std::min(capacity_ * 4, largest));
            continue;
        }
        if (produced > bound) Fail(Error::expansion_limit);
        const auto loaded = static_cast<std::uint64_t>(z.zbuffer - begin) * 8;
        if (z.hit_zeof_once || z.num_bits < 0 || loaded < static_cast<std::uint64_t>(z.num_bits)) Fail(Error::corrupt_data);
        const auto consumed = loaded - static_cast<std::uint64_t>(z.num_bits);
        const auto available = static_cast<std::uint64_t>(input.size()) * 8;
        if (consumed > available) Fail(Error::corrupt_data);
        const Bytes result{output_.get(), produced};
        const auto used = static_cast<std::size_t>((consumed + 7) / 8);
        if (used != input.size() && !AdlerTrailer(input.subspan(used), result)) Fail(Error::corrupt_data);
        return result;
    }
}

Bytes Decompressor::snappy(Bytes input, std::uint64_t maximum) {
    if (input.size() < 5) Fail(Error::corrupt_data);
    const auto byte = [&](std::size_t i) { return std::to_integer<std::uint32_t>(input[i]); };
    const std::size_t end = input.size() - 4;
    const std::uint32_t expected = (byte(end) << 24) | (byte(end + 1) << 16) | (byte(end + 2) << 8) | byte(end + 3);
    std::size_t at = 0;
    std::uint64_t length = 0;
    for (unsigned shift = 0;; shift += 7) {
        if (at >= end || shift > 28) Fail(Error::corrupt_data);
        const std::uint64_t b = byte(at++);
        length |= (b & 0x7f) << shift;
        if (!(b & 0x80)) break;
    }
    if (length > 0xffffffffull) Fail(Error::corrupt_data);
    // A copy element yields at most 64 bytes from 2 or more: a larger claim is a lie.
    if (length > static_cast<std::uint64_t>(end) * 32) Fail(Error::corrupt_data);
    if (length > maximum) Fail(Error::expansion_limit);
    const auto size = static_cast<std::size_t>(length);
    grow(std::max<std::size_t>(size, 1));
    auto* out = output_.get();
    std::size_t made = 0;
    while (at < end) {
        const std::uint32_t tag = byte(at++);
        const auto need = [&](std::size_t n) { if (end - at < n) Fail(Error::corrupt_data); };
        std::size_t count = 0, offset = 0;
        if ((tag & 3) == 0) {
            count = tag >> 2;
            if (count >= 60) {
                const std::size_t extra = count - 59;
                need(extra);
                count = 0;
                for (std::size_t i = 0; i < extra; ++i) count |= static_cast<std::size_t>(byte(at + i)) << (8 * i);
                at += extra;
            }
            ++count;
            need(count);
            if (size - made < count) Fail(Error::corrupt_data);
            std::memcpy(out + made, input.data() + at, count);
            at += count;
            made += count;
            continue;
        }
        if ((tag & 3) == 1) {
            need(1);
            count = ((tag >> 2) & 7) + 4;
            offset = ((tag >> 5) << 8) | byte(at);
            at += 1;
        } else {
            const std::size_t width = (tag & 3) == 2 ? 2 : 4;
            need(width);
            count = (tag >> 2) + 1;
            for (std::size_t i = 0; i < width; ++i) offset |= static_cast<std::size_t>(byte(at + i)) << (8 * i);
            at += width;
        }
        if (offset == 0 || offset > made || size - made < count) Fail(Error::corrupt_data);
        for (std::size_t i = 0; i < count; ++i, ++made) out[made] = out[made - offset];
    }
    if (made != size) Fail(Error::corrupt_data);
    const Bytes result{out, size};
    if (Crc32(result) != expected) Fail(Error::checksum_mismatch);
    return result;
}
} // namespace arken::fmt::avro::detail
