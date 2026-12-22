#include "common.hpp"

namespace arken::fmt::avcontainers {
namespace detail {
namespace {
struct Pes { std::uint32_t id = 0; std::size_t payload = 0, end = 0; bool scrambled = false; }; // id 0x1XX: private substream XX
constexpr std::size_t sectorBytes = 2352; // a disc sector may end in zero bytes after the last packet
struct Totals { std::uint64_t packs = 0, packets = 0, skipped = 0, mapPackets = 0; bool mpeg2 = false, ended = false, elementaryVideo = false; };

// The payload start of a PES packet with an optional header; nullopt when it is malformed.
std::optional<std::size_t> PayloadStart(View v, std::size_t p, std::size_t end, bool& scrambled) {
    if (p < end && (v[p] & 0xc0u) == 0x80u) { // MPEG-2
        if (end - p < 3 || std::size_t(v[p + 2]) > end - p - 3) return std::nullopt;
        scrambled = (v[p] & 0x30u) != 0;
        return p + 3 + v[p + 2];
    }
    // MPEG-1: stuffing, an optional buffer size, optional time stamps
    for (int i = 0; i < 17 && p < end && v[p] == 0xff; ++i) ++p;
    if (p < end && (v[p] & 0xc0u) == 0x40u) p += 2;
    if (p >= end) return std::nullopt;
    const unsigned kind = v[p] >> 4;
    if (kind == 2) p += 5;
    else if (kind == 3) p += 10;
    else if (v[p] == 0x0f) p += 1;
    else return std::nullopt;
    if (p > end) return std::nullopt;
    return p;
}
template <class Handle> void Walk(Context& ctx, bool report, Totals& totals, Handle&& handle) {
    const View v = ctx.file;
    std::size_t p = 0;
    const auto damage = [&](std::string_view code, std::string_view text) { if (report) ctx.damage(code, text); };
    while (p < v.size) {
        if (!v.has(p, 4)) {
            bool zeros = true;
            for (std::size_t q = p; q < v.size; ++q) zeros = zeros && !v[q];
            if (!zeros) damage("truncated", "The program stream ends inside a start code.");
            break;
        }
        const bool code = !v[p] && !v[p + 1] && v[p + 2] == 1;
        const unsigned id = code ? v[p + 3] : 0;
        if (code && id == 0xba) {
            if (!v.has(p, 12)) {
                damage("truncated", "The program stream ends inside a pack header.");
                break;
            }
            std::size_t size = 0;
            if ((v[p + 4] & 0xc0u) == 0x40u) {
                if (!v.has(p, 14) || !v.has(p, 14 + std::size_t(v[p + 13] & 7u))) {
                    damage("truncated", "The program stream ends inside a pack header.");
                    break;
                }
                size = 14 + std::size_t(v[p + 13] & 7u);
                totals.mpeg2 = true;
            } else if ((v[p + 4] & 0xf0u) == 0x20u) size = 12;
            if (size) {
                ++totals.packs;
                totals.ended = false;
                p += size;
                continue;
            }
        } else if (code && id == 0xb9) {
            totals.ended = true;
            p += 4;
            continue;
        } else if (code && id >= 0xbb) {
            if (!v.has(p, 6)) {
                damage("truncated", "The program stream ends inside a packet header.");
                break;
            }
            std::size_t length = v.be16(p + 4), end = p + 6 + length;
            const bool media = id == 0xbd || (id >= 0xc0 && id <= 0xef) || id == 0xfd;
            if (length || !media) {
                const bool cut = !v.has(p + 6, length);
                if (cut) {
                    damage("truncated", "The program stream ends inside a packet.");
                    end = v.size;
                }
                ++totals.packets;
                totals.ended = false;
                if (id == 0xbc) ++totals.mapPackets;
                if (media) {
                    Pes pes;
                    pes.id = id;
                    pes.end = end;
                    const auto start = PayloadStart(v, p + 6, end, pes.scrambled);
                    if (!start) {
                        if (!cut) damage("corrupt_stream", "A program stream packet has a malformed header.");
                    } else {
                        pes.payload = *start;
                        if (id == 0xbd && pes.payload < pes.end) pes.id = 0x100u | v[pes.payload];
                        handle(pes);
                    }
                }
                p = end;
                continue;
            }
        } else if (code && !totals.packs && (id == 0xb3 || id == 0xb0)) {
            totals.elementaryVideo = true;
            return;
        }
        // Zero bytes may pad the gap before a start code or after the end code.
        std::size_t next = p;
        while (next < v.size && !v[next]) ++next;
        if (next == v.size && (totals.ended || next - p <= sectorBytes)) break;
        if (next < v.size && next - p > 2 && v[next] == 1 && v.has(next, 2) && v[next + 1] >= 0xb9) {
            p = next - 2;
            continue;
        }
        damage("corrupt_stream", "The program stream is damaged between two packets.");
        const std::size_t stop = std::size_t(std::min<std::uint64_t>(v.size, std::uint64_t(p) + ctx.limits.maximumResyncBytes));
        next = p + 1;
        while (next < stop && !(v.has(next, 4) && !v[next] && !v[next + 1] && v[next + 2] == 1
            && (v[next + 3] == 0xba || v[next + 3] == 0xbd || (v[next + 3] >= 0xc0 && v[next + 3] <= 0xef)))) ++next;
        if (next >= stop && stop != v.size) Fail("corrupt_stream", "The program stream has no packet within the search limit.");
        totals.skipped += next - p;
        p = next;
    }
}
Stream Describe(View v, const Pes& pes) {
    Stream s;
    s.id = pes.id;
    s.kind = Kind::audio;
    const std::uint32_t id = pes.id;
    std::string name;
    if (id >= 0xc0 && id <= 0xdf) {
        s.format.codec = Codec::mpeg;
        name = "MPEG audio";
    } else if (id >= 0xe0 && id <= 0xef) {
        s.kind = Kind::video;
        name = "video";
    } else if (id == 0xfd) {
        s.kind = Kind::video;
        name = "extended stream (VC-1 or other)";
    } else if (id == 0x10b && pes.end - pes.payload >= 2 && v[pes.payload + 1] == 0x77) name = "AC-3 without a substream header";
    else if (id >= 0x180 && id <= 0x187) name = "AC-3";
    else if (id >= 0x188 && id <= 0x18f) name = "DTS";
    else if (id >= 0x198 && id <= 0x19f) name = "DTS";
    else if (id >= 0x1a0 && id <= 0x1af) {
        s.format.codec = Codec::dvdLpcm;
        name = "DVD LPCM";
    } else if (id >= 0x1b0 && id <= 0x1bf) name = "Dolby TrueHD";
    else if (id >= 0x1c0 && id <= 0x1cf) name = "E-AC-3";
    else {
        s.kind = Kind::other;
        name = id >= 0x120 && id <= 0x13f ? "DVD subpicture" : "private data";
    }
    s.label = name + (id >= 0x100 ? " (private substream " + Hex(id & 0xffu, 2) + ")" : " (stream id " + Hex(id, 2) + ")");
    s.format.name = s.label;
    return s;
}
arken::audio::v1::Audio ProgramStream(Context& ctx) {
    const View v = ctx.file;
    ctx.add("container", "mpegps");
    if (v.is(0, "RIFF") && v.is(8, "CDXA")) Fail("unsupported_variant", "The program stream is wrapped in raw CD sectors (CDXA).");
    if (!v.has(0, 4)) Fail("truncated", "The file is too short for an MPEG program stream.");
    if (v[0] || v[1]) Fail("wrong_magic", "The file is not an MPEG program stream.");
    Totals totals;
    std::vector<Stream> streams;
    Walk(ctx, true, totals, [&](const Pes& pes) {
        if (pes.payload >= pes.end && pes.id == 0xbd) return;
        for (const auto& s : streams)
            if (s.id == pes.id) return;
        // At most 48 stream ids and 256 private substreams exist.
        streams.push_back(Describe(v, pes));
    });
    if (totals.elementaryVideo) Fail("no_audio_stream", "The file is an MPEG video elementary stream; it holds no audio.");
    if (!totals.packs) Fail("wrong_magic", "The file is not an MPEG program stream (no pack header).");
    ctx.add("system_layer", totals.mpeg2 ? "MPEG-2" : "MPEG-1");
    ctx.add("packs", totals.packs);
    ctx.count("skipped_container_bytes", totals.skipped);
    const auto& chosen = Select(ctx, streams);
    Elementary track;
    Totals ignored;
    Walk(ctx, false, ignored, [&](const Pes& pes) {
        if (pes.id != chosen.id) return;
        if (pes.scrambled) Fail("encrypted", "The audio track is scrambled.");
        track.append(ctx, pes.payload, pes.end - pes.payload);
    });
    return DecodeAudio(ctx, chosen.format, track);
}
}
}
Result DecodeMpegPs(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    return detail::Run(source, options, limits, detail::ProgramStream);
}
} // namespace arken::fmt::avcontainers
