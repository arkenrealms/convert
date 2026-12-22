#include "arken_fmt_woff2_v1/woff2.hpp"
#include "samples.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace woff2 = arken::fmt::woff2;
woff2::Limits Bounded(const registry::Limits& limits) {
    woff2::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumFaces = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumFaces, limits.maximumItems));
    return bounded;
}
std::string Text(std::string_view text) { return std::string(text); }
std::string Flag(bool value) { return value ? "true" : "false"; }
}

void arken_fmt_woff2_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "woff2"; info.name = "WOFF2 web font"; info.family = "font";
    info.extensions = {"woff2"}; info.mediaType = "font/woff2";
    info.sniff = [](registry::Bytes bytes) {
        return bytes.size() >= 4 && bytes[0] == std::byte{'w'} && bytes[1] == std::byte{'O'}
            && bytes[2] == std::byte{'F'} && bytes[3] == std::byte{'2'};
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "woff2"; decoder.model = Text(registry::kind::font);
    decoder.notes = "WOFF2 fonts and collections with TrueType, CFF, CFF2 or bitmap glyphs, plain or transformed glyf/loca and hmtx, "
                    "variable and colour fonts. A collection gives all of its faces. Extended metadata and private data are counted, not carried. "
                    "Files that break the specification, and expansion above 100 times, are rejected.";
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        auto decoded = woff2::Decode(source, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(Text(woff2::ErrorCode(decoded.error)), Text(woff2::ErrorMessage(decoded.error)));
        registry::Decoded result;
        result.report = {{"faces", std::to_string(decoded.font.faces.size())}, {"collection", Flag(decoded.collection)},
            {"tables", std::to_string(decoded.tables)}, {"glyf_transform", Flag(decoded.glyfTransformed)},
            {"hmtx_transform", Flag(decoded.hmtxTransformed)}, {"metadata_bytes_dropped", std::to_string(decoded.metadataBytes)},
            {"private_bytes_dropped", std::to_string(decoded.privateBytes)}};
        result.model = registry::MakeModel(registry::kind::font, std::move(decoded.font));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "woff2"; encoder.model = Text(registry::kind::font);
    encoder.options = {{"quality", "integer:0..11", "11", "Brotli compression effort: 0 is fastest, 11 gives the smallest file."}};
    encoder.notes = "WOFF2 with the glyf/loca transform; several faces become one collection that stores identical tables once. "
                    "Outlines, hinting and every other table are preserved; the digital signature (DSIG) is removed as the specification requires.";
    encoder.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        std::int64_t quality = 11;
        if (!options.integer("quality", 0, 11, quality))
            return registry::EncodeFailure("invalid_options", Text(woff2::ErrorMessage(woff2::Error::invalid_quality)));
        auto encoded = woff2::Encode(registry::ModelAs<woff2::Font>(model), {static_cast<std::uint32_t>(quality)}, Bounded(limits));
        if (!encoded) return registry::EncodeFailure(Text(woff2::ErrorCode(encoded.error)), Text(woff2::ErrorMessage(encoded.error)));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        result.report = {{"quality", std::to_string(quality)}, {"signature_tables_dropped", std::to_string(encoded.signaturesDropped)},
            {"shared_tables", std::to_string(encoded.sharedTables)}, {"loca_entries_trimmed", std::to_string(encoded.locaEntriesTrimmed)}};
        return result;
    };
    target.addEncoder(std::move(encoder));

    for (const auto& [name, bytes] : woff2::samples::All()) {
        registry::Sample sample;
        sample.format = "woff2"; sample.name = Text(name);
        const auto view = std::as_bytes(bytes);
        sample.bytes.assign(view.begin(), view.end());
        target.addSample(std::move(sample));
    }
}
