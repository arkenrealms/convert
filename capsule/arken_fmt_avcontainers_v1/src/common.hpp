#pragma once
#include "arken_fmt_avcontainers_v1/avcontainers.hpp"
#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace arken::fmt::avcontainers::detail {
struct Error { std::string code, message; };
[[noreturn]] inline void Fail(std::string code, std::string message) { throw Error{std::move(code), std::move(message)}; }

// Byte access. Every caller checks the range with has() first; nothing here allocates.
struct View {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    [[nodiscard]] bool has(std::size_t at, std::uint64_t count) const noexcept { return at <= size && count <= size - at; }
    [[nodiscard]] std::uint8_t operator[](std::size_t at) const noexcept { return data[at]; }
    [[nodiscard]] std::uint32_t le16(std::size_t p) const noexcept { return data[p] | (std::uint32_t(data[p + 1]) << 8); }
    [[nodiscard]] std::uint32_t le32(std::size_t p) const noexcept { return le16(p) | (le16(p + 2) << 16); }
    [[nodiscard]] std::uint32_t be16(std::size_t p) const noexcept { return (std::uint32_t(data[p]) << 8) | data[p + 1]; }
    [[nodiscard]] std::uint32_t be24(std::size_t p) const noexcept { return (be16(p) << 8) | data[p + 2]; }
    [[nodiscard]] std::uint32_t be32(std::size_t p) const noexcept { return (be16(p) << 16) | be16(p + 2); }
    [[nodiscard]] bool is(std::size_t p, std::string_view tag) const noexcept {
        if (!has(p, tag.size())) return false;
        for (std::size_t i = 0; i < tag.size(); ++i)
            if (data[p + i] != static_cast<std::uint8_t>(tag[i])) return false;
        return true;
    }
};

struct Context {
    View file;
    const Options& options;
    const Limits& limits;
    arken::file_conversion::v1::registry::Report report;
    std::uint64_t damaged = 0;
    // A damaged or truncated place: a typed failure unless the caller asked to tolerate it.
    void damage(std::string_view code, std::string_view message) {
        if (!options.tolerateDamage)
            Fail(std::string(code), std::string(message) + " Set tolerate_damage to true to decode what is readable.");
        ++damaged;
    }
    void add(std::string name, std::string value) { report.emplace_back(std::move(name), std::move(value)); }
    void add(std::string name, std::uint64_t value) { report.emplace_back(std::move(name), std::to_string(value)); }
    void count(std::string name, std::uint64_t value) { if (value) add(std::move(name), value); }
};

enum class Codec { unsupported, mpeg, pcm, pcmBigEndian, alaw, mulaw, imaAdpcm, msAdpcm, swfAdpcm, dvdLpcm, blurayLpcm };
struct AudioFormat {
    Codec codec = Codec::unsupported;
    std::string name;                 // "MP3 (tag 0x0055)"
    std::uint32_t sampleRate = 0, channels = 0;
    std::uint32_t containerBits = 0, validBits = 0, blockAlign = 0;
    std::optional<std::uint32_t> channelMask;
    std::vector<std::array<int, 2>> coefficients; // Microsoft ADPCM
};
enum class Kind { audio, video, other };
struct Stream {
    Kind kind = Kind::other;
    std::uint32_t id = 0; // stream index, PID or stream/substream id
    std::string label;    // printable codec description
    AudioFormat format;
};
// One demultiplexed audio track: the joined payload plus the boundaries of its pieces.
struct Segment { std::size_t offset = 0, size = 0; };
struct Elementary {
    std::vector<std::uint8_t> bytes;
    std::vector<Segment> segments;
    void append(Context& ctx, std::size_t at, std::uint64_t size) {
        if (!ctx.file.has(at, size)) Fail("internal_failure", "The audio piece lies outside the file.");
        begin(ctx);
        extend(ctx, at, size);
    }
    void begin(Context& ctx) {
        if (segments.size() >= ctx.limits.maximumItems) Fail("item_limit", "The file holds more audio pieces than this conversion admits.");
        segments.push_back({bytes.size(), 0});
    }
    void extend(Context& ctx, std::size_t at, std::uint64_t size) {
        // Pieces never overlap in the file, so the sum stays below the source size.
        if (size > ctx.file.size - bytes.size()) Fail("corrupt_stream", "The audio pieces overlap.");
        bytes.insert(bytes.end(), ctx.file.data + at, ctx.file.data + at + size);
        segments.back().size += std::size_t(size);
    }
};

// Chooses the requested audio stream, reports every stream, and rejects codecs outside the profile.
[[nodiscard]] const Stream& Select(Context&, const std::vector<Stream>&);
// Decodes the track into integer PCM (16-bit for compressed audio) and reports it.
[[nodiscard]] arken::audio::v1::Audio DecodeAudio(Context&, const AudioFormat&, const Elementary&);
[[nodiscard]] arken::audio::v1::Audio DecodeMpegAudio(Context&, const AudioFormat&, const Elementary&);
void CheckShape(const Context&, std::uint32_t sampleRate, std::uint32_t channels);
void CheckSamples(const Context&, std::uint64_t frames, std::uint32_t channels);
[[nodiscard]] std::string Hex(std::uint32_t value, int digits);
[[nodiscard]] std::string FourCc(View, std::size_t at); // printable characters or hexadecimal
[[nodiscard]] std::uint32_t Crc32Mpeg(View, std::size_t at, std::size_t size) noexcept;

using Demuxer = arken::audio::v1::Audio (*)(Context&);
[[nodiscard]] Result Run(std::span<const std::byte>, const Options&, const Limits&, Demuxer) noexcept;
} // namespace arken::fmt::avcontainers::detail
