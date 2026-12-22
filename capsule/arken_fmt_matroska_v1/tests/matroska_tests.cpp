#include "writer.hpp"
#include <algorithm>
#include <functional>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace {
using namespace mk;
namespace matroska = arken::fmt::matroska;
namespace registry = arken::file_conversion::v1::registry;
using matroska::Error;

Buffer Pcm16(const std::vector<int>& samples) {
    Buffer out;
    for (const int s : samples) {
        out.push_back(std::byte(unsigned(s) & 0xFF));
        out.push_back(std::byte((unsigned(s) >> 8) & 0xFF));
    }
    return out;
}
std::vector<int> Ramp(int first, int count) {
    std::vector<int> out;
    for (int i = 0; i < count; ++i) out.push_back(first + i);
    return out;
}
std::vector<std::int32_t> Expect(int first, int count) {
    std::vector<std::int32_t> out;
    for (int i = 0; i < count; ++i) out.push_back(first + i);
    return out;
}
Buffer PcmTrack(unsigned number = 1, const Buffer& extra = {}) { return Audio(number, "A_PCM/INT/LIT", 1000, 1, 16, extra); }
void Same(const matroska::DecodeResult& r, const std::vector<std::int32_t>& expected, const std::string& what) {
    Check(bool(r), what + ": " + std::string(matroska::ErrorCode(r.error)));
    Check(r.audio.samples == expected, what + ": wrong samples (" + std::to_string(r.audio.samples.size()) + ")");
    Check(r.audio.frames * r.audio.channels == r.audio.samples.size(), what + ": wrong frame count");
}
void Fails(const Buffer& file, Error error, const std::string& what, const matroska::DecodeOptions& options = {}, const matroska::Limits& limits = {}) {
    const auto r = matroska::Decode(file, options, limits);
    Check(r.error == error, what + ": got " + std::string(matroska::ErrorCode(r.error)));
    Check(r.audio.samples.empty(), what + ": failure carries audio");
    Check(!matroska::ErrorText(r).empty(), what + ": no message");
}

void Structure() {
    const auto a = Simple(1, 0, Pcm16(Ramp(0, 10))), b = Simple(1, 10, Pcm16(Ramp(10, 10)));
    const auto expected = Expect(0, 20);
    Same(matroska::Decode(File(PcmTrack(), Cluster(0, Cat({a, b})))), expected, "one cluster");
    Same(matroska::Decode(File(PcmTrack(), Cat({Cluster(0, a), Cluster(0, b)}), "webm")), expected, "two clusters");
    Same(matroska::Decode(File(PcmTrack(), Cluster(0, Cat({Group(1, 0, Pcm16(Ramp(0, 10))), Group(1, 10, Pcm16(Ramp(10, 10)))})))), expected, "block groups");
    const auto time = U(0xE7, 0);
    // Unknown-size segment and clusters (live WebM), in every combination and with cues after.
    const auto cues = E(0x1C53BB6B, E(0xBB, U(0xB3, 0)));
    for (const unsigned width : {1u, 2u, 4u, 8u}) {
        const auto clusters = Cat({Unsized(0x1F43B675, Cat({time, a}), width), Unsized(0x1F43B675, Cat({time, b}), width)});
        const auto body = Cat({Info(), Tracks(PcmTrack()), clusters, cues});
        Same(matroska::Decode(Cat({Header(), Unsized(0x18538067, body, width)})), expected, "unknown sizes");
        Same(matroska::Decode(Cat({Header(), Segment(body)})), expected, "unknown cluster sizes in a sized segment");
        const auto open = Unsized(0x1C53BB6B, Unsized(0xBB, U(0xB3, 0), width), width);
        Same(matroska::Decode(Cat({Header(), Unsized(0x18538067, Cat({Info(), Tracks(PcmTrack()), clusters, open, Unsized(0x1254C367, {}, width)}), width)})), expected, "unsized cues");
        const auto next = matroska::Decode(Cat({Header(), Unsized(0x18538067, body, width), Header(), Segment(body)}));
        Same(next, expected, "concatenated file");
        Check(next.report.additionalSegments == 1 && next.report.trailingBytes == 0, "second segment not reported");
    }
    // Filler between the header elements of a live stream (Matroska test file 4) is skipped and counted.
    const Buffer filler(40, std::byte{0x0A});
    const auto live = Unsized(0x1F43B675, Cat({time, a, b}));
    const auto junk = matroska::Decode(Cat({Header(), Unsized(0x18538067, Cat({filler, Info(), filler, Tracks(PcmTrack()), filler, live}), 1)}));
    Same(junk, expected, "filler in a live header");
    Check(junk.report.junkBytes == 120, "filler not counted");
    Fails(Cat({Header(), Segment(Cat({filler, Info(), Tracks(PcmTrack()), live}))}), Error::invalid_element, "filler in a sized segment");
    Fails(Cat({Header(), Unsized(0x18538067, Cat({Info(), Tracks(PcmTrack()), live, filler, live}), 1)}), Error::invalid_element, "damage between clusters");
    // Void and CRC-32 everywhere, long size forms, unknown elements, tracks after the clusters.
    const auto pad = E(0xEC, Buffer(5)), crc = E(0xBF, Buffer(4));
    const auto odd = E(0x4DBC, Buffer(3));
    const auto cluster = E(0x1F43B675, Cat({crc, time, pad, a, odd, U(0xA7, 0), b, pad}), 8);
    const auto tracks = E(0x1654AE6B, Cat({crc, pad, E(0xAE, Cat({crc, U(0xD7, 1), pad, odd, U(0x83, 2), E(0x86, T(std::string_view("A_PCM/INT/LIT\0\0", 15))),
        E(0xE1, Cat({pad, F(0xB5, 1000), U(0x6264, 16)}))}), 4)}));
    const auto tags = E(0x1254C367, {}), chapters = E(0x1043A770, {}), attachments = E(0x1941A469, {});
    const auto messy = matroska::Decode(Cat({Header(), pad, Segment(Cat({crc, E(0x114D9B74, {}), pad, Info(), cluster, tracks, tracks, tags, tags, chapters, attachments, odd})), O({0, 1, 2})}));
    Same(messy, expected, "padding and unknown elements");
    Check(messy.report.unknownElements == 2 && messy.report.tags == 2 && messy.report.chapters == 1 && messy.report.attachments == 1
        && messy.report.trailingBytes == 3, "ignored elements not counted");
    // Text that the audio model cannot hold is counted: the title and the selected track's name.
    const auto named = matroska::Decode(Cat({Header(), Segment(Cat({E(0x1549A966, E(0x7BA9, T("Title"))),
        Tracks(Cat({PcmTrack(1, E(0x536E, T("Main"))), PcmTrack(2, E(0x536E, T("Other")))})), Cluster(0, Cat({a, b}))}))}));
    Same(named, expected, "names");
    Check(named.report.names == 2, "dropped names not counted");
    // An EBML header without DocType means matroska; SamplingFrequency as a 32-bit float.
    Same(matroska::Decode(Cat({E(0x1A45DFA3, {}), Segment(Cat({Tracks(E(0xAE, Cat({U(0xD7, 200), U(0x83, 2), E(0x86, T("A_PCM/INT/LIT")),
        E(0xE1, Cat({E(0xB5, O({0x44, 0x7A, 0, 0})), U(0x6264, 16)}))}))), Cluster(0, Cat({Simple(200, 0, Pcm16(Ramp(0, 20)))}))}))})), expected, "defaults");
}

void Lacing() {
    for (const unsigned mode : {unsigned(xiph), unsigned(ebml), unsigned(fixedSize)}) {
        const std::vector<std::vector<int>> shapes = {{1}, {3, 3, 3, 3}, {1, 127, 128, 255, 2, 300, 9000, 1}, {600, 1, 600}};
        for (const auto& shape : shapes) {
            if (mode == fixedSize && std::adjacent_find(shape.begin(), shape.end(), std::not_equal_to<>()) != shape.end()) continue;
            std::vector<Buffer> frames;
            int at = 0;
            for (const int n : shape) {
                frames.push_back(Pcm16(Ramp(at, n)));
                at += n;
            }
            const auto r = matroska::Decode(File(PcmTrack(), Cluster(0, Simple(1, 0, Lace(mode, frames), mode))));
            Same(r, Expect(0, at), "lacing mode " + std::to_string(mode));
            Check(r.report.codecFrames == shape.size() && r.report.blocks == 1, "laced frames miscounted");
        }
        std::vector<Buffer> many(256, Pcm16({7}));
        Check(matroska::Decode(File(PcmTrack(), Cluster(0, Group(1, 0, Lace(mode, many), 0, mode)))).audio.frames == 256, "256 laced frames");
        Fails(File(PcmTrack(), Cluster(0, Simple(1, 0, {}, mode))), Error::invalid_lacing, "empty laced block");
        if (mode != fixedSize) {
            Fails(File(PcmTrack(), Cluster(0, Simple(1, 0, O({1, mode == xiph ? 200u : 0x80u | 100u, 0, 0}), mode))), Error::invalid_lacing, "lace beyond the block");
            Fails(File(PcmTrack(), Cluster(0, Simple(1, 0, O({3, 255}), mode))), Error::invalid_lacing, "lace sizes cut");
        }
    }
    Fails(File(PcmTrack(), Cluster(0, Simple(1, 0, O({1, 1, 2, 3}), fixedSize))), Error::invalid_lacing, "uneven fixed lacing");
    Fails(File(PcmTrack(), Cluster(0, Simple(1, 0, O({2, 0x81, 0x80, 1, 2, 3}), ebml))), Error::invalid_lacing, "negative EBML lace size");
}

void Pcm() {
    const auto decode = [](std::string_view codec, unsigned bits, unsigned channels, const Buffer& data) {
        return matroska::Decode(File(Audio(1, codec, 48000, channels, bits), Cluster(0, Simple(1, 0, data))));
    };
    Same(decode("A_PCM/INT/LIT", 8, 1, O({0, 128, 255})), {-128, 0, 127}, "8-bit");
    Same(decode("A_PCM/INT/BIG", 8, 1, O({0, 128, 255})), {-128, 0, 127}, "8-bit big");
    Same(decode("A_PCM/INT/LIT", 16, 2, O({0, 128, 255, 127})), {-32768, 32767}, "16-bit little");
    Same(decode("A_PCM/INT/BIG", 16, 2, O({128, 0, 127, 255})), {-32768, 32767}, "16-bit big");
    Same(decode("A_PCM/INT/LIT", 24, 1, O({0, 0, 128, 255, 255, 127, 255, 255, 255})), {-8388608, 8388607, -1}, "24-bit little");
    Same(decode("A_PCM/INT/BIG", 24, 1, O({128, 0, 0, 127, 255, 255, 0, 0, 1})), {-8388608, 8388607, 1}, "24-bit big");
    Same(decode("A_PCM/INT/LIT", 32, 1, O({0, 0, 0, 128, 255, 255, 255, 127})), {INT32_MIN, INT32_MAX}, "32-bit little");
    Same(decode("A_PCM/INT/BIG", 32, 1, O({128, 0, 0, 0, 127, 255, 255, 255})), {INT32_MIN, INT32_MAX}, "32-bit big");
    Check(decode("A_PCM/INT/LIT", 16, 8, Buffer(32)).audio.channels == 8, "8 channels");
    const auto fails = [&](std::string_view codec, unsigned bits, unsigned channels, const Buffer& data, Error error, const char* what) {
        Fails(File(Audio(1, codec, 48000, channels, bits), Cluster(0, Simple(1, 0, data))), error, what);
    };
    fails("A_PCM/INT/LIT", 16, 9, Buffer(18), Error::channel_limit, "9 channels");
    fails("A_PCM/INT/LIT", 16, 0, Buffer(18), Error::channel_limit, "no channels");
    for (const unsigned bits : {0u, 1u, 12u, 20u, 64u}) fails("A_PCM/INT/LIT", bits, 1, Buffer(8), Error::unsupported_bit_depth, "odd bit depth");
    fails("A_PCM/INT/LIT", 16, 2, Buffer(6), Error::corrupt_stream, "partial frame");
    fails("A_PCM/FLOAT/IEEE", 32, 1, Buffer(8), Error::unsupported_float, "float PCM");
    for (const double rate : {0.0, -1.0, 44100.5, 1e300, 768001.0, double(NAN)})
        Fails(File(Audio(1, "A_PCM/INT/LIT", rate, 1, 16), Cluster(0, Simple(1, 0, Buffer(4)))), Error::sample_rate_limit, "bad rate");
    // A_MS/ACM: WAVEFORMATEX in CodecPrivate.
    const auto wave = [](unsigned tag, unsigned bits, const Buffer& tail = {}) {
        return E(0x63A2, Cat({O({tag & 255, tag >> 8, 2, 0, 0x44, 0xAC, 0, 0, 0, 0, 0, 0, 2 * bits / 8, 0, bits, 0, unsigned(tail.size()), 0}), tail}));
    };
    const auto acm = [&](const Buffer& priv) { return File(Audio(1, "A_MS/ACM", 44100, 2, 0, priv), Cluster(0, Simple(1, 0, O({1, 0, 2, 0})))); };
    Same(matroska::Decode(acm(wave(1, 16))), {1, 2}, "ACM PCM");
    const auto extensible = matroska::Decode(acm(wave(0xFFFE, 16, O({16, 0, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71}))));
    Same(extensible, {1, 2}, "ACM extensible PCM");
    Check(extensible.audio.channelMask == 3u, "channel mask lost");
    const auto unassigned = matroska::Decode(acm(wave(0xFFFE, 16, O({16, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71}))));
    Check(bool(unassigned) && unassigned.audio.channelMask == 0u, "zero channel mask lost");
    Fails(acm(wave(3, 32)), Error::unsupported_float, "ACM float");
    Fails(acm(wave(0x161, 16)), Error::unsupported_codec, "ACM WMA");
    Fails(acm({}), Error::invalid_codec_header, "ACM without a header");
}

void Trimming() {
    const auto delay = U(0x56AA, 5'000'000); // 5 samples at 1000 Hz
    const auto block = [](int first) { return Pcm16(Ramp(first, 10)); };
    auto r = matroska::Decode(File(PcmTrack(1, delay), Cluster(0, Cat({Simple(1, 0, block(0)), Group(1, 10, block(10), 3'000'000)}))));
    Same(r, Expect(5, 12), "delay and discard");
    Check(r.report.trimmedLeading == 5 && r.report.trimmedTrailing == 3 && r.report.startMicroseconds == -5000, "trim report");
    // Negative DiscardPadding trims the start of its block; both can hit the only block.
    Same(matroska::Decode(File(PcmTrack(), Cluster(0, Cat({Group(1, 0, block(0), -4'000'000), Simple(1, 10, block(10))})))), Expect(4, 16), "negative discard");
    Same(matroska::Decode(File(PcmTrack(1, delay), Cluster(0, Group(1, 0, block(0), 3'000'000)))), Expect(5, 2), "one short block");
    // A delay longer than the first blocks, a discard longer than its block.
    Same(matroska::Decode(File(PcmTrack(1, U(0x56AA, 12'000'000)), Cluster(0, Cat({Simple(1, 0, block(0)), Simple(1, 10, block(10)), Group(1, 20, block(20), 60'000'000)})))),
        Expect(12, 8), "delay over two blocks");
    Fails(File(PcmTrack(1, U(0x56AA, 10'000'000)), Cluster(0, Simple(1, 0, block(0)))), Error::no_audio_data, "everything trimmed");
    Fails(File(PcmTrack(1, U(0x56AA, ~0ull)), Cluster(0, Simple(1, 0, block(0)))), Error::no_audio_data, "absurd delay");
    Fails(File(PcmTrack(), Cluster(0, Group(1, 0, block(0), INT64_MIN))), Error::invalid_element, "absurd discard");
    // Discard in the middle of the track, applied to a laced block as a whole.
    const auto laced = Lace(fixedSize, {Pcm16(Ramp(0, 5)), Pcm16(Ramp(5, 5))});
    Same(matroska::Decode(File(PcmTrack(), Cluster(0, Cat({Group(1, 0, laced, 7'000'000, fixedSize), Simple(1, 10, Pcm16(Ramp(3, 4)))})))), Expect(0, 7), "laced discard");
    // Gaps in the timeline are reported, not filled.
    r = matroska::Decode(File(PcmTrack(), Cat({Cluster(1000, Simple(1, 0, block(0))), Cluster(1500, Simple(1, 0, block(10))), Cluster(1510, Simple(1, 0, block(20)))})));
    Same(r, Expect(0, 30), "gap");
    Check(r.report.timestampGaps == 1 && r.report.startMicroseconds == 1'000'000, "gap report");
}

void Selection() {
    const auto video = E(0xAE, Cat({U(0xD7, 1), U(0x83, 1), E(0x86, T("V_VP8"))}));
    const auto subtitle = E(0xAE, Cat({U(0xD7, 5), U(0x83, 0x11), E(0x86, T("S_TEXT/UTF8"))}));
    const auto button = E(0xAE, Cat({U(0xD7, 6), U(0x83, 0x12), E(0x86, T("B_VOBBTN"))}));
    const auto tracks = Cat({video, Audio(3, "A_AAC", 48000, 2, 0), subtitle, PcmTrack(4), button, PcmTrack(7)});
    const auto clusters = Cluster(0, Cat({Simple(1, 0, Buffer(9)), Simple(3, 0, Buffer(9)), Simple(5, 0, Buffer(2)), Simple(4, 0, Pcm16({1, 2})), Simple(7, 0, Pcm16({3, 4}))}));
    const auto file = File(tracks, clusters);
    const auto r = matroska::Decode(file);
    Check(r.error == Error::unsupported_codec && r.detail == "A_AAC" && matroska::ErrorText(r).find("A_AAC") != std::string::npos, "AAC not named");
    const auto second = matroska::Decode(file, {2});
    Same(second, {1, 2}, "second audio track");
    Check(second.report.audioTracks == 3 && second.report.videoTracks == 1 && second.report.subtitleTracks == 1 && second.report.otherTracks == 1
        && second.report.otherBlocks == 4 && second.report.trackNumber == 4, "track report");
    Same(matroska::Decode(file, {3}), {3, 4}, "third audio track");
    Fails(file, Error::track_not_found, "fourth audio track", {4});
    Fails(file, Error::track_not_found, "track zero", {0});
    Fails(File(video, Cluster(0, Simple(1, 0, Buffer(9)))), Error::no_audio_track, "video only");
    for (const std::string_view codec : {"A_AAC", "A_AC3", "A_EAC3", "A_DTS", "A_TRUEHD", "A_MPEG/L1", "A_AAC/MPEG4/LC", "A_REAL/COOK", "A_WAVPACK4", "A_TTA1", "A_ALAC", "A_QUICKTIME"}) {
        const auto bad = matroska::Decode(File(Audio(1, codec, 48000, 2, 0), Cluster(0, Simple(1, 0, Buffer(9)))));
        Check(bad.error == Error::unsupported_codec && bad.detail == codec, "codec not rejected by name");
    }
    const auto hostile = matroska::Decode(File(Audio(1, "A_\x1b[31m", 48000, 2, 0), Cluster(0, Simple(1, 0, Buffer(9)))));
    Check(hostile.error == Error::unsupported_codec && hostile.detail == "an unnamed codec", "control characters repeated");
    Fails(File(Cat({PcmTrack(1), PcmTrack(1)}), Cluster(0, Simple(1, 0, Buffer(4)))), Error::invalid_element, "duplicate track number");
}

void Encodings() {
    const auto encoding = [](const Buffer& content) { return E(0x6D80, E(0x6240, content)); };
    const auto strip = [&](unsigned scope) { return encoding(Cat({U(0x5031, 0), U(0x5032, scope), U(0x5033, 0), E(0x5034, Cat({U(0x4254, 3), E(0x4255, O({9, 0}))}))})); };
    const auto r = matroska::Decode(File(PcmTrack(1, strip(1)), Cluster(0, Cat({Simple(1, 0, O({1, 0})), Simple(1, 2, Lace(fixedSize, {O({2, 0}), O({3, 0})}), fixedSize)}))));
    Same(r, {9, 1, 9, 2, 9, 3}, "header stripping");
    // zlib stream of 01 00 02 00 03 00 (python zlib level 9).
    const auto packed = O({0x78, 0xda, 0x63, 0x64, 0x60, 0x62, 0x60, 0x66, 0x00, 0x00, 0x00, 0x1a, 0x00, 0x07});
    const auto zlib = encoding(E(0x5034, {}));
    Same(matroska::Decode(File(PcmTrack(1, zlib), Cluster(0, Simple(1, 0, packed)))), {1, 2, 3}, "zlib");
    auto damaged = packed;
    damaged.back() = std::byte{8};
    Fails(File(PcmTrack(1, zlib), Cluster(0, Simple(1, 0, damaged))), Error::corrupt_compression, "bad Adler-32");
    Fails(File(PcmTrack(1, zlib), Cluster(0, Simple(1, 0, Buffer(20)))), Error::corrupt_compression, "not zlib");
    matroska::Limits limits;
    limits.maximumFrameBytes = 5;
    Fails(File(PcmTrack(1, zlib), Cluster(0, Simple(1, 0, packed))), Error::frame_size_limit, "stored frame limit", {}, limits);
    limits.maximumFrameBytes = 14;
    limits.maximumExpandedBytes = 6;
    Check(bool(matroska::Decode(File(PcmTrack(1, zlib), Cluster(0, Simple(1, 0, packed))), {}, limits)), "expansion at the limit");
    limits.maximumExpandedBytes = 5;
    Fails(File(PcmTrack(1, zlib), Cluster(0, Simple(1, 0, packed))), Error::frame_size_limit, "expansion limit", {}, limits);
    for (const unsigned algorithm : {1u, 2u, 9u})
        Fails(File(PcmTrack(1, encoding(E(0x5034, U(0x4254, algorithm)))), Cluster(0, Simple(1, 0, packed))), Error::unsupported_compression, "other compression");
    Fails(File(PcmTrack(1, E(0x6D80, Cat({E(0x6240, E(0x5034, {})), E(0x6240, E(0x5034, {}))}))), Cluster(0, Simple(1, 0, packed))), Error::unsupported_compression, "nested zlib");
    Fails(File(PcmTrack(1, encoding(Cat({U(0x5033, 1), E(0x5035, {})}))), Cluster(0, Simple(1, 0, packed))), Error::encrypted_track, "encryption");
}

const Buffer opusHead = Cat({T("OpusHead"), O({1, 1, 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0})});
void Codecs() {
    const auto silence = O({0xF8, 0xFF, 0xFE});
    const auto opus = [&](const Buffer& head, const Buffer& blocks) { return File(Audio(1, "A_OPUS", 48000, 1, 0, head.empty() ? Buffer{} : E(0x63A2, head)), Cluster(0, blocks)); };
    auto r = matroska::Decode(opus(opusHead, Cat({Simple(1, 0, silence), Simple(1, 20, silence)})));
    Check(bool(r) && r.audio.frames == 1920 - 312 && r.audio.sampleRate == 48000 && r.report.lossy, "opus pre-skip");
    r = matroska::Decode(opus({}, Simple(1, 0, silence)));
    Check(bool(r) && r.audio.frames == 960, "opus without a header");
    r = matroska::Decode(opus(opusHead, Cat({Simple(1, 0, silence), Simple(1, 20, {}), Simple(1, 40, silence)})));
    Check(bool(r) && r.audio.frames == 2880 - 312 && r.report.concealedFrames == 1, "empty opus frame");
    r = matroska::Decode(File(Audio(1, "A_OPUS", 48000, 1, 0, Cat({E(0x63A2, opusHead), U(0x56AA, 6'500'000)})), Cluster(0, Simple(1, 0, silence))));
    Check(bool(r) && !r.report.preSkipDiffers, "matching CodecDelay flagged");
    r = matroska::Decode(File(Audio(1, "A_OPUS", 48000, 1, 0, Cat({E(0x63A2, opusHead), U(0x56AA, 0)})), Cluster(0, Simple(1, 0, silence))));
    Check(bool(r) && r.audio.frames == 648 && r.report.preSkipDiffers, "differing CodecDelay not flagged");
    for (const unsigned family : {2u, 3u, 255u}) {
        auto head = opusHead;
        head[18] = std::byte(family);
        Fails(opus(head, Simple(1, 0, silence)), Error::unsupported_channel_mapping, "mapping family");
    }
    auto head = opusHead;
    head[9] = std::byte{3};
    Fails(opus(head, Simple(1, 0, silence)), Error::invalid_codec_header, "family 0 with 3 channels");
    head[18] = std::byte{1};
    Fails(opus(head, Simple(1, 0, silence)), Error::invalid_codec_header, "family 1 without a table");
    head.insert(head.end(), {std::byte{2}, std::byte{1}, std::byte{0}, std::byte{2}, std::byte{3}});
    Fails(opus(head, Simple(1, 0, silence)), Error::invalid_codec_header, "mapping beyond the streams");
    Fails(opus(opusHead, Simple(1, 0, O({0xFF}))), Error::corrupt_stream, "damaged opus packet");
    for (const std::string_view codec : {"A_VORBIS", "A_FLAC"}) {
        Fails(File(Audio(1, codec, 48000, 1, 0), Cluster(0, Simple(1, 0, Buffer(9)))), Error::invalid_codec_header, "missing CodecPrivate");
        for (const unsigned fill : {0u, 2u, 255u})
            Fails(File(Audio(1, codec, 48000, 1, 0, E(0x63A2, Buffer(80, std::byte(fill)))), Cluster(0, Simple(1, 0, Buffer(9)))), Error::invalid_codec_header, "garbage CodecPrivate");
    }
    const auto mpeg = [](const Buffer& data) { return File(Audio(1, "A_MPEG/L3", 48000, 1, 0), Cluster(0, Simple(1, 0, data))); };
    Fails(mpeg(Buffer(9)), Error::corrupt_stream, "no MPEG sync");
    Fails(mpeg(O({0xFF, 0xFF, 0x90, 0x00, 0})), Error::unsupported_codec, "MPEG Layer I");
    Fails(mpeg(O({0xFF, 0xFB, 0x00, 0x00, 0})), Error::unsupported_codec, "free format");
    Fails(mpeg(O({0xFF, 0xFB, 0x90, 0x00, 0})), Error::truncated, "cut MPEG frame");
    // A silent MPEG-1 Layer III mono frame (all-zero side information), split over two blocks.
    Buffer frame = Cat({O({0xFF, 0xFB, 0x90, 0xC4}), Buffer(413)});
    const auto half = Buffer(frame.begin(), frame.begin() + 200), rest = Buffer(frame.begin() + 200, frame.end());
    r = matroska::Decode(File(Audio(1, "A_MPEG/L3", 44100, 1, 0), Cluster(0, Cat({Simple(1, 0, half), Simple(1, 1, rest)}))));
    Check(bool(r) && r.audio.frames == 1152 && r.audio.sampleRate == 44100 && r.audio.channels == 1, "split MPEG frame");
    auto stereo = frame;
    stereo[3] = std::byte{0x04};
    Fails(mpeg(Cat({frame, stereo})), Error::format_change, "mono to stereo");
}

void Rejections() {
    const auto good = File(PcmTrack(), Cluster(0, Simple(1, 0, Pcm16({1, 2}))));
    Fails({}, Error::truncated, "empty");
    Fails(T("RIFF....WAVEfmt "), Error::wrong_magic, "RIFF");
    Fails(Cat({Header("custom"), Segment({})}), Error::unsupported_doctype, "other doctype");
    Fails(Cat({Header("matroska", 9), Segment({})}), Error::unsupported_version, "future version");
    Fails(Header(), Error::truncated, "header only");
    Fails(Cat({Header(), Segment(Info())}), Error::missing_tracks, "no tracks");
    Fails(File(PcmTrack(), {}), Error::no_audio_data, "no clusters");
    Fails(File(PcmTrack(), Cluster(0, {})), Error::no_audio_data, "empty cluster");
    Fails(File(PcmTrack(), Cluster(0, Simple(1, 0, {}))), Error::no_audio_data, "empty block");
    Fails(File(PcmTrack(), Cluster(~0ull, Simple(1, 0, Buffer(2)))), Error::invalid_timestamp, "timestamp overflow");
    Fails(File(PcmTrack(), Cluster(0, E(0xA0, U(0x9B, 1)))), Error::invalid_element, "group without a block");
    Fails(File(PcmTrack(), Cluster(0, O({0xA3, 0x82, 0x81, 0}))), Error::invalid_element, "short block");
    Fails(File(PcmTrack(), Cat({Cluster(0, O({0xA3, 0x8F, 0x81, 0})), E(0xEC, Buffer(40))})), Error::invalid_element, "child beyond its parent");
    Fails(File(PcmTrack(), Cluster(0, O({0x00, 0x81, 0x81, 0}))), Error::invalid_element, "invalid id");
    Fails(File(PcmTrack(), Cluster(0, O({0xFF, 0x81, 0x81}))), Error::invalid_element, "reserved id");
    Fails(Cat({Header(), Segment(Unsized(0x1654AE6B, PcmTrack()))}), Error::invalid_element, "unsized tracks");
    for (std::size_t cut = 0; cut < good.size(); ++cut)
        Fails(Buffer(good.begin(), good.begin() + std::ptrdiff_t(cut)), Error::truncated, "prefix of " + std::to_string(cut));
}

void LimitBoundaries() {
    const auto file = File(Cat({PcmTrack(1), PcmTrack(2)}), Cluster(0, Cat({Simple(1, 0, Pcm16(Ramp(0, 10))), Simple(1, 10, Pcm16(Ramp(10, 10)))})));
    const auto check = [&](auto field, std::uint64_t at, Error error, const char* what) {
        matroska::Limits limits;
        limits.*field = static_cast<std::remove_reference_t<decltype(limits.*field)>>(at);
        Same(matroska::Decode(file, {}, limits), Expect(0, 20), std::string(what) + " at the limit");
        limits.*field -= 1;
        Fails(file, error, what, {}, limits);
    };
    check(&matroska::Limits::maximumSourceBytes, file.size(), Error::source_limit, "source bytes");
    check(&matroska::Limits::maximumTotalSamples, 20, Error::sample_limit, "samples");
    check(&matroska::Limits::maximumFrames, 2, Error::frame_limit, "codec frames");
    check(&matroska::Limits::maximumFrameBytes, 20, Error::frame_size_limit, "frame bytes");
    check(&matroska::Limits::maximumTracks, 2, Error::metadata_limit, "tracks");
    check(&matroska::Limits::maximumChannels, 1, Error::channel_limit, "channels");
    check(&matroska::Limits::maximumSampleRate, 1000, Error::sample_rate_limit, "sample rate");
    matroska::Limits limits;
    // Empty clusters cost five bytes each in the source and more than that in memory.
    limits.maximumClusters = 2;
    const auto one = Cluster(0, Simple(1, 0, Pcm16({1})));
    Check(bool(matroska::Decode(File(PcmTrack(), Cat({one, one})), {}, limits)), "clusters at the limit");
    Fails(File(PcmTrack(), Cat({one, one, E(0x1F43B675, {})})), Error::metadata_limit, "clusters", {}, limits);
    limits = {};
    limits.maximumCodecPrivateBytes = 18;
    Fails(File(Audio(1, "A_OPUS", 48000, 1, 0, E(0x63A2, opusHead)), Cluster(0, Simple(1, 0, O({0xF8, 0xFF, 0xFE})))), Error::metadata_limit, "private bytes", {}, limits);
    // 120 ms of silence from three bytes: the budget holds while decoding.
    Buffer blocks;
    for (int i = 0; i < 200; ++i) {
        const auto block = Simple(1, i, O({0xFB, 0x06, 0xFF, 0xFE})); // code 3, six CBR 20 ms frames: damaged on purpose below
        blocks.insert(blocks.end(), block.begin(), block.end());
    }
    limits = {};
    limits.maximumTotalSamples = 1000;
    const auto r = matroska::Decode(File(Audio(1, "A_OPUS", 48000, 1, 0, E(0x63A2, opusHead)), Cluster(0, blocks)), {}, limits);
    Check(!r && r.audio.samples.empty(), "opus expansion not bounded");
    // A hostile Vorbis codebook of 2^23 entries is refused before libvorbis sees it.
    const auto id = Cat({O({1}), T("vorbis"), O({0, 0, 0, 0, 1, 0x44, 0xAC, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xB8, 1})});
    const auto comment = Cat({O({3}), T("vorbis"), O({0, 0, 0, 0, 0, 0, 0, 0, 1})});
    const auto setup = Cat({O({5}), T("vorbis"), O({0xFF, 0x42, 0x43, 0x56, 1, 0, 0, 0, 0x80, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0})});
    const auto priv = Cat({O({2, unsigned(id.size()), unsigned(comment.size())}), id, comment, setup});
    Fails(File(Audio(1, "A_VORBIS", 44100, 1, 0, E(0x63A2, priv)), Cluster(0, Simple(1, 0, Buffer(9)))), Error::invalid_codec_header, "hostile codebook");
    // A well-formed book of 2^17 entries, which libvorbis would sort on the stack.
    const auto wide = Cat({O({5}), T("vorbis"), O({0, 66, 67, 86, 1, 0, 0, 0, 2, 33, 0, 128, 0})});
    Fails(File(Audio(1, "A_VORBIS", 44100, 1, 0, E(0x63A2, Cat({O({2, unsigned(id.size()), unsigned(comment.size())}), id, comment, wide}))),
        Cluster(0, Simple(1, 0, Buffer(9)))), Error::invalid_codec_header, "wide codebook");
}

// A stand-in encoder: this capsule only reads, and must be provable on its own.
void Registry() {
    registry::Registry formats;
    arken_fmt_matroska_register(formats);
    registry::FormatInfo probe;
    probe.id = "probe"; probe.name = "Probe"; probe.family = "audio"; probe.extensions = {"probe"}; probe.mediaType = "application/x-probe";
    formats.addFormat(std::move(probe));
    registry::Encoder encoder;
    encoder.format = "probe"; encoder.model = "audio";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        const auto& audio = registry::ModelAs<arken::audio::v1::Audio>(model);
        registry::Encoded out;
        Check(audio.samples.size() == audio.frames * audio.channels, "inconsistent model");
        for (const auto s : audio.samples) out.bytes.push_back(std::byte(std::uint32_t(s) & 0xFF));
        return out;
    };
    formats.addEncoder(std::move(encoder));
    for (const char* id : {"mkv", "webm", "mka"}) Check(formats.format(id) && formats.formatForFileName(std::string("Movie.") + id) == formats.format(id), "format lookup");
    Check(formats.format("mkv")->mediaType == "video/x-matroska" && formats.format("webm")->mediaType == "video/webm" && formats.format("mka")->mediaType == "audio/x-matroska", "media types");
    unsigned samples = 0;
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "probe", sample.bytes);
        Check(bool(converted), sample.format + " sample failed: " + (converted.failure ? converted.failure->code : ""));
        Check(converted.bytes.size() == (sample.format == "webm" ? 1920u - 312 - 500 : 4u), sample.format + " sample length " + std::to_string(converted.bytes.size()));
        Check(formats.convert(sample.format, "probe", sample.bytes).bytes == converted.bytes, "not deterministic");
        Check(formats.format(sample.format)->sniff(sample.bytes), "sniff rejected its own sample");
        Check(formats.format("webm")->sniff(sample.bytes) == (sample.format == "webm"), "sniff confuses the doctypes");
        for (std::size_t cut = 1; cut < sample.bytes.size(); ++cut)
            Check(!formats.convert(sample.format, "probe", std::span(sample.bytes).first(cut)), "truncated sample accepted");
        ++samples;
    }
    Check(samples == 3, "one sample per format");
    const auto& mkv = formats.samples()[1];
    registry::Options options;
    options.set("track", "1");
    const auto converted = formats.convert(mkv.format, "probe", mkv.bytes, options);
    Check(bool(converted), "track option");
    const auto reported = [&](std::string_view name) {
        for (const auto& [key, value] : converted.report)
            if (key == name) return value;
        return std::string();
    };
    Check(reported("codec") == "A_PCM/INT/LIT" && reported("video_tracks_ignored") == "1" && reported("blocks_of_other_tracks_ignored") == "1" && reported("frames") == "4", "report");
    options.set("track", "2");
    Check(formats.convert("mkv", "probe", mkv.bytes, options).failure->code == "track_not_found", "missing track");
    for (const char* bad : {"0", "x", "257"}) {
        options.set("track", bad);
        Check(formats.convert("mkv", "probe", mkv.bytes, options).failure->code == "invalid_options", "bad track option");
    }
    registry::Limits limits;
    limits.maximumModelBytes = 15;
    Check(formats.convert("mkv", "probe", mkv.bytes, {}, limits).failure->code == "sample_limit", "model budget ignored");
    limits = {};
    limits.maximumItems = 0;
    Check(formats.convert("mkv", "probe", mkv.bytes, {}, limits).failure->code == "frame_limit", "item budget ignored");
}

int DecodeFile(const char* path, unsigned track, const char* output) {
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    const auto r = matroska::Decode(std::as_bytes(std::span(text)), {track});
    std::printf("%s rate=%u channels=%u bits=%u frames=%llu codec=%s detail=%s lead=%llu trail=%llu silenced=%u info=%u gaps=%u concealed=%u preskip=%d flaclen=%d trailing=%llu segments=%u delay=%llu\n",
        std::string(matroska::ErrorCode(r.error)).c_str(), r.audio.sampleRate, r.audio.channels, r.audio.bitsPerSample, static_cast<unsigned long long>(r.audio.frames),
        r.report.codecId.c_str(), r.detail.c_str(), static_cast<unsigned long long>(r.report.trimmedLeading), static_cast<unsigned long long>(r.report.trimmedTrailing),
        r.report.silencedFrames, r.report.infoFrames, r.report.timestampGaps, r.report.concealedFrames, r.report.preSkipDiffers, r.report.flacLengthDiffers,
        static_cast<unsigned long long>(r.report.trailingBytes), r.report.additionalSegments,
        static_cast<unsigned long long>(r.report.delayFrames));
    if (output && r) std::ofstream(output, std::ios::binary).write(reinterpret_cast<const char*>(r.audio.samples.data()), std::streamsize(r.audio.samples.size() * 4));
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(matroska::revision).c_str());
            return 0;
        }
        // --decode FILE TRACK [RAW-INT32-OUTPUT]: used by corpus_compare.py.
        if (!std::strcmp(argv[i], "--decode") && i + 2 < argc) return DecodeFile(argv[i + 1], unsigned(std::atoi(argv[i + 2])), i + 3 < argc ? argv[i + 3] : nullptr);
    }
    try {
        Structure(); Lacing(); Pcm(); Trimming(); Selection(); Encodings(); Codecs(); Rejections(); LimitBoundaries(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Matroska format checks passed: %u\n", checks);
    return 0;
}
