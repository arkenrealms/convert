#include "detail.hpp"
#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>

// Only stb_image's memory-only inflater is used, always with a fixed caller-owned output buffer
// (z_expandable = 0), exactly as in arken_document_extraction_v1/src/inflate.cpp.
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
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include <stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::parquet::detail {
namespace {
constexpr std::array<std::uint32_t, 256> crcTable = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    return table;
}();
[[noreturn]] void Corrupt() { Raise(Error::corrupt_compressed_data); }

// Size of the gzip member header at the start of `in` (RFC 1952).
std::size_t GzipHeader(Bytes in) {
    if (in.size() < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8 || (in[3] & 0xe0)) Corrupt();
    const auto flags = in[3];
    std::size_t at = 10;
    if (flags & 4) {
        if (in.size() - at < 2) Corrupt();
        const std::size_t extra = in[at] | (std::size_t(in[at + 1]) << 8);
        at += 2;
        if (extra > in.size() - at) Corrupt();
        at += extra;
    }
    for (const int flag : {8, 16}) { // file name, comment
        if (!(flags & flag)) continue;
        while (at < in.size() && in[at]) ++at;
        if (at >= in.size()) Corrupt();
        ++at;
    }
    if (flags & 2) {
        if (in.size() - at < 2) Corrupt();
        if ((Crc32(in.first(at)) & 0xffff) != (in[at] | (std::uint32_t(in[at + 1]) << 8))) Corrupt();
        at += 2;
    }
    return at;
}
} // namespace

std::uint32_t Crc32(Bytes data) noexcept {
    std::uint32_t c = 0xffffffffu;
    for (const auto b : data) c = crcTable[(c ^ b) & 0xff] ^ (c >> 8);
    return ~c;
}
std::string_view CodecName(std::int32_t codec) noexcept {
    constexpr std::string_view names[] = {"UNCOMPRESSED", "SNAPPY", "GZIP", "LZO", "BROTLI", "LZ4", "ZSTD", "LZ4_RAW"};
    return codec >= 0 && codec < 8 ? names[codec] : "UNKNOWN";
}

void DecompressSnappy(Bytes in, std::size_t expected, std::vector<std::uint8_t>& out) {
    std::size_t at = 0;
    std::uint64_t declared = 0;
    if (!Varint(in, at, declared) || declared != expected) Corrupt();
    // The densest element is a three-byte copy of 64 bytes.
    if (expected / 32 > in.size()) Raise(Error::expansion_limit);
    out.resize(expected);
    std::size_t done = 0;
    while (at < in.size()) {
        const auto tag = in[at++];
        std::size_t length = 0, offset = 0;
        const auto need = [&](std::size_t n) { if (in.size() - at < n) Corrupt(); };
        switch (tag & 3) {
            case 0: {
                length = std::size_t(tag >> 2) + 1;
                if (length > 60) {
                    const auto width = length - 60;
                    need(width);
                    length = 0;
                    for (std::size_t i = 0; i < width; ++i) length |= std::size_t(in[at + i]) << (8 * i);
                    ++length;
                    at += width;
                }
                need(length);
                if (length > expected - done) Corrupt();
                std::memcpy(out.data() + done, in.data() + at, length);
                at += length;
                done += length;
                continue;
            }
            case 1:
                need(1);
                length = std::size_t((tag >> 2) & 7) + 4;
                offset = (std::size_t(tag >> 5) << 8) | in[at];
                at += 1;
                break;
            case 2:
                need(2);
                length = std::size_t(tag >> 2) + 1;
                offset = in[at] | (std::size_t(in[at + 1]) << 8);
                at += 2;
                break;
            default:
                need(4);
                length = std::size_t(tag >> 2) + 1;
                offset = Le32(in.data() + at);
                at += 4;
                break;
        }
        if (offset == 0 || offset > done || length > expected - done) Corrupt();
        for (std::size_t i = 0; i < length; ++i, ++done) out[done] = out[done - offset]; // may overlap
    }
    if (done != expected) Corrupt();
}

void DecompressGzip(Bytes in, std::size_t expected, std::vector<std::uint8_t>& out) {
    // The inflater reads ahead and substitutes zero bits at the end of its input; real zero
    // guard bytes keep the consumed bit count observable. Room for one maximal match beyond the
    // declared size keeps its writes inside the buffer without a special last-symbol case.
    constexpr std::size_t guard = 8, slack = 259;
    if (expected / 1040 > in.size()) Raise(Error::expansion_limit); // deflate cannot exceed 1032:1
    if (expected > std::size_t(std::numeric_limits<int>::max()) - slack) Raise(Error::page_limit);
    std::vector<stbi_uc> source(in.size() + guard, 0);
    if (!in.empty()) std::memcpy(source.data(), in.data(), in.size());
    out.assign(expected + slack, 0);
    std::size_t at = 0, done = 0;
    do { // concatenated members are one stream
        at += GzipHeader(in.subspan(at));
        stbi__zbuf z{};
        z.zbuffer = source.data() + at;
        z.zbuffer_end = source.data() + source.size();
        if (!stbi__do_zlib(&z, reinterpret_cast<char*>(out.data() + done), int(out.size() - done), 0, 0)) Corrupt();
        const auto produced = std::size_t(z.zout - z.zout_start);
        if (produced > expected - done || z.hit_zeof_once || z.num_bits < 0) Corrupt();
        const auto loaded = std::size_t(z.zbuffer - (source.data() + at));
        const auto unread = std::size_t(z.num_bits) / 8;
        if (unread > loaded) Corrupt();
        at += loaded - unread;
        if (at > in.size() || in.size() - at < 8) Corrupt();
        if (Le32(in.data() + at) != Crc32(Bytes(out).subspan(done, produced))
            || Le32(in.data() + at + 4) != static_cast<std::uint32_t>(produced)) Corrupt();
        at += 8;
        done += produced;
    } while (at < in.size());
    if (done != expected) Corrupt();
    out.resize(expected);
}
} // namespace arken::fmt::parquet::detail
