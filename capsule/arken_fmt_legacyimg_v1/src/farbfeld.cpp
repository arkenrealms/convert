#include "codec.hpp"
#include <cstring>

namespace arken::fmt::legacyimg::detail {
// "farbfeld", width and height (big-endian 32-bit), then 16-bit big-endian straight RGBA.
bool SniffFarbfeld(Bytes b) { return b.size() >= 8 && std::memcmp(b.data(), "farbfeld", 8) == 0; }

void ReadFarbfeld(Reading& r) {
    if (!SniffFarbfeld(r.source)) Throw(Error::wrong_magic, "The file is not a farbfeld image.");
    if (r.source.size() < 16) Throw(Error::truncated, "The farbfeld header is truncated.");
    r.admit(r.be32(8), r.be32(12));
    const std::uint64_t need = std::uint64_t(r.image.width) * r.image.height * 8;
    if (r.source.size() - 16 < need) Throw(Error::truncated, "The farbfeld pixel data is truncated.");
    r.allocate();
    std::uint64_t rounded = 0;
    std::size_t at = 16;
    for (auto& value : r.image.rgba8) {
        const auto sample = r.be16(at);
        at += 2;
        value = ScaleTo8(sample, 65535);
        rounded += value * 257u != sample;
    }
    r.image.sourceBitsPerChannel = 16;
    r.noteIf("samples_rounded_to_8_bits", rounded);
    r.noteIf("trailing_bytes_ignored", r.source.size() - at);
}
void WriteFarbfeld(Writing& w) {
    const std::uint64_t size = 16 + std::uint64_t(w.image.rgba8.size()) * 2;
    w.budget(size);
    w.out.reserve(static_cast<std::size_t>(size));
    w.text("farbfeld");
    w.be32(w.image.width);
    w.be32(w.image.height);
    for (const std::uint32_t value : w.image.rgba8) w.be16(value * 257);
}
} // namespace arken::fmt::legacyimg::detail
