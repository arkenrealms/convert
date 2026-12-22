#include "arken_fmt_tnef_v1/src/sample_builder.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>

namespace {
namespace tnef = arken::fmt::tnef;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace document = arken::document::v1;
using namespace tnef::build;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
template <class R> void Fails(const R& result, std::string_view code, const std::string& what) {
    Check(!result && result.failure->code == code, what + ": expected " + std::string(code) + ", got "
        + (result ? "success" : result.failure->code));
}
template <class R> void Succeeds(const R& result, const std::string& what) {
    Check(bool(result), what + ": " + (result ? "" : result.failure->code + ": " + result.failure->message));
}
std::string_view AsText(const Buffer& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
std::string Get(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "";
}
// "path=content;" for every entry.
std::string Listing(const tnef::ArchiveResult& result) {
    std::string out;
    for (const auto& entry : result.value.entries) out += entry.path + "=" + std::string(AsText(entry.data)) + ";";
    return out;
}
void Holds(const tnef::ArchiveResult& result, const std::string& expected, const std::string& what) {
    Succeeds(result, what);
    Check(Listing(result) == expected, what + ": got " + Listing(result));
}
std::string BlockText(const document::Block& block) {
    std::string out;
    for (const auto& run : block.runs) out += run.link.empty() ? run.text : "[" + run.text + "](" + run.link + ")";
    for (const auto& row : block.rows)
        for (const auto& cell : row) out += "|" + (cell.empty() ? std::string() : cell.front().text);
    return out;
}
Properties One(std::uint16_t type, std::uint16_t id, const Buffer& value) { return Properties().variable(type, id, value); }
Buffer MessageObject(const Buffer& inner, unsigned char first = 7) {
    Buffer object;
    if (first == 7) for (const unsigned char byte : {7, 3, 2, 0}) object.push_back(std::byte{byte});
    else for (const unsigned char byte : {int(first), 0, 0, 0}) object.push_back(std::byte(byte));
    for (const unsigned char byte : {0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46}) object.push_back(std::byte(byte));
    object.insert(object.end(), inner.begin(), inner.end());
    return object;
}

void Attachments() {
    // Names: long property, transport name, title, 8.3 property, display name, position.
    auto result = tnef::ReadTnefArchive(Stream().attachment().title("SHORT~1.TXT").data("a")
        .attachmentProperties(One(0x1e, 0x3707, Text("long name.txt"))).bytes());
    Holds(result, "long name.txt=a;", "long file name");
    result = tnef::ReadTnefArchive(Stream().attachment().title("t.txt").attribute(2, 0x00069001, Text("transport.txt")).data("a").bytes());
    Holds(result, "transport.txt=a;", "transport name");
    result = tnef::ReadTnefArchive(Stream().attachment().data("a").title("after-data.txt").bytes());
    Holds(result, "after-data.txt=a;", "data before the name");
    result = tnef::ReadTnefArchive(Stream().attachment().title("").data("a").attachmentProperties(One(0x1f, 0x3001, Wide(u"Z\u00fcrich 1/2"))).bytes());
    Holds(result, "Z\u00fcrich 1_2=a;", "display name");
    result = tnef::ReadTnefArchive(Stream().attachment().data("a").attachment().data("b")
        .attachmentProperties(One(0x1e, 0x370e, Text("image/png"))).bytes());
    Holds(result, "attachment-1.bin=a;attachment-2.png=b;", "unnamed attachments");
    Check(Get(result.report, "attachments_named_by_position") == "2" && Get(result.report, "attachments") == "2", "name counts");
    // Unsafe and repeated names.
    result = tnef::ReadTnefArchive(Stream().attachment().title("..\\..\\up\\esc:ape.txt").data("1").attachment().title("/etc/passwd").data("2")
        .attachment().title("..").data("3").attachment().title("con.txt").data("4").attachment().title("x\x01\x7f.").data("5")
        .attachment().title("A.txt").data("6").attachment().title("a.TXT").data("7").attachment().title("a.txt").data("8")
        .attachment().title("body.txt").data("9").attachment().title(std::string(300, 'n') + ".jpeg").data("0")
        .properties(One(0x1e, 0x1000, Text("text"))).bytes());
    Holds(result, "body.txt=text;esc_ape.txt=1;passwd=2;attachment-3.bin=3;_con.txt=4;x__=5;A.txt=6;a (2).TXT=7;a (3).txt=8;body (2).txt=9;"
        + std::string(195, 'n') + ".jpeg=0;", "unsafe names");
    Check(Get(result.report, "duplicate_names_numbered") == "3", "duplicate count");
    // Data: attribute, property, by reference, none, OLE object, unknown interface.
    result = tnef::ReadTnefArchive(Stream().attachment().title("p.bin").attachmentProperties(One(0x102, 0x3701, Raw("abc"))).bytes());
    Holds(result, "p.bin=abc;", "data property");
    result = tnef::ReadTnefArchive(Stream().attachment().title("p.bin").data("old").attachmentProperties(One(0x102, 0x3701, Raw("abc"))).bytes());
    Holds(result, "p.bin=abc;", "data property beside other data");
    Check(Get(result.report, "placeholder_data_not_carried") == "1", "replaced data not reported");
    result = tnef::ReadTnefArchive(Stream().attachment().title("t").data("content").attachmentProperties(One(0x102, 0x3701, {})).bytes());
    Holds(result, "t=content;", "an empty data property must not hide the data attribute");
    // The last value of a list may lack its padding, also when it is only two bytes wide.
    auto unpadded = Properties().variable(0x1e, 0x3707, Text("n.txt")).fixed(2, 0x3710, 1, 2).bytes();
    unpadded.resize(unpadded.size() - 2);
    Holds(tnef::ReadTnefArchive(Stream().attachment().data("a").attribute(2, 0x00069005, unpadded).bytes()), "n.txt=a;", "unpadded last property");
    result = tnef::ReadTnefArchive(Stream(949).attachment().title("\xb0\xa1.txt").data("a").bytes(), {.lossy = true});
    Check(bool(result) && Get(result.report, "lossy_output") == "true", "replaced characters must mark the output lossy");
    Check(Get(tnef::ReadTnefArchive(Stream().attachment().title("t").data("a").bytes()).report, "lossy_output").empty(), "exact output marked lossy");
    result = tnef::ReadTnefArchive(Stream().attachment().title("e.txt").attachmentProperties(One(0x1e, 0x3707, Text("empty.txt"))).bytes());
    Holds(result, "empty.txt=;", "attachment without data");
    Check(Get(result.report, "attachments_without_data") == "1", "missing data not reported");
    const auto reference = Stream().attachment().title("r.txt").attachmentProperties(Properties().fixed(3, 0x3705, 2, 4).variable(0x1e, 0x3707, Text("r.txt")));
    Fails(tnef::ReadTnefArchive(reference.bytes()), "no_content", "only a reference");
    auto mixed = reference;
    result = tnef::ReadTnefArchive(mixed.attachment().title("k").data("v").bytes());
    Holds(result, "k=v;", "reference beside a file");
    Check(Get(result.report, "attachments_by_reference_not_carried") == "1", "reference not reported");
    result = tnef::ReadTnefArchive(Stream().attachment().title("sheet").attachmentProperties(Properties().fixed(3, 0x3705, 6, 4)
        .variable(0x0d, 0x3701, MessageObject(Raw("OLE"), 0x0b))).bytes());
    Holds(result, "sheet=OLE;", "OLE object");
    result = tnef::ReadTnefArchive(Stream().attachment().title("raw").attachmentProperties(One(0x0d, 0x3701, Raw("0123456789abcdefXY"))).bytes());
    Holds(result, "raw=0123456789abcdefXY;", "unknown interface");
    Fails(tnef::ReadTnefArchive(Stream().attachment().attachmentProperties(One(0x0d, 0x3701, Raw("short"))).bytes()), "truncated", "short object");
    Fails(tnef::ReadTnefArchive(Stream().attachment().title("x").bytes()), "truncated", "attachment that stops after its title");
    // Repeated attributes: the last one wins, as in tnefparse.
    result = tnef::ReadTnefArchive(Stream().attachment().title("x").data("1").data("2").bytes());
    Holds(result, "x=2;", "repeated data");
    Check(Get(result.report, "repeated_attributes_replaced") == "1", "repeated data not reported");
    // Times: FILETIME property, else the 14-byte attribute.
    result = tnef::ReadTnefArchive(Stream().attachment().title("x").data("1").attachmentProperties(Properties().fixed(0x40, 0x3008, 116444736000000000ull + 1581000000ull * 10000000, 8)).bytes());
    Check(result.value.entries[0].hasModified && result.value.entries[0].modifiedUnixSeconds == 1581000000, "FILETIME");
    Buffer date;
    for (const int part : {2020, 2, 29, 12, 34, 56, 6}) Put(date, static_cast<std::uint64_t>(part), 2);
    result = tnef::ReadTnefArchive(Stream().attachment().title("x").data("1").attribute(2, 0x00038013, date).bytes());
    Check(result.value.entries[0].modifiedUnixSeconds == 1582979696, "modification date attribute");
}
void Embedded() {
    const auto leaf = Stream().attachment().title("leaf.txt").data("leaf").bytes();
    const auto object = [](const Buffer& inner, std::string_view name) {
        return Properties().fixed(3, 0x3705, 5, 4).variable(0x1e, 0x3001, Text(name)).variable(0x0d, 0x3701, MessageObject(inner));
    };
    const auto outer = Stream().attachment().title("Untitled Attachment").data("placeholder").attachmentProperties(object(leaf, "RE: a/b")).bytes();
    auto result = tnef::ReadTnefArchive(outer);
    Holds(result, "RE_ a_b.tnef=" + std::string(AsText(leaf)) + ";", "embedded message kept");
    Check(Get(result.report, "embedded_messages") == "1" && Get(result.report, "placeholder_data_not_carried") == "1", "embedded counts");
    tnef::Options expand;
    expand.expandEmbedded = true;
    Holds(tnef::ReadTnefArchive(outer, expand), "RE_ a_b/leaf.txt=leaf;", "embedded message expanded");
    // An embedded message that cannot be read or is empty stays a file and leaves no trace.
    auto damaged = leaf;
    damaged.resize(damaged.size() - 3);
    const auto two = Stream().attachment().attachmentProperties(object(damaged, "m")).attachment().attachmentProperties(object(Stream().bytes(), "m")).bytes();
    result = tnef::ReadTnefArchive(two, expand);
    Succeeds(result, "damaged embedded message");
    Check(result.value.entries.size() == 2 && result.value.entries[0].path == "m.tnef" && result.value.entries[0].data == damaged
        && result.value.entries[1].path == "m (2).tnef" && Get(result.report, "embedded_messages_not_expanded") == "2", "damaged embedded message lost");
    // A forwarded winmail.dat is an ordinary file that can be opened too; the depth is limited.
    auto nested = leaf;
    for (int i = 0; i < 12; ++i) nested = Stream().attachment().title("winmail.dat").data(AsText(nested)).bytes();
    result = tnef::ReadTnefArchive(nested, expand);
    Succeeds(result, "deep nesting");
    std::string path;
    for (int i = 0; i < 9; ++i) path += i ? "/winmail.dat" : "winmail.dat";
    Check(result.value.entries.size() == 1 && result.value.entries[0].path == path && Get(result.report, "embedded_messages_below_depth_limit") == "1", "depth limit");
    Fails(tnef::ReadTnefArchive(Stream().attachment().attachmentProperties(object(Raw("not tnef"), "m")).bytes()), "malformed_embedded_message", "embedded message without signature");
    tnef::Limits limits;
    limits.maximumModelBytes = 10;
    Fails(tnef::ReadTnefArchive(outer, expand, limits), "model_limit", "limit inside an embedded message");
}
void TextAndProperties() {
    // Code pages.
    const auto subject = [](std::uint32_t page, std::string_view text, bool lossy = false) {
        tnef::Options options;
        options.lossy = lossy;
        return tnef::ReadTnefDocument(Stream(page).subject(text).bytes(), options);
    };
    const auto decodes = [&](std::uint32_t page, std::string_view text, const std::string& expected) {
        const auto result = subject(page, text);
        Succeeds(result, "code page " + std::to_string(page));
        Check(BlockText(result.value.blocks[0]) == expected, "code page " + std::to_string(page) + ": " + BlockText(result.value.blocks[0]));
    };
    decodes(1252, "\x80 \xe9\x93", "\u20ac \u00e9\u201c");
    decodes(0, "\xe9", "\u00e9");
    decodes(65001, "\u4e2d\U0001f600", "\u4e2d\U0001f600");
    decodes(1251, "\xcf\xf0\xe8", "\u041f\u0440\u0438");
    decodes(1250, "\xf8", "\u0159");
    decodes(28605, "\xa4", "\u20ac");
    decodes(850, "\x81", "\u00fc");
    decodes(949, "plain", "plain");
    Fails(subject(949, "\xc1\xdf"), "unsupported_code_page", "code page 949");
    Fails(subject(50220, "\x1b$B"), "unsupported_code_page", "stateful code page");
    Fails(subject(65001, "\xc0\xaf"), "invalid_text", "overlong UTF-8");
    Fails(subject(65001, "\xed\xa0\x80"), "invalid_text", "surrogate in UTF-8");
    Fails(subject(20127, "\xe9"), "invalid_text", "8-bit ASCII");
    auto lossy = subject(932, "\x83\x5c\xb1x", true);
    Succeeds(lossy, "lossy text");
    Check(BlockText(lossy.value.blocks[0]) == "\ufffd\ufffdx" && Get(lossy.report, "characters_replaced") == "2", "lossy text: " + BlockText(lossy.value.blocks[0]));
    Buffer lone;
    Put(lone, 0xd800, 2);
    Put(lone, 'x', 2);
    Fails(tnef::ReadTnefDocument(Stream().properties(One(0x1f, 0x37, lone)).bytes()), "invalid_text", "unpaired surrogate");
    lone.push_back(std::byte{0});
    Fails(tnef::ReadTnefDocument(Stream().properties(One(0x1f, 0x37, Raw("a\0b"))).bytes()), "invalid_text", "odd UTF-16");
    // Every property shape, before the one that matters.
    auto list = Properties().fixed(0x0002, 1, 7, 2).fixed(0x000b, 2, 1, 2).fixed(0x0003, 3, 7, 4).fixed(0x0004, 4, 7, 4).fixed(0x000a, 5, 7, 4)
        .fixed(0x0005, 6, 7, 8).fixed(0x0006, 7, 7, 8).fixed(0x0007, 8, 7, 8).fixed(0x0014, 9, 7, 8).fixed(0x0040, 10, 7, 8);
    list.values(0x101e, 11, {Text("one"), Text("two2"), Text("")}).values(0x101f, 12, {Wide(u"one"), Wide(u"two")}).values(0x1102, 13, {Raw("12345")})
        .multiple(0x0003, 14, {1, 2, 3}, 4).multiple(0x0002, 15, {1, 2, 3}, 2).multiple(0x0040, 16, {1, 2}, 8).values(0x1e, 17, {})
        .named(0x1e, 0x8001, u"Keywords", Text("value")).numbered(3, 0x8002, 0x8205, 9).values(0x101e, 0x0037, {Text("not the subject")})
        .variable(0x1e, 0x0037, Text("The subject"));
    const auto shapes = tnef::ReadTnefDocument(Stream().properties(list).bytes());
    Succeeds(shapes, "property shapes");
    Check(BlockText(shapes.value.blocks[0]) == "The subject" && Get(shapes.report, "message_properties_not_carried") == "20", "property shapes: "
        + Get(shapes.report, "message_properties_not_carried"));
    // One property fewer than declared, as Outlook writes at times.
    const auto fewer = tnef::ReadTnefDocument(Stream().attribute(1, 0x00069003, One(0x1e, 0x37, Text("abc")).bytes(1)).bytes());
    Succeeds(fewer, "short property list");
    Check(Get(fewer.report, "properties_declared_but_absent") == "1", "short property list not reported");
    const auto bad = [](const Properties& properties) { return tnef::ReadTnefDocument(Stream().subject("s").properties(properties).bytes()); };
    Fails(bad(Properties().fixed(0x0001, 1, 0, 4)), "unsupported_property_type", "PT_NULL");
    Fails(bad(Properties().fixed(0x0033, 1, 0, 4)), "unsupported_property_type", "unknown type");
    Fails(bad(Properties().values(0x1e, 1, {Text("a"), Text("b")})), "malformed_properties", "several values in a single-value property");
    Buffer huge;
    Put(huge, 1, 4);
    Put(huge, 0x1003, 2);
    Put(huge, 1, 2);
    Put(huge, 0xffffffff, 4);
    Fails(tnef::ReadTnefDocument(Stream().attribute(1, 0x00069003, huge).bytes()), "truncated", "absurd value count");
    huge.resize(8);
    huge[4] = std::byte{0x1e}; huge[5] = std::byte{0};
    Put(huge, 1, 4);
    Put(huge, 0xfffffff0, 4);
    Fails(tnef::ReadTnefDocument(Stream().attribute(1, 0x00069003, huge).bytes()), "truncated", "absurd string length");
    // Subject fallbacks.
    const auto prefixed = tnef::ReadTnefDocument(Stream().properties(Properties().variable(0x1e, 0x3d, Text("RE: ")).variable(0x1e, 0x0e1d, Text("Lunch"))).bytes());
    Check(BlockText(prefixed.value.blocks[0]) == "RE: Lunch", "normalized subject");
    // Recipients are parsed and counted.
    Buffer table;
    Put(table, 2, 4);
    for (int i = 0; i < 2; ++i) for (const auto byte : One(0x1e, 0x3001, Text("Anna")).bytes()) table.push_back(byte);
    const auto recipients = tnef::ReadTnefDocument(Stream().subject("s").attribute(1, 0x00069004, table).bytes());
    Check(bool(recipients) && Get(recipients.report, "recipients_not_carried") == "2", "recipients");
}
Buffer SampleRtf(const registry::Registry& formats) { // the compressed body inside the rtf-body sample
    const auto& bytes = formats.samples()[1].bytes;
    const auto at = AsText(bytes).find("LZFu") - 8;
    return Buffer(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(at + 0x31));
}
void Rtf() {
    registry::Registry formats;
    arken_fmt_tnef_register(formats);
    const auto hello = SampleRtf(formats);
    const auto expanded = tnef::DecompressRtf(hello, 1000);
    Succeeds(expanded, "MS-OXRTFCP example 1");
    Check(expanded.value == "{\\rtf1\\ansi\\ansicpg1252\\pard hello world}\r\n", "MS-OXRTFCP example 1: " + expanded.value);
    // MS-OXRTFCP example 2: references that overlap the write position.
    Buffer crossing;
    for (const int byte : {0x1a, 0, 0, 0, 0x1c, 0, 0, 0, 0x4c, 0x5a, 0x46, 0x75, 0xe2, 0xd4, 0x4b, 0x51, 0x41, 0x00, 0x04, 0x20, 0x57, 0x58, 0x59, 0x5a,
             0x0d, 0x6e, 0x7d, 0x01, 0x0e, 0xb0}) crossing.push_back(std::byte(byte));
    const auto repeated = tnef::DecompressRtf(crossing, 1000);
    Succeeds(repeated, "MS-OXRTFCP example 2");
    Check(repeated.value == "{\\rtf1 WXYZWXYZWXYZWXYZWXYZ}", "MS-OXRTFCP example 2: " + repeated.value);
    Buffer stored;
    Put(stored, 12 + 6, 4); Put(stored, 6, 4); Put(stored, std::string_view("MELA")); Put(stored, 0, 4); Put(stored, std::string_view("{\\rtf}"));
    Check(tnef::DecompressRtf(stored, 6).value == "{\\rtf}", "stored RTF");
    Fails(tnef::DecompressRtf(stored, 5), "model_limit", "stored RTF limit");
    for (std::size_t cut = 0; cut < hello.size(); ++cut) Fails(tnef::DecompressRtf(std::span(hello).first(cut), 1000), "rtf_truncated", "cut RTF");
    auto bad = hello;
    bad[20] ^= std::byte{1};
    Fails(tnef::DecompressRtf(bad, 1000), "rtf_checksum_mismatch", "damaged RTF");
    bad = hello; bad[8] = std::byte{'X'};
    Fails(tnef::DecompressRtf(bad, 1000), "rtf_unsupported", "unknown RTF compression");
    bad = hello; bad[4] = std::byte{0x2a};
    Fails(tnef::DecompressRtf(bad, 1000), "rtf_malformed", "RTF longer than declared");
    bad[4] = std::byte{0x2c};
    Fails(tnef::DecompressRtf(bad, 1000), "rtf_malformed", "RTF shorter than declared");
    bad[7] = std::byte{0x7f};
    Fails(tnef::DecompressRtf(bad, ~0ull), "rtf_malformed", "absurd RTF size");
}
void Bodies() {
    Buffer rtf;
    const std::string text = "{\\rtf1\\ansi Hello \\'e9\\par World}";
    Put(rtf, 12 + text.size(), 4); Put(rtf, text.size(), 4); Put(rtf, std::string_view("MELA")); Put(rtf, 0, 4); Put(rtf, text);
    const std::string html = "<html><head><title>no</title><style>p{}</style></head><body><!-- x --><h2>Hi &amp; bye</h2><p>one\n two<br>three "
        "<a href=\"https://example.org/?a=1&amp;b=2\">link</a>.</p><ul><li>a<li>b</ul><table><tr><td>1</td><td>2</td></tr></table><img src=x>caf\xe9 &#8364;&nbsp;5</body></html>";
    const auto all = Stream().properties(Properties().variable(0x1e, 0x1000, Text("plain \x80\r\n\r\nsecond\r\nline")).variable(0x102, 0x1013, Raw(html))
        .variable(0x102, 0x1009, rtf).fixed(3, 0x3fde, 28591, 4)).bytes();
    const auto archive = tnef::ReadTnefArchive(all);
    Holds(archive, "body.txt=plain \u20ac\r\n\r\nsecond\r\nline;body.html=" + html + ";body.rtf=" + text + ";", "all bodies");
    Check(Get(archive.report, "body_html_code_page") == "28591", "HTML code page not reported");
    const auto blocks = [](const Properties& list) {
        const auto result = tnef::ReadTnefDocument(Stream().properties(list).bytes());
        Succeeds(result, "document body");
        std::string out = Get(result.report, "body_source") + ":";
        for (const auto& block : result.value.blocks) out += std::to_string(int(block.kind)) + "/" + std::to_string(block.level) + "<" + BlockText(block) + ">";
        return out;
    };
    const auto shown = tnef::ReadTnefDocument(all);
    Check(bool(shown) && shown.value.blocks.size() == 2 && BlockText(shown.value.blocks[1]) == "second\nline", "plain body");
    auto got = blocks(One(0x102, 0x1013, Raw(html)));
    Check(got == "html:1/2<Hi & bye>0/0<one two\nthree [link](https://example.org/?a=1&b=2).>2/0<a>2/0<b>0/0<1\t2>0/0<caf\u00e9 \u20ac 5>", "HTML body: " + got);
    got = blocks(One(0x1f, 0x1013, Wide(u"<p>\u4e2d")));
    Check(got == "html:0/0<\u4e2d>", "Unicode HTML body: " + got);
    got = blocks(One(0x102, 0x1009, rtf));
    Check(got == "rtf:0/0<Hello \u00e9>0/0<World>", "RTF body: " + got);
    got = blocks(Properties().variable(0x1e, 0x1000, Text(" \r\n")).variable(0x102, 0x1009, rtf));
    Check(got.starts_with("rtf:"), "blank plain body hides the RTF body");
    const auto classic = tnef::ReadTnefArchive(Stream().attribute(1, 0x0002800c, Text("old body")).bytes());
    Holds(classic, "body.txt=old body;", "attBody");
    for (const char* fragment : {"<", "<a", "<a href=\"x", "<!--", "<p <p>", "&", "&#;", "&#x110000;x", "</", "<script>x", "x<br><br>", "<a href=q>x</a", "\t<td></td>", "<pre>\r\n\t"})
        (void)tnef::ReadTnefDocument(Stream().subject("s").properties(One(0x102, 0x1013, Raw(fragment))).bytes());
    // A link repeated over many blocks is charged each time.
    std::string many = "<a href=" + std::string(8000, 'x') + ">";
    for (int i = 0; i < 1000; ++i) many += "<p>y";
    tnef::Limits limits;
    limits.maximumModelBytes = 1'000'000;
    Fails(tnef::ReadTnefDocument(Stream().properties(One(0x102, 0x1013, Raw(many))).bytes(), {}, limits), "model_limit", "repeated link");
    // So is every run, however little text it holds.
    many.clear();
    for (int i = 0; i < 100'000; ++i) many += "<a>x";
    Fails(tnef::ReadTnefDocument(Stream().properties(One(0x102, 0x1013, Raw(many))).bytes(), {}, limits), "model_limit", "tiny runs");
    // A UTF-16LE body keeps the zero byte that ends its last character and loses only its terminator.
    auto wide = Wide(u"<p>\u4e2dz</p>\n");
    const auto utf16 = Stream().properties(Properties().variable(0x102, 0x1013, wide).fixed(3, 0x3fde, 1200, 4)).bytes();
    wide.resize(wide.size() - 2);
    Holds(tnef::ReadTnefArchive(utf16), "body.html=" + std::string(AsText(wide)) + ";", "UTF-16 HTML bytes");
    got = blocks(Properties().variable(0x102, 0x1013, wide).fixed(3, 0x3fde, 1200, 4));
    Check(got == "html:0/0<\u4e2dz>", "UTF-16 HTML body: " + got);
}
void StreamRejections() {
    const auto good = Stream().subject("s").attachment().title("x").data("y").bytes();
    auto bad = good;
    bad[0] = std::byte{0};
    Fails(tnef::ReadTnefArchive(bad), "wrong_signature", "signature");
    bad = good; bad[bad.size() - 3] = std::byte{'z'};
    Fails(tnef::ReadTnefArchive(bad), "checksum_mismatch", "checksum");
    tnef::Options options;
    options.verifyChecksums = false;
    Holds(tnef::ReadTnefArchive(bad, options), "x=z;", "unverified checksum");
    Check(Get(tnef::ReadTnefArchive(bad, options).report, "checksum_mismatches") == "1", "mismatch not reported");
    bad = good; bad.pop_back();
    Fails(tnef::ReadTnefArchive(bad), "truncated", "checksum cut");
    Holds(tnef::ReadTnefArchive(bad, options), "x=y;", "checksum cut, unverified");
    for (const char* tail : {"\n", "\r\n", "zz", "          \r\n\r\n\r\n\r\n"}) {
        bad = good;
        Put(bad, std::string_view(tail));
        const auto result = tnef::ReadTnefArchive(bad);
        Holds(result, "x=y;", "trailing bytes");
        Check(Get(result.report, "trailing_bytes_ignored") == std::to_string(std::strlen(tail)), "trailing bytes not reported");
    }
    bad = good; Put(bad, std::string_view("another attribute?"));
    Fails(tnef::ReadTnefArchive(bad), "malformed_stream", "unknown level");
    Fails(tnef::ReadTnefArchive(Stream().title("x").bytes()), "malformed_stream", "attachment attribute before the boundary");
    Fails(tnef::ReadTnefArchive(Stream().subject("only").bytes()), "no_content", "nothing to extract");
    Fails(tnef::ReadTnefDocument(Stream().bytes()), "no_content", "nothing to show");
    Fails(tnef::ReadTnefDocument(Stream(1252, false).bytes()), "no_content", "bare header");
    Buffer version;
    Put(version, 0x00020000, 4);
    Fails(tnef::ReadTnefArchive(Stream(1252, false).attribute(1, 0x00089006, version).bytes()), "unsupported_version", "version");
    tnef::Limits limits;
    limits.maximumSourceBytes = good.size();
    Succeeds(tnef::ReadTnefArchive(good, {}, limits), "source limit boundary");
    --limits.maximumSourceBytes;
    Fails(tnef::ReadTnefArchive(good, {}, limits), "source_limit", "source limit");
    Fails(tnef::ReadTnefDocument(good, {}, limits), "source_limit", "source limit, document");
    limits = {}; limits.maximumModelBytes = 2; // "x" and "y"
    Succeeds(tnef::ReadTnefArchive(good, {}, limits), "model limit boundary");
    limits.maximumModelBytes = 1;
    Fails(tnef::ReadTnefArchive(good, {}, limits), "model_limit", "model limit");
    limits = {}; limits.maximumItems = 6; // version, code page, subject and three attachment attributes
    Succeeds(tnef::ReadTnefArchive(good, {}, limits), "item limit boundary");
    limits.maximumItems = 5;
    Fails(tnef::ReadTnefArchive(good, {}, limits), "item_limit", "item limit");
}
std::string Plist(const std::string& inner) { return "<?xml version=\"1.0\"?>\n<plist version=\"1.0\"><dict>" + inner + "</dict></plist>\n"; }
Buffer Emlx(const std::string& mail, const std::string& list) { return Raw(std::to_string(mail.size()) + "\n" + mail + list); }
void AppleMail() {
    const std::string mail = "Subject: x\nX-Apple-Content-Length: 12\nx-apple-content-length:3\n\nbody\n";
    const auto list = Plist("<key>flags</key><integer>" + std::to_string((1ull << 33) | (1 << 25) | (5 << 10) | (1 << 4) | 1) + "</integer>"
        "<key>date-received</key><real>1.5</real><key>a&amp;b</key><dict><key>q</key><array><true/><string/></array></dict><key>e</key><array/><!-- c -->");
    auto result = tnef::ReadEmlx(Emlx(mail, list));
    Holds(result, "message.eml=" + mail + ";metadata.plist=" + list + ";", "emlx");
    Check(Get(result.report, "flag_read") == "true" && Get(result.report, "flag_answered") == "false" && Get(result.report, "flag_flagged") == "true"
        && Get(result.report, "flag_attachment_count") == "5" && Get(result.report, "flag_not_junk") == "true"
        && Get(result.report, "parts_stored_outside_the_message") == "2" && Get(result.report, "property_list_values") == "4", "emlx report");
    Check(!result.value.entries[0].hasModified, "a fractional date is not taken");
    std::string repeated;
    for (int i = 0; i < 1000; ++i) repeated += "<key>flags</key><integer>" + std::to_string(i) + "</integer>";
    result = tnef::ReadEmlx(Emlx(mail, Plist(repeated)));
    Check(bool(result) && result.report.size() < 20 && Get(result.report, "flags") == "999", "repeated keys are reported once, with the last value");
    Check(tnef::LooksLikeEmlx(Emlx(mail, list)), "emlx sniff");
    Succeeds(tnef::ReadEmlx(Raw("  " + std::to_string(mail.size()) + "  \r\n" + mail + "\n" + list)), "padded size line");
    const auto rejected = [&](const Buffer& bytes, std::string_view code, const std::string& what) { Fails(tnef::ReadEmlx(bytes), code, what); };
    rejected(Raw("Subject: x\n\nbody"), "missing_byte_count", "plain mail");
    rejected(Raw("9999999999999999999999\nA: b"), "missing_byte_count", "absurd size");
    rejected(Raw("999\n" + mail), "truncated", "message shorter than its size");
    rejected(Emlx(mail, ""), "truncated", "missing property list");
    rejected(Emlx(mail, "bplist00"), "unsupported_property_list", "binary property list");
    rejected(Emlx("", list), "invalid_message", "empty message");
    rejected(Emlx("no header here\n", list), "invalid_message", "no header");
    for (const char* inner : {"<key>a</key>", "<string>x</string>", "<key>a</key><key>b</key>", "<key>a</key><string>x</integer>", "<key>a</key><string>&x;</string>",
             "<key>a</key><custom/>", "text", "<key>a</key><true>", "</dict><dict>", "<key>a</key><string>&#0;</string>", "<key>a</key><string>\xff</string>"})
        rejected(Emlx(mail, Plist(inner)), "invalid_property_list", inner);
    rejected(Emlx(mail, "<!DOCTYPE plist [<!ENTITY a \"b\">]>" + Plist("")), "invalid_property_list", "internal subset");
    rejected(Emlx(mail, Plist("") + "tail"), "invalid_property_list", "text after the property list");
    std::string deep = "<key>a</key>";
    for (int i = 0; i < 70; ++i) deep += "<array>";
    rejected(Emlx(mail, Plist(deep)), "depth_limit", "deep property list");
    tnef::Limits limits;
    limits.maximumModelBytes = mail.size() + list.size();
    Succeeds(tnef::ReadEmlx(Emlx(mail, list), limits), "emlx model limit boundary");
    --limits.maximumModelBytes;
    Fails(tnef::ReadEmlx(Emlx(mail, list), limits), "model_limit", "emlx model limit");
    limits = {}; limits.maximumItems = 1;
    Fails(tnef::ReadEmlx(Emlx(mail, list), limits), "item_limit", "emlx item limit");
}

// A result that is accepted must satisfy the archive model's path rules.
void ValidArchive(const tnef::ArchiveResult& result) {
    std::set<std::string> paths;
    for (const auto& entry : result.value.entries) {
        const auto& path = entry.path;
        Check(!path.empty() && path.front() != '/' && path.back() != '/' && path.find("//") == std::string::npos && path.find('\\') == std::string::npos
            && ("/" + path + "/").find("/../") == std::string::npos && ("/" + path + "/").find("/./") == std::string::npos && paths.insert(path).second, "invalid path " + path);
        for (const char c : path) Check(static_cast<unsigned char>(c) >= 0x20 && c != 0x7f, "control character in a path");
    }
    if (!result) Check(result.value.entries.empty() && !result.failure->code.empty() && !result.failure->message.empty(), "partial failure");
    else Check(!result.value.entries.empty(), "empty success");
}
void Exercise(tnef::Bytes bytes) {
    tnef::Options lenient;
    lenient.lossy = lenient.expandEmbedded = true;
    lenient.verifyChecksums = false;
    ValidArchive(tnef::ReadTnefArchive(bytes));
    ValidArchive(tnef::ReadTnefArchive(bytes, lenient));
    ValidArchive(tnef::ReadEmlx(bytes));
    const auto document = tnef::ReadTnefDocument(bytes, lenient);
    Check(document ? !document.value.blocks.empty() : document.value.blocks.empty(), "partial document");
}
void Robustness() {
    registry::Registry formats;
    arken_fmt_tnef_register(formats);
    std::uint32_t seed = 2463534242u;
    const auto random = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    for (const auto& sample : formats.samples()) {
        const auto& bytes = sample.bytes;
        const bool apple = sample.format == "emlx";
        // Every prefix. A TNEF stream has no end mark, so a cut between attributes is a shorter message.
        std::set<std::size_t> boundaries;
        for (std::size_t at = 6; !apple && at < bytes.size();) {
            boundaries.insert(at);
            const auto byte = [&](std::size_t i) { return std::to_integer<std::size_t>(bytes[at + i]); };
            at += 11 + (byte(5) | (byte(6) << 8) | (byte(7) << 16));
        }
        const auto end = apple ? bytes.size() - 1 : bytes.size(); // the last line end of an .emlx is optional
        for (std::size_t cut = 0; cut < end; ++cut) {
            const auto part = std::span(bytes).first(cut);
            Exercise(part);
            const auto archive = apple ? tnef::ReadEmlx(part) : tnef::ReadTnefArchive(part);
            if (!boundaries.contains(cut)) Check(!archive, sample.name + ": prefix of " + std::to_string(cut) + " bytes accepted");
            if (!apple && !boundaries.contains(cut)) Check(!tnef::ReadTnefDocument(part), sample.name + ": prefix accepted as a document");
        }
        for (int round = 0; round < 20000; ++round) {
            auto changed = bytes;
            for (auto edits = 1 + random() % 4; edits > 0; --edits) {
                const auto at = random() % changed.size();
                switch (random() % 5) {
                    case 0: changed[at] = std::byte(random() & 0xff); break;
                    case 1: changed[at] ^= std::byte(1u << (random() % 8)); break;
                    case 2: changed[at] = std::byte{0xff}; break;
                    case 3: changed.erase(changed.begin() + static_cast<std::ptrdiff_t>(at)); break;
                    default: changed.insert(changed.begin() + static_cast<std::ptrdiff_t>(at), std::byte(random() & 0xff)); break;
                }
                if (changed.empty()) changed.push_back(std::byte{0});
            }
            Exercise(changed);
            if (sample.name == "rtf-body") (void)tnef::DecompressRtf(std::span(changed).subspan(std::min<std::size_t>(changed.size(), 72)), 1 << 20);
        }
    }
}
void RegistryRoutes() {
    registry::Registry formats;
    arken_fmt_tnef_register(formats);
    Check(formats.format("tnef") && formats.format("emlx") && formats.formatForFileName("Message.EMLX") == formats.format("emlx"), "format lookup");
    Check(!formats.formatForFileName("winmail.dat"), ".dat must not be claimed");
    // Probe encoders stand in for the archive and document writers of other capsules.
    formats.addFormat({"files", "Files", "archive", {"files"}, "text/plain", {}});
    formats.addFormat({"blocks", "Blocks", "document", {"blocks"}, "text/plain", {}});
    registry::Encoder files;
    files.format = "files"; files.model = "archive";
    files.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const auto& entry : registry::ModelAs<models::Archive>(model).entries) Put(out.bytes, entry.path + "=" + std::string(AsText(entry.data)) + ";");
        return out;
    };
    formats.addEncoder(std::move(files));
    registry::Encoder blocks;
    blocks.format = "blocks"; blocks.model = "document";
    blocks.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const auto& block : registry::ModelAs<document::Document>(model).blocks) Put(out.bytes, BlockText(block) + ";");
        return out;
    };
    formats.addEncoder(std::move(blocks));
    Check(formats.samples().size() == 3, "sample count");
    for (const auto& sample : formats.samples()) {
        Check(formats.format(sample.format)->sniff(sample.bytes), "sniff rejected its own sample");
        for (const auto& other : {"tnef", "emlx"}) Check((sample.format == other) == formats.format(other)->sniff(sample.bytes), "sniffers overlap");
        const auto first = formats.convert(sample.format, "files", sample.bytes);
        Succeeds(first, sample.name);
        Check(first.route == "decode:archive:encode" && formats.convert(sample.format, "files", sample.bytes).bytes == first.bytes, "conversion is not deterministic");
    }
    const auto& message = formats.samples()[0].bytes;
    const auto shown = formats.convert("tnef", "blocks", message);
    Succeeds(shown, "document route");
    Check(AsText(shown.bytes).starts_with("Family photos \u2013 June;|Attachment|Bytes|Type|Grandma's note.txt|19|text/plain|Inner message|"), "document: " + std::string(AsText(shown.bytes)));
    Check(AsText(shown.bytes).ends_with("|embedded message;Hello,;The photos are attached.;"), "document: " + std::string(AsText(shown.bytes)));
    registry::Options options;
    options.set("expand_embedded", "true");
    const auto expanded = formats.convert("tnef", "files", message, options);
    Check(AsText(expanded.bytes).ends_with("Inner message/inner.txt=inside\n;"), "expand option");
    Fails(formats.convert("tnef", "blocks", message, options), "invalid_options", "expand_embedded on a document");
    options.set("expand_embedded", "maybe");
    Fails(formats.convert("tnef", "files", message, options), "invalid_options", "malformed option");
    registry::Limits limits;
    limits.maximumSourceBytes = 8;
    Fails(formats.convert("tnef", "files", message, {}, limits), "source_limit", "registry source limit");
}

// Oracle support (tests/oracle.py): writes the entries, or the block text, of one file to standard output.
int Extract(const char* mode, const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto bytes = std::as_bytes(std::span(content));
    const auto print = [](const registry::Report& report) {
        for (const auto& [name, value] : report) std::fprintf(stderr, "%s=%s\n", name.c_str(), value.c_str());
    };
    const std::string selected = mode;
    tnef::Options options;
    options.lossy = selected.find("lossy") != std::string::npos;
    options.verifyChecksums = selected.find("unchecked") == std::string::npos;
    options.expandEmbedded = selected.find("expand") != std::string::npos;
    if (selected.find("document") != std::string::npos) {
        const auto result = tnef::ReadTnefDocument(bytes, options);
        if (!result) return std::fprintf(stderr, "failure=%s\n", result.failure->code.c_str()), 3;
        for (const auto& block : result.value.blocks) std::printf("%d/%d %s\n", int(block.kind), int(block.level), BlockText(block).c_str());
        return print(result.report), 0;
    }
    const auto result = tnef::LooksLikeTnef(bytes) ? tnef::ReadTnefArchive(bytes, options) : tnef::ReadEmlx(bytes);
    if (!result) return std::fprintf(stderr, "failure=%s\n", result.failure->code.c_str()), 3;
    for (const auto& entry : result.value.entries) {
        std::printf("%zu %zu\n", entry.path.size(), entry.data.size());
        std::fwrite(entry.path.data(), 1, entry.path.size(), stdout);
        if (!entry.data.empty()) std::fwrite(entry.data.data(), 1, entry.data.size(), stdout);
    }
    return print(result.report), 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) return std::printf("%s\n", std::string(tnef::revision).c_str()), 0;
    if (argc == 4 && !std::strcmp(argv[1], "--extract")) return Extract(argv[2], argv[3]);
    try {
        Attachments();
        Embedded();
        TextAndProperties();
        Rtf();
        Bodies();
        StreamRejections();
        AppleMail();
        RegistryRoutes();
        Robustness();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("TNEF and Apple Mail format checks passed: %u\n", checks);
    return 0;
}
