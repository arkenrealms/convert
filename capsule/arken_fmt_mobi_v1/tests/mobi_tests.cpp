#include "arken_fmt_mobi_v1/mobi.hpp"
#include "builder.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace mobi = arken::fmt::mobi;
namespace registry = arken::file_conversion::v1::registry;
namespace document = arken::document::v1;
using document::BlockKind;
using mobi::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::span<const std::byte> Bytes(const std::string& s) { return std::as_bytes(std::span(s.data(), s.size())); }

// One line per block: "h1|text", "p|a <b>bold</b>", "li0|", "oli1|", "q|", "---", "code|", "table|a;b/c;d".
std::string Runs(const std::vector<document::Run>& runs) {
    std::string out;
    for (const auto& r : runs) {
        std::string t = r.text;
        if (r.italic) t = "<i>" + t + "</i>";
        if (r.bold) t = "<b>" + t + "</b>";
        if (!r.link.empty()) t = "[" + t + "](" + r.link + ")";
        for (const char c : t) { if (c == '\n') out += "\\n"; else out.push_back(c); }
    }
    return out;
}
std::string Dump(const document::Document& d) {
    std::string out;
    for (const auto& b : d.blocks) {
        switch (b.kind) {
            case BlockKind::paragraph: out += "p|"; break;
            case BlockKind::heading: out += "h" + std::to_string(b.level) + "|"; break;
            case BlockKind::list_item: out += (b.ordered ? "oli" : "li") + std::to_string(b.level) + "|"; break;
            case BlockKind::block_quote: out += "q|"; break;
            case BlockKind::thematic_break: out += "---"; break;
            case BlockKind::code_block: out += "code|"; break;
            case BlockKind::table:
                out += "table|";
                for (std::size_t r = 0; r < b.rows.size(); ++r) {
                    if (r) out += "/";
                    for (std::size_t c = 0; c < b.rows[r].size(); ++c) out += (c ? ";" : "") + Runs(b.rows[r][c]);
                }
                break;
        }
        out += Runs(b.runs) + "\n";
    }
    return out;
}
std::string Value(const registry::Report& report, const std::string& name) {
    std::string out;
    for (const auto& [n, v] : report) if (n == name) out += (out.empty() ? "" : ";") + v;
    return out;
}
mobi::DecodeResult Good(const std::string& file, const std::string& what) {
    auto r = mobi::Decode(Bytes(file));
    Check(bool(r), what + ": " + std::string(mobi::ErrorCode(r.error)));
    return r;
}
void Expect(const std::string& file, const std::string& dump, const std::string& what) {
    const auto got = Dump(Good(file, what).document);
    Check(got == dump, what + ": got\n" + got + "expected\n" + dump);
}
void Rejects(const std::string& file, Error error, const std::string& what) {
    const auto r = mobi::Decode(Bytes(file));
    Check(r.error == error && r.document.blocks.empty() && r.report.empty(), what + ": got " + std::string(mobi::ErrorCode(r.error)));
}

build::Book Sample6() {
    build::Book b;
    b.title = "Caf\xe9 Notes";
    b.exth = {{100, "Ann Author"}, {100, "Bob Writer"}, {524, "en"}};
    b.text = "<html><head><guide><reference title=\"x\" filepos=0000000001 /></guide></head><body>"
             "<h1>Chapter <i>One</i></h1><p height=\"1em\" width=\"0pt\">It cost 5 \x80 \x96 a <b>bold</b> claim.</p>"
             "<blockquote>Quoted words</blockquote><ul><li>first</li><li>second<ol><li>inner</li></ol></li></ul>"
             "<p>See <a href=\"https://example.com/?a=1&amp;b=2\">the site</a> or <a filepos=0000000123>above</a>.<img recindex=\"00001\"></p>"
             "<mbp:pagebreak/><h2>Two</h2><p>Last&nbsp;line &amp; end.</p><mbp:pagebreak/></body></html>";
    return b;
}
const char* const sample6Dump = "h1|Caf\xc3\xa9 Notes\nh1|Chapter <i>One</i>\np|It cost 5 \xe2\x82\xac \xe2\x80\x93 a <b>bold</b> claim.\nq|Quoted words\n"
    "li0|first\nli0|second\noli1|inner\np|See [the site](https://example.com/?a=1&b=2) or above.\n---\nh2|Two\np|Last\xc2\xa0line & end.\n";
build::Book SampleHuff() {
    build::Book b;
    b.compression = 17480; b.codepage = 65001; b.title = "Huffman"; b.recordSize = 61;
    b.text = "<html><body><p>Reading the <p>caf\xc3\xa9 and the naming of the station \xe2\x9c\x93 done \xf0\x9f\x98\x80 and \xc3\xa9t\xc3\xa9 \xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9.</p></body></html>";
    return b;
}
const char* const sampleHuffDump = "h1|Huffman\np|Reading the\np|caf\xc3\xa9 and the naming of the station \xe2\x9c\x93 done \xf0\x9f\x98\x80 and \xc3\xa9t\xc3\xa9 \xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9.\n";
build::Book SampleKf8() {
    build::Book b;
    b.codepage = 65001; b.version = 8; b.headerLength = 264; b.title = "Eight"; b.exth = {{503, "Kindle Eight"}, {100, "K. Author"}};
    const std::string head = "<?xml version=\"1.0\"?><html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head>";
    const std::string open = head + "<body>", close = "</body></html>";
    const auto at = std::uint32_t(open.size());
    // The third piece goes into the middle of the first one.
    b.files = {{open + close, {{at, "<h1>Start</h1><div></div>"}, {at + 25, "<p>Second <em>piece</em></p>"}, {at + 19, "<p>Between</p>"}}},
        {open + "<p>No fragments</p>" + close, {}},
        {head + "<body class=\"x\">" + close, {{std::uint32_t(head.size() + 16), "<p>Last <a href=\"kindle:pos:fid:0001:off:0000000000\">link</a><img src=\"kindle:embed:0001\"/></p>"}}}};
    b.flows = {"p { color: red }", "<svg/>"};
    return b;
}
const char* const sampleKf8Dump = "h1|Kindle Eight\nh1|Start\np|Between\np|Second <i>piece</i>\np|No fragments\np|Last link\n";

void Containers() {
    const auto six = build::File(Sample6());
    Expect(six, sample6Dump, "MOBI 6");
    const auto r = Good(six, "MOBI 6");
    Check(Value(r.report, "variant") == "mobi6" && Value(r.report, "author") == "Ann Author;Bob Writer" && Value(r.report, "title") == "Caf\xc3\xa9 Notes"
        && Value(r.report, "language") == "en" && Value(r.report, "images_dropped") == "1" && Value(r.report, "internal_links_dropped") == "1"
        && Value(r.report, "page_breaks") == "2" && Value(r.report, "encoding") == "cp1252" && Value(r.report, "compression") == "palmdoc", "MOBI 6 report");
    for (const int compression : {1, 2, 17480})
        for (const std::uint32_t flags : {0u, 1u, 2u, 3u, 7u, 0x15u})
            for (const std::size_t size : {std::size_t(7), std::size_t(64), std::size_t(4096)}) {
                auto b = Sample6(); b.compression = compression; b.flags = flags; b.recordSize = size;
                Expect(build::File(b), sample6Dump, "compression " + std::to_string(compression) + " flags " + std::to_string(flags));
                b = SampleHuff(); b.compression = compression; b.flags = flags; b.recordSize = size;
                Expect(build::File(b), sampleHuffDump, "UTF-8, compression " + std::to_string(compression) + " flags " + std::to_string(flags));
                b = SampleKf8(); b.compression = compression; b.flags = flags; b.recordSize = size;
                Expect(build::File(b), sampleKf8Dump, "KF8, compression " + std::to_string(compression) + " flags " + std::to_string(flags));
            }
    const auto eight = Good(build::File(SampleKf8()), "KF8");
    Check(Value(eight.report, "kf8_reassembled") == "true" && Value(eight.report, "kf8_parts") == "3" && Value(eight.report, "kf8_fragments") == "4"
        && Value(eight.report, "kf8_other_flows_dropped") == "2" && Value(eight.report, "variant") == "kf8", "KF8 report");
    // Joint file: the KF8 part wins, with and without the EXTH pointer.
    auto old = Sample6();
    auto joint = build::Joint(old, SampleKf8());
    Expect(joint, sampleKf8Dump, "joint file by boundary mark");
    Check(Value(Good(joint, "joint").report, "joint_file_mobi6_part_skipped") == "true", "joint report");
    std::string pointer;
    build::P32(pointer, std::uint32_t(build::Part(old).size() + 1));
    old.exth.push_back({121, pointer});
    Expect(build::Joint(old, SampleKf8()), sampleKf8Dump, "joint file by EXTH 121");
    old.exth.back().second = "\xff\xff\xff\xff";
    Expect(build::File(old), sample6Dump, "EXTH 121 without KF8");
    // Without a skeleton table the flow is read in order.
    build::Book raw; raw.version = 8; raw.codepage = 65001; raw.text = "<p>One</p><p>Two</p>"; raw.title = "Raw";
    Expect(build::File(raw), "h1|Raw\np|One\np|Two\n", "KF8 without tables");
    Check(Value(Good(build::File(raw), "raw").report, "kf8_reassembled") == "false", "raw KF8 report");
    // A fragment offset inside a tag moves behind it.
    auto odd = SampleKf8(); odd.files.resize(1); odd.files[0].fragments = {{odd.files[0].fragments[0].first - 2, "<p>x</p>"}};
    Expect(build::File(odd), "h1|Kindle Eight\np|x\n", "fragment inside a tag");
    // Text behind the end of a single flow is read, not lost.
    {
        auto tail = SampleKf8(); tail.files.clear(); tail.flows.clear(); tail.flags = 0; tail.compression = 1; tail.text = "<p>One</p><p>Tail</p>";
        auto records = build::Part(tail);
        std::string fdst("FDST");
        for (const std::uint32_t v : {12u, 1u, 0u, 10u}) build::P32(fdst, v);
        build::Set32(records[0], 192, std::uint32_t(records.size())); build::Set32(records[0], 196, 1);
        records.push_back(fdst); records.push_back(build::eof);
        Expect(build::Palm("BOOKMOBI", "x", records), "h1|Kindle Eight\np|One\np|Tail\n", "text behind the FDST end");
    }
    // The PalmDB name comes first in the file and may look like the magic of another format.
    for (const std::string name : {"CONTACT", "TPZ_Guide"}) {
        auto named = Sample6(); named.name = name;
        Expect(build::File(named), sample6Dump, "database named " + name);
    }
    // Header length 116 has no EXTH flag field beyond it and no trailing-entry flags.
    build::Book brief; brief.headerLength = 116; brief.flags = 0; brief.text = "<p>Short header</p>"; brief.title = "Brief";
    Expect(build::File(brief), "h1|Brief\np|Short header\n", "short MOBI header");
}
void PalmDoc() {
    build::Book b; b.type = "TEXtREAd"; b.name = "Palm Text"; b.text = "First line\nSecond line\n\nNext\x85 one";
    Expect(build::File(b), "h1|Palm Text\np|First line\\nSecond line\np|Next\xe2\x80\xa6 one\n", "PalmDOC wrapped text");
    b.text = "One\nTwo\n";
    Expect(build::File(b), "h1|Palm Text\np|One\np|Two\n", "PalmDOC line per paragraph");
    b.compression = 1; b.text = std::string(150, 'x') + "\n\n" + std::string(150, 'y') + "\nz <q> 5 < 6 &amp;";
    Expect(build::File(b), "h1|Palm Text\np|" + std::string(150, 'x') + "\np|" + std::string(150, 'y') + "\np|z <q> 5 < 6 &amp;\n", "PalmDOC long lines");
    b.text = "<HTML><BODY><P>Tagged <B>text</B></BODY></HTML>";
    Expect(build::File(b), "h1|Palm Text\np|Tagged <b>text</b>\n", "PalmDOC with markup");
}
void Markup() {
    const std::vector<std::array<std::string, 2>> cases = {
        {"plain text only", "p|plain text only\n"},
        {"<p>a<p>b", "p|a\np|b\n"},
        {"<b><p>x</b> y</p>", "p|<b>x</b> y\n"},
        {"<p>a <b>b <i>c</b> d</i> e</p>", "p|a <b>b </b><b><i>c</i></b><i> d</i> e\n"},
        {"</b></i></ul></table></td>ok", "p|ok\n"},
        {"<p>one<br/>two<br/><br/>three<br/></p>", "p|one\\ntwo\np|three\n"},
        {"<p> a \n\t b </p><p>&nbsp;</p><p>&#160;</p>", "p|a b\n"},
        {"a < b && c &lt;d&gt; &bogus; &AMP &#x41;&#66;&#0;&#xD800;", "p|a < b && c <d> &bogus; &AMP AB\xef\xbf\xbd\xef\xbf\xbd\n"},
        {"<!-- no --><p>x<!-- <p>y --></p><?xml ?><!DOCTYPE a>", "p|x\n"},
        {"<p>x<!-- open</p>", "p|x open\n"},
        {"<p title=\"a > b\" x='1'>q</p>", "p|q\n"},
        {"<p title=\"oops>kept</p><p>also</p>", "p|kept\np|also\n"},
        {"<ul><li>a<li>b<ul><li>c</ul><li>d</ul>after", "li0|a\nli0|b\nli1|c\nli0|d\np|after\n"},
        {"<ol><li><p>a</p><p>b</p></li></ol>", "oli0|a\\nb\n"},
        {"<li>loose</li>", "li0|loose\n"},
        {"<ul><li>a<table><tr><td>t</td></tr></table>z</li></ul>", "li0|a\ntable|t\nli0|z\n"},
        {"<table><caption>Cap</caption><tr><th>a</th><td><b>b</b></td></tr><tr><td>c<p>d</p><td></table>end", "p|Cap\ntable|a;<b>b</b>/c d;\np|end\n"},
        {"<table><tr><td>a<table><tr><td>x</td><td>y</td></tr></table>b</td><td>c</td></tr></table>", "table|a x y b;c\n"},
        {"<table><td>solo</table>", "table|solo\n"},
        {"<table><tr><td><img src=a></td></tr></table>k", "p|k\n"},
        {"<table>stray<tr><td>a</td>odd</tr></table>", "p|stray\np|odd\ntable|a\n"},
        {"<table><tr><td><ul><li>a</li><li>b</li></ul></td></tr></table>", "table|a b\n"},
        {"<blockquote><p>a</p><p>b</p></blockquote>c", "q|a\nq|b\np|c\n"},
        {"<h3>t<p>u</p></h3>v", "h3|t\nh3|u\np|v\n"},
        {"<h2>open<mbp:pagebreak>text", "h2|open\n---\np|text\n"},
        {"a<hr><hr/>b<hr>", "p|a\n---\np|b\n"},
        {"<pre>\nx  y\n  z</pre>w", "code|x  y\\n  z\np|w\n"},
        {"<ul><li><pre>x\n y</pre></li></ul>", "li0|x\\n y\n"},
        {"<a href=http://e.com/a/>u</a> <a href='mailto:a@b.c'>m</a> <a href=\"javascript:x()\">j</a> <a href=\"#k\">k</a>", "p|[u](http://e.com/a/) [m](mailto:a@b.c) j k\n"},
        {"<a id=\"x\"/>t <a name=y>u</a>", "p|t u\n"},
        {"<head><title>no</title></head><script>var a='<p>';</script><style>p{}</style><p>yes</p>", "p|yes\n"},
        {"<head><body>in</body>", "p|in\n"},
        {"<style>p{} <p>kept", "p|p{}\np|kept\n"},
        {"<p>1</p><svg><text>no</text></svg><math><mi>x</mi></math><p>2</p>", "p|1\np|2\n"},
        {"<idx:entry><idx:orth><b>word</b></idx:orth> meaning</idx:entry><idx:entry>two</idx:entry>", "p|<b>word</b> meaning\np|two\n"},
        {"<![CDATA[a <b> &amp;]]>", "p|a <b> &amp;\n"},
        {"<p><font size=\"7\">Big</font></p><p><font size='+2'>Two <b>x</b></font></p><p><font size=5>a</font> b</p><blockquote><font size=\"6\">Q</font></blockquote><p><font size=7>", "h1|Big\nh2|Two <b>x</b>\np|a b\nh1|Q\n"},
        {"<blockquote>1</blockquote><blockquote>2</blockquote><blockquote>3</blockquote><blockquote>4</blockquote><blockquote>5</blockquote><blockquote>6</blockquote><blockquote>7</blockquote><blockquote>8</blockquote><p>1234567</p>",
            "p|1\np|2\np|3\np|4\np|5\np|6\np|7\np|8\np|1234567\n"},
        {"x<", "p|x<\n"}, {"x</", "p|x</\n"}, {"x<a", "p|x<a\n"}, {"x<!", "p|x<!\n"},
    };
    for (const auto& [text, dump] : cases) {
        build::Book b; b.codepage = 65001; b.title.clear(); b.name.clear(); b.text = text;
        Expect(build::File(b), dump, "markup: " + text);
    }
    build::Book b; b.codepage = 65001; b.title = "Same Title"; b.text = "<h2>Same  title</h2><p>a\xff\x01" "b\xe2\x82</p>";
    Expect(build::File(b), "h2|Same title\np|a\xef\xbf\xbd" "b\xef\xbf\xbd\n", "title not repeated");
    const auto r = Good(build::File(b), "invalid characters");
    Check(Value(r.report, "invalid_characters_replaced") == "2" && Value(r.report, "control_characters_dropped") == "1", "character counts");
}
void Rejections() {
    const auto six = build::File(Sample6());
    auto book = Sample6();
    for (const int encryption : {1, 2, 3}) { book.encryption = encryption; Rejects(build::File(book), Error::drm, "encryption"); }
    { auto kf = SampleKf8(); kf.encryption = 2; Rejects(build::Joint(Sample6(), kf), Error::drm, "encrypted KF8 part"); }
    book = Sample6(); book.codepage = 1251; Rejects(build::File(book), Error::unsupported_encoding, "code page 1251");
    auto bad = six; bad[60] = 'X'; Rejects(bad, Error::wrong_magic, "wrong type");
    bad.replace(60, 8, "PNRdPPrs"); Rejects(bad, Error::unsupported_ereader, "eReader");
    Rejects("TPZ0" + std::string(200, '\0'), Error::unsupported_topaz, "Topaz");
    Rejects("CONT" + std::string(200, '\0'), Error::unsupported_kfx, "KFX");
    Rejects("\xea" "DRMION\xee" + std::string(200, '\0'), Error::unsupported_kfx, "KFX DRMION");
    Rejects("", Error::wrong_magic, "empty");
    const auto first = std::size_t(78 + 8 * (build::Part(Sample6()).size() + 1) + 2);
    bad = six; build::Set16(bad, first, 3); Rejects(bad, Error::unsupported_compression, "compression 3");
    bad = six; build::Set16(bad, first + 8, 60000); Rejects(bad, Error::invalid_header, "text record count");
    bad = six; build::Set16(bad, first + 8, 0); Rejects(bad, Error::invalid_header, "no text records");
    bad = six; build::Set32(bad, first + 4, 100000); Rejects(bad, Error::corrupt_text, "less text than declared");
    bad = six; build::Set32(bad, first + 20, 100000); Rejects(bad, Error::invalid_header, "header length");
    bad = six; build::Set32(bad, 86, 0xffffff00u); Rejects(bad, Error::truncated, "record offset past the end");
    bad = six; build::Set32(bad, 78, 80); Rejects(bad, Error::invalid_container, "record inside the table");
    bad = six; build::Set32(bad, 94, 100); Rejects(bad, Error::invalid_container, "descending offsets");
    bad = six; bad.replace(first + 16 + 232, 4, "EXTX"); Rejects(bad, Error::invalid_header, "EXTH magic");
    book = Sample6(); book.text = "%MOP1234"; Rejects(build::File(book), Error::unsupported_replica, "Print Replica");
    book.text = "<html><body><img recindex=1></body></html>"; Rejects(build::File(book), Error::no_text, "image-only book");
    auto huff = SampleHuff(); huff.cyclicPhrase = true; Rejects(build::File(huff), Error::corrupt_text, "cyclic phrase");
    { // No code length matches: not a shift by more than the word size.
        auto records = build::Part(SampleHuff());
        const auto& head = records[0];
        auto& table = records[std::size_t(static_cast<unsigned char>(head[114])) << 8 | static_cast<unsigned char>(head[115])];
        Check(table.substr(0, 4) == "HUFF", "HUFF record");
        for (std::size_t b = 0; b < 256; ++b) build::Set32(table, 24 + 4 * b, 0xffffff09u);
        for (std::size_t n = 0; n < 32; ++n) build::Set32(table, 24 + 1024 + 8 * n, 0xffffffffu);
        records[1] = std::string(16, '\0') + records[1].substr(records[1].size() - 4);
        records.push_back(build::eof);
        Rejects(build::Palm("BOOKMOBI", "x", records), Error::corrupt_text, "code without a length");
    }
    // Broken LZ77: a distance before the record start, a cut pair, a cut literal run.
    for (const std::string& text : {std::string("a\x80\x20" "b"), std::string("ab\x80"), std::string("ab\x05" "x")}) {
        std::string h(16, '\0'); build::Set16(h, 0, 2); build::Set32(h, 4, 1); build::Set16(h, 8, 1); build::Set16(h, 10, 4096);
        Rejects(build::Palm("TEXtREAd", "x", {h, text}), Error::corrupt_text, "broken LZ77");
    }
    // KF8 tables.
    auto kf = SampleKf8(); kf.files[0].fragments[0].first = 5000; Rejects(build::File(kf), Error::invalid_index, "fragment offset");
    const auto eight = build::File(SampleKf8());
    for (const std::string magic : {"IDXT", "TAGX", "INDX"}) {
        bad = eight; bad[bad.find(magic)] = 'x'; Rejects(bad, Error::invalid_index, "bad " + magic);
    }
}
void LimitsAtBoundary() {
    const auto file = build::File(Sample6());
    const auto textBytes = std::uint64_t(Sample6().text.size());
    const auto at = [&](auto member, std::uint64_t good, Error error, const std::string& source, const std::string& what) {
        mobi::Limits limits;
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(good);
        Check(bool(mobi::Decode(Bytes(source), limits)), what + " at the limit");
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(good - 1);
        Check(mobi::Decode(Bytes(source), limits).error == error, what + " above the limit");
    };
    at(&mobi::Limits::maximumSourceBytes, file.size(), Error::source_limit, file, "source");
    at(&mobi::Limits::maximumTextBytes, textBytes, Error::text_limit, file, "text");
    // Eleven blocks survive; the trailing page break is counted as well.
    at(&mobi::Limits::maximumItems, 12, Error::item_limit, file, "items");
    build::Book deep; deep.title = "Deep";
    for (int i = 0; i < 40; ++i) deep.text += "<blockquote>";
    deep.text += "x";
    at(&mobi::Limits::maximumNesting, 40, Error::nesting_limit, build::File(deep), "nesting");
    at(&mobi::Limits::maximumPhraseDepth, 1, Error::corrupt_text, build::File(SampleHuff()), "phrase depth");
    at(&mobi::Limits::maximumPhraseBytes, 6, Error::text_limit, build::File(SampleHuff()), "phrase bytes");
    at(&mobi::Limits::maximumPhrases, 264, Error::item_limit, build::File(SampleHuff()), "phrases");
    { // Index entries with many tags that hold no value: a few bytes each, kilobytes in memory.
        auto records = build::Part(SampleKf8());
        const auto skeleton = std::size_t(static_cast<unsigned char>(records[0][254])) << 8 | static_cast<unsigned char>(records[0][255]);
        const auto index = build::Index(build::Tags(250, {9, 0, 1, 0}), std::vector<build::Entry>(5000, {"", 1, {}}), 5000);
        Check(index.size() == 2 && records.at(skeleton).substr(0, 4) == "INDX", "skeleton table");
        records[skeleton] = index[0]; records[skeleton + 1] = index[1];
        records.push_back(build::eof);
        mobi::Limits few; few.maximumItems = 5000;
        Check(mobi::Decode(Bytes(build::Palm("BOOKMOBI", "x", records)), few).error == Error::item_limit, "tags without values");
    }
    { // Many fragments, each a long way from any tag: the search is charged as well.
        auto far = SampleKf8(); far.files = {{"<p>" + std::string(9000, 'x'), {}}};
        for (int i = 0; i < 10; ++i) far.files[0].fragments.push_back({4500, "y"});
        mobi::Limits few; few.maximumMoveBytes = 60'000; // The moves alone are about 45,000 bytes.
        Check(mobi::Decode(Bytes(build::File(far)), few).error == Error::text_limit, "searched bytes");
        Check(bool(mobi::Decode(Bytes(build::File(far)))), "distant fragments");
    }
    { // Blank lines of no-break spaces were rescanned at every break.
        build::Book b; b.compression = 1; b.flags = 0; b.recordSize = 60000; b.title = "Blank"; b.text = "<p>x</p>";
        while (b.text.size() < 2'000'000) b.text += "&nbsp;<br>";
        b.text += "<table><tr><td>";
        while (b.text.size() < 4'000'000) b.text += "&nbsp;<p>";
        Check(Dump(Good(build::File(b), "blank lines").document) == "h1|Blank\np|x\n", "blank lines");
    }
    mobi::Limits limits; limits.maximumModelBytes = 1000;
    Check(mobi::Decode(Bytes(file), limits).error == Error::text_limit, "model bytes");
    limits = {}; limits.maximumMoveBytes = 10;
    Check(mobi::Decode(Bytes(build::File(SampleKf8())), limits).error == Error::text_limit, "moved bytes");
    // Pathological but legal markup stays linear.
    for (const std::string unit : {"<a \"", "<p x='", "<!--", "<", "&", "<style>", "<script", "<ul>x</ul>", "<table><tr><td>", "<![CDATA[", "<a b=<a/b="}) {
        build::Book b; b.compression = 1; b.flags = 0; b.recordSize = 60000; b.text = "x ";
        while (b.text.size() < 2'000'000) b.text += unit;
        const auto r = mobi::Decode(Bytes(build::File(b)));
        Check(bool(r) || r.error == Error::nesting_limit, "pathological markup " + unit);
    }
}
void Sweeps() {
    std::vector<std::string> files{build::File(Sample6()), build::File(SampleHuff()), build::File(SampleKf8()), build::Joint(Sample6(), SampleKf8())};
    build::Book palm; palm.type = "TEXtREAd"; palm.text = "One line of text\n\nand another line of text\n";
    files.push_back(build::File(palm));
    std::uint32_t seed = 20261222;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    unsigned accepted = 0, rejected = 0;
    for (const auto& file : files) {
        const auto whole = Dump(Good(file, "sweep source").document);
        Check(Dump(Good(file, "again").document) == whole && mobi::Decode(Bytes(file)).report == mobi::Decode(Bytes(file)).report, "not deterministic");
        for (std::size_t cut = 0; cut < file.size(); ++cut) {
            const auto r = mobi::Decode(Bytes(file.substr(0, cut)));
            Check(!r && r.document.blocks.empty(), "truncated source accepted at " + std::to_string(cut));
        }
        for (int round = 0; round < 6000; ++round) {
            auto bad = file;
            const auto edits = 1 + next() % 4;
            // Half of the edits hit the record table, the headers or the index tables.
            for (unsigned i = 0; i < edits; ++i) bad[(next() & 1 ? next() % std::min<std::size_t>(bad.size(), 700) : next() % bad.size())] = char(next() & 3 ? next() & 255 : (next() & 1 ? 255 : 0));
            const auto r = mobi::Decode(Bytes(bad));
            if (r) { ++accepted; Check(!r.document.blocks.empty(), "empty document accepted"); }
            else { ++rejected; Check(r.document.blocks.empty() && mobi::ErrorCode(r.error) != "unknown", "mutation"); }
        }
    }
    Check(accepted > 100 && rejected > 100, "mutation sweep is one-sided");
}
std::vector<std::pair<std::string, std::string>> Samples() {
    return {{"sampleMobi6", build::File(Sample6())}, {"sampleHuff", build::File(SampleHuff())}, {"sampleKf8", build::File(SampleKf8())}};
}
void Registry() {
    registry::Registry formats;
    arken_fmt_mobi_register(formats);
    registry::FormatInfo info; info.id = "dump"; info.name = "dump"; info.extensions = {"dump"}; info.mediaType = "text/plain";
    formats.addFormat(info);
    registry::Encoder encoder; encoder.format = "dump"; encoder.model = std::string(registry::kind::document);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded e;
        for (const char c : Dump(registry::ModelAs<document::Document>(model))) e.bytes.push_back(std::byte(c));
        return e;
    };
    formats.addEncoder(encoder);
    Check(formats.formatForFileName("A.PRC") == formats.format("mobi") && formats.formatForFileName("a.azw") == formats.format("azw3"), "extensions");
    const auto samples = Samples();
    const std::array<const char*, 3> dumps{sample6Dump, sampleHuffDump, sampleKf8Dump};
    Check(formats.samples().size() == samples.size(), "sample count");
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& sample = formats.samples()[i];
        Check(std::string(reinterpret_cast<const char*>(sample.bytes.data()), sample.bytes.size()) == samples[i].second, "sample differs from the test writer");
        Check(formats.format(sample.format)->sniff(sample.bytes), "sniff rejected its own sample");
        Check(!formats.format(sample.format == "mobi" ? "azw3" : "mobi")->sniff(sample.bytes), "sniff accepted the other format's sample");
        for (const char* from : {"mobi", "azw3"}) { // Either decoder reads every variant.
            const auto converted = formats.convert(from, "dump", sample.bytes);
            Check(bool(converted) && std::string(reinterpret_cast<const char*>(converted.bytes.data()), converted.bytes.size()) == dumps[i] && converted.route == "decode:document:encode", "registry route");
        }
    }
    registry::Options options; options.set("quality", "5");
    Check(formats.convert("mobi", "dump", formats.samples()[0].bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits; limits.maximumItems = 3;
    Check(formats.convert("mobi", "dump", formats.samples()[0].bytes, {}, limits).failure->code == "item_limit", "registry limits ignored");
}
int Extract(const char* path, bool plain) {
    std::ifstream in(path, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    const auto r = mobi::Decode(Bytes(bytes));
    if (!r) { std::printf("error %s\n", std::string(mobi::ErrorCode(r.error)).c_str()); return 2; }
    for (const auto& [n, v] : r.report) std::fprintf(stderr, "%s=%s\n", n.c_str(), v.c_str());
    if (!plain) { std::fputs(Dump(r.document).c_str(), stdout); return 0; }
    for (const auto& b : r.document.blocks) {
        for (const auto& run : b.runs) std::fputs(run.text.c_str(), stdout);
        for (const auto& row : b.rows)
            for (const auto& cell : row) {
                for (const auto& run : cell) std::fputs(run.text.c_str(), stdout);
                std::fputs("\n", stdout);
            }
        std::fputs("\n", stdout);
    }
    return 0;
}
int DumpSamples() {
    for (const auto& [name, bytes] : Samples()) {
        std::printf("constexpr unsigned char %s[] = {", name.c_str());
        for (std::size_t i = 0; i < bytes.size(); ++i) std::printf("%s%u,", i % 32 ? "" : "\n", static_cast<unsigned char>(bytes[i]));
        std::printf("\n};\n");
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(mobi::revision).c_str()); return 0; }
        if (!std::strcmp(argv[i], "--dump-samples")) return DumpSamples();
        if (!std::strcmp(argv[i], "--extract") && i + 1 < argc) return Extract(argv[i + 1], false);
        if (!std::strcmp(argv[i], "--text") && i + 1 < argc) return Extract(argv[i + 1], true); // For tests/oracle_compare.py.
    }
    try { Containers(); PalmDoc(); Markup(); Rejections(); LimitsAtBoundary(); Sweeps(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Mobipocket and Kindle format checks passed: %u\n", checks);
    return 0;
}
