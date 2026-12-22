#include "fixtures.hpp"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include <stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace {
using namespace fixtures;
namespace registry = arken::file_conversion::v1::registry;

// A strict reader for exactly the structure this writer produces: every object must sit
// where the cross-reference table says, and every stream must inflate.
struct Pdf {
    struct Object { std::string dictionary, stream; };
    std::map<int, Object> objects;
    std::string trailer;
    explicit Pdf(const std::vector<std::byte>& bytes) {
        const auto file = String(bytes);
        Check(file.starts_with("%PDF-1.7\n") && file.ends_with("%%EOF\n"), "PDF framing is wrong");
        const auto start = file.rfind("startxref\n");
        const auto table = static_cast<std::size_t>(std::stoull(file.substr(start + 10)));
        Check(file.compare(table, 7, "xref\n0 ") == 0, "startxref does not point at the table");
        const auto count = static_cast<std::size_t>(std::stoull(file.substr(table + 7)));
        const auto first = file.find('\n', table + 5) + 1;
        trailer = file.substr(first + count * 20, start - first - count * 20);
        Check(trailer.starts_with("trailer\n<< /Size " + std::to_string(count) + " "), "trailer is misplaced");
        for (std::size_t i = 1; i < count; ++i) {
            const auto entry = file.substr(first + i * 20, 20);
            Check(entry.ends_with(" 00000 n \n"), "object " + std::to_string(i) + " was reserved but never written");
            const auto at = static_cast<std::size_t>(std::stoull(entry));
            const auto header = std::to_string(i) + " 0 obj\n";
            Check(file.compare(at, header.size(), header) == 0, "cross-reference entry is wrong");
            Object object;
            const auto body = at + header.size();
            const auto length = file.find(" /Length ", body), streamAt = file.find("\nstream\n", body), end = file.find("\nendobj\n", body);
            if (streamAt < end) {
                object.dictionary = file.substr(body, streamAt - body);
                const auto size = static_cast<std::size_t>(std::stoull(file.substr(length + 9)));
                Check(file.compare(streamAt + 8 + size, 18, "\nendstream\nendobj\n") == 0, "stream length is wrong");
                int inflated = 0;
                char* data = stbi_zlib_decode_malloc(file.data() + streamAt + 8, static_cast<int>(size), &inflated);
                Check(data != nullptr, "stream does not inflate: object " + std::to_string(i) + " size " + std::to_string(size) + " " + object.dictionary);
                object.stream.assign(data, static_cast<std::size_t>(inflated));
                std::free(data);
            } else object.dictionary = file.substr(body, end - body);
            objects[static_cast<int>(i)] = object;
        }
    }
    [[nodiscard]] std::size_t count(std::string_view text) const {
        std::size_t n = 0;
        for (const auto& entry : objects) n += entry.second.dictionary.find(text) != std::string::npos;
        return n;
    }
    [[nodiscard]] const Object& first(std::string_view text) const {
        for (const auto& entry : objects)
            if (entry.second.dictionary.find(text) != std::string::npos) return entry.second;
        throw std::runtime_error("no object holds " + std::string(text));
    }
    [[nodiscard]] static int reference(const std::string& dictionary, const std::string& key) {
        const auto at = dictionary.find(key + " ");
        return at == std::string::npos ? 0 : std::stoi(dictionary.substr(at + key.size() + 1));
    }
    [[nodiscard]] std::string pages() const { // all page contents in page order (object order equals page order)
        std::string out;
        for (const auto& entry : objects)
            if (entry.second.dictionary.starts_with("<< /Type /Page ")) out += objects.at(reference(entry.second.dictionary, "/Contents")).stream;
        return out;
    }
};
std::string Number(const std::string& dictionary, const std::string& key) {
    const auto at = dictionary.find(key + " ") + key.size() + 1;
    return dictionary.substr(at, dictionary.find_first_of(" /]", at) - at);
}
// Undoes PNG prediction.
std::string Samples(const Pdf::Object& image) {
    const auto width = std::stoul(Number(image.dictionary, "/Width")), height = std::stoul(Number(image.dictionary, "/Height"));
    const std::size_t channels = image.dictionary.find("/DeviceRGB") != std::string::npos ? 3 : 1, row = width * channels;
    Check(image.stream.size() == (row + 1) * height, "image stream has the wrong size");
    std::string out(row * height, '\0');
    const auto at = [&](std::size_t y, std::size_t x) { return static_cast<int>(static_cast<unsigned char>(out[y * row + x])); };
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < row; ++x) {
            const int a = x >= channels ? at(y, x - channels) : 0, b = y ? at(y - 1, x) : 0, c = x >= channels && y ? at(y - 1, x - channels) : 0;
            const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
            const int paeth = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            const int predictions[] = {0, a, b, (a + b) / 2, paeth};
            const int filter = image.stream[y * (row + 1)];
            Check(filter >= 0 && filter < 5, "unknown PNG filter");
            out[y * row + x] = static_cast<char>(static_cast<unsigned char>(image.stream[y * (row + 1) + 1 + x]) + predictions[filter]);
        }
    return out;
}

void Images() {
    for (int kind = 0; kind < 4; ++kind)
        for (const auto& [width, height] : {std::pair{1u, 1u}, {7u, 5u}, {64u, 48u}, {1u, 300u}, {301u, 2u}}) {
            auto image = Picture(width, height, kind);
            if (kind == 1 || kind == 2) { image.rgba8[0] = 1; image.rgba8[1] = 2; }
            if (kind >= 2) image.rgba8[3] = 9;
            const auto written = WriteImage(image);
            Check(bool(written) && written.statistics.pages == 1, "image failed");
            Check(WriteImage(image).bytes == written.bytes, "image output is not deterministic");
            const Pdf pdf(written.bytes);
            const bool gray = kind == 0 || kind == 3, alpha = kind >= 2;
            Check(written.statistics.grayscale == gray && written.statistics.softMask == alpha, "image classification is wrong");
            const auto& page = pdf.first("/Type /Page ");
            const auto& picture = pdf.objects.at(Pdf::reference(page.dictionary, "/Im0"));
            Check((picture.dictionary.find("/DeviceGray") != std::string::npos) == gray, "colour space is wrong");
            const auto samples = Samples(picture);
            const std::size_t channels = gray ? 1 : 3;
            for (std::size_t i = 0; i < std::size_t{width} * height; ++i)
                for (std::size_t c = 0; c < channels; ++c)
                    if (static_cast<std::uint8_t>(samples[i * channels + c]) != image.rgba8[i * 4 + c]) Check(false, "pixels changed");
            const int mask = Pdf::reference(picture.dictionary, "/SMask");
            Check((mask != 0) == alpha, "soft mask presence is wrong");
            if (mask) {
                const auto values = Samples(pdf.objects.at(mask));
                for (std::size_t i = 0; i < values.size(); ++i)
                    if (static_cast<std::uint8_t>(values[i]) != image.rgba8[i * 4 + 3]) Check(false, "alpha changed");
            }
        }
    // Page geometry.
    const auto box = [](const Image& image, const pdfw::ImageOptions& options) {
        const auto written = WriteImage(image, options);
        Check(bool(written), "image options failed");
        const auto page = Pdf(written.bytes).first("/Type /Page ").dictionary;
        const auto at = page.find("/MediaBox [") + 11;
        return page.substr(at, page.find(']', at) - at);
    };
    const auto image = Picture(96, 48, 1);
    Check(box(image, {}) == "0 0 72 36", "96 pixels at 96 dpi must be one inch");
    pdfw::ImageOptions options;
    options.dpi = 300;
    Check(box(image, options) == "0 0 23.04 11.52", "dpi is ignored");
    options.marginMm = 10;
    Check(box(image, options) == "0 0 79.733 68.213", "margin is ignored");
    options = {};
    options.pageSize = pdfw::PageSize::a4;
    Check(box(image, options) == "0 0 841.89 595.276" && box(Picture(48, 96, 1), options) == "0 0 595.276 841.89", "A4 orientation is wrong");
    options.pageSize = pdfw::PageSize::letter;
    Check(box(Picture(48, 48, 1), options) == "0 0 612 792", "letter size is wrong");
    options = {};
    options.dpi = 10;
    Check(box(Picture(2000, 1, 0), options) == "0 0 14400 7.2", "exact page limit changed");
    const auto large = WriteImage(Picture(2001, 1, 0), options);
    Check(bool(large) && large.statistics.scaledToPageLimit, "oversized page was not scaled");
    Check(box(Picture(1, 1, 0), {}) == "0 0 3 3", "tiny page was not padded");
    // Several images become several pages.
    const auto second = Picture(5, 9, 3);
    const Image* const list[] = {&image, &second, &image};
    const auto book = pdfw::WriteImages(list);
    Check(bool(book) && book.statistics.pages == 3 && Pdf(book.bytes).count("/Type /Page ") == 3, "image list failed");
    // Rejections and limits.
    Check(pdfw::WriteImages({}).error == pdfw::Error::invalid_image, "empty list accepted");
    const Image* const null[] = {nullptr};
    Check(pdfw::WriteImages(null).error == pdfw::Error::invalid_image, "null image accepted");
    Check(WriteImage(Image{}).error == pdfw::Error::invalid_image, "empty image accepted");
    auto broken = image;
    broken.rgba8.pop_back();
    Check(WriteImage(broken).error == pdfw::Error::invalid_image, "short pixel data accepted");
    pdfw::Limits limits;
    limits.maximumPixels = 96 * 48;
    Check(bool(WriteImage(image, {}, limits)), "pixel limit is off by one");
    limits.maximumPixels = 96 * 48 - 1;
    Check(WriteImage(image, {}, limits).error == pdfw::Error::image_limit, "pixel limit ignored");
    limits = {};
    limits.maximumOutputBytes = book.bytes.size();
    Check(bool(pdfw::WriteImages(list, {}, limits)), "output limit is off by one");
    --limits.maximumOutputBytes;
    const auto refused = pdfw::WriteImages(list, {}, limits);
    Check(refused.error == pdfw::Error::output_limit && refused.bytes.empty(), "output limit ignored");
    limits = {};
    limits.maximumPages = 2;
    Check(pdfw::WriteImages(list, {}, limits).error == pdfw::Error::page_limit, "page limit ignored");
    options = {};
    options.dpi = 9;
    Check(WriteImage(image, options).error == pdfw::Error::invalid_options, "dpi 9 accepted");
    options.dpi = 2401;
    Check(WriteImage(image, options).error == pdfw::Error::invalid_options, "dpi 2401 accepted");
}

void Documents() {
    const auto written = pdfw::WriteDocument(Everything());
    Check(bool(written), "document failed");
    Check(pdfw::WriteDocument(Everything()).bytes == written.bytes, "document output is not deterministic");
    const Pdf pdf(written.bytes);
    const auto text = pdf.pages();
    for (const auto* piece : {"(Annual report) Tj", "(bold) Tj", "(italic) Tj", "(link to the site) Tj", "(\x95) Tj", "(\x96) Tj", "(3.) Tj",
             "(    return 0; // \\(ok\\) \\\\n) Tj", "(Region) Tj", "(60%) Tj"})
        Check(text.find(piece) != std::string::npos, std::string("content lacks ") + piece);
    for (const auto* font : {"/Helvetica ", "/Helvetica-Bold ", "/Helvetica-Oblique ", "/Helvetica-BoldOblique ", "/Courier "})
        Check(pdf.count("/BaseFont " + std::string(font)) == 1, std::string("font missing ") + font);
    Check(pdf.count("/FontFile2") == 0 && written.statistics.embeddedFonts == 0, "WinAnsi text must not embed fonts");
    Check(pdf.count("/URI (https://example.com/a\\(b\\)?q=caf%C3%A9%20x)") == 1 && written.statistics.links == 1, "link annotation is wrong");
    Check(written.statistics.bookmarks == 3 && pdf.count("/Type /Outlines") == 1 && pdf.count("/Title (Findings)") == 1, "bookmarks are wrong");
    Check(written.statistics.codeLanguagesDropped == 1, "code language not reported");
    Check(pdf.trailer.find("/ID [<") != std::string::npos && pdf.count("/CreationDate") == 0, "identifier or date is wrong");
    // Ordered numbering continues across nested items, restarts after a bullet, like the TXT writer.
    const auto order = [&](const char* a, const char* b) { return text.find(a) != std::string::npos && text.find(a) < text.find(b); };
    Check(order("(One) Tj", "(Two) Tj") && order("(2.) Tj", "(Inner one) Tj") && order("(Inner one) Tj", "(3.) Tj"), "list order is wrong");

    // Metadata.
    pdfw::DocumentOptions options;
    options.metadata = {"R\xC3\xA9sum\xC3\xA9", "A (B)", "2024-02-29"};
    const Pdf meta(pdfw::WriteDocument(Everything(), options).bytes);
    Check(meta.count("/Title <FEFF005200E900730075006D00E9> /Author (A \\(B\\)) /CreationDate (D:20240229000000Z)") == 1, "metadata is wrong");
    for (const auto* date : {"2023-02-29", "2024-13-01", "2024-00-01", "2024-1-1", "2024-01-01T24:00:00Z", "2024-01-01T00:00:00", "today"}) {
        options.metadata.date = date;
        Check(pdfw::WriteDocument(Everything(), options).error == pdfw::Error::invalid_options, std::string("date accepted: ") + date);
    }
    options = {};
    options.metadata.title.assign(1025, 'x');
    Check(pdfw::WriteDocument(Everything(), options).error == pdfw::Error::invalid_options, "long title accepted");

    // Embedded fonts: one CID per character, a TrueType subset and a Unicode map.
    const auto other = pdfw::WriteDocument(International());
    Check(bool(other) && other.statistics.embeddedFonts == 3 && other.statistics.missingGlyphs == 0, "international text failed");
    const Pdf world(other.bytes);
    Check(world.count("+DejaVuSans ") >= 1 && world.count("+DejaVuSans-Bold ") >= 1 && world.count("+DejaVuSansMono ") >= 1, "fallback fonts missing");
    bool astral = false;
    for (const auto& entry : world.objects) astral = astral || entry.second.stream.find("<D835DD38>") != std::string::npos;
    Check(astral, "astral character is not mapped back to Unicode");
    for (const auto& entry : world.objects)
        if (entry.second.dictionary.find("/Length1") != std::string::npos) {
            Check(entry.second.stream.size() < 60000 && entry.second.stream.starts_with(std::string_view("\0\1\0\0", 4)), "font subset is wrong");
            // A TrueType file sums to the magic number when its adjustment is right.
            std::uint32_t sum = 0;
            for (std::size_t i = 0; i < entry.second.stream.size(); ++i)
                sum += std::uint32_t{static_cast<unsigned char>(entry.second.stream[i])} << (24 - 8 * (i % 4));
            Check(sum == 0xB1B0AFBAu, "font checksum is wrong");
        }
    Check(world.pages().find("(caf\xE9 na\xEFve \x80" "100 \x93quoted\x94 \x97 dash) Tj") != std::string::npos, "WinAnsi text is not in the standard font");

    // Content the page cannot show faithfully is counted.
    Document odd;
    odd.blocks.push_back(Make(BlockKind::paragraph, "\xE4\xB8\xAD\xE6\x96\x87 a\x01" "b \xE2\x80\x8Bzero \xFF bad \xE2\x80\x89thin non\xE2\x80\x91" "break"));
    odd.blocks.push_back(Make(BlockKind::paragraph, "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xE0\xA4\x95 e\xCC\x81"));
    odd.blocks.push_back(Make(BlockKind::paragraph, ""));
    Block links = Make(BlockKind::paragraph, "");
    links.runs = {{"a", "javascript:alert(1)", false, false}, {"b", "#anchor", false, false}, {"c", "file:///etc/passwd", false, false},
        {"d", "mailto:x@example.com", false, false}, {"e", "mailto:x@example.com", true, false}, {"f", "HTTP://EXAMPLE.COM", false, false}};
    odd.blocks.push_back(links);
    const auto counted = pdfw::WriteDocument(odd);
    const auto& s = counted.statistics;
    Check(bool(counted) && s.controlCharactersDropped == 1 && s.invisibleCharactersDropped == 1 && s.invalidUtf8Replaced == 1 && s.spacesNormalized == 1
        && s.hyphensNormalized == 1 && s.rightToLeftCharacters == 4 && s.complexScriptCharacters == 1 && s.combiningMarks == 1 && s.emptyBlocks == 1,
        "dropped content is miscounted");
    Check(s.missingGlyphs == 3, "missing glyphs miscounted: " + std::to_string(s.missingGlyphs));
    Check(s.links == 2 && s.linksDropped == 3 && Pdf(counted.bytes).count("/Subtype /Link") == 2, "unsafe links were not dropped");
    Check(String(counted.bytes).find("javascript") == std::string::npos, "script link leaked");

    // Ligatures become letters; styled mathematical and full-width letters keep their text but
    // are drawn as plain ones.
    Document styled;
    styled.blocks.push_back(Make(BlockKind::paragraph, "classi\xEF\xAC\x81" "ed o\xEF\xAC\x83" "ce \xF0\x9D\x91\x96 \xF0\x9D\x9B\xBC \xF0\x9D\x9F\x8F \xEF\xBC\xA1"));
    const auto plain = pdfw::WriteDocument(styled);
    Check(bool(plain) && plain.statistics.ligaturesExpanded == 2 && plain.statistics.lettersSubstituted == 4 && plain.statistics.missingGlyphs == 0,
        "styled letters are miscounted");
    Check(Pdf(plain.bytes).pages().find("(classified office ) Tj") != std::string::npos, "ligatures were not expanded");

    // A character is missing only when no embedded face holds it: APL symbols exist in the
    // monospaced face alone, sans-serif digits in the regular and bold ones respectively.
    Document scattered;
    scattered.blocks.push_back(Make(BlockKind::paragraph, "\xE2\x8D\x9F \xF0\x9D\x9F\xAC"));
    scattered.blocks.push_back(Make(BlockKind::heading, "\xF0\x9D\x9F\xA2 \xE2\x8D\x9F", 1));
    const auto found = pdfw::WriteDocument(scattered);
    Check(bool(found) && found.statistics.missingGlyphs == 0 && found.statistics.lettersSubstituted == 0 && found.statistics.embeddedFonts == 3,
        "a character held by another embedded face was not found");

    // U+2011 never ends a line, U+2010 may.
    for (const bool breaking : {false, true}) {
        Document d;
        std::string text;
        for (int i = 0; i < 400; ++i) text += std::string(static_cast<std::size_t>(i % 7), 'x') + (breaking ? " left\xE2\x80\x90right" : " left\xE2\x80\x91right");
        d.blocks.push_back(Make(BlockKind::paragraph, text));
        Check((Pdf(pdfw::WriteDocument(d).bytes).pages().find("-) Tj") != std::string::npos) == breaking, "hyphen break rule is wrong");
    }
    // The hyphen shown at a soft hyphen stays inside the margin in every family.
    for (const auto family : {pdfw::FontFamily::helvetica, pdfw::FontFamily::times, pdfw::FontFamily::courier})
        for (int filler = 0; filler < 12; ++filler) {
            Document d;
            std::string text(static_cast<std::size_t>(filler), 'i');
            for (int i = 0; i < 300; ++i) text += " ab\xC2\xAD" "cd\xC2\xAD" "efg";
            d.blocks.push_back(Make(BlockKind::paragraph, text));
            pdfw::DocumentOptions options;
            options.family = family;
            options.pageSize = pdfw::PageSize::letter;
            options.marginMm = 0;
            const auto pages = Pdf(pdfw::WriteDocument(d, options).bytes).pages();
            const double width = 11 * (family == pdfw::FontFamily::courier ? 0.6 : 0.333);
            for (std::size_t at = pages.find(" Tm (-) Tj"); at != std::string::npos; at = pages.find(" Tm (-) Tj", at + 1)) {
                const auto line = pages.rfind('\n', at) + 1, x = pages.find("0 0 1 ", line) + 6;
                Check(std::stod(pages.substr(x)) + width <= 612.002, "hyphen crosses the margin");
            }
        }
    // Endless blank lines stop at the page limit, before a line record is kept for each.
    Document endless;
    endless.blocks.push_back(Make(BlockKind::paragraph, "x" + std::string(4'000'000, '\n') + "x"));
    pdfw::Limits onePage;
    onePage.maximumPages = 1;
    Check(pdfw::WriteDocument(endless, {}, onePage).error == pdfw::Error::page_limit, "endless lines accepted");
    // Tabs in code count as the four characters they may become.
    Document tabs;
    tabs.blocks.push_back(Make(BlockKind::code_block, "\t\t\tx"));
    pdfw::Limits expansion;
    expansion.maximumTextBytes = 13;
    Check(bool(pdfw::WriteDocument(tabs, {}, expansion)), "tab expansion limit is off by one");
    expansion.maximumTextBytes = 12;
    Check(pdfw::WriteDocument(tabs, {}, expansion).error == pdfw::Error::text_limit, "tab expansion is not limited");

    // An empty document is one blank page.
    const auto blank = pdfw::WriteDocument({});
    Check(bool(blank) && blank.statistics.pages == 1 && Pdf(blank.bytes).count("/Type /Page ") == 1, "empty document failed");

    // A heading is not left alone at the foot of a page.
    for (int filler = 30; filler < 60; ++filler) {
        Document d;
        for (int i = 0; i < filler; ++i) d.blocks.push_back(Make(BlockKind::list_item, "x"));
        d.blocks.push_back(Make(BlockKind::heading, "Kept", 2));
        d.blocks.push_back(Make(BlockKind::paragraph, "Together"));
        const Pdf kept(pdfw::WriteDocument(d).bytes);
        for (const auto& entry : kept.objects)
            Check((entry.second.stream.find("(Kept)") == std::string::npos) == (entry.second.stream.find("(Together)") == std::string::npos), "heading separated from its text");
    }
}

void Tables() {
    Document wide;
    Block table;
    table.kind = BlockKind::table;
    for (int r = 0; r < 3; ++r) {
        model::Row row;
        for (int c = 0; c < 200; ++c) row.push_back({Run{"r" + std::to_string(r) + "c" + std::to_string(c), "", false, false}});
        table.rows.push_back(row);
    }
    wide.blocks.push_back(table);
    const auto split = pdfw::WriteDocument(wide);
    Check(bool(split) && split.statistics.tablesSplitByColumns == 1 && split.statistics.tablesShrunk == 1, "wide table was not split");
    const auto text = Pdf(split.bytes).pages();
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 200; ++c) {
            // A cell may be broken over lines, so look for its beginning.
            Check(text.find("(r" + std::to_string(r) + "c") != std::string::npos, "cell lost");
        }
    // A cell taller than a page continues on the next one; ragged and empty rows are kept.
    Document tall;
    Block cell = Table({{"left", "x"}, {"only one"}, {}, {"a", "b", "c"}});
    cell.rows[0][1][0].text = Words(3000, 1);
    tall.blocks.push_back(cell);
    const auto high = pdfw::WriteDocument(tall);
    Check(bool(high) && high.statistics.pages >= 3 && high.statistics.wordsBroken == 0, "tall cell failed");
    std::size_t words = 0;
    const auto content = Pdf(high.bytes).pages();
    for (std::size_t at = content.find("typographic"); at != std::string::npos; at = content.find("typographic", at + 1)) ++words;
    std::size_t expected = 0;
    const auto source = Words(3000, 1);
    for (std::size_t at = source.find("typographic"); at != std::string::npos; at = source.find("typographic", at + 1)) ++expected;
    Check(words == expected, "tall cell lost text");
    pdfw::Limits limits;
    limits.maximumColumns = 199;
    Check(pdfw::WriteDocument(wide, {}, limits).error == pdfw::Error::column_limit, "column limit ignored");
    limits.maximumColumns = 200;
    Check(bool(pdfw::WriteDocument(wide, {}, limits)), "column limit is off by one");
    // One very wide row makes every short row repeat in each column group: refused at once.
    Document jagged;
    jagged.blocks.push_back(Table({{"x"}}));
    jagged.blocks[0].rows.resize(400000);
    jagged.blocks[0].rows[0].resize(1024);
    Check(pdfw::WriteDocument(jagged).error == pdfw::Error::page_limit, "repeated rows accepted");
    Document none;
    none.blocks.push_back(Table({{}, {}}));
    Check(bool(pdfw::WriteDocument(none)) && pdfw::WriteDocument(none).statistics.emptyBlocks == 1, "table without cells failed");
}

void LimitsAndOptions() {
    const auto document = Everything();
    const auto full = pdfw::WriteDocument(document);
    std::uint64_t text = 0;
    for (const auto& block : document.blocks) {
        for (const auto& run : block.runs) text += run.text.size();
        for (const auto& row : block.rows)
            for (const auto& cell : row)
                for (const auto& run : cell) text += run.text.size();
    }
    pdfw::Limits limits;
    limits.maximumTextBytes = text;
    limits.maximumOutputBytes = full.bytes.size();
    limits.maximumPages = static_cast<std::uint32_t>(full.statistics.pages);
    Check(bool(pdfw::WriteDocument(document, {}, limits)), "limits are off by one");
    auto tight = limits;
    --tight.maximumTextBytes;
    Check(pdfw::WriteDocument(document, {}, tight).error == pdfw::Error::text_limit, "text limit ignored");
    // Every output budget below the exact size is a typed failure without bytes.
    for (std::uint64_t budget = 0; budget < full.bytes.size(); budget += 97) {
        tight = limits;
        tight.maximumOutputBytes = budget;
        const auto refused = pdfw::WriteDocument(document, {}, tight);
        Check(refused.error == pdfw::Error::output_limit && refused.bytes.empty(), "output limit ignored");
    }
    tight = limits;
    --tight.maximumPages;
    Check(pdfw::WriteDocument(document, {}, tight).error == pdfw::Error::page_limit, "page limit ignored");
    tight = limits;
    tight.maximumItems = document.blocks.size();
    Check(pdfw::WriteDocument(document, {}, tight).error == pdfw::Error::item_limit, "item limit ignored");
    for (const auto size : {pdfw::PageSize::a3, pdfw::PageSize::a4, pdfw::PageSize::a5, pdfw::PageSize::letter, pdfw::PageSize::legal})
        for (const auto family : {pdfw::FontFamily::helvetica, pdfw::FontFamily::times, pdfw::FontFamily::courier})
            for (const std::uint32_t font : {6u, 11u, 72u})
                for (const std::uint32_t margin : {0u, 20u, 100u})
                    for (const bool landscape : {false, true}) {
                        pdfw::DocumentOptions options;
                        options.pageSize = size; options.family = family; options.fontSize = font;
                        options.marginMm = margin; options.landscape = landscape; options.pageNumbers = true;
                        const auto written = pdfw::WriteDocument(document, options);
                        Check(bool(written) || (written.error == pdfw::Error::invalid_options && (margin == 100 || font == 72)), "option combination failed");
                        if (written) Check(Pdf(written.bytes).count("/Type /Page ") == written.statistics.pages, "page count is wrong");
                    }
    pdfw::DocumentOptions options;
    options.fontSize = 5;
    Check(pdfw::WriteDocument(document, options).error == pdfw::Error::invalid_options, "font size 5 accepted");
    options = {};
    options.pageSize = pdfw::PageSize::image;
    Check(pdfw::WriteDocument(document, options).error == pdfw::Error::invalid_options, "image page accepted for a document");
}

// Seeded random documents: arbitrary Unicode, malformed bytes, odd structures and options.
void Sweep() {
    Random random{20240607};
    const auto text = [&](std::uint32_t most) {
        std::string out;
        const auto length = random(most + 1);
        const auto mode = random(6);
        for (std::uint32_t i = 0; i < length; ++i) {
            std::uint32_t c = 0;
            switch (random(mode < 3 ? 3 : 8)) {
                case 0: case 1: c = 0x20 + random(95); break;
                case 2: c = random(6) ? 'a' + random(26) : ' '; break;
                case 3: c = random(0x100); break;
                case 4: c = random(0x3000); break;
                case 5: c = random(0x10000); break;
                case 6: c = random(0x110000); break;
                default: out += static_cast<char>(random(256)); continue;
            }
            if (c < 0x80) out += static_cast<char>(c);
            else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 63)); }
            else if (c < 0x10000) { out += static_cast<char>(0xE0 | (c >> 12)); out += static_cast<char>(0x80 | ((c >> 6) & 63)); out += static_cast<char>(0x80 | (c & 63)); }
            else { out += static_cast<char>(0xF0 | (c >> 18)); out += static_cast<char>(0x80 | ((c >> 12) & 63)); out += static_cast<char>(0x80 | ((c >> 6) & 63)); out += static_cast<char>(0x80 | (c & 63)); }
        }
        return out;
    };
    const auto runs = [&](std::uint32_t most) {
        std::vector<Run> out;
        for (auto n = random(4); n > 0; --n)
            out.push_back({text(most), random(4) ? "" : (random(2) ? "https://e.org/" + text(20) : text(20)), random(2) == 1, random(2) == 1});
        return out;
    };
    unsigned written = 0;
    for (int round = 0; round < 400; ++round) {
        Document d;
        for (auto n = random(12); n > 0; --n) {
            Block block;
            block.kind = static_cast<BlockKind>(random(7));
            block.level = static_cast<std::uint8_t>(random(4) ? random(9) : random(256));
            block.ordered = random(2) == 1;
            if (block.kind == BlockKind::table)
                for (auto r = random(6); r > 0; --r) {
                    model::Row row;
                    for (auto c = random(random(8) ? 6 : 60); c > 0; --c) row.push_back(runs(30));
                    block.rows.push_back(row);
                }
            else block.runs = runs(400);
            d.blocks.push_back(block);
        }
        pdfw::DocumentOptions options;
        options.pageSize = static_cast<pdfw::PageSize>(1 + random(5));
        options.family = static_cast<pdfw::FontFamily>(random(3));
        options.marginMm = random(60);
        options.fontSize = 6 + random(random(3) ? 10 : 67);
        options.landscape = random(2) == 1;
        options.pageNumbers = random(2) == 1;
        options.metadata.title = text(20);
        const auto result = pdfw::WriteDocument(d, options);
        if (!result) { Check(result.error == pdfw::Error::invalid_options && result.bytes.empty(), "random document failed"); continue; }
        ++written;
        Check(Pdf(result.bytes).count("/Type /Page ") == result.statistics.pages, "random document is malformed");
    }
    Check(written > 300, "too few random documents were written: " + std::to_string(written));
}

void Registry() {
    registry::Registry formats;
    arken_fmt_pdfw_register(formats);
    Check(formats.formats().empty() && formats.encoders().size() == 2, "the writer must not register the pdf format itself");
    // Local stand-ins: the real pdf format comes from arken_fmt_pdf_v1.
    for (const auto* id : {"pdf", "stubimage", "stubdocument"}) {
        registry::FormatInfo info;
        info.id = info.name = id;
        info.extensions = {id};
        info.mediaType = "application/" + std::string(id);
        formats.addFormat(info);
    }
    registry::Decoder decoder;
    decoder.format = "stubimage";
    decoder.model = "image";
    decoder.run = [](registry::Bytes, const registry::Options&, const registry::Limits&) {
        registry::Decoded out;
        auto image = Picture(20, 10, 2);
        image.frameCount = 4;
        out.model = registry::MakeModel(registry::kind::image, image);
        return out;
    };
    formats.addDecoder(decoder);
    decoder.format = "stubdocument";
    decoder.model = "document";
    decoder.run = [](registry::Bytes, const registry::Options&, const registry::Limits&) {
        registry::Decoded out;
        out.model = registry::MakeModel(registry::kind::document, Everything());
        return out;
    };
    formats.addDecoder(decoder);
    const std::vector<std::byte> source(1);
    const auto convert = [&](const char* from, std::initializer_list<std::pair<const char*, const char*>> list, const registry::Limits& limits = {}) {
        registry::Options options;
        for (const auto& [name, value] : list) options.set(name, value);
        return formats.convert(from, "pdf", source, options, limits);
    };
    const auto value = [](const registry::Registry::Conversion& c, std::string_view name) {
        for (const auto& [key, text] : c.report)
            if (key == name) return text;
        return std::string();
    };
    auto image = convert("stubimage", {});
    Check(bool(image) && !image.lossy && image.mediaType == "application/pdf" && image.route == "decode:image:encode", "image route failed");
    Check(value(image, "pages") == "1" && value(image, "color_space") == "rgb" && value(image, "alpha") == "soft_mask" && value(image, "other_frames_dropped") == "3", "image report is wrong");
    Check(bool(convert("stubimage", {{"page_size", "letter"}, {"margin_mm", "10"}, {"dpi", "300"}, {"title", "T"}, {"author", "A"}, {"date", "2024-01-02T03:04:05Z"}})), "image options failed");
    auto document = convert("stubdocument", {});
    Check(bool(document) && document.lossy && value(document, "links") == "1" && value(document, "bookmarks") == "3" && value(document, "missing_glyphs").empty(), "document route failed");
    Check(bool(convert("stubdocument", {{"page_size", "letter"}, {"margin_mm", "15"}, {"font_size", "12"}, {"font_family", "times"}, {"page_numbers", "true"},
        {"orientation", "landscape"}, {"title", "T"}, {"author", "A"}})), "document options failed");
    const auto rejected = [&](const char* from, const char* name, const char* text) {
        const auto result = convert(from, {{name, text}});
        Check(result.failure && result.failure->code == "invalid_options", std::string(name) + "=" + text + " accepted");
    };
    for (const auto* from : {"stubimage", "stubdocument"}) {
        rejected(from, "page_size", "b4");
        rejected(from, "margin_mm", "101");
        rejected(from, "margin_mm", "-1");
        rejected(from, "date", "");
        rejected(from, "date", "yesterday");
        rejected(from, "title", std::string(1025, 'x').c_str());
        rejected(from, "unknown", "1");
    }
    rejected("stubimage", "dpi", "9");
    rejected("stubimage", "font_size", "12");
    rejected("stubdocument", "page_size", "image");
    rejected("stubdocument", "dpi", "96");
    rejected("stubdocument", "font_size", "73");
    rejected("stubdocument", "font_family", "arial");
    rejected("stubdocument", "page_numbers", "yes");
    rejected("stubdocument", "orientation", "upside");
    registry::Limits limits;
    limits.maximumOutputBytes = 500;
    Check(convert("stubdocument", {}, limits).failure->code == "output_limit", "registry output limit ignored");
    limits = {};
    limits.maximumModelBytes = 799;
    Check(convert("stubimage", {}, limits).failure->code == "image_limit", "registry model limit ignored");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(pdfw::revision).c_str()); return 0; }
    try { Images(); Documents(); Tables(); LimitsAndOptions(); Sweep(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("PDF writer checks passed: %u\n", checks);
    return 0;
}
