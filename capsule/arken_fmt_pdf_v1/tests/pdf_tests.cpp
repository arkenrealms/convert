#include "arken_fmt_pdf_v1/pdf.hpp"
#include "arken_fmt_pdf_v1/src/object.hpp" // the trailer of a rebuilt file
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>
namespace pdf = arken::fmt::pdf;
std::string Plain(const arken::document::v1::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        if (block.kind == arken::document::v1::BlockKind::thematic_break) out += "---";
        if (block.kind == arken::document::v1::BlockKind::heading) out += std::string(block.level, '#') + ' ';
        for (const auto& run : block.runs) out += run.text;
        out += "\n\n";
    }
    return out;
}
// Oracle support, not part of the qualification: prints a real file's text and statistics.
int Extract(const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::string data{std::istreambuf_iterator<char>(file), {}};
    const auto result = pdf::Decode(std::as_bytes(std::span(data)));
    const auto& s = result.statistics;
    std::fprintf(stderr, "%s pages=%u glyphs=%llu unmapped=%llu cjk=%llu table=%llu unfinished=%llu assumed=%llu outside=%llu dup=%llu hidden=%llu repaired=%d encrypted=%d missing=%llu fonts=%llu\n",
        std::string(pdf::ErrorCode(result.error)).c_str(), s.pages, static_cast<unsigned long long>(s.glyphs), static_cast<unsigned long long>(s.unmappedGlyphs),
        static_cast<unsigned long long>(s.unmappedPredefinedCMap), static_cast<unsigned long long>(s.fontTableGlyphs), static_cast<unsigned long long>(s.unfinishedStreams), static_cast<unsigned long long>(s.assumedEncodingGlyphs), static_cast<unsigned long long>(s.outsidePageGlyphs),
        static_cast<unsigned long long>(s.duplicateGlyphs), static_cast<unsigned long long>(s.hiddenLayerGlyphs), s.repaired, s.encrypted,
        static_cast<unsigned long long>(s.missingObjects), static_cast<unsigned long long>(s.fontProblems));
    const auto text = Plain(result.document);
    std::fwrite(text.data(), 1, text.size(), stdout);
    return result ? 0 : 2;
}
namespace {
#include "sealed.inc"
namespace registry = arken::file_conversion::v1::registry;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
const std::string kHelvetica = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
std::string Hex(unsigned v, int digits) {
    std::string out;
    for (int i = digits - 1; i >= 0; --i) out.push_back("0123456789ABCDEF"[(v >> (4 * i)) & 15]);
    return out;
}
// zlib container with stored blocks: real FlateDecode input without a compressor.
std::string Stored(const std::string& data) {
    std::string out = "\x78\x01";
    std::size_t at = 0;
    do {
        const std::size_t n = std::min<std::size_t>(65535, data.size() - at);
        out.push_back(at + n == data.size() ? '\1' : '\0');
        out.push_back(static_cast<char>(n & 255));
        out.push_back(static_cast<char>(n >> 8));
        out.push_back(static_cast<char>(~n & 255));
        out.push_back(static_cast<char>((~n >> 8) & 255));
        out.append(data, at, n);
        at += n;
    } while (at < data.size());
    std::uint32_t a = 1, b = 0;
    for (const char c : data) { a = (a + static_cast<unsigned char>(c)) % 65521; b = (b + a) % 65521; }
    for (const std::uint32_t v : {b >> 8, b & 255, a >> 8, a & 255}) out.push_back(static_cast<char>(v));
    return out;
}
std::string StreamObject(const std::string& data, const std::string& extra = "") {
    return "<< /Length " + std::to_string(data.size()) + " " + extra + " >>\nstream\n" + data + "\nendstream";
}
std::string Pad(std::size_t v, std::size_t width) {
    const auto s = std::to_string(v);
    return std::string(width - s.size(), '0') + s;
}
// Object 1 is the catalog. Bodies are numbered from 1.
std::string Assemble(const std::vector<std::string>& bodies, const std::string& prefix = "%PDF-1.7\n") {
    std::string out = prefix;
    std::vector<std::size_t> offsets;
    for (const auto& body : bodies) {
        offsets.push_back(out.size());
        out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    }
    const auto start = out.size();
    out += "xref\n0 " + std::to_string(bodies.size() + 1) + "\n0000000000 65535 f \n";
    for (const auto offset : offsets) out += Pad(offset, 10) + " 00000 n \n";
    out += "trailer\n<< /Size " + std::to_string(bodies.size() + 1) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n";
    return out;
}
// One page: objects 1 catalog, 2 pages, 3 page, 4 contents, 5 font F1, then extras from 6.
std::vector<std::string> Page(const std::string& contents, const std::string& font = kHelvetica, const std::vector<std::string>& extras = {},
                              const std::string& resources = "", const std::string& page = "") {
    std::vector<std::string> bodies = {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 612 792] >>",
        "<< /Type /Page /Parent 2 0 R /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> " + resources + " >> " + page + " >>", contents, font};
    bodies.insert(bodies.end(), extras.begin(), extras.end());
    return bodies;
}
pdf::DecodeResult Decode(const std::string& data, const pdf::DecodeOptions& options = {}, const pdf::Limits& limits = {}) {
    return pdf::Decode(std::as_bytes(std::span(data)), options, limits);
}
void Expect(const std::string& data, const std::string& expected, const std::string& what, const pdf::DecodeOptions& options = {}) {
    const auto result = Decode(data, options);
    const auto text = Plain(result.document);
    Check(bool(result) && text == expected, what + ": " + std::string(pdf::ErrorCode(result.error)) + " [" + text + "] expected [" + expected + "]");
}
void Fails(const std::string& data, pdf::Error error, const std::string& what, const pdf::Limits& limits = {}, const pdf::DecodeOptions& options = {}) {
    const auto result = Decode(data, options, limits);
    Check(result.error == error && result.document.blocks.empty(), what + ": got " + std::string(pdf::ErrorCode(result.error)));
}
// Whether a line end inside a paragraph is kept depends on the widths; operator checks ignore it.
void ExpectWords(const std::string& data, const std::string& expected, const std::string& what) {
    const auto result = Decode(data);
    auto text = Plain(result.document);
    for (std::size_t i = 1; i + 1 < text.size(); ++i)
        if (text[i] == '\n' && text[i - 1] != '\n' && text[i + 1] != '\n') text[i] = ' ';
    Check(bool(result) && text == expected, what + ": " + std::string(pdf::ErrorCode(result.error)) + " [" + text + "] expected [" + expected + "]");
}
const std::string kHello = "BT /F1 12 Tf 72 720 Td (Hello) Tj ET";

void Operators() {
    Expect(Assemble(Page(StreamObject(kHello))), "Hello\n\n", "plain page");
    const auto text = [](const std::string& ops) { return Assemble(Page(StreamObject("BT /F1 10 Tf " + ops + " ET"))); };
    ExpectWords(text("72 700 Td (one) Tj 0 -12 Td (two) Tj"), "one two\n\n", "Td lines");
    ExpectWords(text("72 700 TD (one) Tj 0 -12 TD (two) Tj T* (three) Tj"), "one two three\n\n", "TD sets leading");
    ExpectWords(text("12 TL 72 700 Td (one) Tj (two) ' 0 0 (three) \""), "one two three\n\n", "quote operators");
    Expect(text("1 0 0 1 72 700 Tm [(He) 20 (llo) -400 (you)] TJ"), "Hello you\n\n", "TJ kerning and gap");
    Expect(text("72 700 Td 5 Tw (a b) Tj 0 Tw 3 Tc 100 Tz 0 -40 Td 0 Tc (c) Tj"), "a b\n\nc\n\n", "word spacing and paragraph gap");
    Expect(text("72 700 Td (H) Tj 6 Tf 4 Ts (2) Tj 0 Ts"), "H2\n\n", "a malformed Tf keeps the run") ;
    Expect(text("72 700 Td (E=mc) Tj /F1 6 Tf 4 Ts (2) Tj /F1 10 Tf 0 Ts ( ok) Tj"), "E=mc2 ok\n\n", "superscript stays on its line");
    Expect(text("72 700 Td 4 Tc (LETTER) Tj"), "LETTER\n\n", "character spacing is not a word gap");
    Expect(text("72 700 Td [(T)-160(R)-160(A)-160(C)-160(K)-300(T)-160(W)-160(O)] TJ"), "TRACK TWO\n\n", "letterspacing through TJ");
    Expect(text("72 700 Td -2.78 Tw (a b) Tj"), "ab\n\n", "a cancelled space is not visible");
    Expect(text("72 700 Td --5 -+-3 4-2 .-1 1.2.3 (x) Tj"), "x\n\n", "malformed numbers");
    Expect(text("72 700 Td 3 Tr (ocr) Tj"), "ocr\n\n", "invisible text is kept");
    Expect(text("72 700 Td (Bold) Tj 1 0 0 1 72.3 700 Tm (Bold) Tj"), "Bold\n\n", "double strike dropped");
    Expect(text("72 700 Td <48 65 6C6c 6F> Tj"), "Hello\n\n", "hex string");
    Expect(text("72 700 Td (a\\(b\\)\\101\\\nz) Tj"), "a(b)Az\n\n", "string escapes");
    Expect(text("0 1 -1 0 300 300 Tm (Upward) Tj"), "Upward\n\n", "rotated text");
    Expect(text("0.7071 0.7071 -0.7071 0.7071 300 300 Tm (Diagonal mark) Tj"), "Diagonal mark\n\n", "diagonal text");
    Expect(Assemble(Page(StreamObject("q 2 0 0 2 10 10 cm BT /F1 10 Tf 50 300 Td (big) Tj ET Q BT /F1 10 Tf 72 100 Td (small) Tj ET"))),
        "# big\n\nsmall\n\n", "cm, q and Q");
    Expect(Assemble(Page(StreamObject("BT /F1 12 Tf 72 100 Td (turn) Tj ET"), kHelvetica, {}, "", "/Rotate 90")), "turn\n\n", "page rotation");
    Expect(Assemble(Page(StreamObject("BI /W 2 /H 2 /BPC 8 /CS /G ID \x01 EI\x02\x03 EI BT /F1 12 Tf 72 100 Td (after) Tj ET"))), "after\n\n", "inline image skipped");
    const auto outside = Decode(text("72 700 Td (in) Tj 5000 0 Td (out) Tj"));
    Check(bool(outside) && outside.statistics.outsidePageGlyphs == 3 && Plain(outside.document) == "in\n\n", "off-page glyphs are counted");
    // Contents as an array, split between tokens.
    auto bodies = Page("[6 0 R 7 0 R]", kHelvetica, {StreamObject("BT /F1 12 Tf 72 720 Td"), StreamObject("(split) Tj ET")});
    Expect(Assemble(bodies), "split\n\n", "content array");
}
void Marked() {
    Expect(Assemble(Page(StreamObject("BT /F1 12 Tf 72 720 Td /Span << /ActualText <FEFF00660066> >> BDC (x) Tj EMC (y) Tj ET"))), "ffy\n\n", "ActualText");
    const std::string content = "/OC /L1 BDC BT /F1 12 Tf 72 720 Td (hidden) Tj ET EMC BT /F1 12 Tf 72 600 Td (shown) Tj ET";
    auto bodies = Page(StreamObject(content), kHelvetica, {"<< /Type /OCG /Name (a) >>"}, "/Properties << /L1 6 0 R >>");
    bodies[0] = "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [6 0 R] /D << /OFF [6 0 R] >> >> >>";
    const auto result = Decode(Assemble(bodies));
    Check(bool(result) && Plain(result.document) == "shown\n\n" && result.statistics.hiddenLayerGlyphs == 6, "hidden layer");
}
void Forms() {
    const std::string form = "/Type /XObject /Subtype /Form /BBox [0 0 612 792] ";
    Expect(Assemble(Page(StreamObject("/X Do"), kHelvetica, {StreamObject("BT /F1 12 Tf 10 10 Td (form) Tj ET", form + "/Matrix [1 0 0 1 50 50]")}, "/XObject << /X 6 0 R >>")),
        "form\n\n", "form inherits resources");
    // A form that draws itself stops at the depth bound.
    const auto loop = Decode(Assemble(Page(StreamObject("/X Do"), kHelvetica, {StreamObject("BT /F1 12 Tf 10 10 Td (loop) Tj ET /X Do", form)}, "/XObject << /X 6 0 R >>")));
    Check(bool(loop) && loop.statistics.contentIssues == 1 && Plain(loop.document) == "loop\n\n", "recursive form is bounded");
    // Two calls per level: the operator budget, not the depth, must stop the fan-out.
    pdf::Limits limits;
    limits.maximumOperators = 10'000;
    std::string many;
    for (int i = 0; i < 40; ++i) many += "/X Do ";
    Fails(Assemble(Page(StreamObject("/X Do"), kHelvetica, {StreamObject(many, form)}, "/XObject << /X 6 0 R >>")), pdf::Error::work_limit, "form bomb", limits);
    const auto widget = Assemble(Page(StreamObject(kHello), kHelvetica,
        {"<< /Type /Annot /Subtype /Widget /Rect [100 100 200 120] /AP << /N 7 0 R >> >>",
         StreamObject("BT /F1 12 Tf 2 5 Td (field) Tj ET", form.substr(0, 30) + "/BBox [0 0 100 20] /Resources << /Font << /F1 5 0 R >> >>"),
         "<< /Type /Annot /Subtype /Link /Rect [70 715 200 735] /A << /S /URI /URI (https://example.org/) >> >>"}, "", "/Annots [6 0 R 8 0 R]"));
    const auto annotated = Decode(widget);
    Check(bool(annotated) && Plain(annotated.document) == "Hello\n\nfield\n\n" && annotated.document.blocks[0].runs[0].link == "https://example.org/", "annotations and links");
}
void Fonts() {
    const auto show = [](const std::string& font, const std::string& hex, const std::vector<std::string>& extras = {}) {
        return Assemble(Page(StreamObject("BT /F1 12 Tf 72 720 Td <" + hex + "> Tj ET"), font, extras));
    };
    const std::string simple = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding ";
    Expect(show(simple + "/WinAnsiEncoding >>", "80E99C"), "\u20ac\u00e9\u0153\n\n", "WinAnsi");
    Expect(show(simple + "/MacRomanEncoding >>", "8E8A"), "\u00e9\u00e4\n\n", "MacRoman");
    Expect(show(simple + "/StandardEncoding >>", "27A4AE"), "\u2019\u2044\ufb01\n\n", "Standard");
    Expect(show(simple + "/MacExpertEncoding >>", "2F"), "\u2044\n\n", "MacExpert");
    Expect(show(simple + "<< /BaseEncoding /WinAnsiEncoding /Differences [65 /alpha /uni0416 /f_f_i 200 /u1F600 /a.alt] >> >>", "414243C8C944"),
        "\u03b1\u0416ffi\U0001F600aD\n\n", "Differences and glyph-name forms");
    Expect(show("<< /Type /Font /Subtype /Type1 /BaseFont /Symbol >>", "6162"), "\u03b1\u03b2\n\n", "Symbol");
    Expect(show("<< /Type /Font /Subtype /Type1 /BaseFont /ZapfDingbats >>", "34"), "\u2714\n\n", "ZapfDingbats");
    const std::string cmap = "/CIDInit /ProcSet findresource begin begincmap 1 begincodespacerange <0000> <FFFF> endcodespacerange\n"
        "2 beginbfchar <0001> <0041> <0002> <D83DDE00> endbfchar\n2 beginbfrange <0010> <0012> <0061> <0020> <0021> [<0058> <0059005A>] endbfrange endcmap";
    const std::string type0 = "<< /Type /Font /Subtype /Type0 /BaseFont /Any /Encoding /Identity-H /DescendantFonts [7 0 R] ";
    const std::string cid = "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /Any /DW 500 /W [1 [600] 16 18 500] >>";
    Expect(show(type0 + "/ToUnicode 6 0 R >>", "00010002001000110012002000210099", {StreamObject(cmap), cid}),
        "A\U0001F600abcXYZ\ufffd\n\n", "Type0 with ToUnicode");
    const auto partial = Decode(show(type0 + "/ToUnicode 6 0 R >>", "00010099", {StreamObject(cmap), cid}));
    Check(partial.statistics.unmappedGlyphs == 1 && partial.statistics.glyphs == 1, "unmapped glyph count");
    Fails(show(type0 + ">>", "00010002", {"null", cid}), pdf::Error::text_unmapped, "Identity without ToUnicode");
    auto japanese = type0;
    japanese.replace(japanese.find("Identity-H"), 10, "90ms-RKSJ-H");
    const auto mixed = Decode(Assemble(Page(StreamObject("BT /F1 12 Tf 72 720 Td <82A041> Tj /F2 12 Tf 0 -80 Td (ok) Tj ET"), japanese + ">>",
        {kHelvetica, cid, kHelvetica}, "/ExtGState << /G << /Font [6 0 R 9] >> >>")));
    Check(mixed.error == pdf::Error::text_unmapped && mixed.statistics.unmappedPredefinedCMap == 2, "predefined CJK CMap is reported, not guessed");
    Expect(Assemble(Page(StreamObject("BT /G gs 72 720 Td (gs) Tj ET"), kHelvetica, {kHelvetica}, "/ExtGState << /G << /Font [6 0 R 9] >> >>")), "gs\n\n", "font from gs");
    // Vertical writing runs down and its columns run from right to left.
    auto vertical = type0;
    vertical.replace(vertical.find("Identity-H"), 10, "Identity-V");
    ExpectWords(Assemble(Page(StreamObject("BT /F1 12 Tf 300 700 Td <001000110012> Tj -14 0 Td <00200001> Tj ET"), vertical + "/ToUnicode 6 0 R >>", {StreamObject(cmap), cid})),
        "abc XA\n\n", "vertical writing");
    // Built-in encoding of a Type 1 program.
    Expect(show("<< /Type /Font /Subtype /Type1 /BaseFont /ABCDEF+Odd /FontDescriptor 6 0 R >>", "0102",
        {"<< /Type /FontDescriptor /Flags 4 /FontFile 7 0 R >>", StreamObject("%!PS\n/Encoding 256 array\ndup 1 /Q put\ndup 2 /germandbls put\nreadonly def\ncurrentfile eexec")}),
        "Q\u00df\n\n", "Type 1 built-in encoding");
    // Bitmap-font glyph names carry the code; ".notdef" at 32 is blank; ZapfDingbats names stay out of other fonts.
    const auto type3 = Decode(show("<< /Type /Font /Subtype /Type3 /FontMatrix [0.01 0 0 0.01 0 0] /FontBBox [0 0 100 100] /CharProcs << >> /FirstChar 65 /Widths [50 50] /Encoding << /Differences [65 /a65 /g66 /a99] >> >>", "414243"));
    Check(Plain(type3.document) == "AB\ufffd\n\n" && type3.statistics.assumedEncodingGlyphs == 2 && type3.statistics.unmappedGlyphs == 1, "Type 3 glyph names");
    // Embedded TrueType character table: glyph 7 is U+0416 (one format 4 segment and the end marker).
    const std::string sfnt("\0\1\0\0\0\1\0\0\0\0\0\0cmap\0\0\0\0\0\0\0\x1c\0\0\0\x2c"
        "\0\0\0\1\0\3\0\1\0\0\0\x0c\0\4\0\x20\0\0\0\4\0\4\0\1\0\0\4\x16\xff\xff\0\0\4\x16\xff\xff\xfb\xf1\0\1\0\0\0\0", 28 + 44);
    const auto table = Decode(show("<< /Type /Font /Subtype /Type0 /BaseFont /T /Encoding /Identity-H /DescendantFonts [6 0 R] >>", "00070008",
        {"<< /Type /Font /Subtype /CIDFontType2 /BaseFont /T /CIDToGIDMap /Identity /FontDescriptor 7 0 R >>", "<< /Type /FontDescriptor /Flags 4 /FontFile2 8 0 R >>", StreamObject(sfnt)}));
    Check(Plain(table.document) == "\u0416\ufffd\n\n" && table.statistics.fontTableGlyphs == 1, "embedded character table: " + Plain(table.document));
    // Hebrew drawn left to right in visual order becomes logical order.
    Expect(show(simple + "<< /Differences [1 /uni05D0 /uni05D1 /uni05D2] >> >>", "030201"), "\u05d0\u05d1\u05d2\n\n", "right-to-left text");
}
void Filters() {
    const auto page = [](const std::string& data, const std::string& dictionary) { return Assemble(Page(StreamObject(data, dictionary))); };
    Expect(page(Stored(kHello), "/Filter /FlateDecode"), "Hello\n\n", "Flate");
    std::string hex;
    for (const char c : kHello) hex += Hex(static_cast<unsigned char>(c), 2);
    Expect(page(hex + ">", "/Filter /ASCIIHexDecode"), "Hello\n\n", "ASCIIHex");
    std::string a85;
    for (std::size_t i = 0; i < kHello.size(); i += 4) {
        std::uint32_t v = 0;
        const std::size_t n = std::min<std::size_t>(4, kHello.size() - i);
        for (std::size_t k = 0; k < 4; ++k) v = v << 8 | (k < n ? static_cast<unsigned char>(kHello[i + k]) : 0u);
        std::string group(5, ' ');
        for (int k = 4; k >= 0; --k) { group[static_cast<std::size_t>(k)] = static_cast<char>('!' + v % 85); v /= 85; }
        a85 += group.substr(0, n + 1);
    }
    Expect(page(a85 + "~>", "/Filter [/ASCII85Decode]"), "Hello\n\n", "ASCII85");
    Expect(page(std::string(1, static_cast<char>(kHello.size() - 1)) + kHello + "\x80", "/Filter /RunLengthDecode"), "Hello\n\n", "RunLength");
    // LZW: nine-bit codes only (short data), clear and end markers.
    std::string lzw;
    unsigned bits = 0, have = 0;
    const auto put = [&](unsigned code) {
        bits = bits << 9 | code;
        for (have += 9; have >= 8; have -= 8) lzw.push_back(static_cast<char>((bits >> (have - 8)) & 255));
    };
    put(256);
    for (const char c : kHello) put(static_cast<unsigned char>(c));
    put(257);
    if (have) lzw.push_back(static_cast<char>((bits << (8 - have)) & 255));
    Expect(page(lzw, "/Filter /LZWDecode"), "Hello\n\n", "LZW");
    std::string flateHex;
    for (const char c : Stored(kHello)) flateHex += Hex(static_cast<unsigned char>(c), 2);
    Expect(page(flateHex + ">", "/Filter [/ASCIIHexDecode /FlateDecode] /DecodeParms [null null]"), "Hello\n\n", "filter chain");
    // PNG predictors, one row of eight bytes each, cycling through every filter type.
    std::string padded = kHello, png, tiff;
    while (padded.size() % 8) padded += ' ';
    for (std::size_t row = 0; row * 8 < padded.size(); ++row) {
        const int type = static_cast<int>(row % 5);
        png.push_back(static_cast<char>(type));
        for (std::size_t i = 0; i < 8; ++i) {
            const auto at = [&](std::size_t r, std::size_t k) { return static_cast<int>(static_cast<unsigned char>(padded[r * 8 + k])); };
            const int a = i ? at(row, i - 1) : 0, b = row ? at(row - 1, i) : 0, c = i && row ? at(row - 1, i - 1) : 0;
            const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
            const int guess[5] = {0, a, b, (a + b) / 2, pa <= pb && pa <= pc ? a : pb <= pc ? b : c};
            png.push_back(static_cast<char>((at(row, i) - guess[type]) & 255));
            tiff.push_back(static_cast<char>((at(row, i) - a) & 255));
        }
    }
    Expect(page(Stored(png), "/Filter /FlateDecode /DecodeParms << /Predictor 15 /Columns 8 >>"), "Hello\n\n", "PNG predictors");
    Expect(page(Stored(tiff), "/Filter /FlateDecode /DecodeParms << /Predictor 2 /Columns 8 >>"), "Hello\n\n", "TIFF predictor");
    Fails(page("x", "/Filter /DCTDecode"), pdf::Error::unsupported_filter, "image filter on content");
    Fails(page("x", "/Filter /Unknown"), pdf::Error::unsupported_filter, "unknown filter");
    // Deflate data that stops after its last block without an end: kept and counted.
    auto open = Stored(kHello);
    open[2] = 0;
    open.resize(open.size() - 4);
    const auto unfinished = Decode(page(open, "/Filter /FlateDecode"));
    Check(bool(unfinished) && Plain(unfinished.document) == "Hello\n\n" && unfinished.statistics.unfinishedStreams == 1, "unfinished deflate data");
    auto broken = Stored(kHello);
    broken.resize(broken.size() / 2);
    Fails(page(broken, "/Filter /FlateDecode"), pdf::Error::corrupt_stream, "truncated Flate");
    pdf::Limits limits;
    limits.maximumStreamBytes = kHello.size();
    Check(bool(Decode(page(Stored(kHello), "/Filter /FlateDecode"), {}, limits)), "stream limit at its boundary");
    limits.maximumStreamBytes = kHello.size() - 1;
    Fails(page(Stored(kHello), "/Filter /FlateDecode"), pdf::Error::expansion_limit, "stream limit", limits);
}
// Cross-reference stream with objects 1-3 and 5 in an object stream (6), contents 4 and xref 7.
std::string Compressed() {
    const auto bodies = Page("", kHelvetica);
    std::string head, body;
    for (const std::size_t n : {1u, 2u, 3u, 5u}) {
        head += std::to_string(n) + " " + std::to_string(body.size()) + " ";
        body += bodies[n - 1] + " ";
    }
    std::string out = "%PDF-1.5\n";
    const auto content = out.size();
    out += "4 0 obj\n" + StreamObject(kHello) + "\nendobj\n";
    const auto container = out.size();
    out += "6 0 obj\n" + StreamObject(Stored(head + body), "/Type /ObjStm /N 4 /First " + std::to_string(head.size()) + " /Filter /FlateDecode") + "\nendobj\n";
    const auto start = out.size();
    std::string table;
    const auto entry = [&](int type, std::size_t a, int b) {
        table.push_back(static_cast<char>(type));
        table.push_back(static_cast<char>(a >> 8));
        table.push_back(static_cast<char>(a & 255));
        table.push_back(static_cast<char>(b));
    };
    entry(0, 0, 0); entry(2, 6, 0); entry(2, 6, 1); entry(2, 6, 2); entry(1, content, 0); entry(2, 6, 3); entry(1, container, 0); entry(1, start, 0);
    out += "7 0 obj\n" + StreamObject(Stored(table), "/Type /XRef /Size 8 /W [1 2 1] /Root 1 0 R /Filter /FlateDecode") + "\nendobj\nstartxref\n" + std::to_string(start) + "\n%%EOF\n";
    return out;
}
void Structure() {
    const auto compressed = Compressed();
    auto result = Decode(compressed);
    Check(bool(result) && Plain(result.document) == "Hello\n\n" && !result.statistics.repaired && result.statistics.version == "1.5", "cross-reference and object streams");
    auto broken = compressed;
    broken.replace(broken.find("startxref"), 9, "startxxxx");
    result = Decode(broken);
    Check(bool(result) && Plain(result.document) == "Hello\n\n" && result.statistics.repaired, "object streams found by repair");

    const auto plain = Assemble(Page(StreamObject(kHello)));
    broken = plain;
    broken.replace(broken.find("startxref\n") + 10, 3, "999");
    result = Decode(broken);
    Check(bool(result) && result.statistics.repaired && Plain(result.document) == "Hello\n\n", "bad startxref is repaired");
    broken = plain;
    broken.insert(broken.find("4 0 obj"), "   % shifted\n");
    result = Decode(broken);
    Check(bool(result) && result.statistics.repaired && Plain(result.document) == "Hello\n\n", "shifted offsets are repaired");
    // A rebuild keeps the document information of the trailer: the page operations capsule copies it.
    const std::string informed = "%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n2 0 obj\n<< /Type /Pages /Kids [] /Count 0 >>\nendobj\n"
                                 "3 0 obj\n<< /Title (Kept) >>\nendobj\ntrailer\n<< /Root 1 0 R /Info 3 0 R >>\nstartxref";
    for (const char* end : {"", "\n999\n%%EOF\n"}) {
        const std::string file = informed + end;
        const arken::fmt::pdf::Limits limits;
        arken::fmt::pdf::Statistics statistics;
        arken::fmt::pdf::detail::Document document(file, limits, statistics);
        document.open();
        Check(statistics.repaired && document.get(document.get(document.trailer(), "Info"), "Title").text() == "Kept", "a rebuild keeps Info");
    }
    Check(bool(Decode("junk before\n" + plain)), "leading bytes before the header");
    // A wrong stream length falls back to the endstream keyword.
    auto length = Page(StreamObject(kHello));
    length[3].replace(length[3].find("/Length "), 10, "/Length 9");
    Expect(Assemble(length), "Hello\n\n", "wrong stream length");
    length[3] = "<< /Length 6 0 R >>\nstream\n" + kHello + "\nendstream";
    length.push_back(std::to_string(kHello.size()));
    Expect(Assemble(length), "Hello\n\n", "indirect stream length");

    // Incremental update: the newest section wins, the old one supplies the rest.
    const auto previous = plain.substr(plain.find("startxref\n") + 10, plain.find("\n%%EOF") - plain.find("startxref\n") - 10);
    auto updated = plain;
    const auto offset = updated.size();
    updated += "4 0 obj\n" + StreamObject("BT /F1 12 Tf 72 720 Td (Updated) Tj ET") + "\nendobj\n";
    const auto start = updated.size();
    updated += "xref\n4 1\n" + Pad(offset, 10) + " 00000 n \ntrailer\n<< /Size 6 /Root 1 0 R /Prev " + previous + " >>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n";
    result = Decode(updated);
    Check(bool(result) && Plain(result.document) == "Updated\n\n" && !result.statistics.repaired, "incremental update");
    auto cycle = updated;
    cycle.replace(cycle.rfind("/Prev " + previous), 6 + previous.size(), "/Prev " + std::to_string(start));
    Check(bool(Decode(cycle)), "a Prev cycle ends"); // object 1 is then missing, so the file is repaired

    // Hybrid file: the page is free in the table and defined in the XRefStm.
    auto hybrid = plain.substr(0, plain.find("xref\n"));
    const auto page = hybrid.find("3 0 obj");
    const auto streamAt = hybrid.size();
    hybrid += "6 0 obj\n" + StreamObject(std::string{'\1', static_cast<char>(page >> 8), static_cast<char>(page & 255), '\0'}, "/Type /XRef /Size 7 /Index [3 1] /W [1 2 1]") + "\nendobj\n";
    const auto tableAt = hybrid.size();
    auto table = plain.substr(plain.find("xref\n"), plain.find("trailer") - plain.find("xref\n"));
    table.replace(table.find(Pad(page, 10)), 18, "0000000000 65535 f");
    hybrid += table + "trailer\n<< /Size 7 /Root 1 0 R /XRefStm " + std::to_string(streamAt) + " >>\nstartxref\n" + std::to_string(tableAt) + "\n%%EOF\n";
    result = Decode(hybrid);
    Check(bool(result) && Plain(result.document) == "Hello\n\n" && !result.statistics.repaired, "hybrid file");

    auto loop = Page(StreamObject(kHello));
    loop[1] = "<< /Type /Pages /Kids [2 0 R 3 0 R] /Count 2 >>";
    result = Decode(Assemble(loop));
    Check(bool(result) && Plain(result.document) == "Hello\n\n" && result.statistics.contentIssues == 1, "page tree cycle is cut");
    std::vector<std::string> deep = {"<< /Type /Catalog /Pages 2 0 R >>"};
    for (int i = 0; i < 200; ++i) deep.push_back("<< /Type /Pages /Kids [" + std::to_string(i + 3) + " 0 R] >>");
    deep.push_back("<< /Type /Page >>");
    Fails(Assemble(deep), pdf::Error::nesting_limit, "deep page tree");
    const auto nested = Assemble(Page(StreamObject(std::string(100'000, '[') + kHello)));
    (void)Decode(nested); // bounded recursion: must not overflow the stack
    Fails(Assemble(Page(StreamObject("0 0 m 10 10 l S"))), pdf::Error::no_text, "no text");
    Fails("%PDF-1.4\n%%EOF", pdf::Error::damaged_structure, "no objects");
    Fails("hello", pdf::Error::wrong_magic, "wrong magic");
}
std::string FromBase64(const std::string& text) {
    std::string out;
    std::uint32_t v = 0;
    int have = 0;
    for (const char c : text) {
        const auto at = std::string_view("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/").find(c);
        if (at == std::string_view::npos) continue;
        v = v << 6 | static_cast<std::uint32_t>(at);
        if ((have += 6) >= 8) { have -= 8; out.push_back(static_cast<char>((v >> have) & 255)); }
    }
    return out;
}
void Encryption() {
    for (const auto& sealed : kSealed) {
        const auto data = FromBase64(sealed.base64);
        const auto result = Decode(data);
        if (std::string_view(sealed.name).ends_with("-user")) Check(result.error == pdf::Error::encrypted, std::string(sealed.name) + " must need its password");
        else Check(bool(result) && Plain(result.document) == "Sealed words\n\n" && result.statistics.encrypted, std::string(sealed.name) + " opens with the empty password: " + std::string(pdf::ErrorCode(result.error)));
    }
    auto other = FromBase64(kSealed[0].base64);
    other.replace(other.find("/Standard"), 9, "/Vendored");
    Fails(other, pdf::Error::unsupported_encryption, "unknown security handler");
}
void LayoutAndOptions() {
    const std::string body = "BT /F1 10 Tf 72 700 Td 12 TL ";
    // Wrapped lines join, a line-end hyphen joins, an extra gap separates paragraphs.
    Expect(Assemble(Page(StreamObject(body + "(The quick brown fox jumps over the lazy dog and contin-) Tj T* (ues running through the forest until the evening falls) Tj T* (over it.) Tj 0 -30 Td (Next.) Tj ET"))),
        "The quick brown fox jumps over the lazy dog and continues running through the forest until the evening falls over it.\n\nNext.\n\n", "paragraph assembly");
    // Two prose columns are read one after the other although their baselines coincide.
    std::string columns = "BT /F1 10 Tf ";
    for (int i = 0; i < 4; ++i)
        columns += "1 0 0 1 72 " + std::to_string(700 - 12 * i) + " Tm (left column text " + std::to_string(i) + ") Tj 1 0 0 1 320 " + std::to_string(700 - 12 * i) + " Tm (right column text " + std::to_string(i) + ") Tj ";
    const auto split = Decode(Assemble(Page(StreamObject(columns + "ET"))));
    const auto text = Plain(split.document);
    Check(text.find("left column text 3") < text.find("right column text 0"), "columns: " + text);
    // Short cells stay on their row.
    std::string table = "BT /F1 10 Tf ";
    for (int i = 0; i < 4; ++i)
        table += "1 0 0 1 72 " + std::to_string(700 - 12 * i) + " Tm (r" + std::to_string(i) + ") Tj 1 0 0 1 200 " + std::to_string(700 - 12 * i) + " Tm (" + std::to_string(i * 7) + ") Tj ";
    Expect(Assemble(Page(StreamObject(table + "ET"))), "r0\t0\nr1\t7\nr2\t14\nr3\t21\n\n", "table rows");
    const std::string titled = "BT /F1 24 Tf 72 720 Td (Title) Tj /F1 10 Tf 0 -40 Td (Body text that sets the size.) Tj ET";
    Expect(Assemble(Page(StreamObject(titled))), "# Title\n\nBody text that sets the size.\n\n", "heading");
    pdf::DecodeOptions options;
    options.detectHeadings = false;
    Expect(Assemble(Page(StreamObject(titled))), "Title\n\nBody text that sets the size.\n\n", "headings off", options);

    // Three pages in a nested tree; the font resources are inherited from the root.
    std::vector<std::string> bodies = {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 3 /Resources << /Font << /F1 5 0 R >> >> /MediaBox [0 0 612 792] >>",
        "<< /Type /Pages /Kids [6 0 R 7 0 R] /Count 2 >>", "<< /Type /Page /Contents 10 0 R >>", kHelvetica, "<< /Type /Page /Contents 8 0 R >>", "<< /Type /Page /Contents 9 0 R >>"};
    for (const char* word : {"one", "two", "three"}) bodies.push_back(StreamObject("BT /F1 12 Tf 72 720 Td (" + std::string(word) + ") Tj ET"));
    const auto three = Assemble(bodies);
    options = {};
    options.pageBreaks = true;
    Expect(three, "one\n\n---\n\ntwo\n\n---\n\nthree\n\n", "page breaks", options);
    options = {};
    Check(pdf::ParsePageRange("2-", options) && options.firstPage == 2 && options.lastPage == 0, "open range");
    Expect(three, "two\n\nthree\n\n", "pages 2-", options);
    Check(pdf::ParsePageRange("2", options), "single page");
    Expect(three, "two\n\n", "page 2", options);
    Check(pdf::ParsePageRange("4-9", options), "range beyond the end");
    Fails(three, pdf::Error::page_range, "no such page", {}, options);
    for (const char* bad : {"", "0", "-3", "5-2", "1-2-3", "a", "1,2", "9999999999"}) {
        pdf::DecodeOptions untouched;
        Check(!pdf::ParsePageRange(bad, untouched) && untouched.firstPage == 1, std::string("bad range ") + bad);
    }
    pdf::Limits limits;
    limits.maximumPages = 2;
    Fails(three, pdf::Error::page_limit, "page limit", limits);
    limits.maximumPages = 3;
    Check(bool(Decode(three, {}, limits)), "page limit boundary");
    limits = {};
    limits.maximumBlocks = 2;
    Fails(three, pdf::Error::text_limit, "block limit", limits);
    limits.maximumBlocks = 3;
    Check(bool(Decode(three, {}, limits)), "block limit boundary");
    limits = {};
    limits.maximumPageGlyphs = 4;
    Fails(three, pdf::Error::text_limit, "glyph limit", limits);
    limits = {};
    limits.maximumTextBytes = 4;
    Fails(three, pdf::Error::text_limit, "text limit", limits);
    limits = {};
    limits.maximumSourceBytes = three.size() - 1;
    Fails(three, pdf::Error::source_limit, "source limit", limits);
    limits = {};
    limits.maximumParsedBytes = 100;
    Fails(three, pdf::Error::work_limit, "parse budget", limits);
    limits = {};
    limits.maximumObjects = 5;
    Fails(three, pdf::Error::object_limit, "object limit", limits);
}
std::string Repeat(const std::string& part, std::size_t times) {
    std::string out;
    out.reserve(part.size() * times);
    for (std::size_t i = 0; i < times; ++i) out += part;
    return out;
}
// Small inputs that once cost unbounded time or memory, and content that was lost without a report.
void Hostile() {
    const std::string text = "BT /F1 12 Tf 72 700 Td (Hello) Tj ET\n";
    const auto broken = [](std::string file, const std::string& tail) { return file.substr(0, file.find("xref")) + tail; };
    const auto plain = Assemble(Page(StreamObject(text)));
    pdf::Limits limits;
    limits.maximumParsedBytes = 20'000'000;
    // White space costs time although it holds no operator.
    Fails(Assemble(Page(StreamObject(text + Repeat("/X Do ", 1000)), kHelvetica,
        {StreamObject(std::string(100'000, ' '), "/Type /XObject /Subtype /Form /BBox [0 0 9 9]")}, "/XObject << /X 6 0 R >>")),
        pdf::Error::work_limit, "blank form repeated", limits);
    auto shared = Page(StreamObject(text + std::string(100'000, ' ')));
    shared[1] = "<< /Type /Pages /MediaBox [0 0 612 792] /Kids [" + Repeat("3 0 R ", 1000) + "] >>";
    Fails(Assemble(shared), pdf::Error::work_limit, "one page repeated", limits);
    // Rebuilding stays linear: all of these ran for minutes.
    std::string trailers;
    for (int i = 0; i < 40000; ++i) trailers += "trailer<</Root 1 0 R/K" + std::to_string(i) + " 1>>\n";
    Expect(broken(plain, trailers), "Hello\n\n", "many trailers", {});
    Expect(broken(plain, Repeat("9 0 obj[ ", 100'000)), "Hello\n\n", "unclosed arrays", {});
    const auto open = Decode(broken(plain, Repeat("9 0 obj<<>>stream\nendobj eeeeeeeeeeeeeeeeeeee\n", 60'000)));
    Check(bool(open) && Plain(open.document) == "Hello\n\n", "streams without endstream");
    // The declared row is 8 GiB; the data is one short row.
    Expect(Assemble(Page(StreamObject(Stored('\0' + text), "/Filter /FlateDecode /DecodeParms << /Predictor 12 /Colors 64 /BitsPerComponent 16 /Columns 67108864 >>"))),
        "Hello\n\n", "row longer than the data", {});
    // Failed decoding is charged too: each font asks for the same damaged stream.
    limits.maximumParsedBytes = 20'000'000;
    auto damaged = Stored(std::string(400'000, ' '));
    damaged[damaged.size() - 4 - (400'000 % 65535) - 5] = '\7';
    std::string fonts;
    for (int i = 0; i < 200; ++i) fonts += "/G" + std::to_string(i) + " 1 Tf ";
    std::string resources;
    for (int i = 0; i < 200; ++i) resources += "/G" + std::to_string(i) + " << /Type /Font /Subtype /Type1 /BaseFont /Helvetica /ToUnicode 6 0 R >> ";
    auto many = Page(StreamObject(text + fonts), kHelvetica, {StreamObject(damaged, "/Filter /FlateDecode")});
    many[2].insert(many[2].find("/F1"), resources);
    Fails(Assemble(many), pdf::Error::work_limit, "damaged stream repeated", limits);
    // Work per glyph, per font and per optional-content test follows the size of its data.
    limits = {};
    limits.maximumOperators = 1'000'000;
    Fails(Assemble(Page(StreamObject("BT /F1 12 Tf 72 700 Td (" + std::string(1000, 'A') + ") Tj ET"),
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /ToUnicode 6 0 R >>",
        {StreamObject("1 beginbfchar <41> <" + Repeat("0020", 50'000) + "> endbfchar")})), pdf::Error::work_limit, "long blank mapping", limits);
    Fails(Assemble(Page(StreamObject(Repeat("/S /M BDC EMC ", 1000) + text), kHelvetica, {}, "/Properties << /M << /ActualText (" + std::string(60'000, 'x') + ") >> >>")),
        pdf::Error::work_limit, "long replacement text repeated", limits);
    auto layers = Page(StreamObject(Repeat("/OC /M BDC EMC ", 1000) + text), kHelvetica, {"[ " + Repeat("7 0 R ", 20'000) + "]", "<< /Type /OCG >>"},
        "/Properties << /M << /Type /OCMD /OCGs 6 0 R >> >>");
    layers[0] = "<< /Type /Catalog /Pages 2 0 R /OCProperties << /D << /OFF [7 0 R] >> >> >>";
    Fails(Assemble(layers), pdf::Error::work_limit, "long layer list repeated", limits);
    limits = {};
    limits.maximumParsedBytes = 20'000'000;
    auto wide = Page(StreamObject(text + Repeat("/G 1 Tf ", 1000)), kHelvetica, {"[" + Repeat("1 2 3 ", 20'000) + "]"});
    wide[2].insert(wide[2].find("/F1"), "/G << /Type /Font /Subtype /Type0 /Encoding /Identity-H /DescendantFonts [<< /Subtype /CIDFontType2 /W 6 0 R >>] >> ");
    Fails(Assemble(wide), pdf::Error::work_limit, "width array reloaded", limits);
    limits = {};
    limits.maximumTextBytes = 100'000;
    std::string scattered;
    for (int i = 0; i < 60; ++i) scattered += "BT /F1 4 Tf 72 " + std::to_string(20 + i * 12) + " Td (x) Tj ET\n";
    Fails(Assemble(Page(StreamObject(scattered), kHelvetica, {}, "", "/Annots [<< /Type /Annot /Subtype /Link /Rect [0 0 612 792] /A << /S /URI /URI (" + std::string(4000, 'u') + ") >> >>]")),
        pdf::Error::text_limit, "link copies", limits);
    // Breaks between pages are blocks too.
    auto pages = Page(StreamObject(text));
    pages[1] = "<< /Type /Pages /MediaBox [0 0 612 792] /Kids [3 0 R 3 0 R 3 0 R] /Count 3 >>";
    limits = {};
    limits.maximumBlocks = 4;
    pdf::DecodeOptions breaks;
    breaks.pageBreaks = true;
    Fails(Assemble(pages), pdf::Error::text_limit, "breaks count as blocks", limits, breaks);
    limits.maximumBlocks = 5;
    Check(bool(Decode(Assemble(pages), breaks, limits)), "breaks at the boundary");

    // A file cut before a form or font that its page uses is damaged, not a shorter document.
    const auto form = Assemble(Page(StreamObject(text + "/X Do"), kHelvetica,
        {StreamObject("BT /F1 12 Tf 72 500 Td (Form) Tj ET", "/Type /XObject /Subtype /Form /BBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >>")}, "/XObject << /X 6 0 R >>"));
    Fails(form.substr(0, form.find("6 0 obj")), pdf::Error::damaged_structure, "cut before a form");
    auto second = Page(StreamObject(text + "BT /F2 12 Tf 72 500 Td (Second) Tj ET"), kHelvetica, {kHelvetica});
    second[2].insert(second[2].find("/F1"), "/F2 6 0 R ");
    const auto font = Assemble(second);
    Fails(font.substr(0, font.find("6 0 obj")), pdf::Error::damaged_structure, "cut before a font");

    // A range that covers many shorter ones still maps the codes after them.
    std::string map = "1 begincodespacerange <00> <FF> endcodespacerange 1 beginbfrange <00> <FF> <0000> endbfrange 26 beginbfchar ";
    for (unsigned i = 65; i < 91; ++i) map += "<" + Hex(i, 2) + "> <" + Hex(i + 32, 4) + "> ";
    Expect(Assemble(Page(StreamObject("BT /F1 12 Tf 72 700 Td (ABC xyz) Tj ET"),
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding << /Differences [97 " + Repeat("/q ", 26) + "] >> /ToUnicode 6 0 R >>",
        {StreamObject(map + "endbfchar")})), "abc xyz\n\n", "covering range", {});
    // An explicit empty mapping (WeasyPrint clusters) is not an unmapped glyph.
    const auto cluster = Decode(Assemble(Page(StreamObject("BT /F1 12 Tf 72 700 Td <000100020003> Tj ET"),
        "<< /Type /Font /Subtype /Type0 /BaseFont /X /Encoding /Identity-H /DescendantFonts [<< /Type /Font /Subtype /CIDFontType2 /DW 600 >>] /ToUnicode 6 0 R >>",
        {StreamObject("1 begincodespacerange <0000> <FFFF> endcodespacerange 3 beginbfchar <0001> <00660066> <0002> <> <0003> <0078> endbfchar")})));
    Check(bool(cluster) && Plain(cluster.document) == "ffx\n\n" && cluster.statistics.unmappedGlyphs == 0, "empty mapping");
    // The visibility policy also applies to a group list given by reference.
    auto policy = Page(StreamObject("/OC /M BDC " + text + "EMC"), kHelvetica, {"[7 0 R]", "<< /Type /OCG >>"}, "/Properties << /M << /Type /OCMD /P /AllOff /OCGs 6 0 R >> >>");
    policy[0] = layers[0];
    Expect(Assemble(policy), "Hello\n\n", "policy with a referenced list", {});
    // Values and comments that are not read are counted.
    const auto notes = Decode(Assemble(Page(StreamObject(text), kHelvetica, {"<< /FT /Tx /T (a) /V (value) >>"}, "",
        "/Annots [<< /Type /Annot /Subtype /Widget /Parent 6 0 R /Rect [9 9 99 99] >> << /Type /Annot /Subtype /Text /Contents (note) /Rect [9 9 99 99] >>]")));
    Check(bool(notes) && notes.statistics.fieldsWithoutAppearance == 1 && notes.statistics.commentsDropped == 1, "dropped values and comments are counted");
}
void Sweeps() {
    std::vector<std::string> seeds = {Assemble(Page(StreamObject(kHello))), Compressed(), FromBase64(kSealed[3].base64), FromBase64(kSealed[5].base64)};
    unsigned accepted = 0;
    std::size_t seedNumber = 0;
    for (const auto& seed : seeds) {
        ++seedNumber;
        const auto full = Plain(Decode(seed).document);
        Check(!full.empty() && Plain(Decode(seed).document) == full, "determinism");
        for (std::size_t cut = 0; cut < seed.size(); cut += seedNumber > 3 ? 7 : 1) {
            const auto partial = Decode(seed.substr(0, cut));
            // A cut that leaves every object in place is repaired; nothing else may succeed.
            Check(partial ? Plain(partial.document) == full : partial.document.blocks.empty(), "truncation at " + std::to_string(cut));
        }
        std::uint32_t state = 12345;
        const auto random = [&] { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; };
        for (int round = 0; round < 1500; ++round) {
            auto mutated = seed;
            if (seedNumber > 2 && round >= 300) break; // the AES-256 key derivation is slow by design
            for (unsigned n = 1 + random() % 6; n > 0; --n) {
                const std::size_t at = random() % mutated.size();
                switch (random() % 4) {
                    case 0: mutated[at] = static_cast<char>(random() & 255); break;
                    case 1: mutated[at] = static_cast<char>('0' + random() % 10); break;
                    case 2: mutated.erase(at, 1 + random() % 8); break;
                    default: mutated.insert(at, mutated.substr(random() % mutated.size(), random() % 32)); break;
                }
                if (mutated.empty()) mutated = "%";
            }
            const auto result = Decode(mutated);
            Check(bool(result) != result.document.blocks.empty(), "mutation: failure and output must exclude each other");
            accepted += bool(result);
        }
    }
    Check(accepted > 0, "some mutations remain readable");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_pdf_register(formats);
    registry::FormatInfo info;
    info.id = "plain";
    formats.addFormat(info);
    registry::Encoder encoder;
    encoder.format = "plain";
    encoder.model = "document";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        const auto text = Plain(registry::ModelAs<arken::document::v1::Document>(model));
        const auto bytes = std::as_bytes(std::span(text));
        out.bytes.assign(bytes.begin(), bytes.end());
        return out;
    };
    formats.addEncoder(encoder);
    Check(formats.formatForFileName("A.PDF") == formats.format("pdf") && !formats.samples().empty(), "lookup");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "plain", sample.bytes);
        Check(bool(converted) && std::string(reinterpret_cast<const char*>(converted.bytes.data()), converted.bytes.size()) == "Hello, PDF\n\n", "sample route");
        Check(formats.format("pdf")->sniff(sample.bytes), "sniff");
        registry::Options options;
        options.set("pages", "1-5");
        options.set("page_breaks", "true");
        options.set("detect_headings", "false");
        Check(bool(formats.convert("pdf", "plain", sample.bytes, options)), "options route");
        for (const auto& [name, value] : {std::pair<const char*, const char*>{"pages", "x"}, {"page_breaks", "yes"}, {"dpi", "72"}}) {
            registry::Options bad;
            bad.set(name, value);
            const auto rejected = formats.convert("pdf", "plain", sample.bytes, bad);
            Check(rejected.failure && rejected.failure->code == "invalid_options", std::string("bad option ") + name);
        }
        registry::Limits limits;
        limits.maximumSourceBytes = 16;
        Check(formats.convert("pdf", "plain", sample.bytes, {}, limits).failure->code == "source_limit", "source limit");
    }
}
}
int main(int argc, char** argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--extract")) return Extract(argv[2]);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(pdf::revision).c_str()); return 0; }
    try {
        Operators(); Marked(); Forms(); Fonts(); Filters(); Structure(); Encryption(); LayoutAndOptions(); Hostile(); Registry(); Sweeps();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("PDF format checks passed: %u\n", checks);
    return 0;
}
