#include "arken_fmt_xps_v1/xps.hpp"
#include <algorithm>
#include <initializer_list>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace xps = arken::fmt::xps;

xps::Limits Bounded(const registry::Limits& limits) {
    xps::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    // Expanded markup is parsed one part at a time; its budget still follows the model budget.
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumTextBytes = std::min(bounded.maximumTextBytes, limits.maximumModelBytes / 4);
    bounded.maximumBlocks = std::min(bounded.maximumBlocks, limits.maximumItems);
    return bounded;
}
registry::Decoded Run(registry::Bytes source, const registry::Options& values, const registry::Limits& limits) {
    xps::Options options;
    if (const auto pages = values.text("pages")) options.pages = std::string(*pages);
    if (!values.boolean("page_breaks", options.pageBreaks)) return registry::DecodeFailure("invalid_options", "Option page_breaks must be true or false.");
    if (!values.boolean("detect_headings", options.detectHeadings)) return registry::DecodeFailure("invalid_options", "Option detect_headings must be true or false.");
    auto decoded = xps::Decode(source, options, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(xps::ErrorCode(decoded.error)), std::string(xps::ErrorMessage(decoded.error)));
    const auto& c = decoded.counts;
    registry::Decoded result;
    auto& report = result.report;
    report = {{"variant", c.openXps ? "openxps" : "xps"}};
    const auto always = [&](const char* name, std::uint64_t value) { report.emplace_back(name, std::to_string(value)); };
    const auto present = [&](const char* name, std::uint64_t value) { if (value) always(name, value); };
    always("documents", c.documents);
    always("pages", c.pages);
    always("pages_read", c.pagesRead);
    always("glyph_runs", c.glyphRuns);
    always("paragraphs", c.paragraphs);
    present("headings", c.headings);
    present("links", c.links);
    present("pages_without_text", c.pagesWithoutText);
    present("unrecoverable_glyph_runs", c.unrecoverableRuns);
    present("empty_glyph_runs", c.emptyRuns);
    present("duplicate_glyph_runs_dropped", c.duplicateRuns);
    present("reversed_glyph_runs", c.reversedRuns);
    present("spaces_inferred_in_runs", c.insertedSpaces);
    present("non_finite_values_replaced", c.nonFiniteValues);
    present("brush_glyph_runs_read", c.brushRuns);
    present("brush_glyph_runs_clipped", c.clippedBrushRuns);
    present("brush_glyph_runs_dropped", c.skippedBrushRuns);
    present("rotated_glyph_runs", c.rotatedRuns);
    present("right_to_left_glyph_runs", c.rightToLeftRuns);
    present("estimated_width_glyph_runs", c.estimatedWidthRuns);
    present("links_without_text_dropped", c.unplacedLinks);
    present("paths_dropped", c.paths);
    present("images_dropped", c.images);
    present("alternate_texts_dropped", c.alternateTexts);
    present("unknown_elements_dropped", c.unknownElements);
    present("extra_representations_dropped", c.extraRepresentations);
    result.model = registry::MakeModel(registry::kind::document, std::move(decoded.document));
    return result;
}

// A stored-only ZIP package; just enough for the two samples below.
std::vector<std::byte> Package(std::initializer_list<std::pair<std::string_view, std::string_view>> parts) {
    std::string out, directory;
    const auto put = [](std::string& to, std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) to.push_back(static_cast<char>(static_cast<unsigned char>(value >> (8 * i))));
    };
    for (const auto& [name, body] : parts) {
        std::uint32_t crc = 0xffffffffu;
        for (const char c : body) {
            crc ^= static_cast<unsigned char>(c);
            for (int k = 0; k < 8; ++k) crc = (crc & 1) ? 0xedb88320u ^ (crc >> 1) : crc >> 1;
        }
        const auto offset = static_cast<std::uint32_t>(out.size()), size = static_cast<std::uint32_t>(body.size());
        std::string shared;
        put(shared, 20, 2); put(shared, 0, 2); put(shared, 0, 2); put(shared, 0, 2); put(shared, 0x21, 2);
        put(shared, ~crc, 4); put(shared, size, 4); put(shared, size, 4);
        put(shared, static_cast<std::uint32_t>(name.size()), 2); put(shared, 0, 2);
        put(out, 0x04034b50, 4); out += shared; out += name; out += body;
        put(directory, 0x02014b50, 4); put(directory, 20, 2); directory += shared;
        put(directory, 0, 2); put(directory, 0, 2); put(directory, 0, 2); put(directory, 0, 4); put(directory, offset, 4);
        directory += name;
    }
    const auto offset = static_cast<std::uint32_t>(out.size()), size = static_cast<std::uint32_t>(directory.size());
    out += directory;
    put(out, 0x06054b50, 4); put(out, 0, 4);
    put(out, static_cast<std::uint32_t>(parts.size()), 2); put(out, static_cast<std::uint32_t>(parts.size()), 2);
    put(out, size, 4); put(out, offset, 4); put(out, 0, 2);
    std::vector<std::byte> bytes;
    bytes.reserve(out.size());
    for (const char c : out) bytes.push_back(static_cast<std::byte>(c));
    return bytes;
}
#define XPS_TYPES(ns) \
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">" \
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>" \
    "<Default Extension=\"fdseq\" ContentType=\"application/" ns "-fixeddocumentsequence+xml\"/>" \
    "<Default Extension=\"fdoc\" ContentType=\"application/" ns "-fixeddocument+xml\"/>" \
    "<Default Extension=\"fpage\" ContentType=\"application/" ns "-fixedpage+xml\"/></Types>"
#define XPS_RELS(ns) \
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">" \
    "<Relationship Id=\"R1\" Type=\"" ns "/fixedrepresentation\" Target=\"/s.fdseq\"/></Relationships>"
#define XPS_SEQUENCE(ns) "<FixedDocumentSequence xmlns=\"" ns "\"><DocumentReference Source=\"/d/1/d.fdoc\"/></FixedDocumentSequence>"

registry::Sample XpsSample() {
    return {"xps", "two-pages", Package({
        {"[Content_Types].xml", XPS_TYPES("vnd.ms-package.xps")},
        {"_rels/.rels", XPS_RELS("http://schemas.microsoft.com/xps/2005/06")},
        {"s.fdseq", XPS_SEQUENCE("http://schemas.microsoft.com/xps/2005/06")},
        {"d/1/d.fdoc", "<FixedDocument xmlns=\"http://schemas.microsoft.com/xps/2005/06\"><PageContent Source=\"p/1.fpage\"/><PageContent Source=\"p/2.fpage\"/></FixedDocument>"},
        {"d/1/p/1.fpage", "<FixedPage xmlns=\"http://schemas.microsoft.com/xps/2005/06\" Width=\"816\" Height=\"1056\" xml:lang=\"en-US\">"
            "<Glyphs OriginX=\"96\" OriginY=\"96\" FontRenderingEmSize=\"32\" FontUri=\"/f.ttf\" Fill=\"#000000\" UnicodeString=\"Sample report\" Indices=\",50;,50;,50;,50;,50;,50;,25;,50;,50;,50;,50;,50;,50\"/>"
            "<Glyphs OriginX=\"96\" OriginY=\"144\" FontRenderingEmSize=\"16\" FontUri=\"/f.ttf\" Fill=\"#000000\" UnicodeString=\"The first paragraph has\"/>"
            "<Glyphs OriginX=\"96\" OriginY=\"164\" FontRenderingEmSize=\"16\" FontUri=\"/f.ttf\" Fill=\"#000000\" UnicodeString=\"two lines and a \"/>"
            "<Glyphs OriginX=\"212\" OriginY=\"164\" FontRenderingEmSize=\"16\" FontUri=\"/f.ttf\" Fill=\"#0000FF\" UnicodeString=\"link\" FixedPage.NavigateUri=\"https://example.com/\"/>"
            "</FixedPage>"},
        {"d/1/p/2.fpage", "<FixedPage xmlns=\"http://schemas.microsoft.com/xps/2005/06\" Width=\"816\" Height=\"1056\" xml:lang=\"en-US\">"
            "<Canvas RenderTransform=\"1,0,0,1,96,96\"><Glyphs OriginX=\"0\" OriginY=\"0\" FontRenderingEmSize=\"16\" FontUri=\"/f.ttf\" Fill=\"#000000\" UnicodeString=\"{}{Second} page &#xE9;\"/></Canvas>"
            "</FixedPage>"}})};
}
registry::Sample OxpsSample() {
    return {"oxps", "interleaved", Package({
        {"[Content_Types].xml", XPS_TYPES("oxps")},
        {"_rels/.rels", XPS_RELS("http://schemas.openxps.org/oxps/v1.0")},
        {"s.fdseq", XPS_SEQUENCE("http://schemas.openxps.org/oxps/v1.0")},
        {"d/1/d.fdoc", "<FixedDocument xmlns=\"http://schemas.openxps.org/oxps/v1.0\"><PageContent Source=\"p/1.fpage\"/></FixedDocument>"},
        {"d/1/p/1.fpage/[0].piece", "<FixedPage xmlns=\"http://schemas.openxps.org/oxps/v1.0\" Width=\"816\" Height=\"1056\" xml:lang=\"en-US\">"
            "<Glyphs OriginX=\"96\" OriginY=\"96\" FontRenderingEmSize=\"16\" FontUri=\"/f.ttf\" Fill=\"#000000\" Unicode"},
        {"d/1/p/1.fpage/[1].last.piece", "String=\"One interleaved page\"/></FixedPage>"}})};
}
void Add(registry::Registry& target, std::string id, std::string name, std::string mediaType, xps::Variant variant) {
    registry::FormatInfo info;
    info.id = id;
    info.name = std::move(name);
    info.family = "document";
    info.extensions = {id};
    info.mediaType = std::move(mediaType);
    info.sniff = [variant](registry::Bytes bytes) { return xps::Identify(bytes) == variant; };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = std::move(id);
    decoder.model = std::string(registry::kind::document);
    decoder.options = {
        {"pages", "text", "", "Pages to read, 1-based over the whole document sequence: 3, 2-5, 7-, -4 or a comma-separated list; empty reads all."},
        {"page_breaks", "boolean", "false", "Put a thematic break between consecutive pages."},
        {"detect_headings", "boolean", "false", "Turn short paragraphs whose font is at least 1.15 times the body size into headings."}};
    decoder.notes = "Text of XPS and OpenXPS fixed pages (either variant), never rendered: glyph runs placed by their transforms and "
        "read by position (lines, words, paragraphs), with links, bold and italic. Stored/deflate ZIP, ZIP64 and interleaved pieces; "
        "UTF-8 and UTF-16 markup; markup compatibility. Glyph runs without a UnicodeString are counted, not guessed. "
        "Rejected: rights-managed or encrypted packages, DTDs, damaged or missing parts, documents without any text.";
    decoder.run = Run;
    target.addDecoder(std::move(decoder));
}
}

void arken_fmt_xps_register(registry::Registry& target) {
    Add(target, "xps", "XPS document", "application/vnd.ms-xpsdocument", xps::Variant::xps);
    Add(target, "oxps", "OpenXPS document", "application/oxps", xps::Variant::openxps);
    target.addSample(XpsSample());
    target.addSample(OxpsSample());
}
