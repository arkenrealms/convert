#include "arken_fmt_cfb_v1/cfb.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace cfb = arken::fmt::cfb;

registry::Decoded Decode(registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
    const auto fail = [](cfb::Error error) {
        return registry::DecodeFailure(std::string(cfb::ErrorCode(error)), std::string(cfb::ErrorMessage(error)));
    };
    cfb::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumEntries = std::min(bounded.maximumEntries, limits.maximumItems);
    bounded.maximumStreamBytes = limits.maximumModelBytes;
    const auto opened = cfb::Open(source, bounded);
    if (!opened) return fail(opened.error);
    auto converted = cfb::ToArchive(opened.file, limits.maximumModelBytes);
    if (!converted) return fail(converted.error);
    registry::Decoded result;
    const auto add = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    add("version", opened.file.majorVersion());
    add("sector_size", opened.file.sectorSize());
    add("streams", converted.streams);
    add("storages", converted.storages);
    add("stream_bytes", converted.streamBytes);
    add("names_escaped", converted.namesEscaped);
    add("names_repaired", converted.namesRepaired);
    add("class_ids_dropped", converted.classIdsDropped);
    add("state_bits_dropped", converted.stateBitsDropped);
    add("timestamps_dropped", converted.timestampsDropped);
    add("timestamps_rounded", converted.timestampsRounded);
    add("orphan_entries_skipped", opened.file.orphanEntries());
    add("header_anomalies", opened.file.anomalies());
    result.model = registry::MakeModel(registry::kind::archive, std::move(converted.archive));
    return result;
}

// Version 3 file: "Hello" (mini stream, "hello from a compound file") and "Notes/<05>Info" ("info").
// Sectors: 0 FAT, 1 directory, 2 directory, 3 mini FAT, 4 mini stream.
std::vector<std::byte> SampleFile() {
    std::vector<std::byte> out(6 * 512);
    const auto put = [&](std::size_t at, std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i) out[at + i] = std::byte((value >> (8 * i)) & 0xff);
    };
    constexpr std::uint32_t end = 0xfffffffeu, none = 0xffffffffu;
    put(0, 0xe11ab1a1e011cfd0ull, 8);
    put(24, 0x3e, 2);
    put(26, 3, 2);
    put(28, 0xfffe, 2);
    put(30, 9, 2);
    put(32, 6, 2);
    put(44, 1, 4);    // FAT sectors
    put(48, 1, 4);    // directory start
    put(56, 4096, 4); // mini stream cutoff
    put(60, 3, 4);    // mini FAT start
    put(64, 1, 4);
    put(68, end, 4);  // no DIFAT sectors
    for (std::size_t i = 1; i < 109; ++i) put(76 + i * 4, none, 4);
    const std::uint32_t fat[] = {0xfffffffdu, 2, end, end, end};
    for (std::size_t i = 0; i < 128; ++i) {
        put(512 + i * 4, i < 5 ? fat[i] : none, 4);
        put(4 * 512 + i * 4, i < 2 ? end : none, 4);
    }
    const auto entry = [&](std::size_t id, std::u16string_view name, unsigned type, std::uint32_t right, std::uint32_t child,
                           std::uint32_t start, std::uint32_t size) {
        const std::size_t at = 2 * 512 + id * 128;
        for (std::size_t i = 0; i < name.size(); ++i) put(at + i * 2, name[i], 2);
        if (type) put(at + 64, (name.size() + 1) * 2, 2);
        put(at + 66, type, 1);
        put(at + 67, type ? 1 : 0, 1);
        put(at + 68, none, 4);
        put(at + 72, right, 4);
        put(at + 76, child, 4);
        put(at + 116, start, 4);
        put(at + 120, size, 4);
    };
    entry(0, u"Root Entry", 5, none, 1, 4, 128);
    entry(1, u"Hello", 2, 2, none, 0, 26);
    entry(2, u"Notes", 1, none, 3, 0, 0);
    entry(3, u"\u0005Info", 2, none, none, 1, 4);
    for (std::size_t id = 4; id < 8; ++id) entry(id, u"", 0, none, none, 0, 0);
    const auto text = [&](std::size_t at, std::string_view value) {
        for (const char c : value) out[at++] = std::byte(static_cast<unsigned char>(c));
    };
    text(5 * 512, "hello from a compound file");
    text(5 * 512 + 64, "info");
    return out;
}
}

void arken_fmt_cfb_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "cfb";
    info.name = "OLE2 compound file";
    info.family = "archive";
    info.extensions = {"cfb", "ole"};
    info.mediaType = "application/x-cfb";
    info.sniff = [](registry::Bytes bytes) { return cfb::HasSignature(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "cfb";
    decoder.model = std::string(registry::kind::archive);
    decoder.notes = "Versions 3 and 4 (512 and 4096-byte sectors). Streams become files and storages directories; characters "
                    "unsafe in paths are written as %XX. Class ids, state bits and creation times are not carried. Truncated "
                    "files, broken or cyclic chains and corrupt directories are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Sample sample;
    sample.format = "cfb";
    sample.name = "mini-streams-v3";
    sample.bytes = SampleFile();
    target.addSample(std::move(sample));
}
