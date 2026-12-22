#include "arken_fmt_brotli_v1/brotli.hpp"
#include "arken_file_conversion_v1/models/archive.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
namespace brotli = arken::fmt::brotli;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Buffer Raw(std::string_view text) {
    Buffer out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
Buffer Hex(std::string_view text) {
    Buffer out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2)
        out.push_back(static_cast<std::byte>(std::strtoul(std::string(text.substr(i, 2)).c_str(), nullptr, 16)));
    return out;
}
struct Random {
    std::uint64_t state;
    std::uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>(state >> 33);
    }
};
// Word soup: compressible, with dictionary hits, repeats and some binary noise.
Buffer Text(std::size_t size, std::uint64_t seed) {
    static constexpr std::string_view words[] = {"the ", "conversion ", "of ", "Brotli ", "streams ", "window ",
        "information ", "\n", "2024-01-31", "<div class=\"", "\xE2\x82\xAC", "function("};
    Random random{seed};
    Buffer out;
    while (out.size() < size) {
        const auto pick = random.next() % 14;
        if (pick < 12) {
            for (const char c : words[pick]) out.push_back(static_cast<std::byte>(c));
        } else {
            out.push_back(static_cast<std::byte>(random.next()));
        }
    }
    out.resize(size);
    return out;
}
Buffer Noise(std::size_t size, std::uint64_t seed) {
    Random random{seed};
    Buffer out(size);
    for (auto& b : out) b = static_cast<std::byte>(random.next());
    return out;
}
// Hand-written streams, independent of the encoder.
class Writer {
public:
    void bits(std::uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i, ++used_) {
            if (used_ % 8 == 0) out_.push_back(std::byte{0});
            out_.back() |= static_cast<std::byte>(((value >> i) & 1u) << (used_ % 8));
        }
    }
    void align() { used_ = out_.size() * 8; }
    void bytes(const Buffer& data) {
        out_.insert(out_.end(), data.begin(), data.end());
        align();
    }
    void window(unsigned wbits) {
        if (wbits == 16) bits(0, 1);
        else if (wbits == 17) bits(1, 7);
        else if (wbits > 17) bits(1 | ((wbits - 17) << 1), 4);
        else bits(1 | ((wbits - 8) << 4), 7);
    }
    void largeWindow(unsigned wbits) {
        bits(0x11, 8);
        bits(wbits, 6);
    }
    void stored(const Buffer& data) { // 1..65536 bytes
        bits(0, 3);
        bits(static_cast<std::uint32_t>(data.size() - 1), 16);
        bits(1, 1);
        bytes(data);
    }
    void metadata(const Buffer& data) { // 0..256 bytes
        bits(0, 1);
        bits(3, 2);
        bits(0, 1);
        bits(data.empty() ? 0 : 1, 2);
        if (!data.empty()) bits(static_cast<std::uint32_t>(data.size() - 1), 8);
        bytes(data);
    }
    Buffer end() {
        bits(3, 2);
        return out_;
    }
    const Buffer& partial() const { return out_; }

private:
    Buffer out_;
    std::size_t used_ = 0;
};

void RoundTrips() {
    for (const std::size_t size : {0u, 1u, 2u, 3u, 16u, 255u, 4096u, 65536u, 65537u, 200000u})
        for (int quality = 0; quality <= 11; ++quality)
            for (int shape = 0; shape < 3; ++shape) {
                const auto plain = shape == 0 ? Text(size, size + 7) : shape == 1 ? Noise(size, size + 9) : Buffer(size);
                const auto encoded = brotli::Encode(plain, quality);
                Check(bool(encoded) && !encoded.bytes.empty(), "encode failed");
                Check(encoded.bytes.size() <= size + size / 1000 + 64, "incompressible data expanded too much");
                Check(brotli::Encode(plain, quality).bytes == encoded.bytes, "encoding is not deterministic");
                const auto decoded = brotli::Decode(encoded.bytes);
                Check(bool(decoded) && decoded.bytes == plain, "round trip changed the data");
                Check(decoded.windowBits == 22 || quality <= 1 || size == 0, "unexpected window");
                Check(decoded.streams == 1 && !decoded.largeWindow && decoded.metadataBlocks == 0, "unexpected stream facts");
            }
    // Longer than the window, so the ring buffer wraps and distances span it.
    auto big = Text(5'000'000, 3);
    big.insert(big.end(), big.begin(), big.begin() + 1'000'000);
    for (const int quality : {1, 5, 9}) {
        const auto encoded = brotli::Encode(big, quality);
        Check(bool(encoded) && brotli::Decode(encoded.bytes).bytes == big, "large round trip changed the data");
    }
}

void Variants() {
    const auto data = Raw("variant payload");
    for (unsigned wbits = 10; wbits <= 24; ++wbits) {
        Writer writer;
        writer.window(wbits);
        writer.stored(data);
        const auto decoded = brotli::Decode(writer.end());
        Check(bool(decoded) && decoded.bytes == data && decoded.windowBits == wbits && !decoded.largeWindow, "standard window failed");
    }
    for (unsigned wbits = 10; wbits <= 30; ++wbits) {
        Writer writer;
        writer.largeWindow(wbits);
        writer.stored(data);
        const auto stream = writer.end();
        brotli::Limits limits;
        limits.maximumWindowBytes = 1ull << wbits;
        const auto decoded = brotli::Decode(stream, false, limits);
        Check(bool(decoded) && decoded.bytes == data && decoded.windowBits == wbits && decoded.largeWindow, "large window failed");
        --limits.maximumWindowBytes;
        const auto refused = brotli::Decode(stream, false, limits);
        Check(refused.error == brotli::Error::window_limit && refused.bytes.empty(), "window limit ignored");
    }
    for (const unsigned wbits : {0u, 9u, 31u, 63u}) {
        Writer writer;
        writer.largeWindow(wbits);
        writer.stored(data);
        Check(brotli::Decode(writer.end()).error == brotli::Error::corrupt, "invalid large window accepted");
    }
    // Metadata is skipped but counted; stored blocks join.
    Writer writer;
    writer.window(18);
    writer.metadata(Raw("note"));
    writer.stored(data);
    writer.metadata(Buffer(256));
    writer.stored(Buffer(65536, std::byte{7}));
    const auto decoded = brotli::Decode(writer.end());
    Check(bool(decoded) && decoded.bytes.size() == data.size() + 65536 && decoded.metadataBlocks == 2 && decoded.metadataBytes == 260,
        "metadata not counted");
    // Streams written by the brotli 1.1.0 command-line tool from "ab" and from "Hello, Brotli!\n" * 8 by python brotli.
    Check(brotli::Decode(Hex("8b0080616203")).bytes == Raw("ab"), "CLI fixture changed");
    std::string repeated;
    for (int i = 0; i < 8; ++i) repeated += "Hello, Brotli!\n";
    Check(brotli::Decode(Hex("1b7700f89dc9e3de3b8d9adaa9a8d9de90d2a602885095c965080b5d2418023486eaed00")).bytes == Raw(repeated),
        "python fixture changed");
}

void Concatenation() {
    const auto first = brotli::Encode(Raw("first ")).bytes, second = brotli::Encode(Raw("second"), 11).bytes;
    auto joined = first;
    joined.insert(joined.end(), second.begin(), second.end());
    Check(brotli::Decode(joined).error == brotli::Error::trailing_data, "trailing stream accepted by default");
    const auto decoded = brotli::Decode(joined, true);
    Check(bool(decoded) && decoded.bytes == Raw("first second") && decoded.streams == 2, "concatenated streams failed");
    brotli::Limits limits;
    limits.maximumStreams = 1;
    Check(brotli::Decode(joined, true, limits).error == brotli::Error::stream_limit, "stream limit ignored");
    limits = {};
    limits.maximumOutputBytes = 12;
    Check(bool(brotli::Decode(joined, true, limits)), "combined output at the limit rejected");
    limits.maximumOutputBytes = 11;
    Check(brotli::Decode(joined, true, limits).error == brotli::Error::expansion_limit, "limit is not shared by the streams");
    joined.pop_back();
    Check(brotli::Decode(joined, true).error == brotli::Error::truncated, "truncated second stream accepted");
    joined = first;
    joined.push_back(std::byte{'\n'});
    Check(brotli::Decode(joined).error == brotli::Error::trailing_data, "trailing byte accepted");
}

void Rejections() {
    Check(brotli::Decode({}).error == brotli::Error::truncated, "empty source accepted");
    Check(brotli::Decode(Hex("ff444342000102")).error == brotli::Error::dictionary_required, "dcb not named");
    Check(brotli::Decode(Hex("ceb2cf8100")).error == brotli::Error::framed_stream, "framing not named");
    Check(brotli::Decode(Hex("1f8b0800000000000003")).error != brotli::Error::none, "gzip accepted");
    Check(brotli::Decode(Hex("91")).error == brotli::Error::corrupt, "reserved window accepted");
    Check(brotli::Decode(Hex("11")).error == brotli::Error::truncated, "half a window accepted");
    Check(brotli::Decode(Hex("ff")).error == brotli::Error::corrupt, "nonzero padding accepted");
    for (const int quality : {-1, 12, 1000})
        Check(brotli::Encode(Raw("x"), quality).error == brotli::Error::invalid_quality, "invalid quality accepted");
}

void Budgets() {
    const auto plain = Text(100'000, 21);
    const auto encoded = brotli::Encode(plain).bytes;
    brotli::Limits limits;
    limits.maximumOutputBytes = plain.size();
    Check(brotli::Decode(encoded, false, limits).bytes == plain, "output at the limit rejected");
    for (const std::size_t small : {std::size_t(0), std::size_t(1), std::size_t(1000), plain.size() - 1}) {
        limits.maximumOutputBytes = small;
        const auto refused = brotli::Decode(encoded, false, limits);
        Check(refused.error == brotli::Error::expansion_limit && refused.bytes.empty(), "expansion limit ignored");
    }
    limits = {};
    limits.maximumSourceBytes = encoded.size();
    Check(bool(brotli::Decode(encoded, false, limits)), "source at the limit rejected");
    --limits.maximumSourceBytes;
    Check(brotli::Decode(encoded, false, limits).error == brotli::Error::source_limit, "source limit ignored");
    limits = {};
    limits.maximumWorkBytes = 1000;
    Check(brotli::Decode(encoded, false, limits).error == brotli::Error::work_limit, "decoder memory limit ignored");
    limits.maximumWorkBytes = 60'000;
    Check(brotli::Decode(encoded, false, limits).error == brotli::Error::work_limit, "decoder ring memory limit ignored");
    // Sweep the encoder's memory budget through its whole range: every refusal is typed.
    unsigned refusals = 0, successes = 0;
    for (const int quality : {0, 1, 2, 4, 5, 9, 10, 11})
        for (std::uint64_t budget = 1000; budget < 60'000'000; budget *= 3) {
            limits = {};
            limits.maximumWorkBytes = budget;
            const auto result = brotli::Encode(plain, quality, limits);
            Check(result ? brotli::Decode(result.bytes).bytes == plain : result.error == brotli::Error::work_limit, "encoder budget failure");
            ++(result ? successes : refusals);
        }
    Check(refusals > 16 && successes > 8, "encoder budget sweep did not reach both sides");
    limits = {};
    limits.maximumOutputBytes = encoded.size();
    Check(brotli::Encode(plain, 9, limits).bytes == encoded, "encoder output at the limit rejected");
    --limits.maximumOutputBytes;
    Check(brotli::Encode(plain, 9, limits).error == brotli::Error::output_limit, "encoder output limit ignored");
    limits = {};
    limits.maximumSourceBytes = plain.size() - 1;
    Check(brotli::Encode(plain, 9, limits).error == brotli::Error::source_limit, "encoder source limit ignored");

    // 64 MiB of zeros in under a kilobyte: a small limit stops it, and it stops at the first
    // block, because the bytes after it are not needed to reach the verdict.
    const auto bomb = brotli::Encode(Buffer(64u << 20), 5).bytes;
    Check(bomb.size() < 1024, "bomb is not compact");
    limits = {};
    limits.maximumOutputBytes = 64u << 20;
    Check(brotli::Decode(bomb, false, limits).bytes.size() == 64u << 20, "bomb at the limit rejected");
    for (const std::uint64_t small : {std::uint64_t(1) << 10, std::uint64_t(1) << 20, (std::uint64_t(64) << 20) - 1}) {
        limits.maximumOutputBytes = small;
        Check(brotli::Decode(bomb, false, limits).error == brotli::Error::expansion_limit, "bomb accepted");
    }
    limits.maximumOutputBytes = 1000;
    Check(brotli::Decode(std::span(bomb).first(bomb.size() / 2), false, limits).error == brotli::Error::expansion_limit,
        "bomb was read past the limit");
    // A header alone that declares 16 MiB of content is refused before a ring buffer exists.
    Writer writer;
    writer.window(24);
    writer.bits(0, 1);
    writer.bits(2, 2);
    writer.bits(0xffffff, 24);
    writer.bits(1, 1);
    writer.bytes(Raw("xy"));
    Check(brotli::Decode(writer.partial(), false, limits).error == brotli::Error::expansion_limit, "declared size not refused early");
    Check(brotli::Decode(writer.partial()).error == brotli::Error::truncated, "short stored block accepted");
}

void Hostile() {
    Random random{99};
    for (const int quality : {0, 1, 5, 9, 11}) {
        const auto plain = Text(3000, 40 + static_cast<unsigned>(quality));
        const auto encoded = brotli::Encode(plain, quality).bytes;
        for (std::size_t cut = 0; cut < encoded.size(); ++cut) {
            const auto partial = brotli::Decode(std::span(encoded).first(cut));
            Check(partial.error == brotli::Error::truncated && partial.bytes.empty(), "truncated stream accepted");
        }
        brotli::Limits limits;
        limits.maximumOutputBytes = 1u << 20;
        for (int round = 0; round < 4000; ++round) {
            auto mutated = encoded;
            for (unsigned edits = 1 + random.next() % 4; edits; --edits) {
                const auto at = random.next() % mutated.size();
                switch (random.next() % 4) {
                case 0: mutated[at] = static_cast<std::byte>(random.next()); break;
                case 1: mutated[at] ^= static_cast<std::byte>(1u << (random.next() % 8)); break;
                case 2: mutated.erase(mutated.begin() + static_cast<std::ptrdiff_t>(at)); break;
                default: mutated.insert(mutated.begin() + static_cast<std::ptrdiff_t>(at), static_cast<std::byte>(random.next())); break;
                }
            }
            const auto result = brotli::Decode(mutated, round % 2 != 0, limits);
            Check(result ? result.bytes.size() <= limits.maximumOutputBytes : result.bytes.empty(), "partial result escaped");
            Check(brotli::Decode(mutated, round % 2 != 0, limits).bytes == result.bytes, "decoding is not deterministic");
        }
    }
    brotli::Limits limits;
    limits.maximumOutputBytes = 1u << 20;
    for (int round = 0; round < 20000; ++round) {
        auto noise = Noise(1 + random.next() % 200, random.next());
        if (round % 4 == 0) noise[0] = std::byte{0x11}; // large-window path
        const auto result = brotli::Decode(noise, false, limits);
        Check(result || result.bytes.empty(), "partial result escaped");
    }
}

void Registry() {
    registry::Registry formats;
    arken_fmt_brotli_register(formats);
    Check(formats.format("brotli") && formats.formatForFileName("Index.html.BR") == formats.format("brotli"), "format lookup failed");
    Check(formats.canConvert("brotli", "brotli"), "route missing");
    Check(formats.samples().size() == 4, "samples missing");
    const auto& decoder = formats.decoders().front();
    const auto& encoder = formats.encoders().front();
    for (const auto& sample : formats.samples()) {
        const auto expected = brotli::Decode(sample.bytes);
        Check(bool(expected), "sample is invalid: " + sample.name);
        for (const char* quality : {"0", "9", "11"}) {
            registry::Options options;
            options.set("quality", quality);
            const auto converted = formats.convert("brotli", "brotli", sample.bytes, options);
            Check(bool(converted) && converted.mediaType == "application/brotli" && converted.route == "decode:archive:encode" && !converted.lossy,
                "sample did not convert: " + sample.name);
            Check(brotli::Decode(converted.bytes).bytes == expected.bytes, "sample content changed: " + sample.name);
        }
        const auto decoded = decoder.run(sample.bytes, {}, {});
        const auto& archive = registry::ModelAs<models::Archive>(decoded.model);
        Check(decoded.model.kind == "archive" && archive.entries.size() == 1 && archive.entries[0].path == "data"
            && archive.entries[0].kind == models::ArchiveEntryKind::file && archive.entries[0].data == expected.bytes, "unexpected archive");
    }
    const auto& metadata = formats.samples().back();
    const auto counted = decoder.run(metadata.bytes, {}, {});
    bool reported = false;
    for (const auto& [name, value] : counted.report) reported = reported || (name == "metadata_bytes_dropped" && value == "3");
    Check(reported, "dropped metadata not reported");

    const auto text = formats.samples().front().bytes;
    registry::Options options;
    options.set("quality", "12");
    Check(formats.convert("brotli", "brotli", text, options).failure->code == "invalid_options", "quality 12 accepted");
    options = {};
    options.set("concatenated", "yes");
    Check(formats.convert("brotli", "brotli", text, options).failure->code == "invalid_options", "malformed boolean accepted");
    options = {};
    options.set("window", "22");
    Check(formats.convert("brotli", "brotli", text, options).failure->code == "invalid_options", "unknown option accepted");
    auto joined = text;
    joined.insert(joined.end(), text.begin(), text.end());
    Check(formats.convert("brotli", "brotli", joined).failure->code == "trailing_data", "trailing stream accepted");
    options = {};
    options.set("concatenated", "true");
    Check(brotli::Decode(formats.convert("brotli", "brotli", joined, options).bytes).bytes.size() == 240, "concatenated option ignored");
    registry::Limits limits;
    limits.maximumModelBytes = 120;
    Check(bool(formats.convert("brotli", "brotli", text, {}, limits)), "model at the limit rejected");
    limits.maximumModelBytes = 119;
    Check(formats.convert("brotli", "brotli", text, {}, limits).failure->code == "expansion_limit", "model limit ignored");
    Check(formats.convert("brotli", "brotli", formats.samples()[2].bytes, {}, limits).failure->code == "window_limit", "window limit ignored");
    limits = {};
    limits.maximumItems = 0;
    Check(formats.convert("brotli", "brotli", text, {}, limits).failure->code == "item_limit", "item limit ignored");

    const auto encode = [&](models::Archive archive) {
        return encoder.run(registry::MakeModel(registry::kind::archive, std::move(archive)), {}, {});
    };
    models::ArchiveEntry file;
    file.path = "notes/a.txt";
    file.mode = 0644;
    file.hasModified = true;
    file.data = Raw("content");
    const auto one = encode({{file}});
    Check(bool(one) && brotli::Decode(one.bytes).bytes == file.data && one.report.size() == 5, "dropped attributes not reported");
    auto other = file;
    other.path = "b";
    Check(encode({{file, other}}).failure->code == "single_file_required", "two files accepted");
    Check(encode({}).failure->code == "single_file_required", "empty archive accepted");
    other.kind = models::ArchiveEntryKind::directory;
    other.data.clear();
    Check(encode({{other}}).failure->code == "single_file_required", "directory accepted");
    other.kind = models::ArchiveEntryKind::symlink;
    Check(encode({{other}}).failure->code == "single_file_required", "symlink accepted");
}

Buffer ReadFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read input");
    Buffer out;
    for (std::istreambuf_iterator<char> it(in), last; it != last; ++it) out.push_back(static_cast<std::byte>(*it));
    return out;
}
void WriteFile(const char* path, const Buffer& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write output");
}
}
// Oracle entry points used by hand (see NOTES.md):
//   --decode IN OUT | --decode-concatenated IN OUT | --encode QUALITY IN OUT   (exit 3 = typed failure)
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(brotli::revision).c_str());
            return 0;
        }
    try {
        if (argc == 4 && !std::strncmp(argv[1], "--decode", 8)) {
            const auto result = brotli::Decode(ReadFile(argv[2]), std::strcmp(argv[1], "--decode") != 0);
            std::printf("%s\n", std::string(brotli::ErrorCode(result.error)).c_str());
            if (!result) return 3;
            WriteFile(argv[3], result.bytes);
            return 0;
        }
        if (argc == 5 && !std::strcmp(argv[1], "--encode")) {
            const auto result = brotli::Encode(ReadFile(argv[3]), std::atoi(argv[2]));
            std::printf("%s\n", std::string(brotli::ErrorCode(result.error)).c_str());
            if (!result) return 3;
            WriteFile(argv[4], result.bytes);
            return 0;
        }
        const std::pair<const char*, void (*)()> groups[] = {{"variants", Variants}, {"concatenation", Concatenation},
            {"rejections", Rejections}, {"registry", Registry}, {"budgets", Budgets}, {"hostile", Hostile},
            {"round-trips", RoundTrips}};
        for (const auto& [name, run] : groups) {
            run();
            std::printf("%s ok (%u checks)\n", name, checks);
            std::fflush(stdout);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED after %u checks: %s\n", checks, error.what());
        return 1;
    }
    std::printf("Brotli format checks passed: %u\n", checks);
    return 0;
}
