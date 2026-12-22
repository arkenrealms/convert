#pragma once
#include "arken_fmt_legacyimg_v1/legacyimg.hpp"

// Private: one reader, writer and sniffer per format. A codec reports failure by throwing
// Fail with static text; the public functions in legacyimg.cpp turn it into a typed result.
namespace arken::fmt::legacyimg::detail {
using Bytes = std::span<const std::byte>;
using Image = arken::image::v1::Image;

struct Fail { Error error; std::string_view message; };
[[noreturn]] inline void Throw(Error error, std::string_view message) { throw Fail{error, message}; }

struct Reading {
    Bytes source;
    const Limits& limits;
    const DecodeOptions& options;
    Image& image;
    Report& report;
    void note(std::string name, std::uint64_t value) { report.emplace_back(std::move(name), std::to_string(value)); }
    void noteIf(std::string name, std::uint64_t value) { if (value) note(std::move(name), value); }
    [[nodiscard]] std::uint8_t at(std::size_t p) const noexcept { return std::to_integer<std::uint8_t>(source[p]); }
    [[nodiscard]] std::uint32_t be16(std::size_t p) const noexcept { return (std::uint32_t(at(p)) << 8) | at(p + 1); }
    [[nodiscard]] std::uint32_t be32(std::size_t p) const noexcept { return (be16(p) << 16) | be16(p + 2); }
    // Checks the dimensions against the limits. Nothing is allocated yet.
    void admit(std::uint64_t width, std::uint64_t height);
    // Allocates the admitted canvas; call only after the source is known to be large enough.
    void allocate() { image.rgba8.resize(std::size_t(image.width) * image.height * 4); }
};
struct Writing {
    const Image& image;
    const Limits& limits;
    const EncodeOptions& options;
    std::vector<std::byte>& out;
    Report& report;
    void note(std::string name, std::uint64_t value) { report.emplace_back(std::move(name), std::to_string(value)); }
    void lossy() { report.emplace_back("lossy_output", "true"); }
    // Rejects an output of this many bytes before it is built.
    void budget(std::uint64_t bytes) const;
    void u8(std::uint32_t v) { out.push_back(std::byte(v & 0xffu)); }
    void be16(std::uint32_t v) { u8(v >> 8); u8(v); }
    void be32(std::uint32_t v) { be16(v >> 16); be16(v); }
    void text(std::string_view s) { for (const char c : s) out.push_back(std::byte(static_cast<unsigned char>(c))); }
};
// maximum is the largest value of the source depth; rounds to nearest.
[[nodiscard]] constexpr std::uint8_t ScaleTo8(std::uint32_t value, std::uint32_t maximum) noexcept {
    return static_cast<std::uint8_t>((std::uint64_t(value) * 255 + maximum / 2) / maximum);
}
// One byte per pixel, 1 = black. Rejects or thresholds anything that is not opaque black or white.
[[nodiscard]] std::vector<std::uint8_t> Bilevel(Writing&);

void ReadXbm(Reading&); void WriteXbm(Writing&); bool SniffXbm(Bytes);
void ReadXpm(Reading&); void WriteXpm(Writing&); bool SniffXpm(Bytes);
void ReadSgi(Reading&); void WriteSgi(Writing&); bool SniffSgi(Bytes);
void ReadRas(Reading&); void WriteRas(Writing&); bool SniffRas(Bytes);
void ReadWbmp(Reading&); void WriteWbmp(Writing&); bool SniffWbmp(Bytes);
void ReadFarbfeld(Reading&); void WriteFarbfeld(Writing&); bool SniffFarbfeld(Bytes);
} // namespace arken::fmt::legacyimg::detail
