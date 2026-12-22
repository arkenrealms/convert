#include "arken_fmt_hwp_v1/hwp.hpp"
#include "arken_fmt_hwp_v1/src/samples.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace hwp = arken::fmt::hwp;
namespace samples = arken::fmt::hwp::samples;
namespace registry = arken::file_conversion::v1::registry;
namespace doc = arken::document::v1;

using samples::Buffer;
using E = hwp::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::string Show(E error) { return std::string(hwp::ErrorCode(error)); }
void Fails(const hwp::Result& result, E error, const std::string& what) {
    Check(result.error == error && result.document.blocks.empty(), what + ": got " + Show(result.error) + ", expected " + Show(error));
    Check(!hwp::ErrorMessage(error).empty() && hwp::ErrorCode(error) != "unknown", "missing message");
}

// Compact rendering: "h2:text|" with *bold* /italic/ [link]{text}; tables "t:a,b;c,d|".
std::string Runs(const std::vector<doc::Run>& runs) {
    std::string out;
    for (const auto& run : runs) {
        std::string text = run.text;
        if (run.bold) text = "*" + text + "*";
        if (run.italic) text = "/" + text + "/";
        if (!run.link.empty()) text = "[" + run.link + "]{" + text + "}";
        out += text;
    }
    return out;
}
std::string Render(const doc::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        switch (block.kind) {
        case doc::BlockKind::heading: out += "h" + std::to_string(block.level) + ":" + Runs(block.runs); break;
        case doc::BlockKind::list_item: out += (block.ordered ? "o" : "b") + std::to_string(block.level) + ":" + Runs(block.runs); break;
        case doc::BlockKind::table:
            out += "t:";
            for (std::size_t r = 0; r < block.rows.size(); ++r) {
                if (r) out += ";";
                for (std::size_t c = 0; c < block.rows[r].size(); ++c) out += (c ? "," : "") + Runs(block.rows[r][c]);
            }
            break;
        default: out += Runs(block.runs); break;
        }
        out += "|";
    }
    return out;
}
void Same(const hwp::Result& result, const std::string& expected, const std::string& what) {
    Check(bool(result), what + ": " + Show(result.error) + " " + std::string(result.detail));
    const auto got = Render(result.document);
    Check(got == expected, what + ":\n  got      " + got + "\n  expected " + expected);
}

// ---- HWP 5 builders ----
constexpr std::uint32_t tagText = 0x43, tagControl = 0x47, tagList = 0x48, tagTable = 0x4d;
samples::Hwp Body(const Buffer& section, std::uint32_t flags = 1) {
    samples::Hwp document;
    document.flags = flags;
    document.documentInfo = samples::DocumentInfo(1);
    document.sections = {section};
    return document;
}
hwp::Result Decode(const Buffer& section, std::uint32_t flags = 1) { return hwp::DecodeHwp(samples::BuildHwp(Body(section, flags))); }
Buffer Numbers(std::initializer_list<std::pair<std::uint64_t, unsigned>> values, std::size_t size = 0) {
    Buffer out;
    for (const auto& [value, bytes] : values) samples::Put(out, value, bytes);
    if (size > out.size()) out.resize(size);
    return out;
}
Buffer Text(std::u16string_view text) { // counted UTF-16
    Buffer out;
    samples::Put(out, text.size(), 2);
    samples::PutUtf16(out, text);
    return out;
}
Buffer Join(std::initializer_list<Buffer> parts) {
    Buffer out;
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}
void PutControl(Buffer& out, std::uint32_t level, std::string_view id, const Buffer& data = {}) {
    samples::PutRecord(out, tagControl, level, Join({samples::ControlId(id), data}));
}
void PutTable(Buffer& out, std::uint32_t level, unsigned rows, unsigned columns) {
    samples::PutRecord(out, tagTable, level, Numbers({{0, 4}, {rows, 2}, {columns, 2}}, 22));
}
void PutCell(Buffer& out, std::uint32_t level, unsigned row, unsigned column, std::u16string_view text, unsigned rowSpan = 1, unsigned columnSpan = 1) {
    samples::PutRecord(out, tagList, level, Numbers({{1, 4}, {0, 4}, {column, 2}, {row, 2}, {columnSpan, 2}, {rowSpan, 2}}, 47));
    samples::PutParagraph(out, level, text);
}
const std::u16string tableCode = samples::Control(11, "tbl "), shapeCode = samples::Control(11, "gso ");

void HwpText() {
    Buffer s;
    samples::PutParagraph(s, 0, u"Title", 0, 1);                       // outline style
    samples::PutParagraph(s, 0, u"Sub", 1);                            // outline shape, level 2
    samples::PutParagraph(s, 0, u"");                                  // empty: dropped, counted
    samples::PutParagraph(s, 0, u"one", 2);
    samples::PutParagraph(s, 0, u"dot", 3);
    samples::PutParagraph(s, 0, u"ab" u"cd", 0, 0, {{0, 0}, {2, 1}});
    samples::PutParagraph(s, 0, std::u16string(u"x") + samples::Control(9, "") + u"y\nz\u0018w\u001ev\u001fu\u0019");
    samples::PutParagraph(s, 0, u"\U0001f600 \xd800 \xdc00!", 9);       // pair, two lone surrogates, undefined shape
    const std::string expected = "h1:Title|h2:Sub|o0:one|b0:dot|ab*cd*|x\ty\nz-w\xc2\xa0v u|\xf0\x9f\x98\x80 \xef\xbf\xbd \xef\xbf\xbd!|";
    for (const std::uint32_t flags : {0u, 1u}) {
        const auto result = Decode(s, flags);
        Same(result, expected, "text");
        const auto& t = result.statistics;
        Check(t.sections == 1 && t.headings == 2 && t.listItems == 2 && t.paragraphs == 3 && t.emptyParagraphsDropped == 1 && t.charactersRepaired == 2
            && t.unresolvedStyles == 1 && t.reservedCharactersDropped == 1, "text counters");
        Check(result.version == "5.0.3.4" && result.compressed == (flags == 1), "version");
    }
    // Several sections, large streams outside the mini stream, a record with the extended size.
    std::u16string large(70000, u'k');
    Buffer second;
    samples::PutParagraph(second, 0, large);
    auto document = Body(s, 0);
    document.documentInfo = samples::DocumentInfo(2);
    document.sections.push_back(second);
    Same(hwp::DecodeHwp(samples::BuildHwp(document)), expected + std::string(70000, 'k') + "|", "sections");
    document.flags = 1;
    Same(hwp::DecodeHwp(samples::BuildHwp(document)), expected + std::string(70000, 'k') + "|", "compressed sections");
    document.documentInfo = samples::DocumentInfo(1);
    Check(hwp::DecodeHwp(samples::BuildHwp(document)).statistics.unlistedSections == 1, "unlisted section not reported");
}

void HwpControls() {
    Buffer s;
    const auto field = samples::Control(3, "%hlk"), fieldEnd = samples::Control(4, "%hlk");
    samples::PutParagraph(s, 0, u"see " + field + u"Site" + fieldEnd + u" now");
    PutControl(s, 1, "%hlk", Join({Numbers({{0, 5}}), Text(u"http\\://a.b/?x\\;y;1;0;0;"), Numbers({{0, 8}})}));
    samples::PutParagraph(s, 0, samples::Control(3, "%%*c") + u"mark" + samples::Control(4, "%%*c"));
    PutControl(s, 1, "%unk", Join({Numbers({{0, 5}}), Text(u""), Numbers({{0, 8}})}));
    samples::PutParagraph(s, 0, u"n" + samples::Control(17, "fn  ") + samples::Control(17, "en  ") + samples::Control(16, "head")
        + samples::Control(16, "foot") + samples::Control(15, "tcmt") + samples::Control(2, "secd") + samples::Control(21, "pghd") + u"m");
    for (const auto* id : {"fn  ", "en  ", "head", "foot", "tcmt"}) {
        PutControl(s, 1, id);
        samples::PutRecord(s, tagList, 2, Numbers({{1, 4}, {0, 4}}));
        samples::PutParagraph(s, 2, u"hidden");
    }
    PutControl(s, 1, "secd");
    samples::PutRecord(s, tagList, 2, Numbers({{1, 4}, {0, 4}}));
    samples::PutParagraph(s, 2, u"master");
    PutControl(s, 1, "pghd");
    samples::PutParagraph(s, 0, u"Table " + samples::Control(18, "atno") + samples::Control(18, "atno"));
    PutControl(s, 1, "atno", Numbers({{4, 4}, {7, 2}, {0, 2}, {'(', 2}, {')', 2}}));
    PutControl(s, 1, "atno", Numbers({{0, 4}, {3, 2}, {0, 2}, {0, 2}, {0, 2}})); // page number
    samples::PutParagraph(s, 0, samples::Control(23, "tdut") + samples::Control(23, "tcps") + samples::Control(11, "eqed"));
    PutControl(s, 1, "tdut", Join({Text(u"base"), Text(u"note"), Numbers({{0, 20}})}));
    PutControl(s, 1, "tcps", Join({Text(u"OX"), Numbers({{0, 4}})}));
    PutControl(s, 1, "eqed", Numbers({}, 42));
    samples::PutRecord(s, 0x58, 2, Join({Numbers({{0, 4}}), Text(u"a over b"), Numbers({{0, 12}})}));
    samples::PutRecord(s, 0x5d, 1, Numbers({{1, 4}})); // memo of the last paragraph
    samples::PutRecord(s, tagList, 1, Numbers({{1, 4}, {0, 4}}));
    samples::PutParagraph(s, 1, u"memo");
    const auto result = Decode(s);
    Same(result, "see [http://a.b/?x;y]{Site} now|mark|nm|Table (7)|base(note)OXa over b|", "controls");
    const auto& t = result.statistics;
    Check(t.links == 1 && t.footnotesDropped == 1 && t.endnotesDropped == 1 && t.headersDropped == 1 && t.footersDropped == 1
        && t.hiddenCommentsDropped == 1 && t.masterPagesDropped == 1 && t.memosDropped == 1 && t.pageNumbersDropped == 1
        && t.equationsAsScript == 1 && t.layoutControlsDropped == 2 && t.unknownObjects == 0, "control counters");
}

Buffer NestedTables(unsigned depth) {
    Buffer s;
    for (unsigned d = 0; d < depth; ++d) {
        samples::PutParagraph(s, d * 2, tableCode);
        PutControl(s, d * 2 + 1, "tbl ");
        PutTable(s, d * 2 + 2, 1, 1);
        samples::PutRecord(s, tagList, d * 2 + 2, Numbers({{1, 4}, {0, 4}, {0, 4}, {1, 2}, {1, 2}}, 47));
    }
    samples::PutParagraph(s, depth * 2, u"deep");
    return s;
}
void HwpTables() {
    for (const unsigned side : {2u, 3u}) { // caption above, below
        Buffer s;
        samples::PutParagraph(s, 0, u"before" + tableCode + u"after");
        PutControl(s, 1, "tbl ", Numbers({}, 40));
        samples::PutRecord(s, tagList, 2, Numbers({{1, 4}, {0, 4}, {side, 4}}, 30));
        samples::PutParagraph(s, 2, u"caption");
        PutTable(s, 2, 2, 3);
        PutCell(s, 2, 1, 2, u"last"); // stored order does not matter
        PutCell(s, 2, 0, 0, u"wide", 1, 2);
        PutCell(s, 2, 0, 2, u"r");
        PutCell(s, 2, 1, 0, u"a");
        samples::PutParagraph(s, 2, u"b");
        PutCell(s, 2, 1, 1, u"m");
        const auto result = Decode(s);
        const std::string table = "t:wide,,r;a\nb,m,last|";
        Same(result, side == 2 ? "before|caption|" + table + "after|" : "before|" + table + "caption|after|", "table");
        Check(result.statistics.cells == 5 && result.statistics.mergedCells == 1 && result.statistics.captions == 1, "table counters");
    }
    Same(Decode(NestedTables(3)), "t:deep|", "nested tables");
    Check(Decode(NestedTables(3)).statistics.nestedTablesFlattened == 2, "nested table counter");
    hwp::Limits limits;
    limits.maximumDepth = 6;
    Check(bool(hwp::DecodeHwp(samples::BuildHwp(Body(NestedTables(6))), limits)), "depth at the limit rejected");
    Fails(hwp::DecodeHwp(samples::BuildHwp(Body(NestedTables(7))), limits), E::depth_limit, "depth past the limit");
    Fails(Decode(NestedTables(400)), E::depth_limit, "400 nested tables");

    // A group of two text boxes and a picture, then a table inside a text box.
    Buffer s;
    samples::PutParagraph(s, 0, u"anchor" + shapeCode + u" text");
    PutControl(s, 1, "gso ", Numbers({}, 40));
    samples::PutRecord(s, 0x4c, 2, Numbers({}, 40));
    for (const char16_t c : {u'A', u'B'}) {
        samples::PutRecord(s, 0x4c, 3, Numbers({}, 40));
        samples::PutRecord(s, tagList, 4, Numbers({{1, 4}, {0, 4}}, 20));
        samples::PutParagraph(s, 4, std::u16string(1, c) + tableCode);
        PutControl(s, 5, "tbl ");
        PutTable(s, 6, 1, 1);
        PutCell(s, 6, 0, 0, u"cell");
        samples::PutRecord(s, 0x4f, 4, Numbers({}, 33));
    }
    samples::PutRecord(s, 0x4c, 3, Numbers({}, 40));
    samples::PutRecord(s, 0x55, 4, Numbers({}, 80));
    const auto result = Decode(s);
    Same(result, "anchor text|A|t:cell|B|t:cell|", "text boxes");
    Check(result.statistics.textBoxes == 2 && result.statistics.picturesDropped == 1 && result.statistics.drawingsDropped == 2, "text box counters");

    // Structural damage.
    const auto broken = [](unsigned rows, unsigned columns, unsigned row, unsigned column, bool twice) {
        Buffer out;
        samples::PutParagraph(out, 0, tableCode);
        PutControl(out, 1, "tbl ");
        PutTable(out, 2, rows, columns);
        PutCell(out, 2, row, column, u"x");
        if (twice) PutCell(out, 2, row, column, u"y");
        return Decode(out);
    };
    Check(bool(broken(1, 1, 0, 0, false)), "plain table rejected");
    Fails(broken(1, 1, 1, 0, false), E::corrupt_table, "row outside");
    Fails(broken(1, 1, 0, 1, false), E::corrupt_table, "column outside");
    Fails(broken(0, 1, 0, 0, false), E::corrupt_table, "no rows");
    Fails(broken(1, 1, 0, 0, true), E::corrupt_table, "duplicate cell");
    Fails(broken(65535, 65535, 0, 0, false), E::item_limit, "4 billion cells");
}

void HwpRejections() {
    const auto sample = samples::HwpSample();
    Buffer s;
    samples::PutParagraph(s, 0, u"hello");
    const auto flagged = [&](std::uint32_t flags) { return hwp::DecodeHwp(samples::BuildHwp(Body(s, flags))); };
    Same(flagged(0x21), "hello|", "harmless flags");
    Check(flagged(0x4001).trackedChanges, "tracked changes flag");
    Fails(flagged(0x3), E::password_protected, "password");
    Fails(flagged(0x5), E::distribution_document, "distribution");
    for (const std::uint32_t flag : {0x10u, 0x100u, 0x400u}) Fails(flagged(1 | flag), E::drm_protected, "DRM");
    auto document = Body(s);
    document.version = 0x04000000;
    Fails(hwp::DecodeHwp(samples::BuildHwp(document)), E::unsupported_version, "version 4");
    document.version = 0x05010100;
    Check(hwp::DecodeHwp(samples::BuildHwp(document)).version == "5.1.1.0", "version 5.1");
    Fails(hwp::DecodeHwp(std::as_bytes(std::span("HWP Document File V3.00 \x1a\x01\x02"))), E::unsupported_version, "HWP 3");
    Fails(hwp::DecodeHwp(std::as_bytes(std::span("plain text"))), E::not_hwp, "text");
    Fails(hwp::DecodeHwp({}), E::not_hwp, "empty");
    document = Body(s);
    document.sections.clear();
    Fails(hwp::DecodeHwp(samples::BuildHwp(document)), E::missing_stream, "no section");
    document = Body(s);
    document.documentInfo = samples::DocumentInfo(0);
    Fails(hwp::DecodeHwp(samples::BuildHwp(document)), E::corrupt_record, "zero sections");
    Fails(Decode({}), E::corrupt_record, "empty section");

    // Text: length mismatch, damaged control sequence, control without definition and the reverse.
    const auto paragraph = [](std::u16string_view text, std::uint32_t declared) {
        Buffer out, data;
        samples::PutRecord(out, 0x42, 0, Numbers({{declared, 4}}, 24));
        samples::PutUtf16(data, text);
        samples::PutRecord(out, tagText, 1, data);
        return out;
    };
    Same(Decode(paragraph(u"ab\r", 3)), "ab|", "hand-built paragraph");
    Fails(Decode(paragraph(u"ab\r", 4)), E::corrupt_text, "declared length");
    Fails(Decode(paragraph(u"a\rb", 3)), E::corrupt_text, "text after the end mark");
    Fails(Decode(paragraph(u"\u0009abc\r", 5)), E::corrupt_text, "short control sequence");
    Fails(Decode(paragraph(tableCode, 8)), E::corrupt_text, "undefined control");
    auto extra = paragraph(u"a\r", 2);
    PutControl(extra, 1, "tbl ");
    Fails(Decode(extra), E::corrupt_text, "control without a place");
    auto wrong = paragraph(tableCode, 8);
    PutControl(wrong, 1, "gso ");
    Fails(Decode(wrong), E::corrupt_text, "mismatched control");
    Buffer cut = s;
    cut.pop_back();
    Fails(Decode(cut), E::corrupt_record, "record past the end");
    cut = s;
    cut.resize(cut.size() + 3);
    Fails(Decode(cut), E::corrupt_record, "partial record header");

    // Compressed streams: checksum, size, no trailer, stray data, garbage.
    const auto stored = [&](const Buffer& section) {
        auto prepared = Body(section);
        prepared.documentInfo = samples::Deflate(prepared.documentInfo, true);
        prepared.prepared = true;
        return samples::BuildHwp(prepared);
    };
    const auto good = samples::Deflate(s, true);
    Same(hwp::DecodeHwp(stored(good)), "hello|", "with trailer");
    Same(hwp::DecodeHwp(stored(samples::Deflate(s, false))), "hello|", "without trailer");
    auto bad = good;
    bad[bad.size() - 1] = std::byte{1};
    Fails(hwp::DecodeHwp(stored(bad)), E::corrupt_stream, "size mismatch");
    bad = good;
    bad[bad.size() - 5] ^= std::byte{1};
    Fails(hwp::DecodeHwp(stored(bad)), E::corrupt_stream, "checksum mismatch");
    for (std::size_t i = 5; i <= 8; ++i) bad[bad.size() - i] = std::byte{0};
    Same(hwp::DecodeHwp(stored(bad)), "hello|", "checksum not computed");
    bad.push_back(std::byte{0});
    Fails(hwp::DecodeHwp(stored(bad)), E::corrupt_stream, "stray data");
    Fails(hwp::DecodeHwp(stored(Buffer(100, std::byte{0xff}))), E::corrupt_stream, "garbage");
    const auto raw = samples::Deflate(s, false);
    for (std::size_t n = 0; n < raw.size(); ++n)
        Fails(hwp::DecodeHwp(stored(Buffer(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(n)))), E::corrupt_stream, "deflate prefix");

    // The preview is used only on request, and never for protected files.
    document = Body(cut);
    document.preview = u"first line\r\n\r\nsecond\r\n";
    const auto damaged = samples::BuildHwp(document);
    Fails(hwp::DecodeHwp(damaged), E::corrupt_record, "damaged body");
    hwp::Options options;
    options.previewFallback = true;
    const auto preview = hwp::DecodeHwp(damaged, {}, options);
    Same(preview, "first line|second|", "preview");
    Check(preview.fromPreview && preview.bodyError == E::corrupt_record, "preview not reported");
    Check(!hwp::DecodeHwp(sample, {}, options).fromPreview, "preview used without need");
    document.flags = 3;
    Fails(hwp::DecodeHwp(samples::BuildHwp(document), {}, options), E::password_protected, "preview of a protected file");
}

void Limits() {
    const auto exact = [](const char* name, std::uint64_t hwp::Limits::* limit, E error, const Buffer& source, auto decode) {
        std::uint64_t low = 0, high = 1u << 30; // smallest admitted value
        while (low < high) {
            hwp::Limits limits;
            const auto middle = low + (high - low) / 2;
            limits.*limit = middle;
            const auto result = decode(source, limits);
            if (result) {
                high = middle;
            } else {
                Check(result.error == error && result.document.blocks.empty(), std::string(name) + " failed as " + Show(result.error));
                low = middle + 1;
            }
        }
        Check(low > 0 && low < (1u << 30), std::string(name) + " is not enforced");
        return low;
    };
    const auto binary = samples::HwpSample();
    const auto package = samples::HwpxSample();
    const auto readBinary = [](const Buffer& b, const hwp::Limits& l) { return hwp::DecodeHwp(b, l); };
    const auto readPackage = [](const Buffer& b, const hwp::Limits& l) { return hwp::DecodeHwpx(b, l); };
    Check(exact("source", &hwp::Limits::maximumSourceBytes, E::source_limit, binary, readBinary) == binary.size(), "source limit");
    Check(exact("source", &hwp::Limits::maximumSourceBytes, E::source_limit, package, readPackage) == package.size(), "source limit");
    exact("records", &hwp::Limits::maximumRecords, E::record_limit, binary, readBinary);
    exact("nodes", &hwp::Limits::maximumRecords, E::record_limit, package, readPackage);
    // heading + paragraph + 2 cell paragraphs + 2 cells + table, row and 2 grid positions
    Check(exact("items", &hwp::Limits::maximumItems, E::item_limit, binary, readBinary) == 10, "item limit");
    Check(exact("items", &hwp::Limits::maximumItems, E::item_limit, package, readPackage) == 10, "item limit");
    exact("model", &hwp::Limits::maximumModelBytes, E::model_limit, binary, readBinary);
    exact("model", &hwp::Limits::maximumModelBytes, E::model_limit, package, readPackage);
    exact("expanded", &hwp::Limits::maximumExpandedBytes, E::expansion_limit, package, readPackage);

    // Bomb: 40 MB of one record in 160 KB.
    Buffer section;
    samples::PutParagraph(section, 0, u"x");
    samples::PutRecord(section, 0x46, 1, Buffer(40'000'000));
    const auto bomb = samples::BuildHwp(Body(section));
    Check(bomb.size() < 400'000, "bomb is not compact");
    Same(hwp::DecodeHwp(bomb), "x|", "large record");
    hwp::Limits limits;
    limits.maximumExpandedBytes = 30'000'000;
    Fails(hwp::DecodeHwp(bomb, limits), E::expansion_limit, "bomb");
    limits.maximumExpandedBytes = section.size() + samples::DocumentInfo(1).size();
    Check(bool(hwp::DecodeHwp(bomb, limits)), "expansion at the limit rejected");
    --limits.maximumExpandedBytes;
    Fails(hwp::DecodeHwp(bomb, limits), E::expansion_limit, "expansion one byte past the limit");
}

// ---- HWPX ----
std::string P(const std::string& runs, const std::string& attributes = "paraPrIDRef=\"0\" styleIDRef=\"0\"") {
    return "<hp:p " + attributes + "><hp:run charPrIDRef=\"0\">" + runs + "</hp:run><hp:linesegarray><hp:lineseg/></hp:linesegarray></hp:p>";
}
std::string T(const std::string& text) { return "<hp:t>" + text + "</hp:t>"; }
std::string Sub(const std::string& content) { return "<hp:subList>" + content + "</hp:subList>"; }
std::string Cell(unsigned row, unsigned column, const std::string& content, unsigned rowSpan = 1, unsigned columnSpan = 1) {
    return "<hp:tc>" + Sub(content) + "<hp:cellAddr colAddr=\"" + std::to_string(column) + "\" rowAddr=\"" + std::to_string(row) + "\"/><hp:cellSpan colSpan=\"" +
           std::to_string(columnSpan) + "\" rowSpan=\"" + std::to_string(rowSpan) + "\"/></hp:tc>";
}
hwp::Result Package(const std::string& body) { return hwp::DecodeHwpx(samples::BuildZip(samples::HwpxMembers(body))); }

void Hwpx() {
    Same(hwp::DecodeHwpx(samples::HwpxSample()), "h1:\xed\x95\x9c\xea\xb8\x80 sample|Plain and *bold* text|t:Name,\xea\xb0\x92|", "hwpx sample");
    Same(hwp::DecodeHwp(samples::HwpSample()), "h1:\xed\x95\x9c\xea\xb8\x80 sample|Plain and *bold* text|t:Name,\xea\xb0\x92|", "hwp sample");
    const std::string note = Sub(P(T("hidden")));
    const auto result = Package(
        P(T("Sub"), "paraPrIDRef=\"1\" styleIDRef=\"0\"") + P(T("one"), "paraPrIDRef=\"2\" styleIDRef=\"0\"") + P(T("dot"), "paraPrIDRef=\"3\" styleIDRef=\"0\"") + P("") +
        P(T("a<hp:tab width=\"1\"/>b<hp:lineBreak/>c<hp:nbSpace/>d<hp:fwSpace/>e<hp:hyphen/>&lt;&#xAC00;&#44033;<![CDATA[&]]><!-- c --><hp:markpenBegin/>f<hp:markpenEnd/>")) +
        P(T("keep<hp:deleteBegin Id=\"1\"/> gone<hp:deleteEnd/><hp:insertBegin/> new<hp:insertEnd/>")) +
        P("<hp:ctrl><hp:fieldBegin type=\"HYPERLINK\"><hp:parameters><hp:stringParam name=\"Command\">http\\://a.b;1;</hp:stringParam></hp:parameters></hp:fieldBegin></hp:ctrl>" +
          T("Site") + "<hp:ctrl><hp:fieldEnd/></hp:ctrl>" + T(" end")) +
        P(T("n") + "<hp:ctrl><hp:footNote>" + note + "</hp:footNote><hp:endNote>" + note + "</hp:endNote><hp:header>" + note + "</hp:header><hp:footer>" + note +
          "</hp:footer><hp:hiddenComment>" + note + "</hp:hiddenComment><hp:fieldBegin type=\"MEMO\">" + note + "</hp:fieldBegin><hp:fieldEnd/><hp:colPr/></hp:ctrl>" + T("m")) +
        P(T("Table ") + "<hp:ctrl><hp:autoNum num=\"7\" numType=\"TABLE\"><hp:autoNumFormat type=\"DIGIT\" prefixChar=\"(\" suffixChar=\")\"/></hp:autoNum></hp:ctrl>") +
        P("<hp:dutmal><hp:mainText>base</hp:mainText><hp:subText>note</hp:subText></hp:dutmal><hp:compose composeText=\"OX\"/>"
          "<hp:equation><hp:script>a over b</hp:script></hp:equation><hp:checkBtn/>"));
    Same(result, "h2:Sub|o0:one|b0:dot|a\tb\nc\xc2\xa0""d e-<\xea\xb0\x80\xea\xb0\x81&f|keep new|[http://a.b]{Site} end|nm|Table (7)|base(note)OXa over b|", "hwpx text");
    const auto& t = result.statistics;
    Check(t.footnotesDropped == 1 && t.endnotesDropped == 1 && t.headersDropped == 1 && t.footersDropped == 1 && t.hiddenCommentsDropped == 1 && t.memosDropped == 1
        && t.trackedDeletionsDropped == 1 && t.links == 1 && t.formControlsDropped == 1 && t.emptyParagraphsDropped == 1 && t.unknownObjects == 0, "hwpx counters");

    const std::string inner = "<hp:tbl rowCnt=\"1\" colCnt=\"2\"><hp:tr>" + Cell(0, 0, P(T("x"))) + Cell(0, 1, P(T("y"))) + "</hp:tr></hp:tbl>";
    Same(Package(P(T("before") + "<hp:tbl rowCnt=\"2\" colCnt=\"2\"><hp:caption side=\"TOP\">" + Sub(P(T("cap"))) + "</hp:caption><hp:tr>" +
                   Cell(0, 0, P(T("wide")), 1, 2) + "</hp:tr><hp:tr>" + Cell(1, 0, P(T("a")) + P(inner)) + Cell(1, 1, P(T("b"))) + "</hp:tr></hp:tbl>" + T("after"))),
        "before|cap|t:wide,;a\nx\ty,b|after|", "hwpx table");
    Same(Package(P("<hp:container><hp:rect><hp:drawText>" + Sub(P(T("box"))) + "</hp:drawText></hp:rect><hp:pic/></hp:container><hp:textart text=\"art\"/>" + T("anchor"))),
        "anchor|box|art|", "hwpx text box");
    const std::string ole = "<hp:default><hp:rect><hp:drawText>" + Sub(P(T("old"))) + "</hp:drawText></hp:rect></hp:default>";
    const std::string chart = "<hp:case><hp:rect><hp:drawText>" + Sub(P(T("new"))) + "</hp:drawText></hp:rect></hp:case>";
    Same(Package(P("<hp:switch>" + chart + ole + "</hp:switch>" + T("a"))), "a|old|", "switch with default");
    Same(Package(P("<hp:switch>" + chart + "</hp:switch>" + T("a"))), "a|new|", "switch without default");
    Fails(Package(P("<hp:tbl rowCnt=\"1\" colCnt=\"1\"><hp:tr>" + Cell(0, 1, P(T("x"))) + "</hp:tr></hp:tbl>")), E::corrupt_table, "hwpx cell outside");
    std::string deep = P(T("x"));
    for (int i = 0; i < 31; ++i) deep = P("<hp:tbl rowCnt=\"1\" colCnt=\"1\"><hp:tr>" + Cell(0, 0, deep) + "</hp:tr></hp:tbl>");
    Same(Package(deep), "t:x|", "31 nested tables");
    for (int i = 0; i < 9; ++i) deep = P("<hp:tbl rowCnt=\"1\" colCnt=\"1\"><hp:tr>" + Cell(0, 0, deep) + "</hp:tr></hp:tbl>");
    Fails(Package(deep), E::depth_limit, "40 nested tables");
    std::string elements;
    for (int i = 0; i < 300; ++i) elements += "<hp:x>";
    Fails(Package(P(elements)), E::depth_limit, "300 nested elements");

    // An alternative without a default is read again after being skipped: quadratic, not exponential.
    std::string choices = "<hp:pic/>";
    for (int i = 0; i < 120; ++i) choices = "<hp:switch><hp:case>" + choices + "</hp:case></hp:switch>";
    hwp::Limits few;
    few.maximumRecords = 60'000;
    const auto nested = hwp::DecodeHwpx(samples::BuildZip(samples::HwpxMembers(P(choices))), few);
    Check(nested && nested.statistics.picturesDropped == 1, "120 nested alternatives");

    for (const auto* bad : {"<hp:p>", "<hp:p></hp:q>", "<hp:p a=\"1\" a=\"2\"/>", "<hp:p a=1/>", "&nbsp;", "<hp:p/>&#0;", "<!DOCTYPE x><hp:p/>", "<hp:p a=\"<\"/>", "\x01<hp:p/>",
                            "\xff<hp:p/>", "\xed\xa0\x80<hp:p/>", "", "</hs:sec><hs:sec>"})
        Fails(Package(bad), E::xml_malformed, std::string("malformed XML ") + bad);

    // Package structure.
    auto members = samples::HwpxMembers(P(T("x")));
    const auto edit = [&](auto change) {
        auto copy = members;
        change(copy);
        return hwp::DecodeHwpx(samples::BuildZip(copy));
    };
    Same(edit([](auto&) {}), "x|", "package");
    Same(edit([](auto& m) { m.pop_back(); }), "x|", "no content.hpf");
    Fails(edit([](auto& m) { m.erase(m.begin() + 1); }), E::missing_part, "no header");
    Fails(edit([](auto& m) { m.erase(m.begin() + 2); }), E::missing_part, "no section");
    Fails(edit([](auto& m) { m.resize(1); }), E::not_hwpx, "no parts");
    Fails(edit([](auto& m) { m.push_back(m[2]); }), E::invalid_package, "duplicate member");
    Fails(edit([](auto& m) { m.push_back({"META-INF/manifest.xml", "<m><e><encryption-data/></e></m>", true}); }), E::encrypted_package, "encrypted");
    const auto two = edit([](auto& m) {
        m.push_back(m[2]);
        m.back().name = "Contents/section10.xml";
    });
    Check(two && two.statistics.unlistedSections == 1 && two.statistics.sections == 1, "unlisted section");
    Same(edit([](auto& m) { // numeric order without a package file
        m.pop_back();
        m.push_back({"Contents/section10.xml", "<s:sec xmlns:s=\"u\"><p><run><t>ten</t></run></p></s:sec>", true});
        m.push_back({"Contents/section2.xml", "<s:sec xmlns:s=\"u\"><p><run><t>two</t></run></p></s:sec>", true});
    }), "x|two|ten|", "section order");
    Fails(hwp::DecodeHwpx(std::as_bytes(std::span("plain text that is long enough"))), E::not_hwpx, "text");
    auto zip = samples::HwpxSample();
    const auto patch = [&](std::size_t fromCentral, unsigned value) { // every central entry
        auto copy = zip;
        for (std::size_t i = 0; i + 46 < copy.size(); ++i)
            if (copy[i] == std::byte{'P'} && copy[i + 1] == std::byte{'K'} && copy[i + 2] == std::byte{1} && copy[i + 3] == std::byte{2}) copy[i + fromCentral] = static_cast<std::byte>(value);
        return hwp::DecodeHwpx(copy);
    };
    Fails(patch(8, 1), E::encrypted_package, "ZIP encryption");
    Fails(patch(10, 12), E::unsupported_package, "bzip2 member");
    Check(!patch(16, 1), "checksum ignored");
}

// Inputs that once lost text, repeated it, or made the work grow far beyond the file.
void Regressions() {
    // An equation inside the caption of an equation is reported once.
    const auto equationCode = samples::Control(11, "eqed");
    const auto script = [](Buffer& out, std::uint32_t level, std::u16string_view text) {
        samples::PutRecord(out, 0x58, level, Join({Numbers({{0, 4}}), Text(text), Numbers({{0, 12}})}));
    };
    Buffer s;
    samples::PutParagraph(s, 0, equationCode);
    PutControl(s, 1, "eqed", Numbers({}, 42));
    samples::PutRecord(s, tagList, 2, Numbers({{1, 4}, {0, 4}}, 30));
    samples::PutParagraph(s, 2, u"cap " + equationCode);
    PutControl(s, 3, "eqed", Numbers({}, 42));
    script(s, 4, u"inner");
    script(s, 2, u"outer");
    const auto equations = Decode(s);
    Same(equations, "outer|cap inner|", "equation in an equation caption");
    Check(equations.statistics.equationsAsScript == 2, "nested equation counter");

    // Paragraphs outside a list and tables without cells are damage, not silent loss.
    s.clear();
    samples::PutParagraph(s, 0, u"a");
    samples::PutParagraph(s, 1, u"lost");
    Fails(Decode(s), E::corrupt_record, "nested paragraph without a list");
    s.clear();
    samples::PutParagraph(s, 0, tableCode);
    PutControl(s, 1, "tbl ");
    PutTable(s, 2, 2, 2);
    Fails(Decode(s), E::corrupt_table, "table without cells");
    Fails(Package(P("<hp:tbl rowCnt=\"2\" colCnt=\"2\"/>")), E::corrupt_table, "hwpx table without cells");

    // A damaged body with an empty preview is a failure, not an empty document.
    hwp::Options options;
    options.previewFallback = true;
    auto damaged = Body({});
    for (const char16_t* preview : {u"", u"\r\n \r\n"}) {
        damaged.preview = preview;
        Fails(hwp::DecodeHwp(samples::BuildHwp(damaged), {}, options), E::corrupt_record, "empty preview");
    }

    // 3,000 nested fields inside a link of 60,000 characters: 180 MB when each keeps a copy.
    std::u16string text = samples::Control(3, "%hlk");
    for (int i = 0; i < 3000; ++i) text += samples::Control(3, "%unk");
    text += u"x";
    for (int i = 0; i < 3000; ++i) text += samples::Control(4, "%unk") + u"y";
    s.clear();
    samples::PutParagraph(s, 0, text);
    PutControl(s, 1, "%hlk", Join({Numbers({{0, 5}}), Text(std::u16string(60000, u'l')), Numbers({{0, 8}})}));
    for (int i = 0; i < 3000; ++i) PutControl(s, 1, "%unk", Join({Numbers({{0, 5}}), Text(u""), Numbers({{0, 8}})}));
    const auto linked = Decode(s);
    Same(linked, "[" + std::string(60000, 'l') + "]{x" + std::string(3000, 'y') + "}|", "nested fields");
    // The same for a 4 MB target compared with 100,000 pieces of text (400 GB when compared each time).
    std::string pieces;
    for (int i = 0; i < 100'000; ++i) pieces += "z<!---->";
    const auto compared = Package(P("<hp:ctrl><hp:fieldBegin type=\"HYPERLINK\"><hp:parameters><hp:stringParam name=\"Path\">" + std::string(4'000'000, 'l') +
        "</hp:stringParam></hp:parameters></hp:fieldBegin></hp:ctrl>" + T(pieces)));
    Check(compared && compared.document.blocks.size() == 1 && compared.document.blocks[0].runs.size() == 1 &&
        compared.document.blocks[0].runs[0].text.size() == 100'000, "long link with many pieces");

    // Text art: line break symbols are removed in one pass (6 MB here).
    std::string breaks;
    for (int i = 0; i < 1'000'000; ++i) breaks += "\xe2\x90\x8d\xe2\x90\x8a";
    Same(Package(P("<hp:textart text=\"a\xe2\x90\x8d\xe2\x90\x8a\xe2\x90\x8b" "b" + breaks + "\"/>")), "a\n\xe2\x90\x8b" "b" + std::string(1'000'000, '\n') + "|", "text art line breaks");

    // Reading an alternative again costs nodes in proportion to its bytes.
    std::string choices = T(std::string(1'000'000, 'q'));
    for (int i = 0; i < 100; ++i) choices = "<hp:switch><hp:case>" + choices + "</hp:case></hp:switch>";
    hwp::Limits limits;
    limits.maximumRecords = 1'000'000;
    Fails(hwp::DecodeHwpx(samples::BuildZip(samples::HwpxMembers(P(choices))), limits), E::record_limit, "replayed text");

    // Two members with one body: the first one's extra field covers the header of the second.
    const std::string shared = "<s:sec xmlns:s=\"u\"><p><run><t>two</t></run></p></s:sec>" + std::string(50'000, ' ');
    auto members = samples::HwpxMembers("");
    members.pop_back();
    members[2] = {"Contents/section0.xml", shared, false};
    members.push_back({"Contents/section1.xml", shared, false});
    Same(hwp::DecodeHwpx(samples::BuildZip(members)), "two|two|", "two separate members");
    members[2].content.clear();
    auto zip = samples::BuildZip(members);
    const auto position = [&](std::string_view what, std::size_t start) {
        return std::string_view(reinterpret_cast<const char*>(zip.data()), zip.size()).find(what, start);
    };
    zip[position("Contents/section0.xml", 0) - 2] = std::byte{30 + 21};
    const auto directory = position("PK\1\2", 0);
    const auto one = position("Contents/section0.xml", directory) - 30, two = position("Contents/section1.xml", directory) - 30;
    for (std::size_t i = 0; i < 12; ++i) zip[one + i] = zip[two + i]; // checksum and sizes
    Fails(hwp::DecodeHwpx(zip), E::invalid_package, "members with one body");

    // A writer that deflates the mimetype member.
    members = samples::HwpxMembers(P(T("x")));
    members[0].deflate = true;
    const auto other = samples::BuildZip(members);
    Check(hwp::LooksLikeHwpx(other) && bool(hwp::DecodeHwpx(other)), "deflated mimetype not recognized");
    members[2].name = "OEBPS/section.xml";
    members.pop_back();
    Check(!hwp::LooksLikeHwpx(samples::BuildZip(members)), "foreign package recognized");
}

// ---- Damage ----
struct Random {
    std::uint32_t state = 2463534242u;
    std::uint32_t operator()() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
};
void Consistent(const hwp::Result& result) {
    ++checks;
    if (!result && !result.document.blocks.empty()) throw std::runtime_error("failure with a document");
    if (result) (void)Render(result.document);
}
Buffer Mutated(Random& random, Buffer bytes) {
    const auto edits = 1 + random() % 4;
    for (std::uint32_t i = 0; i < edits && !bytes.empty(); ++i) {
        const auto at = random() % bytes.size();
        switch (random() % 4) {
        case 0: bytes[at] ^= static_cast<std::byte>(1u << (random() % 8)); break;
        case 1: bytes[at] = static_cast<std::byte>(random()); break;
        case 2: bytes[at] = random() % 2 ? std::byte{0xff} : std::byte{0}; break;
        default: bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(bytes.size(), at + 1 + random() % 8)));
        }
    }
    return bytes;
}
void Damage() {
    const auto binary = samples::HwpSample();
    const auto package = samples::HwpxSample();
    for (std::size_t n = 0; n < binary.size(); ++n) {
        const auto result = hwp::DecodeHwp(std::span(binary).first(n));
        Check(!result && result.document.blocks.empty(), "truncated hwp accepted");
    }
    for (std::size_t n = 0; n < package.size(); ++n) {
        const auto result = hwp::DecodeHwpx(std::span(package).first(n));
        Check(!result && result.document.blocks.empty(), "truncated hwpx accepted");
        (void)hwp::LooksLikeHwpx(std::span(package).first(n));
    }
    Random random;
    Buffer section = NestedTables(3);
    samples::PutParagraph(section, 0, u"x" + samples::Control(3, "%hlk") + u"y" + samples::Control(4, "%hlk") + shapeCode + samples::Control(18, "atno"));
    PutControl(section, 1, "%hlk", Join({Numbers({{0, 5}}), Text(u"http\\://a.b;"), Numbers({{0, 8}})}));
    PutControl(section, 1, "gso ");
    samples::PutRecord(section, 0x4c, 2, {});
    samples::PutRecord(section, tagList, 3, Numbers({}, 20));
    samples::PutParagraph(section, 3, u"box");
    PutControl(section, 1, "atno", Numbers({{4, 4}, {7, 2}, {0, 2}, {'(', 2}, {')', 2}}));
    Check(bool(Decode(section, 0)), "mutation seed is not valid");
    std::string body;
    for (const auto& member : samples::HwpxMembers(P(T("a<hp:tab/>b") + "<hp:tbl rowCnt=\"1\" colCnt=\"1\"><hp:tr>" + Cell(0, 0, P(T("c"))) + "</hp:tr></hp:tbl><hp:rect><hp:drawText>" +
             Sub(P(T("d"))) + "</hp:drawText></hp:rect><hp:switch><hp:case><hp:pic/></hp:case></hp:switch>")))
        if (member.name == "Contents/section0.xml") body = member.content;
    const auto bodyBytes = std::as_bytes(std::span(body));
    for (int i = 0; i < 20000; ++i) {
        Consistent(hwp::DecodeHwp(Mutated(random, binary)));
        Consistent(hwp::DecodeHwpx(Mutated(random, package)));
        // Below the container and checksum layers.
        auto document = Body(Mutated(random, section), 0);
        if (i % 4 == 0) document.documentInfo = Mutated(random, document.documentInfo);
        Consistent(hwp::DecodeHwp(samples::BuildHwp(document)));
        auto members = samples::HwpxMembers("");
        const auto xml = Mutated(random, Buffer(bodyBytes.begin(), bodyBytes.end()));
        members[2].content.assign(reinterpret_cast<const char*>(xml.data()), xml.size());
        members[2].deflate = false;
        Consistent(hwp::DecodeHwpx(samples::BuildZip(members)));
    }
}

void Registry() {
    registry::Registry formats;
    arken_fmt_hwp_register(formats);
    registry::Encoder text; // stands in for the text writer of the converter
    text.format = "hwpx";
    text.model = "document";
    text.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const char c : Render(registry::ModelAs<doc::Document>(model))) out.bytes.push_back(static_cast<std::byte>(c));
        return out;
    };
    formats.addEncoder(text);
    Check(formats.formatForFileName("A.HWP") == formats.format("hwp") && formats.formatForFileName("b.hwpx") == formats.format("hwpx"), "extensions");
    Check(formats.samples().size() == 2, "samples");
    for (const auto& sample : formats.samples()) {
        const auto first = formats.convert(sample.format, "hwpx", sample.bytes), second = formats.convert(sample.format, "hwpx", sample.bytes);
        Check(bool(first) && first.route == "decode:document:encode" && first.bytes.size() > 40, "sample route failed");
        Check(first.bytes == second.bytes && first.report == second.report, "not deterministic");
        for (const auto& info : formats.formats()) Check(info.sniff(sample.bytes) == (info.id == sample.format), "sniff");
        registry::Limits limits;
        limits.maximumItems = 9;
        Check(formats.convert(sample.format, "hwpx", sample.bytes, {}, limits).failure->code == "item_limit", "registry limit ignored");
        registry::Options options;
        options.set("quality", "5");
        Check(formats.convert(sample.format, "hwpx", sample.bytes, options).failure->code == "invalid_options", "unknown option accepted");
    }
    registry::Options options;
    options.set("preview_fallback", "maybe");
    const auto& sample = formats.samples().front().bytes;
    Check(formats.convert("hwp", "hwpx", sample, options).failure->code == "invalid_options", "bad option value accepted");
    options.set("preview_fallback", "true");
    Check(bool(formats.convert("hwp", "hwpx", sample, options)), "option rejected");
    auto damaged = Body({});
    damaged.preview = u"preview text of the document, long enough";
    const auto converted = formats.convert("hwp", "hwpx", samples::BuildHwp(damaged), options);
    bool lossy = false;
    for (const auto& [name, value] : converted.report) lossy = lossy || (name == "lossy_output" && value == "true");
    Check(bool(converted) && lossy, "preview not reported as lossy");
}

// ---- --dump KIND FILE: one JSON status line, then one JSON line per block (see oracle.py) ----
std::string Json(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(u));
            out += escaped;
        } else {
            out += c;
        }
    }
    return out + "\"";
}
int Dump(const std::string& kind, const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto bytes = std::as_bytes(std::span(content));
    const auto result = kind == "hwp" ? hwp::DecodeHwp(bytes) : hwp::DecodeHwpx(bytes);
    std::string out = "{\"error\":" + Json(std::string(hwp::ErrorCode(result.error))) + ",\"detail\":" + Json(std::string(result.detail));
    for (const auto& [name, value] : hwp::Entries(result.statistics)) out += "," + Json(std::string(name)) + ":" + std::to_string(value);
    out += "}\n";
    for (const auto& block : result.document.blocks) {
        if (block.kind == doc::BlockKind::table) {
            out += "{\"k\":\"t\",\"rows\":[";
            for (std::size_t r = 0; r < block.rows.size(); ++r) {
                out += r ? ",[" : "[";
                for (std::size_t c = 0; c < block.rows[r].size(); ++c) {
                    std::string text;
                    for (const auto& run : block.rows[r][c]) text += run.text;
                    out += (c ? "," : "") + Json(text);
                }
                out += "]";
            }
            out += "]}\n";
            continue;
        }
        const char* name = block.kind == doc::BlockKind::heading ? "h" : block.kind == doc::BlockKind::paragraph ? "p" : block.ordered ? "o" : "b";
        out += "{\"k\":\"" + std::string(name) + "\",\"l\":" + std::to_string(block.level) + ",\"r\":[";
        std::string runs, text;
        bool first = true;
        for (std::size_t i = 0; i < block.runs.size(); ++i) { // the reference does not split runs at links
            const auto& run = block.runs[i];
            text += run.text;
            if (i + 1 < block.runs.size() && block.runs[i + 1].bold == run.bold && block.runs[i + 1].italic == run.italic) continue;
            runs += (first ? "[" : ",[") + Json(text) + (run.bold ? ",true" : ",false") + (run.italic ? ",true]" : ",false]");
            first = false;
            text.clear();
        }
        out += runs + "]}\n";
    }
    std::fwrite(out.data(), 1, out.size(), stdout);
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc == 4 && !std::strcmp(argv[1], "--dump")) return Dump(argv[2], argv[3]);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(hwp::revision).c_str());
            return 0;
        }
    try {
        HwpText();
        HwpControls();
        HwpTables();
        HwpRejections();
        Limits();
        Hwpx();
        Regressions();
        Damage();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("HWP format checks passed: %u\n", checks);
    return 0;
}
