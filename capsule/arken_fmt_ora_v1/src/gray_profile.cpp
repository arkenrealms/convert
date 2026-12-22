#include "detail.hpp"
#include <algorithm>
#include <cmath>

namespace arken::fmt::ora::detail {
namespace {
constexpr std::uint32_t iccpChunk = 0x69434350, cicpChunk = 0x63494350;
constexpr std::size_t maximumProfileBytes = 4u * 1024 * 1024;
[[noreturn]] void Unsupported() {
    Fail("unsupported_colour_profile", "The image embeds a gray ICC profile whose tone curve is not supported.");
}
double S15Fixed16(Bytes b, std::size_t p) {
    const auto raw = static_cast<std::int64_t>(B32(b, p));
    return static_cast<double>(raw >= 0x80000000ll ? raw - 0x100000000ll : raw) / 65536.0;
}
// ICC.1 'curv' and 'para' tone curves: device value 0..1 to linear light.
double Evaluate(Bytes curve, double x) {
    const auto type = B32(curve, 0);
    if (type == 0x63757276u) { // curv
        const std::uint64_t count = B32(curve, 8);
        if (!Range(curve, 12, count * 2)) Unsupported();
        if (count == 0) return x;
        if (count == 1) return std::pow(x, B16(curve, 12) / 256.0);
        const auto position = x * static_cast<double>(count - 1);
        const auto low = std::min(static_cast<std::uint64_t>(position), count - 2);
        const double a = B16(curve, 12 + static_cast<std::size_t>(low) * 2), b = B16(curve, 14 + static_cast<std::size_t>(low) * 2);
        return (a + (b - a) * (position - static_cast<double>(low))) / 65535.0;
    }
    if (type != 0x70617261u) Unsupported(); // para
    const auto kind = B16(curve, 8);
    constexpr unsigned counts[] = {1, 3, 4, 5, 7};
    if (kind > 4 || !Range(curve, 12, counts[kind] * 4)) Unsupported();
    double v[7] = {1, 1, 0, 0, 0, 0, 0}; // g a b c d e f
    for (unsigned i = 0; i < counts[kind]; ++i) v[i] = S15Fixed16(curve, 12 + i * 4);
    const auto power = [&](double base) { return base <= 0 ? 0.0 : std::pow(base, v[0]); };
    const auto shaped = v[1] * x + v[2];
    switch (kind) {
    case 0: return power(x);
    case 1: return shaped >= 0 ? power(shaped) : 0;
    case 2: return shaped >= 0 ? power(shaped) + v[3] : v[3];
    case 3: return x >= v[4] ? power(shaped) : v[3] * x;
    default: return x >= v[4] ? power(shaped) + v[5] : v[3] * x + v[6];
    }
}
std::vector<std::uint8_t> ToneCurve(Bytes chunk) {
    std::size_t at = 0;
    while (at < chunk.size() && U8(chunk, at)) ++at; // profile name
    // NUL, compression method 0, then a zlib stream.
    if (!Range(chunk, at, 2 + 2 + 4) || U8(chunk, at + 1)) Unsupported();
    if ((U8(chunk, at + 2) & 15) != 8 || B16(chunk, at + 2) % 31 || (U8(chunk, at + 3) & 32)) Unsupported();
    std::vector<std::byte> storage;
    const auto stream = chunk.subspan(at + 4, chunk.size() - at - 4 - 4);
    const auto bound = std::min<std::uint64_t>(maximumProfileBytes, std::uint64_t{stream.size()} * 1032);
    if (!InflateUpTo(stream, static_cast<std::size_t>(bound), storage)) Unsupported();
    const Bytes profile(storage);
    if (profile.size() < 132 || B32(profile, 16) != 0x47524159u) Unsupported(); // 'GRAY'
    const auto tags = B32(profile, 128);
    if (!Range(profile, 132, std::uint64_t{tags} * 12)) Unsupported();
    for (std::uint32_t i = 0; i < tags; ++i) {
        const auto tag = 132 + std::size_t{i} * 12;
        if (B32(profile, tag) != 0x6b545243u) continue; // kTRC
        const auto offset = B32(profile, tag + 4), size = B32(profile, tag + 8);
        if (size < 12 || !Range(profile, offset, size)) Unsupported();
        const auto curve = profile.subspan(offset, size);
        std::vector<std::uint8_t> table(256);
        for (unsigned value = 0; value < 256; ++value) {
            const auto linear = Evaluate(curve, value / 255.0);
            if (!std::isfinite(linear)) Unsupported();
            const auto clamped = std::clamp(linear, 0.0, 1.0);
            const auto encoded = clamped <= 0.0031308 ? clamped * 12.92 : 1.055 * std::pow(clamped, 1 / 2.4) - 0.055;
            table[value] = static_cast<std::uint8_t>(std::clamp(encoded, 0.0, 1.0) * 255 + 0.5);
        }
        return table;
    }
    Unsupported();
}
}
std::uint64_t ProfileBytes(Bytes png, std::uint64_t maximum) {
    std::uint64_t total = 0;
    for (std::size_t at = 8; Range(png, at, 12);) {
        const auto count = B32(png, at), kind = B32(png, at + 4);
        if (!Range(png, at + 12, count) || kind == 0x49444154u) break;
        if (kind == iccpChunk) {
            const auto chunk = png.subspan(at + 8, count);
            std::size_t name = 0;
            while (name < chunk.size() && U8(chunk, name)) ++name;
            if (total || !Range(chunk, name, 8)) return total; // the decoder rejects a second or damaged profile
            const auto stream = chunk.subspan(name + 4, chunk.size() - name - 8);
            const auto bound = std::min({std::uint64_t{maximumProfileBytes}, std::uint64_t{stream.size()} * 1032, maximum});
            std::vector<std::byte> storage;
            // A stream that is damaged or longer than admitted has cost as much as was admitted.
            total = InflateUpTo(stream, static_cast<std::size_t>(bound), storage) ? storage.size() : bound + 1;
        }
        at += std::size_t{count} + 12;
    }
    return total;
}
PreparedPng PreparePng(std::vector<std::byte> png) {
    PreparedPng result;
    result.bytes = std::move(png);
    const Bytes bytes(result.bytes);
    if (bytes.size() < 33 || B32(bytes, 12) != 0x49484452u) return result; // the decoder reports what is wrong
    const bool gray = U8(bytes, 25) == 0 || U8(bytes, 25) == 4;
    // Which description of the colours wins: cICP, then sRGB, then iCCP, then gAMA and cHRM.
    Bytes profile;
    bool srgbCodePoints = false, srgbChunk = false, codePoints = false;
    struct Chunk {
        std::size_t at, size;
    };
    std::vector<Chunk> colour; // the chunks to leave out when this capsule takes over
    for (std::size_t at = 8; Range(bytes, at, 12);) {
        const auto count = B32(bytes, at), kind = B32(bytes, at + 4);
        if (!Range(bytes, at + 12, count) || kind == 0x49444154u) break; // IDAT ends the colour chunks
        const auto data = bytes.subspan(at + 8, count);
        // What is left out never reaches the decoder, so its checks are made here: an intact chunk, at most one of each.
        const bool leaveOut = kind == cicpChunk || kind == iccpChunk || kind == 0x67414d41u || kind == 0x6348524du;
        if (leaveOut) {
            for (const auto& other : colour)
                if (B32(bytes, other.at + 4) == kind) Fail("invalid_png", "A PNG image in the package repeats a colour chunk.");
            if (Crc32(bytes.subspan(at + 4, std::size_t{count} + 4)) != B32(bytes, at + 8 + count))
                Fail("invalid_png", "A colour chunk of a PNG image in the package failed its checksum.");
            colour.push_back({at, std::size_t{count} + 12});
        }
        // sRGB spelled as coding-independent code points (BT.709 primaries, sRGB transfer, RGB, full range).
        if (kind == cicpChunk) codePoints = true, srgbCodePoints = count == 4 && B32(data, 0) == 0x010d0001u;
        if (kind == 0x73524742u) srgbChunk = true;
        if (kind == iccpChunk) profile = data;
        at += std::size_t{count} + 12;
    }
    if (!srgbCodePoints) {
        if (codePoints || !gray || profile.empty()) return result; // the decoder refuses other code points
        if (!srgbChunk) result.toneCurve = ToneCurve(profile);
    }
    std::vector<std::byte> kept;
    kept.reserve(bytes.size());
    std::size_t from = 0;
    for (const auto& chunk : colour) {
        kept.insert(kept.end(), bytes.begin() + static_cast<std::ptrdiff_t>(from), bytes.begin() + static_cast<std::ptrdiff_t>(chunk.at));
        from = chunk.at + chunk.size;
    }
    kept.insert(kept.end(), bytes.begin() + static_cast<std::ptrdiff_t>(from), bytes.end());
    result.bytes = std::move(kept);
    return result;
}
} // namespace arken::fmt::ora::detail
