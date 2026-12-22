#include "arken_fmt_eml_v1/eml.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>

namespace {
namespace eml = arken::fmt::eml;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace document = arken::document::v1;
using Kind = document::BlockKind;
using namespace std::string_literals;
#include "dump.inc"

unsigned checks = 0, failures = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what.c_str());
    if (++failures >= 40) throw std::runtime_error("too many failures");
}
void Equal(const std::string& actual, const std::string& expected, const std::string& what) {
    Check(actual == expected, what + ": got [" + actual + "] expected [" + expected + "]");
}
eml::Bytes In(std::string_view s) { return std::as_bytes(std::span(s.data(), s.size())); }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
std::string Joined(const std::vector<document::Run>& runs) {
    std::string out;
    for (const auto& run : runs) out += run.text;
    return out;
}
std::string Report(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "";
}
eml::DocumentResult Doc(std::string_view s, bool lossy = false, bool html = false) { return eml::ReadDocument(In(s), {lossy, html}); }
eml::ArchiveResult Arc(std::string_view s, bool lossy = false) { return eml::ReadArchive(In(s), {lossy, false}); }
std::string Code(std::string_view s, bool lossy = false) {
    const auto a = Doc(s, lossy);
    const auto b = Arc(s, lossy);
    if (a.failure) Check(a.document.blocks.empty() && a.report.empty(), "a failure carries a document");
    if (b.failure) Check(b.archive.entries.empty() && b.report.empty(), "a failure carries an archive");
    Check(bool(a) == bool(b) && (a || a.failure->code == b.failure->code), "document and archive readers disagree");
    return a.failure ? a.failure->code : "";
}
std::string Entry(const eml::ArchiveResult& r, std::string_view path) {
    Check(bool(r), "archive failed: " + (r.failure ? r.failure->code : ""));
    for (const auto& entry : r.archive.entries)
        if (entry.path == path) return Text(entry.data);
    std::string names;
    for (const auto& entry : r.archive.entries) names += entry.path + "|";
    throw std::runtime_error("no entry " + std::string(path) + " in " + names);
}
std::string Paths(const eml::ArchiveResult& r) {
    std::string out;
    for (const auto& entry : r.archive.entries) out += entry.path + "|";
    return out;
}
// One line per block: kind letter and level, then the text with [link] and *bold* marks.
std::string Outline(const document::Document& d, std::size_t from = 0) {
    std::string out;
    for (std::size_t i = from; i < d.blocks.size(); ++i) {
        const auto& block = d.blocks[i];
        out += "phltqrc"[static_cast<int>(block.kind)];
        if (block.kind == Kind::heading || block.kind == Kind::list_item) out += std::to_string(block.level) + (block.ordered ? "o" : "");
        out += ":";
        for (const auto& run : block.runs) {
            auto text = run.text;
            if (run.bold) text = "*" + text + "*";
            if (run.italic) text = "_" + text + "_";
            if (!run.link.empty()) text = "[" + text + "](" + run.link + ")";
            out += text;
        }
        for (const auto& row : block.rows) {
            for (const auto& cell : row) out += Joined(cell) + ",";
            out += ";";
        }
        out += "\n";
    }
    return out;
}
const std::string minimal = "From: a@example.com\n";
std::string WithBody(const std::string& headers, const std::string& body) { return minimal + "Subject: s\n" + headers + "\n" + body; }
std::string Body(const std::string& headers, const std::string& body, bool lossy = false) {
    return Entry(Arc(WithBody(headers, body), lossy), "body.txt");
}

void Messages(const registry::Registry& formats) {
    const auto sample = Text(formats.samples()[0].bytes);
    const auto d = Doc(sample);
    Check(bool(d), "sample rejected");
    Equal(Outline(d.document),
        "h1:Report for Janvier \xc3\xa9\n"
        "t:From,Zo\xc3\xab Example <zoe@example.com>,;To,Team <team@example.com>,;Date,Tue, 03 Feb 2026 10:20:30 +0000,;\n"
        "p:Hello team,\np:the caf\xc3\xa9 report is attached.\n"
        "t:Attachment,Type,Size (bytes),;r\xc3\xa9port.csv,text/csv,8,;\n", "sample document");
    Equal(Report(d.report, "alternative_bodies_not_shown"), "1", "alternative count");
    Equal(Report(d.report, "headers_not_shown"), "2", "hidden header count");
    const auto html = Doc(sample, false, true);
    Check(Outline(html.document).find("p:the *report* is attached.\n") != std::string::npos, "body=html ignored");
    const auto a = Arc(sample);
    Equal(Paths(a), "headers.txt|body.txt|body.html|r\xc3\xa9port.csv|", "sample entries");
    Equal(Entry(a, "body.txt"), "Hello team,\n\nthe caf\xc3\xa9 report is attached.", "sample body");
    Equal(Entry(a, "body.html"), "<p>Hello team,</p><p>the <b>report</b> is attached.</p>", "sample html");
    Equal(Entry(a, "r\xc3\xa9port.csv"), "a,b\n1,2\n", "sample attachment");
    Check(Entry(a, "headers.txt").find("Subject: Report for Janvier \xc3\xa9\n") != std::string::npos, "headers.txt");

    // Header table: repeated fields join, Reply-To shows, folded values unfold.
    const auto h = Doc("FROM : A <a@x>\nTo: b@x,\n\tc@x\nTo: d@x\nCc: e@x\nReply-To: f@x\nSubject: one\n two\nSubject: other\n\n");
    Equal(Outline(h.document), "h1:one two\nt:From,A <a@x>,;To,b@x, c@x, d@x,;Cc,e@x,;Reply-To,f@x,;\n", "header table");
    Equal(Report(h.report, "repeated_headers_not_shown"), "1", "repeated subject");
    Equal(Outline(Doc("To: a\n\nx").document), "h1:(no subject)\nt:To,a,;\np:x\n", "missing subject");
    Equal(Outline(Doc("From: a\r\rx\r\ry").document), "h1:(no subject)\nt:From,a,;\np:x\np:y\n", "CR line ends");
    Equal(Outline(Doc("\xef\xbb\xbfSubject: a\n\nx").document), "h1:a\np:x\n", "BOM");
    Equal(Outline(Doc("From a@x Tue Feb  3 10:20:30 2026\nSubject: a\n\nx").document), "h1:a\np:x\n", "mbox line before the header");
}

void EncodedWords() {
    const auto subject = [](const std::string& value, bool lossy = false) {
        const auto d = Doc("Subject: " + value + "\n\n", lossy);
        return d ? Joined(d.document.blocks[0].runs) : "!" + d.failure->code;
    };
    // Expected values from Python's email.header (and RFC 2047 section 8).
    const std::pair<const char*, const char*> cases[] = {
        {"=?ISO-8859-1?Q?a?=", "a"}, {"=?ISO-8859-1?Q?a?= b", "a b"}, {"=?ISO-8859-1?Q?a?= =?ISO-8859-1?Q?b?=", "ab"},
        {"=?ISO-8859-1?Q?a?=\n    =?ISO-8859-1?Q?b?=", "ab"}, {"=?ISO-8859-1?Q?a_b?=", "a b"}, {"=?ISO-8859-1?Q?a?= =?ISO-8859-2?Q?_b?=", "a b"},
        {"=?utf-8?B?4pyT?= ok", "\xe2\x9c\x93 ok"}, {"=?utf-8?B?4p?= =?utf-8?B?yT?=", "=?utf-8?B?4p?= =?utf-8?B?yT?="},
        {"=?UTF-8?Q?=E2=9C?= =?UTF-8?Q?=93?=", "\xe2\x9c\x93"}, {"=?iso-8859-15?q?=A4?=", "\xe2\x82\xac"}, {"=?windows-1252?q?=80=93?=", "\xe2\x82\xac\xe2\x80\x9c"},
        {"=?utf-16?B?/v8nEw==?=", "\xe2\x9c\x93"}, {"=?utf-16le?B?EycA2AHc?=", "\xe2\x9c\x93\xf0\x90\x80\x81"}, {"=?us-ascii*en?Q?Keith?= M", "Keith M"},
        {"=?utf-8?Q?" "?=x", "x"}, {"a=?utf-8?Q?b?=c", "abc"}, {"=?utf-8?X?b?= =? =?a =?utf-8?Q?b", "=?utf-8?X?b?= =? =?a =?utf-8?Q?b"},
        {"=?utf-8?Q?a=ZZ=4?=", "a=ZZ=4"}, {"raw \xc3\xa9", "raw \xc3\xa9"}, {"raw \xe9", "raw \xc3\xa9"}, {"=?utf-8?Q?a=0D=0ABcc:_x=00?=", "a Bcc: x"},
        {"=?koi8-r?Q?plain?=", "plain"}, {"=?koi8-r?Q?=C1?=", "!unsupported_charset"}, {"=?utf-8?Q?=FF?=", "=?utf-8?Q?=FF?="}};
    for (const auto& [in, out] : cases) Equal(subject(in), out, std::string("encoded word ") + in);
    Equal(subject("=?koi8-r?Q?=C1?= x", true), "=?koi8-r?Q?=C1?= x", "lossy keeps the encoded word");
    const auto failed = Doc("Subject: =?Big5?B?pKQ=?=\n\n");
    Check(failed.failure && failed.failure->message.find("'big5'") != std::string::npos, "the charset is not named");
    const auto archive = Arc("Subject: =?Big5?B?pKQ=?=\n\nx"); // no text is lost in headers.txt
    Equal(Entry(archive, "headers.txt"), "Subject: =?Big5?B?pKQ=?=\n", "undecodable header kept");
}

void Parameters() {
    const auto name = [](const std::string& disposition) {
        const auto a = Arc(WithBody("Content-Type: application/pdf\nContent-Disposition: " + disposition + "\n", "x"));
        return a ? a.archive.entries.at(1).path : "!" + a.failure->code;
    };
    const std::pair<std::string, std::string> cases[] = {
        {"attachment; filename=a.pdf", "a.pdf"}, {"attachment; filename=\"a b;c.pdf\"", "a b;c.pdf"}, {"attachment; filename=a b.pdf ; x=y", "a b.pdf"},
        {"attachment (note); filename=\"a\\\"b.pdf\"", "a_b.pdf"}, {"attachment; filename*=iso-8859-1'en'%A3%20rates.pdf", "\xc2\xa3 rates.pdf"},
        {"attachment; filename*0*=utf-8''r%C3%A9;\n filename*1=\"su%6d\"; filename*2*=%65.pdf", "r\xc3\xa9su%6de.pdf"},
        {"attachment; filename*1=b.pdf; filename*0=a", "ab.pdf"}, {"attachment; filename=\"plain.pdf\"; filename*=utf-8''%E2%9C%93.pdf", "\xe2\x9c\x93.pdf"},
        {"attachment; filename=\"=?utf-8?Q?=E2=9C=93.pdf?=\"", "\xe2\x9c\x93.pdf"}, {"attachment; filename*=koi8-r''%C1.pdf", "!unsupported_charset"},
        {"attachment; filename*=utf-8''%FF.pdf", "!corrupt_text"}, {"attachment", "part-1.pdf"}, {"attachment; filename=\"\"", "part-1.pdf"},
        {"attachment; filename=\"../../etc/passwd\"", ".._.._etc_passwd"}, {"attachment; filename=\"C:\\\\dir\\\\f.exe\"", "C__dir_f.exe"}, {"attachment; filename=\"..\"", "part-1.pdf"},
        {"attachment; filename=\"nul.txt\"", "_nul.txt"}, {"attachment; filename=\"a.pdf. \"", "a.pdf"}, {"attachment; filename=\"x\xe2\x80\xaegpj.exe\"", "x_gpj.exe"},
        {"attachment; filename=\"BODY.TXT\"", "BODY (2).TXT"}, {"attachment; filename=\"headers.txt\"", "headers (2).txt"},
        {"attachment; filename=\"" + std::string(400, 'a') + ".pdf\"", std::string(176, 'a') + ".pdf"}};
    for (const auto& [in, out] : cases) Equal(name(in), out, "file name " + in);
    Equal(Body("Content-Type: text/plain (comment (nested)); charset=\"iso-8859-1\" (Latin)\n", "\xe9"), "\xc3\xa9", "comments in parameters");
    std::string many = "attachment";
    for (int i = 0; i < 256; ++i) many += "; p" + std::to_string(i) + "=1";
    Equal(name(many), "part-1.pdf", "256 parameters");
    Equal(name(many + ";q=1"), "!parameter_limit", "257 parameters");
}

void Encodings() {
    const std::string qp = "Content-Transfer-Encoding: Quoted-Printable\n", b64 = "Content-Transfer-Encoding: base64\n";
    Equal(Body(qp, "a=3Db =\nc  \nd=E2=9C=93 =\r\n!\n"), "a=b c\nd\xe2\x9c\x93 !\n", "quoted-printable");
    Equal(Body(qp, "a=ZZb=4\n"), "a=ZZb=4\n", "invalid escapes stay");
    Equal(Body(b64, "aGVs\nbG8 gd29ybGQ=\n"), "hello world", "base64");
    Equal(Body(b64, "aGVs*bG8=\n-- \nlist footer"), "hello", "base64 with noise");
    Equal(Report(Arc(WithBody(b64, "aGVs*bG8=\n-- \nlist footer")).report, "base64_characters_ignored"), "13", "ignored characters are counted");
    Equal(Body(b64, "aGVsbG8=\nIHdvcmxk\nIQ==\nIQ==\n"), "hello world!!", "separately padded base64 pieces");
    Equal(Report(Arc(WithBody(b64, "aGVsbG8=\nIHdvcmxk\nIQ==\nIQ==\n")).report, "base64_pieces_joined"), "2", "joined pieces are counted");
    Equal(Body(b64, "aGVsbG8=\nIHdvcmxk\nIQ="), "hello", "an incomplete remainder is not data");
    Equal(Body("Content-Transfer-Encoding: x-uuencode\n", "begin 644 a.txt\n#0V%T\n`\nend\n"), "Cat", "uuencode");
    Equal(Code(WithBody("Content-Transfer-Encoding: x-uuencode\n", "begin 644 a\n#0V%T\n`\nend\nbegin 644 b\n#0V%T\n`\nend\n")), "truncated", "a second uuencoded file is not lost silently");
    Equal(Body("Content-Transfer-Encoding: 8bit\n", "a\r\nb\r\n"), "a\nb\n", "8bit");
    Equal(Code(WithBody("Content-Transfer-Encoding: rot13\n", "x")), "unsupported_transfer_encoding", "unknown encoding");
    Equal(Body("Content-Transfer-Encoding: rot13\n", "x", true), "x", "unknown encoding, lossy");
    Equal(Code(WithBody(b64, "aGVsb")), "truncated", "cut base64");
    Equal(Code(WithBody(b64, "aGVsbG8")), "truncated", "base64 without padding at the end of the file");
    Equal(Body(b64, "aGVsb", true), "hel", "cut base64, lossy");
    Equal(Code(WithBody(qp, "abc=")), "truncated", "cut escape");
    Equal(Code(WithBody(qp, "abc=4")), "truncated", "cut escape digit");
    Equal(Code(WithBody("Content-Transfer-Encoding: x-uuencode\n", "begin 644 a\n#0V%T\n")), "truncated", "uuencode without end");
    // Every byte value through both encodings, from Python's base64 and quopri.
    std::string all;
    for (int i = 0; i < 256; ++i) all.push_back(static_cast<char>(i));
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t length = 1; length <= all.size(); length += 17) {
        std::string encoded, escaped;
        for (std::size_t i = 0; i < length; i += 3) {
            const auto byte = [&](std::size_t n) { return n < length ? static_cast<unsigned>(static_cast<unsigned char>(all[n])) : 0u; };
            const unsigned group = byte(i) << 16 | byte(i + 1) << 8 | byte(i + 2);
            for (std::size_t k = 0; k < 4; ++k) encoded.push_back(k > 1 && i + k - 1 >= length ? '=' : table[(group >> (18 - 6 * k)) & 63]);
        }
        for (std::size_t i = 0; i < length; ++i) escaped += "=" + HexOf(all.substr(i, 1)) + (i % 20 == 19 ? "=\n" : "");
        const std::string file = "Content-Type: application/octet-stream; name=f\n";
        Equal(Entry(Arc(WithBody(file + b64, encoded)), "f"), all.substr(0, length), "all bytes in base64");
        Equal(Entry(Arc(WithBody(file + qp, escaped)), "f"), all.substr(0, length), "all bytes in quoted-printable");
    }
}

void Charsets() {
    const auto body = [](const std::string& charset, const std::string& bytes, bool lossy = false) {
        const auto a = Arc(WithBody("Content-Type: text/plain; charset=" + charset + "\n", bytes), lossy);
        return a ? Entry(a, "body.txt") : "!" + a.failure->code;
    };
    Equal(body("utf-8", "\xc3\xa9\xf0\x9f\x98\x80"), "\xc3\xa9\xf0\x9f\x98\x80", "utf-8");
    for (const std::string bad : {"\xff", "\xc3", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x9c"}) {
        Equal(body("utf-8", bad), "!corrupt_text", "malformed UTF-8 accepted");
        Check(body("utf-8", bad, true).starts_with("\xef\xbf\xbd"), "malformed UTF-8, lossy");
    }
    Equal(body("ISO-8859-1", "\xa4\xe9\xff"), "\xc2\xa4\xc3\xa9\xc3\xbf", "latin1");
    Equal(body("latin1", "\x93x\x94"), "\xe2\x80\x9cx\xe2\x80\x9d", "latin1 holding Windows-1252");
    Equal(body("ISO-8859-15", "\xa4\xa6\xa8\xb4\xb8\xbc\xbd\xbe\xe9"), "\xe2\x82\xac\xc5\xa0\xc5\xa1\xc5\xbd\xc5\xbe\xc5\x92\xc5\x93\xc5\xb8\xc3\xa9", "latin9");
    Equal(body("\"windows-1252\"", "\x80\x85\x99\xe9"), "\xe2\x82\xac\xe2\x80\xa6\xe2\x84\xa2\xc3\xa9", "windows-1252");
    Equal(body("cp1252", "\x81"), "!corrupt_text", "undefined windows-1252 byte");
    Equal(body("utf-16", "\xff\xfe" "a\0"s), "a", "utf-16 with BOM");
    Equal(body("utf-16be", "\0a\xd8\x3d\xde\x00"s), "a\xf0\x9f\x98\x80", "utf-16be surrogates");
    Equal(body("utf-16be", "\0a\0"s), "!corrupt_text", "odd utf-16");
    Equal(body("utf-16be", "\xd8\x3d\0a"s), "!corrupt_text", "lone surrogate");
    Equal(body("us-ascii", "\xc3\xa9"), "\xc3\xa9", "8-bit us-ascii that is UTF-8");
    Equal(body("us-ascii", "\xe9"), "\xc3\xa9", "8-bit us-ascii that is not UTF-8");
    Equal(body("gb2312", "ascii only"), "ascii only", "7-bit text of an ASCII superset");
    Equal(body("gb2312", "\xd6\xd0"), "!unsupported_charset", "gb2312");
    Equal(body("gb2312", "a\xd6\xd0", true), "a\xef\xbf\xbd\xef\xbf\xbd", "gb2312, lossy");
    for (const char* other : {"iso-2022-jp", "utf-7", "hz-gb-2312", "ebcdic-us", "nonsense"}) Equal(body(other, "x"), "!unsupported_charset", other);
    Equal(Report(Arc(WithBody("Content-Type: text/plain; charset=big5\n", "\xa4\xa4"), true).report, "lossy_output"), "true", "lossy_output");
    const auto meta = Arc(WithBody("Content-Type: text/html\n", "<meta charset=\"iso-8859-15\"><p>\xa4"));
    Equal(Entry(meta, "body.html"), "\xef\xbb\xbf<meta charset=\"iso-8859-15\"><p>\xe2\x82\xac", "charset from <meta>");
}

void Structure() {
    const std::string mixed = "MIME-Version: 1.0\nContent-Type: multipart/mixed; boundary=\"b b\"\n";
    const auto a = Arc(WithBody(mixed, "preamble\n--b b\n\none\n\n--b b  \nContent-Type: message/rfc822\n\nSubject: inner\n\ntext\n--b b\n"
        "Content-Type: image/png; name=i.png\nContent-ID: <1>\nContent-Disposition: inline\nContent-Transfer-Encoding: base64\n\nAAEC\n--b b\nContent-Type: image/png; name=I.PNG\n\nz\r\n--b b\n\ntwo\n--b b--\nepilogue"));
    Equal(Paths(a), "headers.txt|body.txt|message-2.eml|i.png|I (2).PNG|part-5.txt|", "mixed entries");
    Equal(Entry(a, "body.txt"), "one\n", "first text");
    Equal(Entry(a, "message-2.eml"), "Subject: inner\n\ntext", "attached message");
    Equal(Entry(a, "i.png"), "\0\1\2"s, "inline image");
    Equal(Entry(a, "I (2).PNG"), "z", "the line break before a delimiter is not content");
    Equal(Entry(a, "part-5.txt"), "two", "second text");
    Check(Report(a.report, "multipart_preambles_dropped") == "1" && Report(a.report, "multipart_epilogues_dropped") == "1" && Report(a.report, "content_ids_dropped") == "1", "dropped content is counted");
    // A digest defaults to messages; named text is a file unless it stands first.
    Equal(Paths(Arc(WithBody("Content-Type: multipart/digest; boundary=x\n", "--x\n\nFrom: a\n\nm\n--x--"))), "headers.txt|message-1.eml|", "digest");
    Equal(Paths(Arc(WithBody("Content-Type: multipart/mixed; boundary=x\n", "--x\nContent-Type: text/plain; name=m.txt\n\nm\n--x\nContent-Type: text/plain; name=n.txt\n\nn\n--x--"))),
        "headers.txt|body.txt|n.txt|", "named text");
    // alternative( plain blank, related( html, image ) ): the blank plain text does not win.
    const std::string alternative = "Content-Type: multipart/alternative; boundary=x\n";
    const auto r = Doc(WithBody(alternative, "--x\n\n \n--x\nContent-Type: multipart/related; boundary=y\n\n--y\nContent-Type: text/html\n\n<p>rich\n--y\nContent-Type: image/gif\n\ng\n--y--\n--x--\n"));
    Equal(Outline(r.document, 2), "p:rich\nt:Attachment,Type,Size (bytes),;(unnamed),image/gif,1,;\n", "blank plain alternative");
    // Encrypted and signed content is reported, kept and not decrypted.
    const auto pgp = Arc(WithBody("Content-Type: multipart/encrypted; protocol=\"application/pgp-encrypted\"; boundary=x\n",
        "--x\nContent-Type: application/pgp-encrypted\n\nVersion: 1\n--x\nContent-Type: application/octet-stream; name=encrypted.asc\n\n-----BEGIN PGP MESSAGE-----\n--x--"));
    Equal(Paths(pgp), "headers.txt|part-1.txt|encrypted.asc|", "PGP/MIME entries");
    Equal(Report(pgp.report, "encrypted_parts_not_decrypted"), "1", "PGP/MIME report");
    const auto smime = Doc(WithBody("Content-Type: application/pkcs7-mime; smime-type=enveloped-data; name=smime.p7m\nContent-Transfer-Encoding: base64\n", "MIAGCSqGSIb3DQEHA6CA"));
    Equal(Report(smime.report, "encrypted_parts_not_decrypted"), "1", "S/MIME report");
    Equal(Report(Doc(WithBody("Content-Type: application/pkcs7-mime; smime-type=signed-data\n", "x")).report, "smime_signed_parts_not_unpacked"), "1", "opaque signature");
    Equal(Report(Doc(WithBody("", "-----BEGIN PGP MESSAGE-----\nx")).report, "encrypted_parts_not_decrypted"), "1", "inline PGP");
    const auto sign = Doc(WithBody("Content-Type: multipart/signed; boundary=x\n", "--x\n\nsigned text\n--x\nContent-Type: application/pgp-signature; name=s.asc\n\ns\n--x--"));
    Equal(Outline(sign.document, 2), "p:signed text\nt:Attachment,Type,Size (bytes),;s.asc,application/pgp-signature,1,;\n", "signed");
    Equal(Report(sign.report, "signatures_not_verified"), "1", "signature report");
    // Damage.
    Equal(Code("hello world\n"), "not_a_message", "no headers");
    Equal(Code("\n\n"), "not_a_message", "blank file");
    Equal(Code("Key: value\nOther: value\n\nx"), "not_a_message", "unknown headers");
    Equal(Code("Subject: cut"), "truncated", "cut header");
    Equal(Code(WithBody("Content-Type: multipart/mixed\n", "x")), "missing_boundary", "no boundary");
    Equal(Body("Content-Type: multipart/mixed\n", "x", true), "x", "no boundary, lossy");
    Equal(Code(WithBody(mixed, "--b b\n\nx\n")), "truncated", "no closing boundary");
    Equal(Body(mixed, "--b b\n\nx\n", true), "x\n", "no closing boundary, lossy");
    const auto unclosed = Arc(WithBody(mixed, "--b b\nContent-Type: multipart/mixed; boundary=in\n\n--in\n\nx\n--b b--\n"));
    Equal(Entry(unclosed, "body.txt"), "x", "inner multipart without its closing boundary");
    Equal(Report(unclosed.report, "unclosed_multiparts"), "1", "unclosed count");
    Equal(Code(WithBody(mixed, "--b b\nContent-Type: multipart/mixed; boundary=in\n\nx\n--b b--\n")), "malformed_multipart", "unused inner boundary");
    Equal(Body(mixed, "--b b--\n--b b\n\nlate\n--b b--\n"), "late", "parts after the closing boundary");
}

void Html() {
    const auto html = [](const std::string& s) {
        const auto d = Doc("Subject: s\nContent-Type: text/html; charset=utf-8\n\n" + s);
        Check(bool(d), "html rejected");
        return Outline(d.document, 1);
    };
    const std::pair<const char*, const char*> cases[] = {
        {"<html><head><title>T</title><style>p{}</style><script>if(a<b)'</p>'</script></head><body><P>One\n  two</P><div>Three</div>", "p:One two\np:Three\n"},
        {"a <b>bold</b> and <i>it</i> <a href='https://e.com/?a=1&amp;b=2'>li<b>nk</b></a>.", "p:a *bold* and _it_ [li](https://e.com/?a=1&b=2)[*nk*](https://e.com/?a=1&b=2).\n"},
        {"<h2>Head</h2>text<hr><blockquote>quoted<p>more</blockquote>after", "h2:Head\np:text\nr:\nq:quoted\nq:more\np:after\n"},
        {"<ul><li>a<li>b<ol><li>c</ol></ul><p>d", "l0:a\nl0:b\nl1o:c\np:d\n"},
        {"line<br>two<br><br>para", "p:line\ntwo\np:para\n"}, {"<table><tr><td>a</td><td>b</td></tr><tr><td>c</table>", "p:a\tb\np:c\n"},
        {"<pre>a\n  b</pre>", "p:a\n  b\n"}, {"&lt;&amp;&eacute;&copy&#8364;&#x80;&#0;&bogus;&nbsp;x &", "p:<&\xc3\xa9\xc2\xa9\xe2\x82\xac\xe2\x82\xac\xef\xbf\xbd&bogus;\xc2\xa0x &\n"},
        {"a<!-- <p>no</p> -->b<!DOCTYPE x>c<?php ?>d", "p:abcd\n"}, {"1 < 2 <3", "p:1 < 2 <3\n"}, {"<p>&nbsp;</p><p> </p>x", "p:x\n"},
        {"<img src=x alt='A cat'>!", "p:A cat!\n"}, {"x<a href=\"unfinished", "p:x\n"}, {"x<script>never", "p:x\n"}, {"x<!-- never", "p:x\n"}, {"</b></ul></blockquote>x", "p:x\n"},
        {"<a href='?a=1&copy=2&reg=x&amp;b&eacute;'>t</a>", "p:[t](?a=1&copy=2&reg=x&b\xc3\xa9)\n"},
        {"<a href=u>a<b></b>b</a><a href=u>c</a><a href=v>d</a>e", "p:[abc](u)[d](v)e\n"},
        {"<a title='>' href=http://e.com/>t</a>", "p:[t](http://e.com/)\n"}};
    for (const auto& [in, out] : cases) Equal(html(in), out, std::string("html ") + in);
    Equal(Report(Doc("Subject: s\nContent-Type: text/html\n\nx<img src=a>y<a href=\"cut").report, "html_images_not_shown"), "1", "image count");
    Equal(Report(Doc("Subject: s\nContent-Type: text/html\n\nx<a href=\"cut").report, "html_unfinished_markup_bytes_dropped"), "12", "unfinished markup count");
    // Plain text: paragraphs, format=flowed (RFC 3676), control characters.
    Equal(Outline(Doc(WithBody("", "a\nb\n\n\nc  \x07\x1b[0m")).document, 2), "p:a\nb\np:c  [0m\n", "plain paragraphs");
    Equal(Outline(Doc(WithBody("Content-Type: text/plain; format=flowed\n", "one \ntwo\n>> q \n>> r\n From x\n-- \nsig")).document, 2), "p:one two\n>> q r\nFrom x\n--\nsig\n", "format=flowed");
    Equal(Outline(Doc(WithBody("Content-Type: text/plain; format=flowed; delsp=yes\n", "ab \ncd")).document, 2), "p:abcd\n", "delsp");
}

void Mailboxes() {
    const std::string box = "From a@x Tue Feb  3 10:20:30 2026\nSubject: 1\n\nx\n>From y\n>>From z\n\nFrom here it goes on.\n\n"
        "From - Wed, 04 Feb 2026 11:00:00 +0100\r\nSubject: 2\r\n\r\ny\r\n\r\nFrom -\nSubject: 3\n\n\nFrom b@x Tue Feb  3 10:20 PST 2026\nSubject: 4\n";
    const auto r = eml::ReadMbox(In(box));
    Equal(Paths(r), "0001.eml|0002.eml|0003.eml|0004.eml|", "mailbox entries");
    Equal(Entry(r, "0001.eml"), "Subject: 1\n\nx\nFrom y\n>From z\n\nFrom here it goes on.\n", "first message");
    Equal(Entry(r, "0002.eml"), "Subject: 2\r\n\r\ny\r\n", "second message");
    Equal(Entry(r, "0003.eml"), "Subject: 3\n\n", "third message");
    Equal(Entry(r, "0004.eml"), "Subject: 4\n", "fourth message");
    const auto& e = r.archive.entries;
    Check(e[0].hasModified && e[0].modifiedUnixSeconds == 1770114030, "separator date");
    Check(e[1].hasModified && e[1].modifiedUnixSeconds == 1770199200, "separator date with an offset");
    Check(!e[2].hasModified && !e[3].hasModified, "no date from an undated line or unknown zone");
    Check(Report(r.report, "messages") == "4" && Report(r.report, "from_lines_unescaped") == "2" && Report(r.report, "unescaped_from_lines_kept") == "1", "mailbox report");
    Check(Entry(eml::ReadMbox(In(box), false), "0001.eml").find("\n>From y\n>>From z\n") != std::string::npos, "unescape_from=false ignored");
    Equal(eml::ReadMbox(In("Subject: x\n\n")).failure->code, "not_mbox", "not a mailbox");
    for (const char* prose : {"From here to eternity\nis a film.\n", "From \n", "From a@example.com\n"}) {
        const auto r = eml::ReadMbox(In(prose));
        Check(r.failure && r.failure->code == "not_mbox", std::string("prose read as a mailbox: ") + prose);
    }
    Check(bool(eml::ReadMbox(In("From a@example.com\nSubject: x\n\ny\n"))), "undated first separator");
    eml::Limits limits;
    limits.maximumMessages = 4;
    Check(bool(eml::ReadMbox(In(box), true, limits)), "message limit too tight");
    limits.maximumMessages = 3;
    Equal(eml::ReadMbox(In(box), true, limits).failure->code, "message_limit", "message limit ignored");
    limits = {};
    limits.maximumSourceBytes = box.size() - 1;
    Equal(eml::ReadMbox(In(box), true, limits).failure->code, "source_limit", "mailbox source limit ignored");
    limits = {};
    limits.maximumModelBytes = box.size() - 1;
    Equal(eml::ReadMbox(In(box), true, limits).failure->code, "model_limit", "mailbox model limit ignored");
    Check(eml::LooksLikeMbox(In(box)) && !eml::LooksLikeMbox(In("From here on\n")) && !eml::LooksLikeMessage(In(box)), "mailbox sniffing");
}

void Bounds() {
    const auto nested = [](int depth) {
        std::string s = minimal;
        for (int i = 0; i < depth; ++i) s += "Content-Type: multipart/mixed; boundary=b" + std::to_string(i) + "_\n\n--b" + std::to_string(i) + "_\n";
        s += "\ndeep\n";
        for (int i = depth; i--;) s += "--b" + std::to_string(i) + "_--\n";
        return s;
    };
    Equal(Entry(Arc(nested(32)), "body.txt"), "deep", "32 levels");
    Equal(Code(nested(33)), "nesting_limit", "33 levels");
    std::string parts = WithBody("Content-Type: multipart/mixed; boundary=b\n", "");
    for (int i = 0; i < 9; ++i) parts += "--b\nContent-Type: image/png; name=same.png\n\nx\n";
    parts += "--b--\n";
    eml::Limits limits;
    limits.maximumParts = 10;
    Check(bool(eml::ReadArchive(In(parts), {}, limits)) && bool(eml::ReadDocument(In(parts), {}, limits)), "part limit too tight");
    std::set<std::string> unique;
    const auto archive = Arc(parts);
    for (const auto& entry : archive.archive.entries) unique.insert(entry.path);
    Check(unique.size() == 10 && unique.contains("same (9).png"), "names are not unique");
    limits.maximumParts = 9;
    Equal(eml::ReadDocument(In(parts), {}, limits).failure->code, "part_limit", "part limit ignored");
    const auto message = WithBody("", "a\n\nb\n\nc");
    limits = {};
    limits.maximumBlocks = 5; // heading, table, three paragraphs
    Check(bool(eml::ReadDocument(In(message), {}, limits)), "block limit too tight");
    limits.maximumBlocks = 4;
    Equal(eml::ReadDocument(In(message), {}, limits).failure->code, "block_limit", "block limit ignored");
    limits = {};
    limits.maximumSourceBytes = message.size();
    Check(bool(eml::ReadDocument(In(message), {}, limits)), "source limit too tight");
    limits.maximumSourceBytes = message.size() - 1;
    Equal(eml::ReadDocument(In(message), {}, limits).failure->code, "source_limit", "source limit ignored");
    limits = {};
    limits.maximumHeaders = 2;
    Check(bool(eml::ReadDocument(In(message), {}, limits)), "header limit too tight");
    limits.maximumHeaders = 1;
    Equal(eml::ReadDocument(In(message), {}, limits).failure->code, "header_limit", "header count ignored");
    limits = {};
    limits.maximumHeaderBytes = static_cast<std::uint32_t>(message.find("\n\n") + 2);
    Check(bool(eml::ReadDocument(In(message), {}, limits)), "header byte limit too tight");
    limits.maximumHeaderBytes -= 2;
    Equal(eml::ReadDocument(In(message), {}, limits).failure->code, "header_limit", "header bytes ignored");
    // The model budget has one threshold, above which the result does not change.
    limits = {};
    std::uint64_t low = 0, high = 100000;
    while (high - low > 1) {
        limits.maximumModelBytes = (low + high) / 2;
        const auto r = eml::ReadDocument(In(message), {}, limits);
        if (r) high = limits.maximumModelBytes;
        else {
            Equal(r.failure->code, "model_limit", "model limit");
            low = limits.maximumModelBytes;
        }
    }
    Check(low > message.size(), "model budget does not cover the text");
    // A long link target repeated by many runs is charged for every copy.
    std::string bomb = "Subject: s\nContent-Type: text/html\n\n<a href='http://" + std::string(100000, 'x') + "'>";
    for (int i = 0; i < 100000; ++i) bomb += "<b>a</b>b";
    Equal(Doc(bomb).failure->code, "model_limit", "link amplification");
    // One long link over many style changes that start no run is not compared at each of them.
    std::string restyled = "Subject: s\nContent-Type: text/html\n\n<a href='http://" + std::string(4'000'000, 'x') + "'>";
    for (int i = 0; i < 1'000'000; ++i) restyled += "x<b></b>";
    Check(Outline(Doc(restyled).document, 1).size() > 5'000'000, "long link over many style changes");
    // Shapes that would be quadratic in a careless reader.
    for (const char* unit : {"=?", "=?a?q?", "(", "\"", ";a*=", "<!--", "<a ", "<a b=\"", "</", "&", "&#", "<script>", "<ul>", "<b>", "<br>", "\\", "--b\n", "a:\n", "<td>", "From \n"}) {
        std::string many;
        while (many.size() < 400000) many += unit;
        std::string folded = many;
        for (std::size_t i = 900; i < folded.size(); i += 900) folded[i] = ' ';
        (void)Doc("Subject: " + folded + "\n\n");
        (void)Doc("Subject: s\nContent-Type: " + folded + "\n\nx");
        (void)Doc("Subject: s\nContent-Type: text/html\n\n" + many, true);
        (void)Doc("Subject: s\nContent-Type: multipart/mixed; boundary=b\n\n" + many, true);
        (void)Arc(many);
        (void)eml::ReadMbox(In("From a\nSubject: x\n\n" + many));
        ++checks;
    }
}

void Validate(const eml::ArchiveResult& r) {
    std::set<std::string> paths;
    for (const auto& entry : r.archive.entries) {
        const auto& p = entry.path;
        bool ok = !p.empty() && p != "." && p != ".." && paths.insert(p).second;
        for (const char c : p) ok = ok && c != '/' && c != '\\' && c != ':' && static_cast<unsigned char>(c) >= 0x20 && c != 0x7f;
        if (!ok) throw std::runtime_error("unsafe entry path");
    }
}
void Sweeps(const registry::Registry& formats) {
    const auto sample = Text(formats.samples()[0].bytes);
    const auto start = sample.find('\n') + 1, end = sample.rfind("--outer--") + 9;
    for (std::size_t cut = 0; cut < sample.size(); ++cut) {
        const auto part = std::string_view(sample).substr(0, cut);
        // Once the multipart type is known, only the closing boundary completes the message.
        if (cut >= start && cut < end) Check(!Doc(part) && !Arc(part), "truncated message accepted at " + std::to_string(cut));
        (void)Doc(part, true);
        Validate(Arc(part, true));
    }
    Check(bool(Doc(std::string_view(sample).substr(0, end))), "complete message rejected");
    std::uint32_t seed = 20260203;
    const auto next = [&] { return seed = seed * 1664525u + 1013904223u, seed >> 8; };
    static constexpr std::string_view interesting("\0\r\n\t =?;:\"'<>&()-*%/\\\xff\xc3\x80" "A0", 26);
    std::size_t accepted = 0;
    for (int round = 0; round < 30000; ++round) {
        const auto& source = formats.samples()[static_cast<std::size_t>(round) % formats.samples().size()];
        auto bytes = Text(source.bytes);
        for (auto edits = 1 + next() % 4; edits--;) {
            const auto at = next() % bytes.size();
            switch (next() % 4) {
                case 0: bytes[at] = static_cast<char>(next()); break;
                case 1: bytes[at] = interesting[next() % interesting.size()]; break;
                case 2: bytes.erase(at, 1 + next() % 8); break;
                default: bytes.insert(at, bytes.substr(next() % bytes.size(), next() % 64)); break;
            }
            if (bytes.empty()) bytes = "x";
        }
        const bool lossy = next() % 2;
        if (source.format == "mbox") {
            const auto r = eml::ReadMbox(In(bytes));
            Validate(r);
            accepted += bool(r);
            continue;
        }
        const auto d = Doc(bytes, lossy, next() % 2);
        const auto a = Arc(bytes, lossy);
        Validate(a);
        accepted += bool(d);
        Check(d ? !d.document.blocks.empty() : !d.failure->code.empty() && !d.failure->message.empty() && d.document.blocks.empty(), "untyped failure");
        Check(!lossy || a || a.failure->code == "not_a_message" || a.failure->code == "nesting_limit", "lossy reading failed: " + (a ? "" : a.failure->code));
        if (round % 16 == 0) Check(Outline(d.document) == Outline(Doc(bytes, lossy).document) || d, "not deterministic");
    }
    Check(accepted > 5000, "the mutation sweep accepts almost nothing");
}

std::string Flatten(const registry::Model& model) {
    if (model.kind == "document") return Outline(registry::ModelAs<document::Document>(model));
    std::string out;
    for (const auto& entry : registry::ModelAs<models::Archive>(model).entries) out += entry.path + "=" + Text(entry.data) + "\n";
    return out;
}
void Registry() {
    registry::Registry formats;
    arken_fmt_eml_register(formats);
    Check(formats.format("eml") && formats.formatForFileName("Mail.EML") == formats.format("eml") && formats.formatForFileName("in.mbox") == formats.format("mbox"), "format lookup failed");
    for (const char* kind : {"document", "archive"}) { // stand-ins for the real encoders
        registry::FormatInfo info;
        info.id = kind; info.name = kind; info.family = "test"; info.extensions = {kind}; info.mediaType = "text/plain";
        formats.addFormat(info);
        registry::Encoder encoder;
        encoder.format = kind; encoder.model = kind;
        encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
            registry::Encoded result;
            const auto text = Flatten(model);
            result.bytes.assign(In(text).begin(), In(text).end());
            return result;
        };
        formats.addEncoder(std::move(encoder));
    }
    for (const auto& sample : formats.samples()) {
        for (const auto& info : {formats.format("eml"), formats.format("mbox")})
            Check(info->sniff(sample.bytes) == (info->id == sample.format), "sniffing is not exclusive");
        const auto archive = formats.convert(sample.format, "archive", sample.bytes);
        Check(bool(archive) && archive.route == "decode:archive:encode", "archive route failed");
        Check(formats.convert(sample.format, "archive", sample.bytes).bytes == archive.bytes, "archive route is not deterministic");
        Check(formats.canConvert(sample.format, "document") == (sample.format == "eml"), "document routes");
        if (sample.format != "eml") continue;
        const auto text = formats.convert("eml", "document", sample.bytes);
        Check(bool(text) && text.route == "decode:document:encode", "document route failed");
        Check(formats.convert("eml", "document", sample.bytes).bytes == text.bytes, "document route is not deterministic");
    }
    const auto& sample = formats.samples()[0].bytes;
    const auto code = [&](const char* format, const char* to, const char* name, const char* value, const std::vector<std::byte>& bytes) {
        registry::Options options;
        options.set(name, value);
        const auto r = formats.convert(format, to, bytes, options);
        return r ? std::string() : r.failure->code;
    };
    Equal(code("eml", "document", "body", "html", sample), "", "body option");
    Equal(code("eml", "document", "body", "both", sample), "invalid_options", "bad body option");
    Equal(code("eml", "document", "lossy", "1", sample), "invalid_options", "bad lossy option");
    Equal(code("eml", "archive", "lossy", "true", sample), "", "lossy option");
    Equal(code("eml", "archive", "body", "html", sample), "invalid_options", "undeclared option");
    Equal(code("mbox", "archive", "unescape_from", "false", formats.samples()[2].bytes), "", "unescape option");
    Equal(code("mbox", "archive", "unescape_from", "no", formats.samples()[2].bytes), "invalid_options", "bad unescape option");
    registry::Limits limits;
    limits.maximumItems = 4; // root, inner container, two texts; the attachment is the fifth part
    Equal(formats.convert("eml", "archive", sample, {}, limits).failure->code, "part_limit", "item limit ignored");
    limits = {};
    limits.maximumModelBytes = 100;
    Equal(formats.convert("eml", "document", sample, {}, limits).failure->code, "model_limit", "model limit ignored");
    Messages(formats);
    Sweeps(formats);
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(eml::revision).c_str());
            return 0;
        }
        if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) return Dump(argv[i + 1], argc > i + 2);
    }
    try {
        EncodedWords();
        Parameters();
        Encodings();
        Charsets();
        Structure();
        Html();
        Mailboxes();
        Bounds();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    if (failures) return 1;
    std::printf("EML and mbox format checks passed: %u\n", checks);
    return 0;
}
