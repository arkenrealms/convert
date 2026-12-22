#include "arken_fmt_woff_v1/woff.hpp"
#include "samples.hpp"
#include <algorithm>
#include <charconv>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace woff = arken::fmt::woff;

woff::Limits Bounded(const registry::Limits& limits) {
    woff::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumTables = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumTables, limits.maximumItems));
    bounded.maximumFaces = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumFaces, limits.maximumItems));
    return bounded;
}
bool ReadOptions(const registry::Options& options, woff::ReadOptions& read) {
    if (!options.boolean("repair", read.repair) || !options.boolean("allow_incomplete", read.allowIncomplete)) return false;
    const auto face = options.text("face");
    if (!face || *face == "all") return true;
    std::int64_t index = 0;
    if (!options.integer("face", 0, 0xffff, index)) return false;
    read.face = static_cast<std::uint32_t>(index);
    return true;
}
constexpr const char* badOptions = "repair and allow_incomplete are true or false; face is all or a face number from 0.";

registry::OptionSpec AllowIncomplete() {
    return {"allow_incomplete", "boolean", "false", "Convert fonts that lack required tables other than head; the missing ones are reported."};
}
registry::OptionSpec Repair() {
    return {"repair", "boolean", "false",
        "Accept wrong table checksums, a flavour that does not match the outlines, and unaligned or unowned WOFF data; the output is written correctly and every repair is counted."};
}
void Count(registry::Report& report, const char* name, std::uint64_t value) {
    if (value) report.emplace_back(name, std::to_string(value));
}
void Repairs(registry::Report& report, const woff::Statistics& s) {
    Count(report, "checksums_corrected", s.checksumsCorrected);
    Count(report, "flavours_corrected", s.versionsCorrected);
    Count(report, "misaligned_tables_moved", s.misalignedTables);
    Count(report, "table_directories_sorted", s.unsortedDirectories);
    Count(report, "search_fields_corrected", s.searchFieldsCorrected);
}
using DecodeFunction = woff::DecodeResult (*)(woff::Bytes, const woff::ReadOptions&, const woff::Limits&) noexcept;
void AddDecoder(registry::Registry& target, std::string format, DecodeFunction decode, std::string notes) {
    registry::Decoder decoder;
    decoder.model = std::string(registry::kind::font);
    decoder.notes = std::move(notes);
    decoder.options = {Repair(), AllowIncomplete()};
    if (format == "ttc")
        decoder.options.push_back({"face", "text", "all", "Which face to read: all, or a zero-based face number."});
    decoder.format = std::move(format);
    decoder.run = [decode](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        woff::ReadOptions read;
        if (!ReadOptions(options, read)) return registry::DecodeFailure("invalid_options", badOptions);
        auto decoded = decode(source, read, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(woff::ErrorCode(decoded.error)), woff::ErrorMessage(decoded.error, decoded.table));
        const auto& s = decoded.statistics;
        registry::Decoded result;
        auto& report = result.report;
        report = {{"outlines", s.sfntVersion == 0x4f54544fu ? "cff" : "truetype"}, {"source_faces", std::to_string(s.sourceFaces)},
            {"faces", std::to_string(s.faces)}, {"tables", std::to_string(s.tables)}, {"glyphs", std::to_string(s.glyphs)}};
        if (read.face) report.emplace_back("face", std::to_string(*read.face));
        Repairs(report, s);
        if (!s.missingTables.empty()) report.emplace_back("missing_tables", s.missingTables);
        Count(report, "shared_tables_copied", s.sharedTables);
        Count(report, "checksum_adjustments_corrected", s.adjustmentsCorrected);
        Count(report, "unreferenced_bytes_dropped", s.unreferencedBytes);
        Count(report, "collection_signature_bytes_dropped", s.collectionSignatureBytes);
        Count(report, "metadata_bytes_dropped", s.metadataBytes);
        Count(report, "private_bytes_dropped", s.privateBytes);
        if (s.signedFaces) report.emplace_back("digital_signature", "kept_unverified");
        result.model = registry::MakeModel(registry::kind::font, std::move(decoded.fonts));
        return result;
    };
    target.addDecoder(std::move(decoder));
}
template <class Encode> void AddEncoder(registry::Registry& target, std::string format, Encode encode, std::string notes) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(registry::kind::font);
    encoder.notes = std::move(notes);
    encoder.options = {AllowIncomplete()};
    encoder.run = [encode](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        woff::ReadOptions read;
        if (!options.boolean("allow_incomplete", read.allowIncomplete)) return registry::EncodeFailure("invalid_options", badOptions);
        auto encoded = encode(registry::ModelAs<woff::FontCollection>(model), read, Bounded(limits));
        if (!encoded) return registry::EncodeFailure(std::string(woff::ErrorCode(encoded.error)), woff::ErrorMessage(encoded.error, encoded.table));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        const auto& counted = encoded.statistics;
        if (!counted.missingTables.empty()) result.report.emplace_back("output_missing_tables", counted.missingTables);
        Repairs(result.report, counted);
        Count(result.report, "unreferenced_bytes_dropped", counted.unreferencedBytes);
        Count(result.report, "tables_shared", counted.sharedTables);
        Count(result.report, "tables_compressed", counted.compressedTables);
        return result;
    };
    target.addEncoder(std::move(encoder));
}
template <std::size_t N> void AddSample(registry::Registry& target, const char* format, const char* name, const unsigned char (&bytes)[N]) {
    registry::Sample sample;
    sample.format = format;
    sample.name = name;
    for (const auto b : bytes) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
void AddFormat(registry::Registry& target, const char* id, const char* name, std::vector<std::string> extensions,
               const char* mediaType, std::vector<std::uint32_t> magics) {
    registry::FormatInfo info;
    info.id = id;
    info.name = name;
    info.family = "font";
    info.extensions = std::move(extensions);
    info.mediaType = mediaType;
    info.sniff = [magics = std::move(magics)](registry::Bytes bytes) {
        if (bytes.size() < 12) return false;
        std::uint32_t magic = 0;
        for (std::size_t i = 0; i < 4; ++i) magic = (magic << 8) | std::to_integer<std::uint32_t>(bytes[i]);
        return std::find(magics.begin(), magics.end(), magic) != magics.end();
    };
    target.addFormat(std::move(info));
}
} // namespace

void arken_fmt_woff_register(registry::Registry& target) {
    AddFormat(target, "ttf", "TrueType font", {"ttf"}, "font/ttf", {0x00010000u, 0x74727565u});
    AddFormat(target, "otf", "OpenType font (CFF outlines)", {"otf"}, "font/otf", {0x4f54544fu});
    AddFormat(target, "ttc", "TrueType/OpenType font collection", {"ttc", "otc"}, "font/collection", {0x74746366u});
    AddFormat(target, "woff", "Web Open Font Format 1.0", {"woff"}, "font/woff", {0x774f4646u});

    const std::string sfnt = "One sfnt face with TrueType, CFF, CFF2 or bitmap glyphs, including variable and colour fonts. Table bounds, "
        "overlap, checksums and required tables are verified. Collections, WOFF and Type 1 sfnts are rejected.";
    AddDecoder(target, "ttf", woff::DecodeSfnt, sfnt);
    AddDecoder(target, "otf", woff::DecodeSfnt, sfnt);
    AddDecoder(target, "ttc", woff::DecodeCollection,
        "TTC/OTC version 1 and 2; every face or the selected one, with shared tables copied into each. Up to 256 faces. A collection signature is dropped.");
    AddDecoder(target, "woff", woff::DecodeWoff,
        "WOFF 1.0 with TrueType or CFF outlines; exact sizes, zlib integrity and table checksums are verified. Metadata and private blocks are dropped and counted.");
    AddEncoder(target, "ttf", [](const woff::FontCollection& fonts, const woff::ReadOptions& read, const woff::Limits& limits) {
        return woff::EncodeSfnt(fonts, woff::Flavour::truetype, read, limits);
    }, "One face without CFF outlines, tables sorted and checksums recomputed. Outlines are never converted.");
    AddEncoder(target, "otf", [](const woff::FontCollection& fonts, const woff::ReadOptions& read, const woff::Limits& limits) {
        return woff::EncodeSfnt(fonts, woff::Flavour::cff, read, limits);
    }, "One face with CFF or CFF2 outlines, tables sorted and checksums recomputed. Outlines are never converted.");
    AddEncoder(target, "ttc", [](const woff::FontCollection& fonts, const woff::ReadOptions& read, const woff::Limits& limits) {
        return woff::EncodeCollection(fonts, read, limits);
    }, "Collection version 1 with one or more faces; identical tables are stored once.");
    AddEncoder(target, "woff", [](const woff::FontCollection& fonts, const woff::ReadOptions& read, const woff::Limits& limits) {
        return woff::EncodeWoff(fonts, read, limits);
    }, "WOFF 1.0 with one face, zlib-compressed tables, no metadata or private data.");

    AddSample(target, "ttf", "truetype", woff::samples::ttf);
    AddSample(target, "otf", "cff", woff::samples::otf);
    AddSample(target, "ttc", "two-faces", woff::samples::ttc);
    AddSample(target, "woff", "truetype", woff::samples::woff);
    AddSample(target, "woff", "cff", woff::samples::woffCff);
}
