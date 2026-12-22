#include "arken_fmt_msg_v1/src/builder.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
using namespace std::string_literals;
namespace msg = arken::fmt::msg;
namespace cfb = arken::fmt::cfb;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using msg::detail::Builder;
using File = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Equal(const std::string& got, const std::string& want, const std::string& what) {
    Check(got == want, what + ": got \"" + got + "\", expected \"" + want + "\"");
}
std::string ReportValue(const msg::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "(absent)";
}
// Compact rendering of a document: H1|text, P|text, L0|, Q|, C|, --- and T|cell;cell/cell;cell
std::string Flat(const doc::Document& document) {
    std::string out;
    const auto runs = [](const std::vector<doc::Run>& list) {
        std::string text;
        for (const auto& run : list) {
            if (run.bold) text += "*";
            if (run.italic) text += "_";
            text += run.text;
            if (run.italic) text += "_";
            if (run.bold) text += "*";
            if (!run.link.empty()) text += "(" + run.link + ")";
        }
        return text;
    };
    for (const auto& block : document.blocks) {
        if (!out.empty()) out += "\n";
        switch (block.kind) {
        case doc::BlockKind::heading: out += "H" + std::to_string(block.level) + "|" + runs(block.runs); break;
        case doc::BlockKind::list_item: out += (block.ordered ? "O" : "L") + std::to_string(block.level) + "|" + runs(block.runs); break;
        case doc::BlockKind::block_quote: out += "Q|" + runs(block.runs); break;
        case doc::BlockKind::code_block: out += "C|" + runs(block.runs); break;
        case doc::BlockKind::thematic_break: out += "---"; break;
        case doc::BlockKind::paragraph: out += "P|" + runs(block.runs); break;
        case doc::BlockKind::table:
            out += "T|";
            for (std::size_t r = 0; r < block.rows.size(); ++r) {
                if (r) out += "/";
                for (std::size_t c = 0; c < block.rows[r].size(); ++c) out += (c ? ";" : "") + runs(block.rows[r][c]);
            }
            break;
        }
    }
    return out;
}
std::string Render(const File& file, msg::BodyChoice body = msg::BodyChoice::automatic) {
    const auto result = msg::ToDocument(file, {body});
    Check(bool(result), "document rejected: " + (result.failure ? result.failure->code : ""));
    return Flat(result.document);
}
std::string DocumentCode(msg::Bytes file, const msg::DocumentOptions& options = {}, const msg::Limits& limits = {}) {
    const auto result = msg::ToDocument(file, options, limits);
    return result.failure ? result.failure->code : "";
}
std::string ArchiveCode(msg::Bytes file, const msg::Limits& limits = {}) {
    const auto result = msg::ToArchive(file, {}, limits);
    return result.failure ? result.failure->code : "";
}
std::string Text(const std::vector<std::byte>& bytes) { return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()); }
const std::vector<std::byte>* Find(const msg::ArchiveResult& result, std::string_view path) {
    for (const auto& entry : result.archive.entries)
        if (entry.path == path) return &entry.data;
    return nullptr;
}
std::string Le32(std::uint32_t value) {
    std::string out;
    for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<char>(value >> (8 * i) & 0xff));
    return out;
}
std::string Mela(const std::string& rtf) {
    return Le32(static_cast<std::uint32_t>(rtf.size() + 12)) + Le32(static_cast<std::uint32_t>(rtf.size())) + "MELA" + Le32(0) + rtf;
}

void Headers() {
    Builder out;
    out.unicode(0x0037, u"\u0001\u0005RE:  a\r\nsubject\u0000");
    out.unicode(0x0c1a, u"Ada").unicode(0x0c1f, u"/O=X/CN=ADA").unicode(0x5d01, u"ada@example.com");
    out.unicode(0x0042, u"Boss").unicode(0x0065, u"boss@example.com");
    out.unicode(0x0e04, u"Bo; dee@example.com").unicode(0x0e03, u"Cy; Missing Person").unicode(0x0e02, u"Eve");
    out.fixed(0x00390040, 128281732370000000ull);
    out.recipient(0, 1, u"Bo", u"bo@example.com");
    out.recipient(1, 0x10000001, u"'dee@example.com'", u"dee@example.com");
    out.recipient(2, 2, u"Cy", u"cy@example.com");
    out.unicode(0x1000, u"one\r\ntwo\r\n \r\n\r\nthree\u0007\v\U0001f600\u0000");
    Equal(Render(out.build()),
        "H1|RE: a subject\nT|From;Ada <ada@example.com>/On behalf of;Boss <boss@example.com>/To;Bo <bo@example.com>; dee@example.com/"
        "Cc;Cy; Missing Person/Bcc;Eve/Date;2007-07-06T05:27:17Z\nP|one\ntwo\nP|three\n\xF0\x9F\x98\x80", "header table");
    {
        // Address fallbacks: representing sender, directory name only, transport headers.
        Builder b;
        b.unicode(0x0042, u"Boss").unicode(0x0065, u"boss@example.com").unicode(0x003d, u"FW: ").unicode(0x0e1d, u"plan");
        Equal(Render(b.build()), "H1|FW: plan\nT|From;Boss <boss@example.com>", "representing sender");
        Builder c;
        c.unicode(0x0c1f, u"/O=X/CN=ADA");
        Equal(Render(c.build()), "T|From;/O=X/CN=ADA", "directory name");
        Builder d;
        d.unicode(0x007d, u"Received: x\r\nSubject: =?utf-8?Q?caf=C3=A9?=\r\n =?ISO-8859-1?B?6fg=?= end\r\nFrom: \"Ada\"\r\n <ada@example.com>\r\n"
                          u"To: bo@example.com\r\nCC: cy@example.com\r\nDate: Fri, 6 Jul 2007 01:27:17 -0400\r\n");
        Equal(Render(d.build()), "H1|caf\xC3\xA9\xC3\xA9\xC3\xB8 end\nT|From;\"Ada\" <ada@example.com>/To;bo@example.com/Cc;cy@example.com/"
                                 "Date;2007-07-06T05:27:17Z", "transport headers");
    }
    const auto date = [](std::u16string header, std::uint64_t submit, std::uint64_t delivery) {
        Builder b;
        b.unicode(0x0037, u"s").fixed(0x00390040, submit).fixed(0x0e060040, delivery);
        b.unicode(0x007d, u"Date: " + header + u"\r\n");
        const auto text = Render(b.build());
        const auto at = text.find("Date;");
        return at == text.npos ? std::string() : text.substr(at + 5);
    };
    constexpr std::uint64_t none = 0x0cb34557a3dd4000ull;
    Equal(date(u"29 Feb 2000 23:59:60 +0100", 0, 0), "2000-02-29T23:00:00Z", "leap second and day");
    Equal(date(u"1 Jan 99 00:00 PST", none, 0), "1999-01-01T08:00:00Z", "two-digit year");
    Equal(date(u"29 Feb 2001 10:00:00 GMT", 0, 0), "29 Feb 2001 10:00:00 GMT", "impossible date kept as text");
    Equal(date(u"nonsense", 0, 116444736000000000ull), "1970-01-01T00:00:00Z", "delivery time");
    Equal(date(u"", 116444735990000000ull, 0), "1969-12-31T23:59:59Z", "before 1970");
    Equal(date(u"", 1, 0), "1601-01-01T00:00:00Z", "first FILETIME");
    Equal(date(u"", none, none), "", "no date");
}

void Details() {
    // __nameid_version1.0: the property sets, then {name, set index << 1, number} for each property.
    const auto item = [](std::u16string_view name, unsigned char set, std::initializer_list<std::uint32_t> properties) {
        Builder b;
        b.unicode(0x001a, name).unicode(0x0037, u"x");
        const auto storage = b.storage("__nameid_version1.0", 0, 0);
        std::string guid = "????\0\0\0\0\xc0\0\0\0\0\0\0\x46"s;
        guid.replace(0, 4, std::string{static_cast<char>(set), 0x20, 0x06, 0});
        std::string entries;
        unsigned number = 0;
        for (const auto property : properties) entries += Le32(property) + Le32(number++ << 16 | 3u << 1);
        entries += Le32(8) + Le32(7u); // a string-named entry is skipped
        b.stream("__substg1.0_00020102", Builder::Raw(guid), storage);
        b.stream("__substg1.0_00030102", Builder::Raw(entries), storage);
        return b;
    };
    auto meeting = item(u"IPM.Appointment", 2, {0x8208, 0x820d, 0x820e});
    meeting.unicode(0x8000, u"Room 1").fixed(0x80010040, 116444736000000000ull).fixed(0x80020040, 116444772000000000ull);
    Equal(Render(meeting.build()), "H1|x\nT|Start;1970-01-01T00:00:00Z/End;1970-01-01T01:00:00Z/Location;Room 1", "appointment");
    auto contact = item(u"IPM.Contact", 4, {0x8083});
    contact.unicode(0x8000, u"a@example.com").unicode(0x3a16, u"Acme");
    Equal(Render(contact.build()), "H1|x\nT|Company;Acme/E-mail;a@example.com", "contact");
    auto note = item(u"IPM.Note", 2, {0x8208});
    note.unicode(0x8000, u"Room 1");
    Equal(Render(note.build()), "H1|x", "a plain message shows no appointment fields");
}

void CodePages() {
    const auto body = [](std::uint32_t page, std::string_view text, std::uint32_t id = 0x3ffd) {
        Builder b;
        b.fixed(id << 16 | 3, page).ansi(0x1000, text);
        const auto result = msg::ToDocument(b.build());
        return result ? Flat(result.document) + "|" + ReportValue(result.report, "characters_replaced") : result.failure->code;
    };
    Equal(body(1252, "\x80\xe9\x81"), "P|\xE2\x82\xAC\xC3\xA9\xEF\xBF\xBD|1", "cp1252");
    Equal(body(1049, "\xcf\xf0", 0x3ff1), "P|\xD0\x9F\xD1\x80|0", "locale");
    Equal(body(20866, "\xf0"), "P|\xD0\x9F|0", "koi8-r");
    Equal(body(932, "\x93\xfa\x96\x7b\x83\x41\xb1"), "P|\xE6\x97\xA5\xE6\x9C\xAC\xE3\x82\xA2\xEF\xBD\xB1|0", "cp932");
    Equal(body(51932, "\xc6\xfc\xcb\xdc\xa5\xa2\x8e\xb1"), "P|\xE6\x97\xA5\xE6\x9C\xAC\xE3\x82\xA2\xEF\xBD\xB1|0", "euc-jp");
    Equal(body(50220, "\x1b$BF|K\\%\"\x1b(Bok"), "P|\xE6\x97\xA5\xE6\x9C\xAC\xE3\x82\xA2ok|0", "iso-2022-jp");
    Equal(body(936, "\xd6\xd0\xce\xc4\x80"), "P|\xE4\xB8\xAD\xE6\x96\x87\xE2\x82\xAC|0", "cp936");
    Equal(body(54936, "\x94\x39\xfc\x36"), "P|\xF0\x9F\x98\x80|0", "gb18030 four-byte");
    Equal(body(949, "\xc7\xd1\xb1\xdb"), "P|\xED\x95\x9C\xEA\xB8\x80|0", "cp949");
    Equal(body(950, "\xa4\xa4\xa4\xe5"), "P|\xE4\xB8\xAD\xE6\x96\x87|0", "cp950");
    Equal(body(950, "\xa4<"), "P|\xEF\xBF\xBD<|1", "broken pair keeps ASCII");
    Equal(body(65001, "\xe4\xb8\xad\xe4\xb8"), "P|\xE4\xB8\xAD\xEF\xBF\xBD\xEF\xBF\xBD|2", "utf-8");
    Equal(body(37, "plain"), "P|plain|0", "unknown page, ASCII text");
    Equal(body(37, "\x81"), "unsupported_code_page", "unknown page");
    Equal(body(65000, "a+AGE-"), "unsupported_code_page", "utf-7");
}

// Properties that are listed or counted but cannot be shown.
void Losses() {
    const auto listed = [](std::uint32_t tag, std::uint64_t size, bool plain = false) {
        Builder b;
        b.unicode(0x0e1d, u"x").fixed(tag, size);
        if (plain) b.unicode(0x1000, u"text");
        const auto file = b.build();
        const auto code = DocumentCode(file);
        Equal(ArchiveCode(file), code, "archive and document disagree");
        return code;
    };
    for (const std::uint32_t tag : {0x1000001fu, 0x1000001eu, 0x10130102u, 0x10090102u, 0x0037001fu}) {
        Equal(listed(tag, 40), "corrupt_property", "lost stream");
        Equal(listed(tag, tag & 1 ? 2 : tag & 4 ? 1 : 0), "", "listed as empty");
    }
    Equal(listed(0x10130102, 40, true), "", "lost body that is not needed");
    for (const std::uint32_t tag : {0x37010102u, 0x3701000du}) {
        Builder b;
        b.unicode(0x0037, u"x").fixed(tag, 40, b.attachment(0, tag & 1 ? 5 : 1, u"a.bin"));
        Equal(DocumentCode(b.build()), "corrupt_property", "lost attachment");
    }
    {
        Builder b;
        b.unicode(0x0037, u"x").recipient(0, 0, u"Origin", u"o@example.com");
        b.recipient(1, 1, u"Bo", u"bo@example.com");
        const auto result = msg::ToDocument(b.build());
        Equal(ReportValue(result.report, "recipients_not_shown"), "1", "originator");
    }
    {
        // Three names for one property number: it is still one property.
        Builder b;
        b.unicode(0x001a, u"IPM.Contact");
        const auto storage = b.storage("__nameid_version1.0", 0, 0);
        std::string entries;
        for (const std::uint32_t name : {0x8083u, 0x8093u, 0x80a3u}) entries += Le32(name) + Le32(3u << 1);
        b.stream("__substg1.0_00020102", Builder::Raw("\x04\x20\x06\0\0\0\0\0\xc0\0\0\0\0\0\0\x46"s), storage);
        b.stream("__substg1.0_00030102", Builder::Raw(entries), storage);
        b.unicode(0x8000, u"a@example.com");
        const auto result = msg::ToDocument(b.build());
        Equal(ReportValue(result.report, "properties_not_carried"), "0", "shared property number");
    }
    {
        Builder b;
        b.fixed(0x3fde0003, 65001).property(0x10130102, Builder::Raw("<p><a href='http://x/'>here</a> <a href='http://y/'>http://y/</a></p>"));
        const auto result = msg::ToArchive(b.build());
        Equal(Text(*Find(result, "body.txt")), "here http://y/\n", "link text");
        Equal(ReportValue(result.report, "body_links_dropped"), "1", "links counted");
    }
}

void Html() {
    const auto html = [](std::string_view text, std::uint32_t page = 65001) {
        Builder b;
        b.fixed(0x3fde0003, page).property(0x10130102, Builder::Raw(text));
        return Render(b.build(), msg::BodyChoice::html);
    };
    Equal(html("<html><head><title>x</title><style>p{}</style></head><body><!-- c --><p>a <b>b</b>\n <i>c</i>&nbsp;&amp;&eacute;&#x41;&#128;</p>"
               "<p>&nbsp;</p><div>l1<br>l2</div><a href='http://x/?a=1&amp;b'>link</a><script>if(a<b){}</script></body>"),
        "P|a *b* _c_ &\xC3\xA9" "A\xE2\x82\xAC\nP|l1\nl2\nP|link(http://x/?a=1&b)", "inline html");
    Equal(html("<h2>T</h2><ul><li>a<ul><li>b</ul><li>c</ul><ol><li><p>d</p></ol><blockquote>q</blockquote><hr><pre>\n x\n  y\n</pre>1 < 2"),
        "H2|T\nL0|a\nL1|b\nL0|c\nO0|d\nQ|q\n---\nC| x\n  y\nP|1 < 2", "block html");
    {
        // GB 18030 writes the euro sign as A2 E3, code page 936 as 80.
        Builder b;
        b.fixed(0x3ffd0003, 54936).ansi(0x0037, "\xa2\xe3\x80");
        Equal(Render(b.build()), "H1|\xE2\x82\xAC\xE2\x82\xAC", "GB 18030 euro sign");
    }
    Equal(html("<p hidden>x<b>y</b><p>a<div><p style='display:none'>z</div>b<noscript>c</noscript>"), "P|a\nP|bc", "hidden paragraph without an end tag");
    Equal(html("<table><tr><th>h<th>i<tr><td><p>1</p><p>2</p><td>3</table>"), "T|h;i/1\n2;3", "data table");
    Equal(html("<table><tr><td><table><tr><td>a<td>b<tr><td>c<td>d</table></td><td>e</td></tr></table>f"), "T|a;b/c;d\nP|e\nP|f", "nested table");
    Equal(html("<p style='x; Display : none'>secret<b>s</b><p>in</p></p>seen<img alt=pic><img src=x>"), "P|in\nP|seenpic", "hidden");
    Equal(html("<div hidden>secret<p>in</p><div>x</div>y</div>seen"), "P|seen", "hidden block");
    Equal(html("<meta charset=\"utf-8\">\xc3\xa9", 1252), "P|\xC3\xA9", "markup overrides legacy page for UTF-8");
    Equal(html("\xcf\xf0", 1251), "P|\xD0\x9F\xD1\x80", "internet code page");
    Equal(html("<p>a</p><unclosed attr=\"x"), "P|a", "unterminated tag");
    std::string deep;
    for (int i = 0; i < 20000; ++i) deep += "<table><tr><td><ul><li><blockquote><b>";
    Equal(html(deep + "x"), "L8|*x*", "deep nesting");
}

void HtmlAsText() {
    Builder b;
    b.fixed(0x3ffd0003, 1251).fixed(0x3fde0003, 65001).ansi(0x1013, "<p>\xc3\xa9");
    Equal(Render(b.build()), "P|\xC3\xA9", "8-bit HTML string uses the internet code page");
}

void Rtf() {
    // [MS-OXRTFCP] examples 1 and 2.
    constexpr unsigned char one[] = {0x2d, 0, 0, 0, 0x2b, 0, 0, 0, 0x4c, 0x5a, 0x46, 0x75, 0xf1, 0xc5, 0xc7, 0xa7, 0x03, 0, 0x0a, 0, 0x72, 0x63, 0x70, 0x67,
        0x31, 0x32, 0x35, 0x42, 0x32, 0x0a, 0xf3, 0x20, 0x68, 0x65, 0x6c, 0x09, 0, 0x20, 0x62, 0x77, 0x05, 0xb0, 0x6c, 0x64, 0x7d, 0x0a, 0x80, 0x0f, 0xa0};
    constexpr unsigned char two[] = {0x1a, 0, 0, 0, 0x1c, 0, 0, 0, 0x4c, 0x5a, 0x46, 0x75, 0xe2, 0xd4, 0x4b, 0x51, 0x41, 0, 0x04, 0x20, 0x57, 0x58, 0x59, 0x5a,
        0x0d, 0x6e, 0x7d, 0x01, 0x0e, 0xb0};
    const auto bytes = std::as_bytes(std::span(one));
    Equal(msg::DecompressRtf(bytes, 4096).text, "{\\rtf1\\ansi\\ansicpg1252\\pard hello world}\r\n", "LZFu example 1");
    Equal(msg::DecompressRtf(std::as_bytes(std::span(two)), 4096).text, "{\\rtf1 WXYZWXYZWXYZWXYZWXYZ}", "LZFu example 2");
    Check(bool(msg::DecompressRtf(bytes, 43)) && msg::DecompressRtf(bytes, 42).failure->code == "model_limit", "RTF limit");
    for (std::size_t cut = 0; cut < bytes.size(); ++cut) Check(!msg::DecompressRtf(bytes.first(cut), 4096), "truncated RTF accepted");
    for (std::size_t i = 0; i < bytes.size() * 8; ++i) {
        File bad(bytes.begin(), bytes.end());
        bad[i / 8] ^= std::byte{static_cast<unsigned char>(1u << (i % 8))};
        const auto result = msg::DecompressRtf(bad, 4096);
        Check(!result, "damaged RTF accepted, bit " + std::to_string(i));
    }
    const auto rtf = [](const std::string& text) {
        Builder b;
        b.property(0x10090102, Builder::Raw(Mela(text)));
        return Render(b.build());
    };
    Equal(rtf("{\\rtf1\\ansi\\ansicpg1252{\\fonttbl{\\f0\\fcharset0 Arial;}{\\f1\\fcharset204 Cyr;}{\\f2\\fcharset128 Jp;}}{\\colortbl;\\red0;}"
              "{\\*\\generator x;}{\\info{\\title t}}\\f0 caf\\'e9 \\f1\\'cf\\'f0 \\f2\\'93\\'fa\\'96{\\f0 !}\\par\\par "
              "\\uc1\\u8364 ?\\u-10179 ?\\u-8704 ?\\uc2\\u233 ab.\\{\\}\\\\\\tab\\emdash{\\pict 00ff}{\\*\\x \\bin3 }}}}"
              "{\\field{\\*\\fldinst HYPERLINK \"u\"}{\\fldrslt shown}}}trailer"),
        "P|caf\xC3\xA9 \xD0\x9F\xD1\x80 \xE6\x97\xA5\xEF\xBF\xBD!\nP|\xE2\x82\xAC\xF0\x9F\x98\x80\xC3\xA9.{}\\\t\xE2\x80\x94shown", "RTF text");
    Equal(rtf("{\\rtf1\\ansi\\ansicpg1252\\fromhtml1 \\deff0{\\*\\htmltag64 <p>}\\htmlrtf \\par \\htmlrtf0 a{\\*\\htmltag84 <b>}\\htmlrtf {\\b \\htmlrtf0 b"
              "{\\*\\htmltag92 </b>}\\htmlrtf }\\htmlrtf0{\\*\\htmltag84 &nbsp;}\\'e9{\\*\\htmltag72 </p>}}"),
        "P|a*b* \xC3\xA9", "HTML inside RTF");
    {
        // A stored body whose raw size wrongly counts the rest of the header.
        auto stored = Mela("{\\rtf1 x}");
        stored.replace(4, 4, stored.substr(0, 4));
        Equal(msg::DecompressRtf(std::as_bytes(std::span(stored)), 100).text, "{\\rtf1 x}", "stored RTF with a header-sized surplus");
    }
    std::string deep = "{\\rtf1 ";
    for (int i = 0; i < 2000; ++i) deep += "{";
    Builder b;
    b.property(0x10090102, Builder::Raw(Mela(deep)));
    Equal(DocumentCode(b.build()), "depth_limit", "deep RTF groups");
    // The RTF body is not read when another body supplies the text.
    Builder c;
    c.property(0x10090102, Builder::Raw("damaged")).unicode(0x1000, u"text");
    Equal(Render(c.build()), "P|text", "plain body first");
    Equal(DocumentCode(c.build(), {msg::BodyChoice::rtf}), "truncated_rtf", "damaged RTF body");
    Equal(DocumentCode(c.build(), {msg::BodyChoice::html}), "body_not_stored", "missing body");
}

void Attachments() {
    Builder out;
    out.unicode(0x0037, u"files").unicode(0x1000, u"exact\r\ntext\r\n");
    const auto big = std::string(300'000, 'x') + "end";
    struct Item {
        std::u16string_view name;
        std::string data;
    };
    const Item items[] = {{u"a.txt", "1"}, {u"A.TXT", "2"}, {u"../..\\evil:?.exe", "3"}, {u"body.txt", "4"}, {u"nul.txt", "5"}, {u" . ", "6"},
        {u"rev\u202egnp.exe", "7"}, {u"empty.bin", ""}, {u"big.bin", big}, {u"", "8"}, {u"a (2).txt", "9"}, {u"com1", "10"}};
    unsigned index = 0;
    for (const auto& item : items) {
        const auto id = out.attachment(index++, 1, item.name);
        if (item.name.empty()) out.unicode(0x3703, u".dat", id);
        out.property(0x37010102, Builder::Raw(item.data), id);
    }
    out.unicode(0x3708, u"c:\\x.doc", out.attachment(index++, 2, u"linked.doc"));
    const auto holder = out.attachment(index++, 5, u"");
    const auto inner = out.embedded(holder);
    out.unicode(0x0037, u"Inner / subject", inner).ansi(0x1000, "inner body", inner);
    out.property(0x37010102, Builder::Raw("deep"), out.attachment(0, 1, u"deep.bin", inner));
    const auto object = out.attachment(index++, 6, u"sheet");
    out.stream("Contents", Builder::Raw("object data"), out.storage("__substg1.0_3701000D", object, 0));
    const auto names = out.storage("__nameid_version1.0", 0, 0);
    out.stream("__substg1.0_00020102", Builder::Raw("guids"), names);
    const auto file = out.build();
    const auto result = msg::ToArchive(file);
    Check(bool(result), "archive rejected");
    const std::pair<const char*, std::string> expected[] = {{"body.txt", "exact\r\ntext\r\n"}, {"a.txt", "1"}, {"A (2).TXT", "2"},
        {".._.._evil__.exe", "3"}, {"body (2).txt", "4"}, {"_nul.txt", "5"}, {"attachment", "6"}, {"rev_gnp.exe", "7"}, {"empty.bin", ""},
        {"big.bin", big}, {"attachment-10.dat", "8"}, {"a (2) (2).txt", "9"}, {"_com1", "10"}};
    for (const auto& [path, data] : expected) {
        const auto* found = Find(result, path);
        Check(found && Text(*found) == data, std::string("archive entry ") + path);
    }
    Check(result.archive.entries.size() == std::size(expected) + 2, "entry count");
    Equal(ReportValue(result.report, "attachments_without_data"), "1", "reference attachment counted");
    const auto* nested = Find(result, "Inner _ subject.msg");
    Check(nested, "embedded message entry");
    Equal(Render(*nested), "H1|Inner / subject\nP|inner body\nT|Attachment;Type;Size/deep.bin;;4 bytes", "embedded message opens on its own");
    const auto again = msg::ToArchive(*nested);
    Check(again && Find(again, "deep.bin") && Text(*Find(again, "deep.bin")) == "deep", "attachment of the embedded message");
    const auto opened = cfb::Open(*nested);
    Check(opened && !opened.file.anomalies() && opened.file.contains("__nameid_version1.0/__substg1.0_00020102"), "named properties copied");
    const auto* ole = Find(result, "sheet.ole");
    Check(ole, "OLE object entry");
    const auto objectFile = cfb::Open(*ole);
    Check(objectFile && Text(objectFile.file.read("Contents").bytes) == "object data", "OLE object content");
    Check(Render(file).find("Inner / subject;Outlook message;") != std::string::npos && Render(file).find("linked.doc;;not stored in the message") != std::string::npos, "attachment table");
    // Large containers need DIFAT sectors; compare through the independent reader.
    Builder large;
    std::string data(8'000'000, '\0');
    std::uint32_t seed = 7;
    for (auto& c : data) c = static_cast<char>((seed = seed * 1664525u + 1013904223u) >> 24);
    large.property(0x37010102, Builder::Raw(data), large.attachment(0, 1, u"x"));
    const auto largeResult = msg::ToArchive(large.build());
    Check(largeResult && Find(largeResult, "x") && Text(*Find(largeResult, "x")) == data, "8 MB attachment");
}

File Nested(unsigned levels) {
    Builder out;
    std::uint32_t at = 0;
    for (unsigned i = 0; i < levels; ++i) at = out.embedded(out.attachment(0, 5, u"n", at));
    out.unicode(0x1000, u"bottom", at);
    return out.build();
}
void Bounds() {
    Equal(ArchiveCode(Nested(16)), "", "16 embedded levels");
    Equal(ArchiveCode(Nested(17)), "depth_limit", "17 embedded levels");
    Equal(DocumentCode(Nested(17)), "", "documents do not open embedded messages");

    Builder many;
    for (unsigned i = 0; i < 9; ++i) many.recipient(i, 1, u"n", u"n@x.y");
    many.unicode(0x1000, u"a\n\nb");
    const auto file = many.build();
    msg::Limits limits;
    limits.maximumItems = 9 + 1 + 2; // recipients, header table, paragraphs
    Equal(DocumentCode(file, {}, limits), "", "item limit reached");
    --limits.maximumItems;
    Equal(DocumentCode(file, {}, limits), "item_limit", "item limit");
    limits = {};
    limits.maximumSourceBytes = file.size();
    Equal(DocumentCode(file, {}, limits), "", "source limit reached");
    --limits.maximumSourceBytes;
    Equal(DocumentCode(file, {}, limits), "source_limit", "source limit");
    limits = {};
    std::uint64_t low = 0, high = 1 << 20; // the smallest admitted model budget is a sharp boundary
    while (low + 1 < high) {
        limits.maximumModelBytes = (low + high) / 2;
        const auto code = DocumentCode(file, {}, limits);
        Check(code.empty() || code == "model_limit" || code == "stream_limit", "unexpected budget failure " + code);
        (code.empty() ? high : low) = (low + high) / 2;
    }
    Check(high > 100 && high < 100'000, "model budget boundary");

    Equal(DocumentCode({}), "truncated", "empty input");
    Builder none;
    Equal(Render(none.build()), "", "message without properties");
    // Not a message: a compound file of another kind.
    std::vector<msg::detail::Node> nodes(2);
    nodes[0].storage = true;
    nodes[0].children = {1};
    nodes[1].name = "WordDocument";
    msg::detail::Budget budget{1 << 20, 100};
    const auto other = msg::detail::WriteCompound(nodes, nullptr, budget);
    Equal(DocumentCode(other), "not_a_message", "other compound file");
    Check(!msg::IsMessage(other) && msg::IsMessage(file), "sniff");
    nodes[1].name = "__properties_version1.0";
    nodes[1].data.resize(31);
    Equal(DocumentCode(msg::detail::WriteCompound(nodes, nullptr, budget)), "truncated_properties", "short property list");
}

void Registry() {
    registry::Registry formats;
    arken_fmt_msg_register(formats);
    registry::FormatInfo info;
    info.id = "probe";
    info.extensions = {"probe"};
    info.mediaType = "text/plain";
    formats.addFormat(info);
    info.id = "list";
    info.extensions = {"list"};
    formats.addFormat(info);
    registry::Encoder probe;
    probe.format = "probe";
    probe.model = "document";
    probe.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        out.bytes = Builder::Raw(Flat(registry::ModelAs<doc::Document>(model)));
        return out;
    };
    formats.addEncoder(probe);
    registry::Encoder list;
    list.format = "list";
    list.model = "archive";
    list.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        std::string text;
        for (const auto& entry : registry::ModelAs<arken::file_conversion::v1::models::Archive>(model).entries)
            text += entry.path + "=" + std::to_string(entry.data.size()) + "\n";
        out.bytes = Builder::Raw(text);
        return out;
    };
    formats.addEncoder(list);
    Check(formats.formatForFileName("Mail.MSG") == formats.format("msg"), "extension lookup");
    Check(formats.samples().size() == 2, "samples");
    for (const auto& sample : formats.samples())
        for (const std::string to : {"probe", "list"}) {
            const auto first = formats.convert("msg", to, sample.bytes), second = formats.convert("msg", to, sample.bytes);
            Check(bool(first) && first.bytes == second.bytes && first.report == second.report, sample.name + " to " + to);
            Check(formats.format("msg")->sniff(sample.bytes), "sample not recognised");
        }
    const auto& sample = formats.samples()[0].bytes;
    Equal(Text(formats.convert("msg", "probe", formats.samples()[1].bytes).bytes),
        "H1|\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82\nT|From;\xD0\x90\xD0\xB4\xD0\xB0/To;Bo Example/Date;2007-02-21T21:00:00Z\nP|"
        "\xD0\x94\xD0\xBE \xD0\xB2\xD1\x81\xD1\x82\xD1\x80\xD0\xB5\xD1\x87\xD0\xB8.", "ANSI sample text");
    Check(formats.convert("msg", "list", sample).route == "decode:archive:encode", "archive route");
    for (const std::string body : {"auto", "plain", "html", "rtf"})
        for (const std::string to : {"probe", "list"}) {
            registry::Options options;
            options.set("body", body);
            Check(bool(formats.convert("msg", to, sample, options)), "body option " + body);
        }
    registry::Options all;
    all.set("all_bodies", "true");
    const auto listed = Text(formats.convert("msg", "list", sample, all).bytes);
    Check(listed.find("body.html=") != listed.npos && listed.find("body.rtf=") != listed.npos && listed.find("Earlier note.msg=") != listed.npos, "all bodies: " + listed);
    registry::Options bad;
    bad.set("body", "x");
    Equal(formats.convert("msg", "probe", sample, bad).failure->code, "invalid_options", "bad option");
    registry::Limits limits;
    limits.maximumSourceBytes = 100;
    Equal(formats.convert("msg", "probe", sample, {}, limits).failure->code, "source_limit", "registry source limit");
}

void Damage() {
    registry::Registry formats;
    arken_fmt_msg_register(formats);
    std::uint64_t accepted = 0, rejected = 0;
    const auto run = [&](msg::Bytes bytes) {
        for (const auto body : {msg::BodyChoice::automatic, msg::BodyChoice::html, msg::BodyChoice::rtf}) {
            const auto document = msg::ToDocument(bytes, {body});
            Check(document || (!document.failure->code.empty() && !document.failure->message.empty() && document.document.blocks.empty()), "untyped failure");
            (document ? accepted : rejected) += 1;
        }
        const auto archive = msg::ToArchive(bytes, {msg::BodyChoice::automatic, true});
        Check(archive || (!archive.failure->code.empty() && archive.archive.entries.empty()), "untyped archive failure");
        (archive ? accepted : rejected) += 1;
    };
    for (const auto& sample : formats.samples()) {
        // Every sector of these files is in use, so each prefix lacks something.
        for (std::size_t cut = 0; cut < sample.bytes.size(); cut += cut < 1100 ? 1 : 61) {
            const auto prefix = msg::Bytes(sample.bytes).first(cut);
            Check(!msg::ToDocument(prefix), "truncated message accepted at " + std::to_string(cut));
            Check(!msg::ToArchive(prefix), "truncated archive accepted at " + std::to_string(cut));
        }
        std::uint32_t seed = 99;
        const auto random = [&] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
        for (int round = 0; round < 6000; ++round) {
            auto bytes = sample.bytes;
            for (unsigned n = 1 + random() % 6; n; --n) bytes[random() % bytes.size()] = static_cast<std::byte>(random() & 0xff);
            run(bytes);
        }
    }
    Check(accepted > 1000 && rejected > 1000, "mutation sweep is one-sided");
    // Text parsers on arbitrary token soup.
    const std::string_view tokens[] = {"<table>", "</table>", "<tr>", "<td>", "<li>", "<ul>", "</ul>", "<pre>", "</pre>", "&#", "&amp", "<", ">", "\"", "=", "<a href=",
        "<p hidden>", "</p>", "<!--", "-->", "{", "}", "\\", "\\*", "\\u-1 ", "\\'8", "\\'83", "\\bin9 ", "\\fonttbl", "\\f1", "\\htmlrtf", "\\fcharset128", "\\par", "\xe3", " ", "x", "\\uc0", "<br>", "</"};
    std::uint32_t seed = 5;
    for (int round = 0; round < 20000; ++round) {
        std::string soup = round % 3 == 0 ? "{\\rtf1\\fromhtml1 " : round % 3 == 1 ? "{\\rtf1 " : "";
        for (unsigned n = 30; n; --n) soup += tokens[((seed = seed * 1664525u + 1013904223u) >> 8) % std::size(tokens)];
        msg::detail::Budget budget{1 << 20, 10000};
        msg::detail::Dropped dropped;
        std::uint64_t replaced = 0;
        try {
            if (round % 3 == 2) (void)msg::detail::HtmlToBlocks(soup, budget, dropped);
            else (void)msg::detail::RtfToText(soup, budget, replaced, dropped);
        } catch (const msg::detail::Error& error) {
            Check(!error.code.empty(), "untyped parser failure");
        }
        ++checks;
    }
}

// ---- tools for the oracle and corpus runs (NOTES.md) ----
std::string Json(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        char escaped[8];
        if (static_cast<unsigned char>(c) < 0x20 || c == '"' || c == '\\') {
            std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(c));
            out += escaped;
        } else {
            out += c;
        }
    }
    return out + "\"";
}
int Dump(const char* path, const char* extractTo, const std::string& choice) {
    std::ifstream in(path, std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(in)), {});
    const auto bytes = std::as_bytes(std::span(raw.data(), raw.size()));
    const auto document = msg::ToDocument(bytes, {choice == "html" ? msg::BodyChoice::html : choice == "rtf" ? msg::BodyChoice::rtf : msg::BodyChoice::automatic});
    const auto archive = msg::ToArchive(bytes, {msg::BodyChoice::automatic, true});
    std::string out = "{\"document_error\":" + Json(document ? "" : document.failure->code) + ",\"archive_error\":" + Json(archive ? "" : archive.failure->code) + ",\"report\":{";
    for (std::size_t i = 0; i < document.report.size(); ++i) out += (i ? "," : "") + Json(document.report[i].first) + ":" + Json(document.report[i].second);
    out += "},\"header\":{";
    std::string subject;
    bool first = true, seen = false;
    for (const auto& block : document.document.blocks) {
        if (block.kind == doc::BlockKind::heading && block.level == 1 && !seen && subject.empty()) subject = block.runs[0].text;
        if (block.kind != doc::BlockKind::table || seen) continue;
        seen = true;
        for (const auto& row : block.rows) {
            if (row.size() != 2 || row[0].empty() || row[1].empty()) continue;
            out += (first ? "" : ",") + Json(row[0][0].text) + ":" + Json(row[1][0].text);
            first = false;
        }
    }
    out += "},\"subject\":" + Json(subject) + ",\"text\":" + Json(Flat(document.document)) + ",\"entries\":[";
    for (std::size_t i = 0; i < archive.archive.entries.size(); ++i) {
        const auto& entry = archive.archive.entries[i];
        out += (i ? "," : "") + Json(entry.path);
        if (extractTo) {
            std::ofstream file(std::filesystem::path(extractTo) / std::to_string(i), std::ios::binary);
            file.write(reinterpret_cast<const char*>(entry.data.data()), static_cast<std::streamsize>(entry.data.size()));
        }
    }
    std::printf("%s]}\n", out.c_str());
    return 0;
}
int Fuzz(const char* path, int rounds) {
    std::ifstream in(path, std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(in)), {});
    std::uint32_t seed = 1;
    const auto random = [&] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
    unsigned accepted = 0;
    for (int round = 0; round < rounds; ++round) {
        auto copy = raw;
        for (unsigned n = 1 + random() % 8; n && !copy.empty(); --n) copy[random() % copy.size()] = static_cast<char>(random());
        const auto bytes = std::as_bytes(std::span(copy.data(), copy.size()));
        accepted += bool(msg::ToDocument(bytes));
        accepted += bool(msg::ToDocument(bytes, {msg::BodyChoice::html})) + bool(msg::ToDocument(bytes, {msg::BodyChoice::rtf}));
        accepted += bool(msg::ToArchive(bytes, {msg::BodyChoice::automatic, true}));
    }
    std::printf("%d rounds, %u of %d conversions accepted\n", rounds, accepted, rounds * 4);
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "--version")) {
        std::printf("%s\n", std::string(msg::revision).c_str());
        return 0;
    }
    if (argc >= 3 && !std::strcmp(argv[1], "--dump")) return Dump(argv[2], argc > 3 && *argv[3] ? argv[3] : nullptr, argc > 4 ? argv[4] : "");
    if (argc == 4 && !std::strcmp(argv[1], "--fuzz")) return Fuzz(argv[2], std::atoi(argv[3]));
    try {
        Headers();
        Details();
        CodePages();
        Losses();
        Html();
        HtmlAsText();
        Rtf();
        Attachments();
        Bounds();
        Registry();
        Damage();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("MSG format checks passed: %u\n", checks);
    return 0;
}
