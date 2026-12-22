#include "internal.hpp"
// Everything tinyexr.h includes, so that including it inside a namespace below is well formed.
#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <float.h>
#include <limits>
#include <math.h>
#include <set>
#include <sstream>
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>
#if defined(__linux__) || defined(__unix__) || defined(__APPLE__)
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// Only tinyexr's chunk codec primitives are called, never its file parser or public API. Those
// stay in this object because the header declares them extern "C"; the two zlib entry points
// they would use are renamed and refuse, so nothing binds to another copy of stb by accident.
#define stbi_zlib_decode_buffer arken_fmt_exr_v1_unused_inflate
#define stbi_zlib_compress arken_fmt_exr_v1_unused_deflate
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#define TINYEXR_IMPLEMENTATION
namespace {
#include <tinyexr.h>
}
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

extern "C" int arken_fmt_exr_v1_unused_inflate(char*, int, const char*, int) { return -1; }
extern "C" unsigned char* arken_fmt_exr_v1_unused_deflate(unsigned char*, int, int*, int) { return nullptr; }

static_assert(std::endian::native == std::endian::little, "tinyexr's PIZ codec and this capsule need a little-endian host");

namespace arken::fmt::exr::detail {
namespace codec = ::tinyexr;
namespace {
[[noreturn]] void Corrupt(const char* method) {
    Reject(Error::corrupt_data, std::string("The EXR file is damaged: a ") + method + " chunk does not decompress.");
}
std::uint32_t Le32(const std::uint8_t* p) noexcept {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

// The byte predictor and the even/odd byte split shared by RLE, ZIPS and ZIP.
void Unpredict(std::vector<std::uint8_t>& coded, std::vector<std::uint8_t>& raw) {
    for (std::size_t i = 1; i < coded.size(); ++i) coded[i] = static_cast<std::uint8_t>(coded[i - 1] + coded[i] - 128);
    raw.resize(coded.size());
    const std::size_t half = (coded.size() + 1) / 2;
    for (std::size_t i = 0; i < coded.size(); ++i) raw[i] = coded[(i & 1) ? half + i / 2 : i / 2];
}

struct Code { std::uint32_t symbol = 0, length = 0; };
// The packed code lengths of the symbols first..last: 6 bits each, 59 to 62 for a run of 2 to 5
// unused symbols, 63 and 8 more bits for 6 to 261. Only used symbols are kept, so the work
// follows the bytes stored and not the 65537 possible symbols (files can hold many tiny tiles).
bool UnpackLengths(Raw body, std::uint32_t first, std::uint32_t last, std::vector<Code>& codes, std::size_t& consumed) {
    std::size_t at = 0;
    std::uint32_t held = 0, heldBits = 0;
    const auto take = [&](std::uint32_t count, std::uint32_t& value) {
        while (heldBits < count) {
            if (at == body.size()) return false;
            held = ((held & 0xffff) << 8) | body[at++];
            heldBits += 8;
        }
        heldBits -= count;
        value = (held >> heldBits) & ((1u << count) - 1);
        return true;
    };
    for (std::uint32_t symbol = first; symbol <= last;) {
        std::uint32_t length = 0, run = 1;
        if (!take(6, length)) return false;
        if (length == 63) {
            if (!take(8, run)) return false;
            run += 6;
        } else if (length >= 59) run = length - 57;
        else if (length) codes.push_back(Code{symbol, length});
        if (run > last + 1 - symbol) return false;
        symbol += run;
    }
    consumed = at;
    return true;
}

// PIZ entropy stage, first-party because tinyexr's decoder ignores its own failures, searches
// long codes linearly and sets up tables for every possible symbol in each chunk.
bool DecodeHuffman(Raw input, std::vector<std::uint16_t>& output) {
    constexpr std::uint32_t symbols = codec::HUF_ENCSIZE;
    constexpr int shortBits = 14;
    if (input.size() < 20) return false;
    const auto first = Le32(input.data()), last = Le32(input.data() + 4), bits = Le32(input.data() + 12);
    if (first >= symbols || last >= symbols || first > last) return false;
    const auto body = input.subspan(20);
    std::vector<std::uint8_t> padded(body.size() + 16, 0);
    std::copy(body.begin(), body.end(), padded.begin());
    std::vector<Code> codes;
    std::size_t tableBytes = 0;
    if (!UnpackLengths(body, first, last, codes, tableBytes)) return false;
    if (bits > 8 * std::uint64_t(body.size() - tableBytes)) return false;

    std::vector<Code> table(std::size_t(1) << shortBits);
    std::uint64_t firstCode[59] = {}, nextCode[59] = {};
    std::uint32_t counts[59] = {}, starts[60] = {};
    for (const auto& [symbol, length] : codes) ++counts[length];
    // Canonical: the longest codes start at 0, and codes of one length are consecutive.
    for (int length = 57; length >= 1; --length) firstCode[length] = (firstCode[length + 1] + counts[length + 1]) >> 1;
    std::copy(std::begin(firstCode), std::end(firstCode), std::begin(nextCode));
    for (const auto& [symbol, length] : codes) {
        const auto code = nextCode[length]++;
        if (code >> length) return false;
        if (length <= shortBits) {
            const auto from = static_cast<std::size_t>(code << (shortBits - length));
            std::fill_n(table.begin() + static_cast<std::ptrdiff_t>(from), std::size_t(1) << (shortBits - length), Code{symbol, length});
        }
    }
    for (int length = 1; length <= 58; ++length) starts[length + 1] = starts[length] + counts[length];
    std::vector<std::uint32_t> ordered(starts[59]);
    {
        std::uint32_t next[60];
        std::copy(std::begin(starts), std::end(starts), std::begin(next));
        for (const auto& [symbol, length] : codes) ordered[next[length]++] = symbol;
    }
    const std::uint8_t* stream = padded.data() + tableBytes; // at least 16 zero bytes follow it
    std::uint64_t position = 0;
    std::size_t produced = 0;
    while (position < bits) {
        const auto* p = stream + position / 8;
        const auto shift = static_cast<unsigned>(position % 8);
        std::uint64_t window = 0;
        for (int i = 0; i < 8; ++i) window = (window << 8) | p[i];
        if (shift) window = (window << shift) | (std::uint64_t(p[8]) >> (8 - shift));
        auto entry = table[static_cast<std::size_t>(window >> (64 - shortBits))];
        if (entry.length == 0) {
            for (std::uint32_t length = shortBits + 1; length <= 58; ++length) {
                const auto code = window >> (64 - length);
                if (counts[length] && code >= firstCode[length] && code - firstCode[length] < counts[length]) {
                    entry = Code{ordered[starts[length] + static_cast<std::uint32_t>(code - firstCode[length])], length};
                    break;
                }
            }
            if (entry.length == 0) return false;
        }
        position += entry.length;
        if (position > bits) return false;
        if (entry.symbol != last) {
            if (produced == output.size()) return false;
            output[produced++] = static_cast<std::uint16_t>(entry.symbol);
            continue;
        }
        // The largest symbol means "repeat the previous value", with an 8-bit count.
        if (position + 8 > bits || produced == 0) return false;
        const auto* q = stream + position / 8;
        const auto count = static_cast<std::uint8_t>(((std::uint32_t(q[0]) << 8) | q[1]) >> (8 - position % 8));
        position += 8;
        if (count > output.size() - produced) return false;
        std::fill_n(output.begin() + static_cast<std::ptrdiff_t>(produced), count, output[produced - 1]);
        produced += count;
    }
    return produced == output.size();
}

struct Plane {
    std::uint32_t width = 0, height = 0; // samples
    std::size_t bytes = 0;               // offset of the plane in the planar buffer
};
std::vector<Plane> Planes(const Part& part, const Rect& rect) {
    std::vector<Plane> planes;
    std::size_t at = 0;
    for (const auto& channel : part.channels) {
        Plane plane;
        plane.width = static_cast<std::uint32_t>(SampleCount(channel.xSampling, rect.x, rect.x + rect.width - 1));
        plane.height = static_cast<std::uint32_t>(SampleCount(channel.ySampling, rect.y, rect.y + rect.height - 1));
        plane.bytes = at;
        at += std::size_t(plane.width) * plane.height * SampleBytes(channel.type);
        planes.push_back(plane);
    }
    return planes;
}
// Channel planes -> line order.
void Interleave(const Part& part, const Rect& rect, const std::vector<Plane>& planes, const std::uint8_t* planar,
                std::vector<std::uint8_t>& raw) {
    std::vector<std::uint32_t> lines(planes.size(), 0);
    std::size_t at = 0;
    for (std::int64_t y = rect.y; y < rect.y + rect.height; ++y)
        for (std::size_t c = 0; c < planes.size(); ++c) {
            if (y % part.channels[c].ySampling) continue;
            const std::size_t row = std::size_t(planes[c].width) * SampleBytes(part.channels[c].type);
            std::memcpy(raw.data() + at, planar + planes[c].bytes + row * lines[c]++, row);
            at += row;
        }
}

void DecodePiz(const Part& part, const Rect& rect, Raw packed, std::vector<std::uint8_t>& raw) {
    if (packed.size() < 4) Corrupt("PIZ");
    const std::uint32_t low = packed[0] | (std::uint32_t(packed[1]) << 8), high = packed[2] | (std::uint32_t(packed[3]) << 8);
    std::size_t at = 4;
    // The 16-bit values in use, as a bitmap of bytes low..high; 0 is always in use.
    std::vector<std::uint16_t> lut(codec::USHORT_RANGE, 0);
    std::size_t used = 1;
    if (high >= codec::BITMAP_SIZE) Corrupt("PIZ");
    if (low <= high) {
        const std::size_t count = high - low + 1;
        if (count > packed.size() - at) Corrupt("PIZ");
        for (std::size_t i = 0; i < count; ++i)
            for (std::uint32_t bit = 0; bit < 8; ++bit)
                if (const auto value = (low + i) * 8 + bit; value && (packed[at + i] >> bit & 1)) lut[used++] = static_cast<std::uint16_t>(value);
        at += count;
    }
    if (packed.size() - at < 4) Corrupt("PIZ");
    const std::uint32_t length = Le32(packed.data() + at);
    at += 4;
    if (length > packed.size() - at) Corrupt("PIZ");
    const auto maximum = static_cast<std::uint16_t>(used - 1);

    std::vector<std::uint16_t> values(raw.size() / 2);
    if (!DecodeHuffman(packed.subspan(at, length), values)) Corrupt("PIZ");
    const auto planes = Planes(part, rect);
    for (std::size_t c = 0; c < planes.size(); ++c) {
        const auto& plane = planes[c];
        if (plane.width == 0 || plane.height == 0) continue;
        const int words = static_cast<int>(SampleBytes(part.channels[c].type) / 2);
        for (int word = 0; word < words; ++word)
            codec::wav2Decode(values.data() + plane.bytes / 2 + word, static_cast<int>(plane.width), words,
                              static_cast<int>(plane.height), static_cast<int>(plane.width) * words, maximum);
    }
    codec::applyLut(lut.data(), values.data(), static_cast<int>(values.size()));
    Interleave(part, rect, planes, reinterpret_cast<const std::uint8_t*>(values.data()), raw);
}

// PXR24: per line and channel, byte planes of differences; floats keep their upper 24 bits.
void DecodePxr24(const Part& part, const Rect& rect, Raw packed, std::vector<std::uint8_t>& raw) {
    const auto planes = Planes(part, rect);
    std::size_t expected = 0;
    for (std::size_t c = 0; c < planes.size(); ++c)
        expected += std::size_t(planes[c].width) * planes[c].height * (part.channels[c].type == PixelType::float32 ? 3 : SampleBytes(part.channels[c].type));
    std::vector<std::uint8_t> coded;
    if (!InflateZlib(packed, expected, coded)) Corrupt("PXR24");
    const std::uint8_t* in = coded.data();
    std::uint8_t* out = raw.data();
    for (std::int64_t y = rect.y; y < rect.y + rect.height; ++y)
        for (std::size_t c = 0; c < planes.size(); ++c) {
            const auto& channel = part.channels[c];
            if (y % channel.ySampling) continue;
            const std::size_t width = planes[c].width;
            const std::size_t depth = channel.type == PixelType::half ? 2 : channel.type == PixelType::float32 ? 3 : 4;
            const std::uint32_t drop = channel.type == PixelType::float32 ? 8 : 0;
            std::uint32_t value = 0;
            for (std::size_t x = 0; x < width; ++x) {
                std::uint32_t difference = 0;
                for (std::size_t plane = 0; plane < depth; ++plane) difference = (difference << 8) | in[plane * width + x];
                value += difference << drop;
                for (std::uint32_t byte = 0; byte < SampleBytes(channel.type); ++byte) *out++ = static_cast<std::uint8_t>(value >> (8 * byte));
            }
            in += depth * width;
        }
}

// "pLinear" channels are coded as exp(x / 8); this is the way back, 8 ln(x), rounded to half.
// tinyexr's own table truncates and keeps mutable global state.
std::vector<std::uint16_t> PerceptualTable() {
    std::vector<std::uint16_t> table(65536, 0);
    for (std::uint32_t i = 1; i < 0x7c00; ++i) {
        codec::FP32 value;
        value.f = static_cast<float>(8 * std::log(static_cast<double>(HalfToFloat(static_cast<std::uint16_t>(i)))));
        table[i] = codec::float_to_half_full(value).u;
    }
    return table;
}

// B44 and B44A: half channels as 4x4 blocks of 14 or 3 bytes, other channels stored plain.
void DecodeB44(const Part& part, const Rect& rect, Raw packed, std::vector<std::uint8_t>& raw) {
    static const auto perceptual = PerceptualTable(); // constant after its thread-safe initialization
    const auto planes = Planes(part, rect);
    std::vector<std::uint8_t> planar(raw.size());
    std::size_t at = 0;
    for (std::size_t c = 0; c < planes.size(); ++c) {
        const auto& plane = planes[c];
        const auto& channel = part.channels[c];
        if (channel.type != PixelType::half) {
            const std::size_t bytes = std::size_t(plane.width) * plane.height * 4;
            if (bytes > packed.size() - at) Corrupt("B44");
            if (bytes) std::memcpy(planar.data() + plane.bytes, packed.data() + at, bytes);
            at += bytes;
            continue;
        }
        for (std::uint32_t by = 0; by < plane.height; by += 4)
            for (std::uint32_t bx = 0; bx < plane.width; bx += 4) {
                unsigned short block[16];
                if (packed.size() - at < 3) Corrupt("B44");
                if (packed[at + 2] >= (13 << 2)) {
                    codec::UnpackB44FlatBlock(block, packed.data() + at);
                    at += 3;
                } else {
                    if (packed.size() - at < 14) Corrupt("B44");
                    codec::UnpackB44Block(block, packed.data() + at);
                    at += 14;
                }
                for (std::uint32_t y = 0; y < 4 && by + y < plane.height; ++y)
                    for (std::uint32_t x = 0; x < 4 && bx + x < plane.width; ++x) {
                        const auto value = channel.perceptual ? perceptual[block[y * 4 + x]] : block[y * 4 + x];
                        const auto to = plane.bytes + 2 * (std::size_t(by + y) * plane.width + bx + x);
                        planar[to] = static_cast<std::uint8_t>(value);
                        planar[to + 1] = static_cast<std::uint8_t>(value >> 8);
                    }
            }
    }
    if (at != packed.size()) Corrupt("B44");
    Interleave(part, rect, planes, planar.data(), raw);
}
}

float HalfToFloat(std::uint16_t half) noexcept {
    codec::FP16 value;
    value.u = half;
    return codec::half_to_float(value).f;
}

void DecodeChunk(const Part& part, const Rect& rect, Raw packed, std::vector<std::uint8_t>& raw) {
    const auto expected = static_cast<std::size_t>(ChunkBytes(part, rect));
    raw.resize(expected);
    if (packed.size() > expected) Reject(Error::corrupt_data, "The EXR file is damaged: a chunk is larger than its pixels.");
    if (packed.size() == expected) { // writers store a chunk plain when compressing does not shrink it
        std::copy(packed.begin(), packed.end(), raw.begin());
        return;
    }
    switch (static_cast<Compression>(part.compression)) {
        case Compression::none: Reject(Error::corrupt_data, "The EXR file is damaged: an uncompressed chunk is too small.");
        case Compression::rle: {
            std::vector<std::uint8_t> coded(expected);
            if (packed.empty() || codec::rleUncompress(static_cast<int>(packed.size()), static_cast<int>(expected),
                    reinterpret_cast<const signed char*>(packed.data()), reinterpret_cast<char*>(coded.data())) != static_cast<int>(expected))
                Corrupt("RLE");
            Unpredict(coded, raw);
            return;
        }
        case Compression::zips: case Compression::zip: {
            std::vector<std::uint8_t> coded;
            if (!InflateZlib(packed, expected, coded)) Corrupt("ZIP");
            Unpredict(coded, raw);
            return;
        }
        case Compression::piz: return DecodePiz(part, rect, packed, raw);
        case Compression::pxr24: return DecodePxr24(part, rect, packed, raw);
        case Compression::b44: case Compression::b44a: return DecodeB44(part, rect, packed, raw);
    }
    Reject(Error::unsupported_compression, "The EXR compression method is not supported.");
}
} // namespace arken::fmt::exr::detail
