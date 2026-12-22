#include "common.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace av = arken::fmt::avcontainers;
using DecodeFunction = av::Result (*)(std::span<const std::byte>, const av::Options&, const av::Limits&) noexcept;

template <DecodeFunction decode> registry::Decoded Run(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    av::Options chosen;
    std::int64_t track = 1;
    if (!options.integer("track", 1, 99, track)) return registry::DecodeFailure("invalid_options", "Option 'track' must be a number from 1 to 99.");
    if (!options.boolean("tolerate_damage", chosen.tolerateDamage))
        return registry::DecodeFailure("invalid_options", "Option 'tolerate_damage' must be true or false.");
    chosen.track = static_cast<std::uint32_t>(track);
    av::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    bounded.maximumItems = limits.maximumItems;
    auto decoded = decode(source, chosen, bounded);
    if (!decoded) return registry::DecodeFailure(std::move(decoded.code), decoded.message.empty() ? "The conversion ran out of memory." : std::move(decoded.message));
    registry::Decoded result;
    result.report = std::move(decoded.report);
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}

using Data = std::vector<std::uint8_t>;
void Text(Data& out, std::string_view text) { out.insert(out.end(), text.begin(), text.end()); }
void Le(Data& out, std::uint32_t value, int bytes) { for (int i = 0; i < bytes; ++i) out.push_back(std::uint8_t(value >> (8 * i))); }
void Be(Data& out, std::uint32_t value, int bytes) { for (int i = bytes - 1; i >= 0; --i) out.push_back(std::uint8_t(value >> (8 * i))); }
void Append(Data& out, const Data& more) { out.insert(out.end(), more.begin(), more.end()); }
Data Chunk(std::string_view id, const Data& body) {
    Data out;
    Text(out, id);
    Le(out, std::uint32_t(body.size()), 4);
    Append(out, body);
    if (body.size() & 1) out.push_back(0);
    return out;
}
Data List(std::string_view type, std::initializer_list<Data> parts, std::string_view id = "LIST") {
    Data body;
    Text(body, type);
    for (const auto& part : parts) Append(body, part);
    return Chunk(id, body);
}
// A 16-bit ramp that is easy to recognise in any output.
std::uint32_t Ramp(std::uint32_t i) { return (i * 1024 + 0x8000) & 0xffff; }
// 16-bit mono PCM at 8000 Hz: 64 frames in two chunks, no video, legacy index.
Data AviSample() {
    Data avih(56, 0), strh, strf, first, second, idx;
    avih[24] = 1; // one stream
    Text(strh, "auds");
    for (const std::uint32_t value : {0u, 0u, 0u, 0u, 2u, 16000u, 0u, 64u, 64u, 0xffffffffu, 2u, 0u, 0u}) Le(strh, value, 4);
    Le(strf, 1, 2); Le(strf, 1, 2); Le(strf, 8000, 4); Le(strf, 16000, 4); Le(strf, 2, 2); Le(strf, 16, 2);
    for (std::uint32_t i = 0; i < 32; ++i) Le(first, Ramp(i), 2);
    for (std::uint32_t i = 32; i < 64; ++i) Le(second, Ramp(i), 2);
    for (const std::uint32_t offset : {4u, 76u}) {
        Text(idx, "00wb");
        Le(idx, 0x10, 4); Le(idx, offset, 4); Le(idx, 64, 4);
    }
    return List("AVI ", {List("hdrl", {Chunk("avih", avih), List("strl", {Chunk("strh", strh), Chunk("strf", strf)})}),
        List("movi", {Chunk("00wb", first), Chunk("00wb", second)}), Chunk("idx1", idx)}, "RIFF");
}
// mu-law mono at 8000 Hz, 64 frames in two tags.
Data FlvSample() {
    Data out;
    Text(out, "FLV");
    Be(out, 0x0104, 2); Be(out, 9, 4); Be(out, 0, 4);
    for (std::uint32_t tag = 0; tag < 2; ++tag) {
        out.push_back(8);
        Be(out, 33, 3); Be(out, tag * 4, 3); Be(out, 0, 4);
        out.push_back(0x82);
        for (std::uint32_t i = 0; i < 32; ++i) out.push_back(std::uint8_t((tag * 32 + i) * 4));
        Be(out, 44, 4);
    }
    return out;
}
// PAT, PMT and one PES packet with two MPEG-1 Layer II frames (32 kbit/s mono, 48 kHz).
Data TsSample() {
    Data out;
    const auto packet = [&](std::uint32_t pid, bool start, unsigned counter, const Data& payload) {
        out.push_back(0x47);
        Be(out, (start ? 0x4000u : 0u) | pid, 2);
        const std::size_t room = 184 - payload.size();
        out.push_back(std::uint8_t((room ? 0x30 : 0x10) | counter));
        if (room) {
            out.push_back(std::uint8_t(room - 1));
            if (room > 1) out.push_back(0);
            for (std::size_t i = 2; i < room; ++i) out.push_back(0xff);
        }
        Append(out, payload);
    };
    const auto section = [](Data body) { // a pointer field, then the section with its checksum
        const av::detail::View view{body.data(), body.size()};
        const auto crc = av::detail::Crc32Mpeg(view, 0, body.size());
        Data whole{0};
        Append(whole, body);
        Be(whole, crc, 4);
        return whole;
    };
    packet(0, true, 0, section({0x00, 0xb0, 13, 0, 1, 0xc1, 0, 0, 0, 1, 0xe1, 0x00}));
    packet(0x100, true, 0, section({0x02, 0xb0, 18, 0, 1, 0xc1, 0, 0, 0xe1, 0x01, 0xf0, 0, 0x03, 0xe1, 0x01, 0xf0, 0}));
    Data pes{0, 0, 1, 0xc0, 0, 195, 0x80, 0, 0};
    for (int frame = 0; frame < 2; ++frame) {
        Data audio(96, 0);
        audio[0] = 0xff; audio[1] = 0xfd; audio[2] = 0x14; audio[3] = 0xc0; // every subband silent
        Append(pes, audio);
    }
    const Data head(pes.begin(), pes.begin() + 184), tail(pes.begin() + 184, pes.end());
    packet(0x101, true, 0, head);
    packet(0x101, false, 1, tail);
    return out;
}
// One pack with a DVD LPCM packet: 16-bit stereo at 48 kHz, 32 frames.
Data PsSample() {
    Data out{0, 0, 1, 0xba, 0x44, 0, 4, 0, 4, 1, 0x01, 0x89, 0xc3, 0xf8};
    Be(out, 0x1bd, 4); Be(out, 3 + 7 + 128, 2);
    Append(out, {0x80, 0, 0, 0xa0, 1, 0, 4, 0, 0x01, 0x80});
    for (std::uint32_t i = 0; i < 64; ++i) Be(out, Ramp(i), 2);
    Be(out, 0x1b9, 4);
    return out;
}

void Add(registry::Registry& target, registry::FormatInfo info, std::string notes, decltype(registry::Decoder::run) run, std::string sample, const Data& bytes) {
    registry::Decoder decoder;
    decoder.format = info.id;
    decoder.model = std::string(registry::kind::audio);
    decoder.options = {{"track", "integer:1..99", "1", "Audio track to decode, counted from 1 in file order."},
        {"tolerate_damage", "boolean", "false", "Decode what is readable of a truncated or damaged file and count the damage instead of failing."}};
    decoder.notes = std::move(notes) + " Video is never decoded, only reported; time stamps are not applied.";
    decoder.run = std::move(run);
    registry::Sample file;
    file.format = info.id;
    file.name = std::move(sample);
    for (const auto b : bytes) file.bytes.push_back(std::byte{b});
    info.family = "video";
    target.addFormat(std::move(info));
    target.addDecoder(std::move(decoder));
    target.addSample(std::move(file));
}
av::detail::View Raw(registry::Bytes bytes) { return {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()}; }
}

void arken_fmt_avcontainers_register(registry::Registry& target) {
    Add(target, {"avi", "AVI video (audio track)", "", {"avi"}, "video/x-msvideo", [](registry::Bytes bytes) {
            const auto v = Raw(bytes);
            return v.is(0, "RIFF") && v.is(8, "AVI ");
        }},
        "RIFF AVI and OpenDML; PCM 8/16/24/32-bit, MPEG audio Layers I-III, IMA and Microsoft ADPCM, A-law and mu-law. AC-3, DTS, AAC, WMA, float PCM and DV type 1 are rejected.",
        Run<av::DecodeAvi>, "pcm16-mono", AviSample());
    Add(target, {"flv", "Flash Video (audio track)", "", {"flv"}, "video/x-flv", [](registry::Bytes bytes) {
            const auto v = Raw(bytes);
            return v.is(0, "FLV") && v.size >= 9 && v[3] == 1;
        }},
        "FLV 1; MP3, PCM, Flash ADPCM, A-law and mu-law. AAC, Nellymoser, Speex, enhanced and encrypted audio are rejected.",
        Run<av::DecodeFlv>, "mulaw-mono", FlvSample());
    Add(target, {"mpegts", "MPEG transport stream (audio track)", "", {"ts", "m2ts", "mts"}, "video/mp2t", [](registry::Bytes bytes) {
            const auto v = Raw(bytes);
            for (const std::size_t size : {std::size_t(188), std::size_t(192), std::size_t(204)}) {
                const std::size_t first = size == 192 ? 4 : 0;
                if (v.has(first, 2 * size + 1) && v[first] == 0x47 && v[first + size] == 0x47 && v[first + 2 * size] == 0x47) return true;
            }
            return false;
        }},
        "188, 192 and 204-byte packets, PAT and PMT; MPEG audio (stream types 0x03, 0x04) and Blu-ray LPCM. AAC, AC-3, DTS and scrambled audio are rejected.",
        Run<av::DecodeMpegTs>, "mp2-silence", TsSample());
    Add(target, {"mpegps", "MPEG program stream (audio track)", "", {"mpg", "mpeg", "vob"}, "video/mpeg", [](registry::Bytes bytes) {
            const auto v = Raw(bytes);
            return v.size >= 4 && v.be32(0) == 0x1baU;
        }},
        "MPEG-1 and MPEG-2 packs; MPEG audio (ids 0xC0-0xDF) and DVD LPCM 16/20/24-bit. AC-3, DTS and scrambled audio are rejected.",
        Run<av::DecodeMpegPs>, "dvd-lpcm16-stereo", PsSample());
}
