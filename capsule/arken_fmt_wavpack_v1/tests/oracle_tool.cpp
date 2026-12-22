// Manual oracle tool driven by tests/oracle.py. PCM files are right-justified int32
// little-endian interleaved samples.
//   decode <in.wv> <out.pcm>...            prints one status line per pair
//   encode <in.pcm> <rate> <channels> <bits> <mask|-> <out.wv>
//   mutate <seed> <rounds> <in.wv>...      seeded corruption with repaired block checksums
#include "arken_fmt_wavpack_v1/wavpack.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>

namespace {
namespace wavpack = arken::fmt::wavpack;
std::vector<std::byte> Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto bytes = std::as_bytes(std::span(text));
    return {bytes.begin(), bytes.end()};
}
void Save(const char* path, std::span<const std::byte> bytes) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
void Describe(const wavpack::DecodeResult& d) {
    const auto& a = d.audio;
    const auto& r = d.report;
    std::printf("%s rate=%u channels=%u bits=%u frames=%llu mask=%s lossy=%d md5=%u wrapper=%llu ids=%u unknown=%u tags=%u/%u/%u tagbytes=%llu trailing=%llu undeclared=%d version=%x blocks=%llu\n",
        std::string(wavpack::ErrorCode(d.error)).c_str(), a.sampleRate, a.channels, a.bitsPerSample, static_cast<unsigned long long>(a.frames),
        a.channelMask ? std::to_string(*a.channelMask).c_str() : "-", r.lossy, static_cast<unsigned>(r.md5),
        static_cast<unsigned long long>(r.wrapperBytes), r.channelIdentities, r.unknownMetadata, r.id3v1Tags, r.id3v2Tags, r.apeTags,
        static_cast<unsigned long long>(r.tagBytes), static_cast<unsigned long long>(r.trailingBytes), r.unknownLength, r.streamVersion,
        static_cast<unsigned long long>(r.blocks));
}
}
int main(int argc, char** argv) {
    const std::string_view verb = argc > 1 ? argv[1] : "";
    if (verb == "decode") {
        for (int i = 2; i + 1 < argc; i += 2) {
            const auto decoded = wavpack::Decode(Load(argv[i]));
            Describe(decoded);
            if (decoded) Save(argv[i + 1], std::as_bytes(std::span(decoded.audio.samples)));
        }
        return 0;
    }
    if (verb == "encode" && argc == 8) {
        arken::audio::v1::Audio audio;
        const auto bytes = Load(argv[2]);
        audio.samples.resize(bytes.size() / 4);
        std::memcpy(audio.samples.data(), bytes.data(), audio.samples.size() * 4);
        audio.sampleRate = static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 10));
        audio.channels = static_cast<std::uint32_t>(std::strtoul(argv[4], nullptr, 10));
        audio.bitsPerSample = static_cast<std::uint32_t>(std::strtoul(argv[5], nullptr, 10));
        if (std::strcmp(argv[6], "-")) audio.channelMask = static_cast<std::uint32_t>(std::strtoul(argv[6], nullptr, 0));
        audio.frames = audio.samples.size() / audio.channels;
        const auto encoded = wavpack::Encode(audio);
        std::printf("%s bytes=%zu\n", std::string(wavpack::ErrorCode(encoded.error)).c_str(), encoded.bytes.size());
        if (encoded) Save(argv[7], encoded.bytes);
        return encoded ? 0 : 1;
    }
    if (verb == "mutate" && argc > 4) {
        std::mt19937 random(static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10)));
        const auto rounds = std::strtoul(argv[3], nullptr, 10);
        unsigned long accepted = 0, rejected = 0;
        for (int i = 4; i < argc; ++i) {
            const auto original = Load(argv[i]);
            if (original.size() < 32) continue;
            for (unsigned long round = 0; round < rounds; ++round) {
                auto bytes = original;
                const std::size_t block = 0;
                const auto u32 = [&](std::size_t p) {
                    std::uint32_t v = 0;
                    for (unsigned k = 0; k < 4; ++k) v |= std::to_integer<std::uint32_t>(bytes[p + k]) << (8 * k);
                    return v;
                };
                for (unsigned edits = 1 + random() % 4; edits; --edits) {
                    // Bias towards the first bytes, where headers and decoder state live.
                    const std::size_t span = random() % 3 ? std::min<std::size_t>(bytes.size(), 512) : bytes.size();
                    bytes[random() % span] = std::byte(random() & 0xff);
                }
                // Clear the "has checksum" bit so damage reaches the decoder, and retype checksum items as ignorable.
                bytes[block + 27] &= std::byte{0xef};
                const std::size_t end = std::min<std::size_t>(bytes.size(), u32(4) + std::size_t{8});
                for (std::size_t p = 32; p + 2 <= end;) {
                    const auto raw = std::to_integer<std::uint32_t>(bytes[p]);
                    std::size_t size = std::to_integer<std::size_t>(bytes[p + 1]) * 2;
                    std::size_t head = 2;
                    if (raw & 0x80) {
                        if (p + 4 > end) break;
                        size += (std::to_integer<std::size_t>(bytes[p + 2]) << 9) + (std::to_integer<std::size_t>(bytes[p + 3]) << 17);
                        head = 4;
                    }
                    if ((raw & 0x3f) == 0x2f) bytes[p] = (bytes[p] & std::byte{0xc0}) | std::byte{0x20};
                    p += head + size;
                }
                (wavpack::Decode(bytes) ? accepted : rejected)++;
            }
        }
        std::printf("accepted=%lu rejected=%lu\n", accepted, rejected);
        return 0;
    }
    std::fprintf(stderr, "usage: decode|encode|mutate ...\n");
    return 2;
}
