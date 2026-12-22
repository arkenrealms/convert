#include "arken_file_conversion_v1/formats.hpp"
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_image_codecs_v1/encode.hpp"
#include <array>
#include <stdexcept>

// One tiny valid source per built-in format: written by the owner's own encoder where it has
// one, otherwise authored here. The generic proof converts each through every route.
namespace arken::file_conversion::v1::registry {
namespace {
using Buffer = std::vector<std::byte>;
using Members = std::vector<std::pair<std::string_view, std::string>>;
Buffer Raw(std::string_view text) {
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    return {begin, begin + text.size()};
}
void Little(std::string& out, std::uint32_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) out.push_back(static_cast<char>(value >> (8 * i) & 255));
}
// Stored (method 0) ZIP without extras or descriptors, members in the given order.
Buffer StoredZip(const Members& members) {
    std::string out, central;
    for (const auto& [name, data] : members) {
        std::uint32_t crc = 0xFFFFFFFFu;
        for (const char c : data) {
            crc ^= static_cast<unsigned char>(c);
            for (int bit = 0; bit < 8; ++bit) crc = crc >> 1 ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        std::string common;
        Little(common, 20, 2); Little(common, 0, 4); Little(common, 0, 2); Little(common, 0x21, 2);
        Little(common, ~crc, 4); Little(common, std::uint32_t(data.size()), 4); Little(common, std::uint32_t(data.size()), 4);
        Little(common, std::uint32_t(name.size()), 2); Little(common, 0, 2);
        Little(central, 0x02014B50, 4); Little(central, 20, 2);
        central += common;
        Little(central, 0, 2); Little(central, 0, 2); Little(central, 0, 2); Little(central, 0, 4);
        Little(central, std::uint32_t(out.size()), 4);
        central += name;
        Little(out, 0x04034B50, 4);
        out += common; out += name; out += data;
    }
    const auto offset = std::uint32_t(out.size());
    out += central;
    Little(out, 0x06054B50, 4); Little(out, 0, 4);
    Little(out, std::uint32_t(members.size()), 2); Little(out, std::uint32_t(members.size()), 2);
    Little(out, std::uint32_t(central.size()), 4); Little(out, offset, 4); Little(out, 0, 2);
    return Raw(out);
}
constexpr std::string_view xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>";
constexpr std::string_view office = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
std::string Relationships(std::initializer_list<std::pair<std::string_view, std::string_view>> targets) {
    std::string out(xml);
    out += "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
    int id = 0;
    for (const auto& [type, target] : targets)
        out.append("<Relationship Id=\"rId").append(std::to_string(++id)).append("\" Type=\"").append(office).append("/")
            .append(type).append("\" Target=\"").append(target).append("\"/>");
    return out + "</Relationships>";
}
std::string ContentTypes(std::string_view part, std::string_view type, std::string_view more = {}) {
    return std::string(xml).append("<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/").append(part)
        .append("\" ContentType=\"application/vnd.openxmlformats-officedocument.").append(type).append(".main+xml\"/>").append(more).append("</Types>");
}
Buffer Docx() {
    return StoredZip({{"[Content_Types].xml", ContentTypes("word/document.xml", "wordprocessingml.document")},
        {"_rels/.rels", Relationships({{"officeDocument", "word/document.xml"}})},
        {"word/document.xml", std::string(xml) + "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>"
            "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr><w:r><w:t>Plan</w:t></w:r></w:p>"
            "<w:p><w:r><w:t xml:space=\"preserve\">Ship </w:t></w:r><w:r><w:rPr><w:b/></w:rPr><w:t>today</w:t></w:r></w:p>"
            "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>a</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>b</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"
            "<w:sectPr/></w:body></w:document>"}});
}
Buffer Pptx() {
    const std::string names = std::string(" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
        " xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" xmlns:r=\"").append(office).append("\"");
    return StoredZip({{"[Content_Types].xml", ContentTypes("ppt/presentation.xml", "presentationml.presentation",
            "<Override PartName=\"/ppt/slides/slide1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slide+xml\"/>")},
        {"_rels/.rels", Relationships({{"officeDocument", "ppt/presentation.xml"}})},
        {"ppt/presentation.xml", std::string(xml) + "<p:presentation" + names + "><p:sldIdLst><p:sldId id=\"256\" r:id=\"rId1\"/></p:sldIdLst></p:presentation>"},
        {"ppt/_rels/presentation.xml.rels", Relationships({{"slide", "slides/slide1.xml"}})},
        {"ppt/slides/slide1.xml", std::string(xml) + "<p:sld" + names + "><p:cSld><p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>"
            "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"t\"/><p:cNvSpPr/><p:nvPr><p:ph type=\"title\"/></p:nvPr></p:nvSpPr><p:spPr/>"
            "<p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:r><a:t>Hello</a:t></a:r></a:p></p:txBody></p:sp></p:spTree></p:cSld></p:sld>"}});
}
Buffer Xlsx() {
    const std::string sheet = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
    return StoredZip({{"[Content_Types].xml", ContentTypes("xl/workbook.xml", "spreadsheetml.sheet")},
        {"_rels/.rels", Relationships({{"officeDocument", "xl/workbook.xml"}})},
        {"xl/workbook.xml", std::string(xml) + "<workbook xmlns=\"" + sheet + "\" xmlns:r=\"" + std::string(office)
            + "\"><sheets><sheet name=\"Data\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels", Relationships({{"worksheet", "worksheets/sheet1.xml"}})},
        {"xl/worksheets/sheet1.xml", std::string(xml) + "<worksheet xmlns=\"" + sheet + "\"><sheetData>"
            "<row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>item</t></is></c><c r=\"B1\" t=\"inlineStr\"><is><t>qty</t></is></c></row>"
            "<row r=\"2\"><c r=\"A2\" t=\"inlineStr\"><is><t>bolt</t></is></c><c r=\"B2\"><f>1+1</f><v>2</v></c></row></sheetData></worksheet>"}});
}
Buffer OpenDocument(std::string_view kind, std::string_view body) {
    const auto type = std::string("application/vnd.oasis.opendocument.").append(kind);
    std::string content(xml);
    content += "<office:document-content";
    for (const std::string_view name : {"office", "text", "table", "presentation"})
        content.append(" xmlns:").append(name).append("=\"urn:oasis:names:tc:opendocument:xmlns:").append(name).append(":1.0\"");
    content.append(" xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" office:version=\"1.3\"><office:body><office:")
        .append(kind).append(">").append(body).append("</office:").append(kind).append("></office:body></office:document-content>");
    return StoredZip({{"mimetype", type},
        {"META-INF/manifest.xml", std::string(xml) + "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\">"
            "<manifest:file-entry manifest:full-path=\"/\" manifest:media-type=\"" + type + "\"/>"
            "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/></manifest:manifest>"},
        {"content.xml", content}});
}
Buffer Epub() {
    return StoredZip({{"mimetype", "application/epub+zip"},
        {"META-INF/container.xml", std::string(xml) + "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
            "<rootfile full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
        {"content.opf", std::string(xml) + "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">"
            "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"id\">urn:uuid:1</dc:identifier><dc:title>T</dc:title><dc:language>en</dc:language></metadata>"
            "<manifest><item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/></manifest><spine><itemref idref=\"c1\"/></spine></package>"},
        {"c1.xhtml", std::string(xml) + "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head><body><h1>Intro</h1><p>Some <b>text</b>.</p></body></html>"}});
}
// 4x4 BC1: one solid-red block.
Buffer Dds() {
    std::string out;
    for (const std::uint32_t value : {0x20534444u, 124u, 0x1007u, 4u, 4u, 0u, 0u, 0u}) Little(out, value, 4);
    out.resize(76);
    Little(out, 32, 4); Little(out, 4, 4); out += "DXT1";
    out.resize(108);
    Little(out, 0x1000, 4);
    out.resize(128);
    Little(out, 0xF800, 2);
    out.resize(136);
    return Raw(out);
}
Buffer Image(image::v1::Format format) {
    constexpr std::uint32_t side = 8;
    std::vector<std::uint8_t> pixels;
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x)
            for (const auto value : {x * 36, y * 36, 128u, 255u}) pixels.push_back(static_cast<std::uint8_t>(value));
    auto encoded = image::v1::EncodeImage(format, side, side, pixels);
    if (!encoded) throw std::runtime_error("image sample");
    return std::move(encoded.bytes);
}
Buffer Cursor() {
    auto bytes = Image(image::v1::Format::ico);
    bytes[2] = std::byte{2};                                      // type: cursor
    for (std::size_t i = 10; i < 14; ++i) bytes[i] = std::byte{}; // hotspot 0,0 replaces planes and depth
    return bytes;
}
#if defined(ARKEN_IMAGE_HEIF_DECODER)
// There is no HEIC encoder here, so these two were authored for this repository with pillow-heif
// 1.9.0 (libheif 1.23.7, x265) from synthetic images: 64x64 with red, green, blue and light grey
// quadrants, and a collection of that image (primary) and its quarter turn.
constexpr std::array<unsigned char, 443> heicFixture{
    0,0,0,28,102,116,121,112,104,101,105,99,0,0,0,0,109,105,102,49,104,101,105,99,
    109,105,97,102,0,0,1,86,109,101,116,97,0,0,0,0,0,0,0,33,104,100,108,114,
    0,0,0,0,0,0,0,0,112,105,99,116,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,34,105,108,111,99,0,0,0,0,68,64,0,1,0,1,0,0,0,0,1,
    122,0,1,0,0,0,0,0,0,0,65,0,0,0,35,105,105,110,102,0,0,0,0,0,
    1,0,0,0,21,105,110,102,101,2,0,0,0,0,1,0,0,104,118,99,49,0,0,0,
    0,14,112,105,116,109,0,0,0,0,0,1,0,0,0,214,105,112,114,112,0,0,0,183,
    105,112,99,111,0,0,0,120,104,118,99,67,1,3,112,0,0,0,144,0,0,0,0,0,
    30,240,0,252,253,248,248,0,0,15,3,96,0,1,0,24,64,1,12,1,255,255,3,112,
    0,0,3,0,144,0,0,3,0,0,3,0,30,186,2,64,97,0,1,0,43,66,1,1,
    3,112,0,0,3,0,144,0,0,3,0,0,3,0,30,160,32,129,5,150,234,73,41,174,
    110,2,26,12,8,0,0,3,0,200,0,0,3,0,8,64,98,0,1,0,7,68,1,193,
    114,176,34,64,0,0,0,19,99,111,108,114,110,99,108,120,0,1,0,13,0,6,128,0,
    0,0,20,105,115,112,101,0,0,0,0,0,0,0,64,0,0,0,64,0,0,0,16,112,
    105,120,105,0,0,0,0,3,8,8,8,0,0,0,23,105,112,109,97,0,0,0,0,0,
    0,0,1,0,1,4,129,2,3,4,0,0,0,73,109,100,97,116,0,0,0,61,40,1,
    175,4,248,65,50,105,219,255,172,143,255,255,235,68,125,151,246,247,134,23,238,126,185,253,
    191,254,66,35,255,252,212,59,52,251,250,93,250,55,237,48,55,255,242,85,234,216,205,255,
    125,129,140,63,103,147,191,253,112,255,128,
};
constexpr std::array<unsigned char, 543> heicCollection{
    0,0,0,28,102,116,121,112,104,101,105,99,0,0,0,0,109,105,102,49,104,101,105,99,
    109,105,97,102,0,0,1,132,109,101,116,97,0,0,0,0,0,0,0,33,104,100,108,114,
    0,0,0,0,0,0,0,0,112,105,99,116,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,52,105,108,111,99,0,0,0,0,68,64,0,2,0,1,0,0,0,0,1,
    168,0,1,0,0,0,0,0,0,0,60,0,2,0,0,0,0,1,228,0,1,0,0,0,
    0,0,0,0,59,0,0,0,56,105,105,110,102,0,0,0,0,0,2,0,0,0,21,105,
    110,102,101,2,0,0,0,0,1,0,0,104,118,99,49,0,0,0,0,21,105,110,102,101,
    2,0,0,0,0,2,0,0,104,118,99,49,0,0,0,0,14,112,105,116,109,0,0,0,
    0,0,1,0,0,0,221,105,112,114,112,0,0,0,183,105,112,99,111,0,0,0,120,104,
    118,99,67,1,3,112,0,0,0,144,0,0,0,0,0,30,240,0,252,253,248,248,0,0,
    15,3,96,0,1,0,24,64,1,12,1,255,255,3,112,0,0,3,0,144,0,0,3,0,
    0,3,0,30,186,2,64,97,0,1,0,43,66,1,1,3,112,0,0,3,0,144,0,0,
    3,0,0,3,0,30,160,32,129,5,150,234,73,41,174,110,2,26,12,8,0,0,3,0,
    200,0,0,3,0,8,64,98,0,1,0,7,68,1,193,114,176,34,64,0,0,0,19,99,
    111,108,114,110,99,108,120,0,1,0,13,0,6,128,0,0,0,20,105,115,112,101,0,0,
    0,0,0,0,0,64,0,0,0,64,0,0,0,16,112,105,120,105,0,0,0,0,3,8,
    8,8,0,0,0,30,105,112,109,97,0,0,0,0,0,0,0,2,0,1,4,129,2,3,
    4,0,2,4,129,2,3,4,0,0,0,127,109,100,97,116,0,0,0,56,40,1,175,19,
    128,229,51,192,159,255,232,10,143,255,121,28,240,252,128,200,170,86,249,248,71,254,98,139,
    255,218,65,97,31,253,171,20,143,195,221,119,254,116,135,217,146,199,236,37,133,31,81,4,
    167,172,80,208,0,0,0,55,40,1,175,19,128,229,51,192,157,255,152,168,255,250,117,213,
    255,174,36,74,165,111,215,209,37,31,134,39,23,233,129,97,31,255,42,125,35,129,35,223,
    238,12,145,25,127,247,171,220,126,122,225,191,49,214,64,
};
Buffer Raw(std::span<const unsigned char> data) {
    const auto bytes = std::as_bytes(data);
    return {bytes.begin(), bytes.end()};
}
#endif
}
std::vector<Sample> BuiltInSamples() {
    std::vector<Sample> samples;
    const auto add = [&](std::string_view format, std::string_view name, Buffer bytes) {
        samples.push_back({std::string(format), std::string(name), std::move(bytes)});
    };
    using I = image::v1::Format;
    for (const auto& [id, format] : std::initializer_list<std::pair<std::string_view, I>>{{"png", I::png}, {"jpeg", I::jpeg},
             {"bmp", I::bmp}, {"tga", I::tga}, {"ico", I::ico}, {"tiff", I::tiff}, {"webp", I::webp}})
        add(id, "opaque-8x8", Image(format));
    add("cur", "opaque-8x8", Cursor());
#if defined(ARKEN_IMAGE_HEIF_DECODER)
    add("avif", "opaque-8x8", Image(I::avif));
    add("heic", "quadrants-64x64", Raw(std::span<const unsigned char>(heicFixture)));
    add("heic", "two-images-64x64", Raw(std::span<const unsigned char>(heicCollection)));
#endif
    // GIF89a, 2x1, two palette entries, one frame.
    add("gif", "still-2x1", Raw(std::string_view("GIF89a\2\0\1\0\x80\0\0\0\0\0\xFF\0\0,\0\0\0\0\2\0\1\0\0\2\2\x44\x0A\0;", 35)));
    add("dds", "bc1-4x4", Dds());

    // 40 ms of a 48 kHz mono square wave: a rate every built-in encoder accepts.
    audio::v1::Audio tone;
    tone.sampleRate = 48000; tone.channels = 1; tone.bitsPerSample = 16; tone.frames = 1920;
    for (std::uint32_t i = 0; i < tone.frames; ++i) tone.samples.push_back(i / 48 % 2 ? 6000 : -6000);
    const auto audioSample = [&](std::string_view id, audio::v1::EncodeResult encoded) {
        if (!encoded) throw std::runtime_error("audio sample");
        add(id, "square-48k-mono", std::move(encoded.bytes));
    };
    audioSample("wav", audio::v1::EncodeWav(tone));
    audioSample("flac", audio::v1::EncodeFlac(tone));
    audioSample("aiff", audio::v1::EncodeAiff(tone));
    audioSample("mp3", audio::v1::EncodeMp3(tone));
    audioSample("opus", audio::v1::EncodeOpus(tone));
    audioSample("vorbis", audio::v1::EncodeVorbis(tone));

    add("docx", "heading-table", Docx());
    add("rtf", "bold", Raw("{\\rtf1\\ansi{\\fonttbl{\\f0 Arial;}}\\pard Body {\\b strong}\\par}"));
    add("pptx", "one-slide", Pptx());
    add("odt", "heading", OpenDocument("text", "<text:h text:outline-level=\"1\">Title</text:h><text:p>Body</text:p>"));
    add("odp", "one-page", OpenDocument("presentation", "<draw:page draw:name=\"p1\"><draw:frame presentation:class=\"title\"><draw:text-box>"
        "<text:p>Hello</text:p></draw:text-box></draw:frame></draw:page>"));
    add("epub", "one-chapter", Epub());
    add("txt", "two-paragraphs", Raw("First paragraph.\n\nSecond paragraph.\n"));

    add("csv", "quoted", Raw("name,qty\nwidget,2\n\"a,b\",3\n"));
    add("tsv", "plain", Raw("name\tqty\nwidget\t2\n"));
    add("json", "objects", Raw("[{\"name\":\"widget\",\"qty\":2},{\"name\":\"bolt\",\"qty\":3}]\n"));
    add("xlsx", "one-sheet", Xlsx());
    add("ods", "one-sheet", OpenDocument("spreadsheet", "<table:table table:name=\"Data\"><table:table-row>"
        "<table:table-cell office:value-type=\"string\"><text:p>item</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"float\" office:value=\"7\"><text:p>7</text:p></table:table-cell></table:table-row></table:table>"));

    add("html", "page", Raw("<!DOCTYPE html>\n<html><head><title>t</title></head><body><h1>Title</h1><p>Some <b>bold</b> <a href=\"https://example.org/\">link</a>.</p></body></html>\n"));
    add("markdown", "heading", Raw("# Title\n\nSome **bold** text.\n\n- one\n- two\n"));
    add("srt", "two-cues", Raw("1\n00:00:01,000 --> 00:00:02,500\nHello, <b>world</b>.\n\n2\n00:00:03,000 --> 00:00:04,000\nTwo\n\n"));
    add("vtt", "two-cues", Raw("WEBVTT\n\n00:00:01.000 --> 00:00:02.500\nHello, <b>world</b>.\n\n00:00:03.000 --> 00:00:04.000\nTwo\n\n"));
    return samples;
}
}
