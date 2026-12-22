#include "arken_fmt_mobi_v1/mobi.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace mobi = arken::fmt::mobi;
// Written by tests/mobi_tests.cpp --dump-samples; the tests check that they still match.
#include "samples.inc"

mobi::Limits Bounded(const registry::Limits& limits) {
    mobi::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    // Raw text, its UTF-8 form and the model exist together.
    bounded.maximumTextBytes = std::min<std::uint64_t>(bounded.maximumTextBytes, limits.maximumModelBytes / 4);
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
registry::Decoded Run(registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
    auto decoded = mobi::Decode(source, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(mobi::ErrorCode(decoded.error)), std::string(mobi::ErrorMessage(decoded.error)));
    registry::Decoded result;
    result.report = std::move(decoded.report);
    result.model = registry::MakeModel(registry::kind::document, std::move(decoded.document));
    return result;
}
void Add(registry::Registry& target, std::string id, std::string name, std::vector<std::string> extensions, std::string mediaType,
         std::function<bool(registry::Bytes)> sniff) {
    registry::FormatInfo info;
    info.id = id;
    info.name = std::move(name);
    info.family = "ebook";
    info.extensions = std::move(extensions);
    info.mediaType = std::move(mediaType);
    info.sniff = std::move(sniff);
    target.addFormat(std::move(info));
    registry::Decoder decoder;
    decoder.format = std::move(id);
    decoder.model = std::string(registry::kind::document);
    decoder.notes = "PalmDOC, Mobipocket (MOBI 6) and Kindle Format 8 books, uncompressed, PalmDOC or HUFF/CDIC, CP1252 or UTF-8; "
                    "joint files are read from their KF8 part. Images, fonts, styles and internal links are dropped and counted. "
                    "DRM, Topaz, KFX and Print Replica are rejected.";
    decoder.run = Run;
    target.addDecoder(std::move(decoder));
}
template <std::size_t N> void AddSample(registry::Registry& target, std::string format, std::string name, const unsigned char (&bytes)[N]) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    for (const auto b : bytes) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
}

void arken_fmt_mobi_register(registry::Registry& target) {
    Add(target, "mobi", "Mobipocket e-book", {"mobi", "prc"}, "application/x-mobipocket-ebook",
        [](registry::Bytes bytes) { return mobi::LooksLikeMobi(bytes) && !mobi::LooksLikeKf8(bytes); });
    Add(target, "azw3", "Kindle Format 8 e-book", {"azw3", "azw"}, "application/vnd.amazon.ebook",
        [](registry::Bytes bytes) { return mobi::LooksLikeKf8(bytes); });
    AddSample(target, "mobi", "mobi6-palmdoc-cp1252", sampleMobi6);
    AddSample(target, "mobi", "mobi6-huff-utf8", sampleHuff);
    AddSample(target, "azw3", "kf8-skeleton", sampleKf8);
}
