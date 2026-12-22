#include "arken_fmt_plist_v1/plist.hpp"
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace {
namespace plist = arken::fmt::plist;
namespace registry = arken::file_conversion::v1::registry;
using namespace std::string_literals;
using namespace std::string_view_literals;
using plist::Error;
using plist::Flavour;
using plist::Value;
using plist::ValueKind;

unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::vector<std::byte> Raw(std::string_view text) {
    std::vector<std::byte> out(text.size());
    if (!text.empty()) std::memcpy(out.data(), text.data(), text.size());
    return out;
}
std::string Text(const std::vector<std::byte>& bytes) {
    std::string out;
    for (const auto b : bytes) out.push_back(static_cast<char>(b));
    return out;
}
std::string Hex(const void* data, std::size_t size) {
    std::string out;
    for (std::size_t i = 0; i < size; ++i) {
        const auto b = static_cast<const unsigned char*>(data)[i];
        out += "0123456789abcdef"[b >> 4];
        out += "0123456789abcdef"[b & 15];
    }
    return out;
}
// One typed token per value; tests and oracle.py compare models through it.
void Dump(const Value& v, std::string& out) {
    switch (v.kind) {
        case ValueKind::null: out += "N\n"; break;
        case ValueKind::boolean: out += v.boolean ? "T\n" : "F\n"; break;
        case ValueKind::integer: out += "I" + std::to_string(v.integer) + "\n"; break;
        case ValueKind::unsignedInteger: out += "I" + std::to_string(v.unsignedInteger) + "\n"; break;
        case ValueKind::real: {
            char text[24];
            std::snprintf(text, sizeof text, "R%016llx\n", static_cast<unsigned long long>(std::bit_cast<std::uint64_t>(v.real)));
            out += std::isnan(v.real) ? "Rnan\n" : text;
            break;
        }
        case ValueKind::text: out += "S" + Hex(v.text.data(), v.text.size()) + "\n"; break;
        case ValueKind::bytes: out += "B" + Hex(v.bytes.data(), v.bytes.size()) + "\n"; break;
        case ValueKind::timestamp: out += "D" + v.text + "\n"; break;
        case ValueKind::array:
            out += "[" + std::to_string(v.array.size()) + "\n";
            for (const auto& item : v.array) Dump(item, out);
            break;
        case ValueKind::object:
            out += "{" + std::to_string(v.object.size()) + "\n";
            for (const auto& member : v.object) {
                out += "K" + Hex(member.name.data(), member.name.size()) + "\n";
                Dump(member.value, out);
            }
            break;
    }
}
std::string Dump(const Value& v) {
    std::string out;
    Dump(v, out);
    return out;
}
plist::ReadResult Read(std::string_view text, const plist::ReadOptions& options = {}, const plist::Limits& limits = {}) {
    return plist::Read(Raw(text), options, limits);
}
std::string Wrap(std::string_view body) { return "<plist version=\"1.0\">" + std::string(body) + "</plist>"; }
void Is(std::string_view body, const std::string& dump) {
    const auto read = Read(Wrap(body));
    Check(bool(read), "rejected " + std::string(body) + ": " + std::string(plist::ErrorCode(read.error)));
    Check(Dump(read.value) == dump, "wrong value for " + std::string(body) + ": " + Dump(read.value));
}
void Fails(std::string_view document, Error error) {
    const auto read = Read(document);
    Check(read.error == error, "expected " + std::string(plist::ErrorCode(error)) + ", got " + std::string(plist::ErrorCode(read.error))
        + " for " + std::string(document.substr(0, 100)));
    Check(read.value.kind == ValueKind::null, "a failed read returned a value");
}
plist::WriteResult Put(const Value& value, Flavour flavour) {
    plist::WriteOptions options;
    options.flavour = flavour;
    return plist::Write(value, options);
}

// ---- Binary builder: raw objects in, a complete file out -------------------------------------
std::string Big(std::uint64_t value, std::size_t size) {
    std::string out;
    for (std::size_t i = size; i-- > 0;) out.push_back(static_cast<char>((value >> (i * 8)) & 0xff));
    return out;
}
std::string Build(const std::vector<std::string>& objects, std::size_t offsetBytes = 1, std::size_t referenceBytes = 1,
                  std::uint64_t top = 0, std::string_view magic = "bplist00") {
    std::string out(magic), table;
    for (const auto& object : objects) {
        table += Big(out.size(), offsetBytes);
        out += object;
    }
    const auto at = out.size();
    out += table + std::string(6, '\0') + Big(offsetBytes, 1) + Big(referenceBytes, 1) + Big(objects.size(), 8) + Big(top, 8) + Big(at, 8);
    return out;
}
void BinaryIs(const std::string& file, const std::string& dump) {
    const auto read = Read(file);
    Check(bool(read), "binary rejected: " + std::string(plist::ErrorCode(read.error)) + ", expected " + dump);
    Check(Dump(read.value) == dump, "wrong binary value: " + Dump(read.value) + ", expected " + dump);
}

Value Everything() {
    auto root = Value::Object();
    const auto add = [&](const char* name, Value v) { root.object.push_back({name, std::move(v)}); };
    add("text", Value::Text("caf\xc3\xa9 \xf0\x9f\x98\x80 <&> \"'\r\n\t]]>"));
    add("empty", Value::Text(""));
    add("ascii", Value::Text("text"));
    add("min", Value::Integer(INT64_MIN));
    add("minus", Value::Integer(-1));
    add("zero", Value::Integer(0));
    add("byte", Value::Integer(255));
    add("short", Value::Integer(256));
    add("word", Value::Integer(65536));
    add("long", Value::Integer(4294967296));
    add("max", Value::Integer(INT64_MAX));
    add("umax", Value::Unsigned(UINT64_MAX));
    add("real", Value::Real(0.1));
    add("negative zero", Value::Real(-0.0));
    add("whole", Value::Real(1));
    add("tiny", Value::Real(5e-324));
    add("huge", Value::Real(std::numeric_limits<double>::max()));
    add("inf", Value::Real(std::numeric_limits<double>::infinity()));
    add("-inf", Value::Real(-std::numeric_limits<double>::infinity()));
    add("nan", Value::Real(std::numeric_limits<double>::quiet_NaN()));
    add("yes", Value::Boolean(true));
    add("no", Value::Boolean(false));
    add("date", Value::Timestamp("2026-01-31T12:00:00Z"));
    add("past", Value::Timestamp("0000-01-01T00:00:00Z"));
    add("future", Value::Timestamp("9999-12-31T23:59:59Z"));
    std::vector<std::byte> bytes;
    for (int i = 0; i < 300; ++i) bytes.push_back(std::byte(i & 255));
    add("bytes", Value::Bytes(bytes));
    add("no bytes", Value::Bytes({}));
    auto array = Value::Array();
    for (int i = 0; i < 40; ++i) array.array.push_back(Value::Integer(i % 20));
    array.array.push_back(Value::Array());
    array.array.push_back(Value::Object());
    add("array", array);
    auto uid = Value::Object();
    uid.object.push_back({"CF$UID", Value::Integer(70000)});
    add("uid", uid);
    return root;
}

void Xml() {
    Is("<string>a &lt;&gt;&amp;&quot;&apos;&#65;&#x1F600;</string>", "S61203c3e26222741f09f9880\n");
    Is("<string/>", "S\n");
    Is("<string></string>", "S\n");
    Is("<string>a\r\nb\rc\n</string>", "S610a620a630a\n");
    Is("<string>a&#13;</string>", "S610d\n");
    Is("<string>a<![CDATA[<b>&amp;\r\n]]]]>c</string>", "S613c623e26616d703b0a5d5d63\n");
    Is("<string>a<!-- x -->b<?p q?>c</string>", "S616263\n");
    Is("<string> pad </string >", "S2070616420\n");
    Is("<integer>0</integer>", "I0\n");
    Is("<integer> -12 </integer>", "I-12\n");
    Is("<integer>+7</integer>", "I7\n");
    Is("<integer>0xfF</integer>", "I255\n");
    Is("<integer>-0x10</integer>", "I-16\n");
    Is("<integer>-9223372036854775808</integer>", "I-9223372036854775808\n");
    Is("<integer>18446744073709551615</integer>", "I18446744073709551615\n");
    Is("<real>1</real>", "R3ff0000000000000\n");
    Is("<real>+1.5e0</real>", "R3ff8000000000000\n");
    Is("<real>-.5</real>", "Rbfe0000000000000\n");
    Is("<real>NaN</real>", "Rnan\n");
    Is("<real>-Infinity</real>", "Rfff0000000000000\n");
    Is("<real>+inf</real>", "R7ff0000000000000\n");
    Is("<real>1e-400</real>", "R0000000000000000\n");
    Is("<real>-0.0000001e-330</real>", "R8000000000000000\n");
    Is("<true/>", "T\n");
    Is("<false></false>", "F\n");
    Is("<date>2004-02-29T23:59:59Z</date>", "D2004-02-29T23:59:59Z\n");
    Is("<date>2004-02-29T23:59:59.1250Z</date>", "D2004-02-29T23:59:59.125Z\n");
    Is("<date>2004-01-01T00:30:00+01:00</date>", "D2003-12-31T23:30:00Z\n");
    Is("<date>2004Z</date>", "D2004-01-01T00:00:00Z\n");
    Is("<date>2004-03-01T10Z</date>", "D2004-03-01T10:00:00Z\n");
    Is("<data>\n\tAAEC\n\tAw==\n</data>", "B00010203\n");
    Is("<data>AAECAw</data>", "B00010203\n");
    Is("<data>AAECAwQ=</data>", "B0001020304\n");
    Is("<data/>", "B\n");
    Is("<data>AAECAwQ==</data>", "B0001020304\n");
    Is("<data>AAEC==</data>", "B000102\n");
    for (const auto* odd : {"AA", "AA=", "AAA", "AAA==", "AAAA=", "AAAA=="})
        Check(Read(Wrap("<data>" + std::string(odd) + "</data>")).statistics.paddingRepaired == 1, "padding repair not counted");
    for (const auto* even : {"", "AA==", "AAA=", "AAAA"})
        Check(Read(Wrap("<data>" + std::string(even) + "</data>")).statistics.paddingRepaired == 0, "padding repair miscounted");
    Is("<array/>", "[0\n");
    Is("<array> <!-- c --> <true/><array><false/></array></array>", "[2\nT\n[1\nF\n");
    Is("<dict><key>b</key><true/><key>a</key><dict/></dict>", "{2\nK62\nT\nK61\n{0\n");
    Is("<dict><key/><string>x</string></dict>", "{1\nK\nS78\n");
    Is("<dict><key>CF$UID</key><integer>5</integer></dict>", "{1\nK4346245549" "44\nI5\n");

    Check(bool(Read("<true/>")), "a root without <plist> was rejected");
    Check(bool(Read(" \n<?xml version='1.0'?><!DOCTYPE plist SYSTEM \"x>y\" [<!-- it's ] --><!ENTITY a \"]>\"><?p ]>?>]><plist><true/></plist>\n<!-- end -->")),
        "DOCTYPE with an internal subset was rejected");
    const auto counted = Read("<?xml version=\"1.0\"?><!DOCTYPE plist []><!--a--><?b c?><plist version=\"1.0\" x='1'><array q=\"2\"><!--d--><string>\x01&#2;</string>"
        "<real>0.1234567890123456789</real><real>1e-999</real><date>2001-01Z</date><date>2001-01-01T00:00:00.0000000001Z</date></array></plist>");
    const auto& s = counted.statistics;
    Check(bool(counted) && s.comments == 2 && s.instructions == 1 && s.attributes == 2 && s.internalSubset && s.controlCharacters == 2
        && s.realsRounded == 1 && s.realsUnderflowed == 1 && s.datesCompleted == 1 && s.datesRounded == 1 && s.values == 6 && s.depth == 1
        && s.encoding == "utf-8", "statistics are wrong");

    Fails("", Error::not_a_property_list);
    Fails("hello", Error::not_a_property_list);
    Fails("{ a = b; }", Error::unsupported_variant);
    Fails("// !$*UTF8*$!\n{}", Error::unsupported_variant);
    Fails("\"key\" = \"value\";", Error::unsupported_variant);
    Fails("<html></html>", Error::not_a_property_list);
    Fails("<plist/>", Error::empty_document);
    Fails("<plist> </plist>", Error::empty_document);
    Fails("<plist><true/><true/></plist>", Error::multiple_roots);
    Fails("<plist><true/>x</plist>", Error::unexpected_text);
    Fails("<plist><true/></plist>x", Error::trailing_content);
    Fails("<plist><true/></plist><plist/>", Error::trailing_content);
    Fails("<plist><true/></dict>", Error::syntax_error);
    Fails("<plist><true>x</true></plist>", Error::unexpected_text);
    Fails("<plist><null/></plist>", Error::unknown_element);
    Fails("<plist><plist/></plist>", Error::unexpected_element);
    Fails("<plist><key>a</key></plist>", Error::unexpected_element);
    Fails("<plist><string>a<true/></string></plist>", Error::unexpected_element);
    Fails("<plist><string>a<b/></string></plist>", Error::unknown_element);
    Fails("<plist><string>&x;</string></plist>", Error::unsupported_entity);
    Fails("<!DOCTYPE plist [<!ENTITY x \"y\">]><plist><string>&x;</string></plist>", Error::unsupported_entity);
    Fails("<plist><string>a & b, a long tail follows</string></plist>", Error::syntax_error);
    Fails("<plist><string>&#0;</string></plist>", Error::invalid_text);
    Fails("<plist><string>&#xD800;</string></plist>", Error::invalid_text);
    Fails("<plist><string>&#x110000;</string></plist>", Error::invalid_text);
    Fails("<plist><string>&#99999999999;</string></plist>", Error::syntax_error);
    Fails("<plist><string>\xc0\x80</string></plist>", Error::invalid_text);
    Fails("<plist><string>\xed\xa0\x80</string></plist>", Error::invalid_text);
    Fails("<plist><string>\0</string></plist>"sv, Error::invalid_text);
    Fails("<plist><array>x</array></plist>", Error::unexpected_text);
    Fails("<plist><dict><true/></dict></plist>", Error::missing_key);
    Fails("<plist><dict><key>a</key></dict></plist>", Error::missing_value);
    Fails("<plist><dict><key>a</key><key>b</key><true/></dict></plist>", Error::missing_value);
    Fails("<plist><dict><key>a</key><true/><key>a</key><true/></dict></plist>", Error::duplicate_name);
    Fails("<plist x><true/></plist>", Error::syntax_error);
    Fails("<plist x=\"<\"><true/></plist>", Error::syntax_error);
    Fails("<plist x=\"><true/></plist>", Error::truncated);
    for (const auto* bad : {"", "-", "1.5", "0x", "1 2", "--1", "abc", "+-1"})
        Fails(Wrap("<integer>" + std::string(bad) + "</integer>"), Error::invalid_integer);
    for (const auto* bad : {"18446744073709551616", "-9223372036854775809", "0x10000000000000000"})
        Fails(Wrap("<integer>" + std::string(bad) + "</integer>"), Error::integer_range);
    for (const auto* bad : {"", "x", "1,5", "nan(1)", "--1", "1e", ".", "0x1p3", "+-1"})
        Fails(Wrap("<real>" + std::string(bad) + "</real>"), Error::invalid_real);
    for (const auto* bad : {"1e999", "-1e99999999999999999999", "100000e305", "0.001e312"})
        Fails(Wrap("<real>" + std::string(bad) + "</real>"), Error::real_range);
    for (const auto* bad : {"", "2004-02-30T00:00:00Z", "2003-02-29Z", "2004-13-01Z", "2004-00-01Z", "2004-01-01T24:00:00Z", "2004-01-01T00:60:00Z",
             "2004-01-01T00:00:60Z", "2004-01-01T00:00:00", "2004-01-01", "04-01-01Z", "2004-1-1Z", "2004-01-01T00:00:00.Z", "2004-01-01T00:00:00ZZ",
             "2004-01-01+01:00", "2004-01-01T00:00:00+0100", "-2004-01-01T00:00:00Z", "12:00:00"})
        Fails(Wrap("<date>" + std::string(bad) + "</date>"), Error::invalid_date);
    Fails(Wrap("<date>0000-01-01T00:00:00+00:01</date>"), Error::date_range);
    Fails(Wrap("<date>9999-12-31T23:59:59-00:01</date>"), Error::date_range);
    for (const auto* bad : {"A", "AAAAA", "A===", "A=", "AA==AA==", "AA-_", "====", "AA=A"})
        Fails(Wrap("<data>" + std::string(bad) + "</data>"), Error::invalid_base64);

    const auto located = Read("<plist>\n<dict>\n\xc3\xa9");
    Check(located.error == Error::unexpected_text && located.line == 3 && located.column == 1, "failure position is wrong");
}

void Encodings() {
    const std::string body = "<plist><string>caf\xc3\xa9 \xf0\x9f\x98\x80</string></plist>";
    const std::string expected = "S636166c3a920f09f9880\n";
    Check(Dump(Read("\xef\xbb\xbf" + body).value) == expected, "UTF-8 byte order mark");
    std::u16string wide = u"<?xml version=\"1.0\" encoding=\"UTF-16\"?><plist><string>caf\u00e9 \U0001F600</string></plist>";
    for (const bool big : {false, true})
        for (const bool mark : {false, true}) {
            std::string bytes;
            const auto put = [&](char16_t c) {
                const char high = static_cast<char>(c >> 8), low = static_cast<char>(c & 0xff);
                bytes += big ? high : low;
                bytes += big ? low : high;
            };
            if (mark) put(0xfeff);
            for (const auto c : wide) put(c);
            const auto read = Read(bytes);
            Check(Dump(read.value) == expected && read.statistics.encoding == (big ? "utf-16be" : "utf-16le"), "UTF-16 text");
            Check(plist::Sniff(Raw(bytes)), "UTF-16 was not detected");
            Check(Read(std::string_view(bytes).substr(0, bytes.size() - 1)).error == Error::truncated, "odd UTF-16 length");
        }
    Fails("\xff\xfe<\0\0\xd8"sv, Error::invalid_text);
    Check(Dump(Read("<?xml version=\"1.0\" encoding='ISO-8859-1'?><plist><string>\xe9</string></plist>").value) == "Sc3a9\n", "Latin-1");
    Check(bool(Read("<?xml version=\"1.0\" encoding = \"us-ascii\"?><plist><true/></plist>")), "ASCII");
    Fails("<?xml version=\"1.0\" encoding=\"us-ascii\"?><plist><string>\xc3\xa9</string></plist>", Error::invalid_text);
    Fails("<?xml version=\"1.0\" encoding=\"Shift_JIS\"?><plist><true/></plist>", Error::unsupported_encoding);
    Fails("<?xml version=\"1.0\" encoding=\"UTF-16\"?><plist><true/></plist>", Error::unsupported_encoding);
    std::u32string wider = U"<plist><string>caf\u00e9 \U0001F600</string></plist>";
    for (const bool big : {false, true})
        for (const bool mark : {false, true}) {
            std::string bytes;
            for (const auto c : (mark ? U"\ufeff" : U"") + wider)
                for (int i = 0; i < 4; ++i) bytes += static_cast<char>((c >> (big ? 24 - i * 8 : i * 8)) & 0xff);
            const auto read = Read(bytes);
            Check(Dump(read.value) == expected && read.statistics.encoding == (big ? "utf-32be" : "utf-32le"), "UTF-32 text");
            Check(plist::Sniff(Raw(bytes)), "UTF-32 was not detected");
            Check(Read(std::string_view(bytes).substr(0, bytes.size() - 1)).error == Error::truncated, "UTF-32 length");
        }
    Fails("<\0\0\0\0\0\x11\0"sv, Error::invalid_text);
    Fails("<\0\0\0\0\xd8\0\0"sv, Error::invalid_text);
}

std::string Real(double v) { return Big(std::bit_cast<std::uint64_t>(v), 8); }
void Binary() {
    BinaryIs(Build({Big(0x00, 1)}), "N\n");
    BinaryIs(Build({Big(0x08, 1)}), "F\n");
    BinaryIs(Build({Big(0x09, 1)}), "T\n");
    BinaryIs(Build({"\x10\xff"}), "I255\n");
    BinaryIs(Build({"\x11\xff\xff"}), "I65535\n");
    BinaryIs(Build({"\x12\xff\xff\xff\xff"}), "I4294967295\n");
    BinaryIs(Build({"\x13" + Big(UINT64_MAX, 8)}), "I-1\n");
    BinaryIs(Build({"\x14" + Big(0, 8) + Big(UINT64_MAX, 8)}), "I18446744073709551615\n");
    BinaryIs(Build({"\x14" + Big(0, 8) + Big(5, 8)}), "I5\n");
    BinaryIs(Build({"\x14" + Big(UINT64_MAX, 8) + Big(UINT64_MAX - 1, 8)}), "I-2\n");
    BinaryIs(Build({"\x22" + Big(std::bit_cast<std::uint32_t>(1.5f), 4)}), "R3ff8000000000000\n");
    BinaryIs(Build({"\x23" + Real(-0.0)}), "R8000000000000000\n");
    BinaryIs(Build({"\x33" + Real(0)}), "D2001-01-01T00:00:00Z\n");
    BinaryIs(Build({"\x33" + Real(-0.5)}), "D2000-12-31T23:59:59.5Z\n");
    BinaryIs(Build({"\x33" + Real(500000000.1)}), "D2016-11-05T00:53:20.1Z\n");
    BinaryIs(Build({"\x33" + Real(-63114076800)}), "D0000-12-30T00:00:00Z\n"); // NSDate.distantPast, 0001-01-01 in the Julian calendar
    BinaryIs(Build({"\x33" + Real(63113904000)}), "D4001-01-01T00:00:00Z\n");  // NSDate.distantFuture
    BinaryIs(Build({"\x33" + Real(1e-12)}), "D2001-01-01T00:00:00Z\n");
    Check(Read(Build({"\x33" + Real(1e-12)})).statistics.datesRounded == 1, "date rounding not counted");
    BinaryIs(Build({"\x43\x01\x02\x03"}), "B010203\n");
    BinaryIs(Build({"\x5f\x10\x10" "0123456789abcdef"}), "S30313233343536373839616263646566\n");
    BinaryIs(Build({"\x5f\x11" + Big(1, 2) + "x"}), "S78\n");
    BinaryIs(Build({"\x62\x00\xe9\x20\xac"s.substr(0, 5)}), "Sc3a9e282ac\n");
    BinaryIs(Build({"\x62\xd8\x3d\xde\x00"s.substr(0, 5)}), "Sf09f9880\n");
    BinaryIs(Build({"\x72\xc3\xa9"}), "Sc3a9\n");
    BinaryIs(Build({"\x52\xc3\xa9"}), "Sc3a9\n");
    Check(Read(Build({"\x52\xc3\xa9"})).statistics.mislabelledStrings == 1, "UTF-8 behind the ASCII marker not counted");
    BinaryIs(Build({"\x80\x07"}), "{1\nK434624554944\nI7\n");
    BinaryIs(Build({"\x87" + Big(UINT64_MAX, 8)}), "{1\nK434624554944\nI18446744073709551615\n");
    BinaryIs(Build({"\x8f" + Big(0, 8) + Big(9, 8)}), "{1\nK434624554944\nI9\n");
    BinaryIs(Build({"\xa2\x01\x01", "\x09"}), "[2\nT\nT\n");
    BinaryIs(Build({"\xb1\x01", "\x09"}), "[1\nT\n");
    BinaryIs(Build({"\xc1\x01", "\x09"}), "[1\nT\n");
    BinaryIs(Build({"\xd2\x01\x02\x03\x01", "Qb", "Qa", "\x09"}), "{2\nK62\nT\nK61\nS62\n");
    // Every offset and reference width, and a top object other than the first.
    for (std::size_t offsets = 1; offsets <= 8; ++offsets)
        for (std::size_t references = 1; references <= 8; ++references)
            BinaryIs(Build({"\x09", "\xa2" + Big(0, references) + Big(2, references), "\x08"}, offsets, references, 1), "[2\nT\nF\n");
    BinaryIs(Build({"\x09"}, 1, 1, 0, "bplist01"), "T\n");
    Check(Read(Build({"\x09", "\x08", "\x08"})).statistics.unreferencedObjects == 2, "unreferenced objects not counted");
    // Shared containers are not cycles.
    BinaryIs(Build({"\xa2\x01\x01", "\xa1\x02", "\x09"}), "[2\n[1\nT\n[1\nT\n");

    const auto fails = [](const std::string& file, Error error) {
        Fails(file, error);
        Check(Read(file).offset.has_value(), "a binary failure has no offset");
    };
    fails("bplist", Error::truncated);
    fails("bplist15" + std::string(60, 'x'), Error::unsupported_version);
    fails("bplist00", Error::truncated);
    fails(Build({"\x14" + Big(1, 8) + Big(0, 8)}), Error::integer_range);
    fails(Build({"\x14" + Big(UINT64_MAX, 8) + Big(5, 8)}), Error::integer_range);
    fails(Build({"\x88" + Big(1, 1) + Big(0, 8)}), Error::integer_range);
    fails(Build({"\x15" + std::string(32, '\0')}), Error::invalid_object);
    fails(Build({"\x21\x01\x01"}), Error::invalid_object);
    fails(Build({"\x32" + Big(0, 8)}), Error::invalid_object);
    fails(Build({"\x33" + Real(std::numeric_limits<double>::quiet_NaN())}), Error::invalid_date);
    for (const double bad : {std::numeric_limits<double>::infinity(), 252423993600.0, -63145526400.5, 1e300})
        fails(Build({"\x33" + Real(bad)}), Error::date_range);
    BinaryIs(Build({"\x33" + Real(252423993599)}), "D9999-12-31T23:59:59Z\n");
    BinaryIs(Build({"\x33" + Real(-63145526400)}), "D0000-01-01T00:00:00Z\n");
    for (const auto marker : {0x01, 0x07, 0x0c, 0x0d, 0x0e, 0x0f, 0x90, 0xe0, 0xf0}) fails(Build({Big(static_cast<unsigned>(marker), 1)}), Error::unsupported_object);
    fails(Build({"\x5f\x14" + Big(1, 8)}), Error::invalid_object);
    fails(Build({"\x5f\x33" + Big(1, 8)}), Error::invalid_object);
    fails(Build({"\x5f"}), Error::invalid_object);
    for (const auto type : {0x4f, 0x5f, 0x6f, 0x7f, 0xaf, 0xbf, 0xcf, 0xdf})
        for (const std::uint64_t count : {std::uint64_t(100), std::uint64_t(1) << 63, UINT64_MAX})
            fails(Build({Big(static_cast<unsigned>(type), 1) + "\x13" + Big(count, 8)}), Error::invalid_object);
    fails(Build({"\x51\xe9"}), Error::invalid_text);
    fails(Build({"\x71\xe9"}), Error::invalid_text);
    fails(Build({"\x61\xd8\x3d"}), Error::lone_surrogate);
    fails(Build({"\x61\xde\x00"s.substr(0, 3)}), Error::lone_surrogate);
    plist::ReadOptions options;
    options.replaceLoneSurrogates = true;
    const auto replaced = Read(Build({"\x63\xd8\x3d\xd8\x3d\xde\x00"s.substr(0, 7)}), options);
    Check(Dump(replaced.value) == "Sefbfbdf09f9880\n" && replaced.statistics.loneSurrogates == 1, "surrogate replacement");
    fails(Build({"\xa1\x01"}), Error::invalid_reference);
    fails(Build({"\xa1\x00"s.substr(0, 2)}), Error::cyclic_reference);
    fails(Build({"\xa1\x01", "\xd1\x02\x00"s.substr(0, 3), "Qa"}), Error::cyclic_reference);
    fails(Build({"\xd1\x01\x01", "\x09"}), Error::non_text_key);
    fails(Build({"\xd2\x01\x01\x02\x02", "Qa", "\x09"}), Error::duplicate_name);
    fails(Build({"\xa2\x01\x01", "\xa2\x02\x02", "\xa1\x01"}), Error::cyclic_reference);
    // Trailer and offsets.
    auto file = Build({"\x09"});
    const auto edit = [&](std::size_t fromEnd, char value) {
        auto copy = file;
        copy[copy.size() - fromEnd] = value;
        return copy;
    };
    fails(edit(26, 0), Error::invalid_trailer);
    fails(edit(26, 9), Error::invalid_trailer);
    fails(edit(25, 0), Error::invalid_trailer);
    fails(edit(17, 0), Error::invalid_trailer);
    fails(edit(17, 2), Error::invalid_trailer);
    fails(edit(24, 1), Error::invalid_trailer);
    fails(edit(9, 1), Error::invalid_trailer);
    fails(edit(1, 8), Error::invalid_trailer);
    fails(edit(1, 10), Error::invalid_trailer);
    fails(edit(8, '\x80'), Error::invalid_trailer);
    fails(edit(33, 7), Error::invalid_offset);
    fails(edit(33, 9), Error::invalid_offset);
}

void Duplicates() {
    const std::string xml = Wrap("<dict><key>a</key><integer>1</integer><key>b</key><integer>2</integer><key>a</key><integer>3</integer><key>a</key><integer>4</integer></dict>");
    const auto binary = Build({"\xd4\x01\x02\x01\x01\x03\x04\x05\x06", "Qa", "Qb", "\x10\x01", "\x10\x02", "\x10\x03", "\x10\x04"});
    for (const auto& file : {xml, binary}) {
        plist::ReadOptions options;
        options.duplicateNames = plist::DuplicateNames::keepFirst;
        auto read = Read(file, options);
        Check(Dump(read.value) == "{2\nK61\nI1\nK62\nI2\n" && read.statistics.duplicateNames == 2, "keepFirst");
        options.duplicateNames = plist::DuplicateNames::keepLast;
        read = Read(file, options);
        Check(Dump(read.value) == "{2\nK61\nI4\nK62\nI2\n" && read.statistics.duplicateNames == 2, "keepLast");
    }
}

void Writing() {
    const auto all = Everything();
    for (const auto flavour : {Flavour::xml, Flavour::binary}) {
        const auto written = Put(all, flavour);
        Check(bool(written), "writing failed: " + std::string(plist::ErrorCode(written.error)));
        const auto read = plist::Read(written.bytes);
        Check(bool(read) && read.statistics.flavour == flavour, "own output rejected: " + std::string(plist::ErrorCode(read.error)));
        Check(Dump(read.value) == Dump(all), "the round trip changed a value");
        Check(Put(read.value, flavour).bytes == written.bytes, "writing is not deterministic");
        Check(plist::Sniff(written.bytes), "own output not detected");
    }
    Check(Put(all, Flavour::binary).uids == 1, "UID not written");
    // Exact bytes of plistlib.dumps(value, fmt=FMT_BINARY, sort_keys=False).
    auto small = Value::Object();
    small.object.push_back({"a", Value::Array()});
    for (int i = 0; i < 2; ++i) small.object[0].value.array.push_back(Value::Text("\xc3\xa9"));
    small.object.push_back({"b", Value::Text("a")});
    Check(Hex(Put(small, Flavour::binary).bytes.data(), Put(small, Flavour::binary).bytes.size())
        == "62706c6973743030d20102030151615162a204046100e9080d0f111400000000000001010000000000000005000000000000"
            "00000000000000000017",
        "binary output differs from plistlib");
    auto nested = Value::Object();
    nested.object.push_back({"z<", Value::Array()});
    nested.object[0].value.array.push_back(Value::Bytes(std::vector<std::byte>(50, std::byte{0})));
    nested.object[0].value.array.push_back(Value::Real(1e16));
    nested.object.push_back({"y", Value::Object()});
    Check(Text(Put(nested, Flavour::xml).bytes) == "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n\t<key>z&lt;</key>\n\t<array>\n\t\t<data>\n\t\tAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n"
        "\t\tAAAAAAA=\n\t\t</data>\n\t\t<real>1e+16</real>\n\t</array>\n\t<key>y</key>\n\t<dict/>\n</dict>\n</plist>\n", "XML layout is wrong");
    for (const auto& [number, text] : {std::pair(100000.0, "100000.0"), std::pair(0.0001, "0.0001"), std::pair(0.00001, "1e-05"),
             std::pair(-0.0, "-0.0"), std::pair(9007199254740992.0, "9007199254740992.0"), std::pair(1e16, "1e+16"), std::pair(-1.5e300, "-1.5e+300"),
             std::pair(std::numeric_limits<double>::infinity(), "+infinity"), std::pair(-0.00012345678901234567, "-0.00012345678901234567")})
        Check(Text(Put(Value::Real(number), Flavour::xml).bytes).find("<real>" + std::string(text) + "</real>") != std::string::npos,
            std::string("real layout: ") + text);
    plist::WriteOptions options;
    options.sortKeys = true;
    Check(Dump(plist::Read(plist::Write(nested, options).bytes).value).starts_with("{2\nK79\n{0\nK7a3c\n"), "keys not sorted");

    // Timestamps.
    const auto stamped = [](const char* text, Flavour flavour) {
        const auto written = Put(Value::Timestamp(text), flavour);
        Check(bool(written), std::string("timestamp rejected: ") + text);
        return std::pair(Dump(plist::Read(written.bytes).value), written);
    };
    auto [dump, stamp] = stamped("2026-01-31T12:00:00.75Z", Flavour::xml);
    Check(dump == "D2026-01-31T12:00:00Z\n" && stamp.dateFractions == 1, "XML date fraction");
    std::tie(dump, stamp) = stamped("2026-01-31T12:00:00.75Z", Flavour::binary);
    Check(dump == "D2026-01-31T12:00:00.75Z\n" && stamp.datesRounded == 0, "binary date fraction");
    std::tie(dump, stamp) = stamped("2026-01-31T12:00:00.123456789Z", Flavour::binary);
    Check(stamp.datesRounded == 1, "binary date rounding not counted");
    // Finer than a nanosecond: one date is one count, in the counter of its flavour.
    std::tie(dump, stamp) = stamped("2026-01-31T12:00:00.1234567891Z", Flavour::binary);
    Check(stamp.datesRounded == 1 && stamp.dateFractions == 0, "binary date rounding counted twice");
    std::tie(dump, stamp) = stamped("2026-01-31T12:00:00.0000000001Z", Flavour::xml);
    Check(dump == "D2026-01-31T12:00:00Z\n" && stamp.dateFractions == 1 && stamp.datesRounded == 0, "XML date fraction below a nanosecond");
    std::tie(dump, stamp) = stamped("2026-01-31", Flavour::xml);
    Check(dump == "D2026-01-31T00:00:00Z\n" && stamp.datesAssumedUtc == 1, "bare date");
    std::tie(dump, stamp) = stamped("2026-01-31t12:00:00-02:30", Flavour::xml);
    Check(dump == "D2026-01-31T14:30:00Z\n" && stamp.datesAssumedUtc == 0, "date offset");
    for (const auto* text : {"12:00:00", "2016-12-31T23:59:60Z", "0000-01-01T00:00:00+01:00"}) {
        std::tie(dump, stamp) = stamped(text, Flavour::binary);
        Check(dump == "S" + Hex(text, std::strlen(text)) + "\n" && stamp.timestampsAsText == 1, "timestamp as text");
    }

    // Nulls.
    auto nulls = Value::Array();
    nulls.array.push_back(Value::Null());
    nulls.array.push_back(Value::Object());
    nulls.array[1].object.push_back({"n", Value::Null()});
    Check(Put(nulls, Flavour::xml).error == Error::null_value, "XML null accepted");
    Check(Dump(plist::Read(Put(nulls, Flavour::binary).bytes).value) == Dump(nulls), "binary null lost");
    for (const auto flavour : {Flavour::xml, Flavour::binary}) {
        options = {};
        options.flavour = flavour;
        options.nullValues = plist::NullValues::omit;
        auto written = plist::Write(nulls, options);
        Check(Dump(plist::Read(written.bytes).value) == "[1\n{0\n" && written.nullsOmitted == 2, "null omission");
        Check(plist::Write(Value::Null(), options).error == Error::null_value, "a lone null was omitted");
        options.nullValues = plist::NullValues::emptyText;
        written = plist::Write(nulls, options);
        Check(Dump(plist::Read(written.bytes).value) == "[2\nS\n{1\nK6e\nS\n" && written.nullsAsText == 2, "null as text");
    }

    // Text that a flavour or any property list cannot hold.
    for (const auto text : {"\x01"sv, "a\0"sv, "\xef\xbf\xbe"sv}) {
        const auto value = Value::Text(std::string(text));
        Check(Put(value, Flavour::xml).error == Error::control_character, "control character written to XML");
        Check(Dump(plist::Read(Put(value, Flavour::binary).bytes).value) == Dump(value), "binary control character");
    }
    options = {};
    options.rawControlCharacters = true;
    auto written = plist::Write(Value::Text("\x01\xef\xbf\xbf"), options);
    Check(written.controlCharacters == 2 && plist::Read(written.bytes).statistics.controlCharacters == 2, "raw control characters");
    Check(plist::Write(Value::Text(std::string(1, '\0')), options).error == Error::control_character, "NUL written to XML");
    for (const auto flavour : {Flavour::xml, Flavour::binary}) {
        Check(Put(Value::Text("\xff"), flavour).error == Error::invalid_text, "invalid UTF-8 written");
        auto twice = Value::Object();
        twice.object.push_back({"a", Value::Integer(1)});
        twice.object.push_back({"a", Value::Integer(2)});
        Check(Put(twice, flavour).error == Error::duplicate_name, "duplicate name written");
        Value broken;
        broken.kind = static_cast<ValueKind>(99);
        Check(Put(broken, flavour).error == Error::invalid_model, "invalid kind written");
    }
    // Reference and offset widths beyond one byte.
    for (const int count : {200, 256, 300, 70000}) {
        auto wide = Value::Array();
        for (int i = 0; i < count; ++i) wide.array.push_back(Value::Text("item " + std::to_string(i)));
        const auto bytes = Put(wide, Flavour::binary).bytes;
        Check(Dump(plist::Read(bytes).value) == Dump(wide), "wide reference round trip");
    }
}

void Boundaries() {
    // Depth: 256 containers are read and written, 257 are not, in both flavours.
    const auto nested = [](std::size_t depth, const char* open, const char* close) {
        std::string out;
        for (std::size_t i = 0; i < depth; ++i) out += open;
        for (std::size_t i = 0; i < depth; ++i) out += close;
        return Wrap(out);
    };
    for (const auto& [open, close] : {std::pair("<array>", "</array>"), std::pair("<dict><key>k</key>", "</dict>")}) {
        const bool dictionary = std::string_view(open).starts_with("<dict>");
        const auto inner = [&](std::size_t depth) {
            auto text = nested(depth, open, close);
            if (dictionary) text.insert(text.find("</dict>"), "<true/>");
            return text;
        };
        const auto deepest = Read(inner(256));
        Check(bool(deepest) && deepest.statistics.depth == 256, "depth 256 rejected");
        Check(Read(inner(257)).error == Error::depth_limit, "depth 257 accepted");
        Check(Read(inner(100000)).error == Error::depth_limit, "depth 100000 accepted");
        for (const auto flavour : {Flavour::xml, Flavour::binary}) {
            const auto written = Put(deepest.value, flavour);
            Check(bool(written) && Dump(plist::Read(written.bytes).value) == Dump(deepest.value), "depth 256 round trip");
            auto deeper = Value::Array();
            deeper.array.push_back(deepest.value);
            Check(Put(deeper, flavour).error == Error::depth_limit, "depth 257 written");
        }
    }
    std::vector<std::string> chain;
    for (int i = 0; i < 257; ++i) chain.push_back("\xa1" + Big(static_cast<unsigned>(i) + 1, 2));
    chain.push_back("\x09");
    Check(Read(Build(chain, 2, 2)).error == Error::depth_limit, "binary depth 257 accepted");
    Check(bool(Read(Build(chain, 2, 2, 1))), "binary depth 256 rejected");

    // Exponential expansion through shared containers stops at a limit, quickly.
    std::vector<std::string> bomb;
    for (int i = 0; i < 60; ++i) bomb.push_back("\xa2" + Big(static_cast<unsigned>(i) + 1, 1) + Big(static_cast<unsigned>(i) + 1, 1));
    bomb.push_back("\x09");
    Check(Read(Build(bomb)).error == Error::item_limit, "shared containers expanded without limit");
    std::vector<std::string> heavy{"\xaf\x11" + Big(1000, 2)};
    for (int i = 0; i < 1000; ++i) heavy[0] += Big(1, 1);
    heavy.push_back("\x4f\x12" + Big(1 << 20, 4) + std::string(1 << 20, 'x'));
    Check(Read(Build(heavy, 4)).error == Error::model_limit, "shared data expanded without limit");

    const auto xml = Text(Put(Everything(), Flavour::xml).bytes), binary = Text(Put(Everything(), Flavour::binary).bytes);
    for (const auto& file : {xml, binary}) {
        plist::Limits limits;
        const auto nodes = Read(file).statistics.values;
        limits.maximumNodes = nodes;
        Check(bool(Read(file, {}, limits)), "node limit rejects at the boundary");
        limits.maximumNodes = nodes - 1;
        Check(Read(file, {}, limits).error == Error::item_limit, "node limit ignored");
        limits = {};
        limits.maximumSourceBytes = file.size();
        Check(bool(Read(file, {}, limits)), "source limit rejects at the boundary");
        --limits.maximumSourceBytes;
        Check(Read(file, {}, limits).error == Error::source_limit, "source limit ignored");
        // The smallest sufficient model budget: everything below fails, everything above succeeds.
        std::uint64_t low = 0, high = 1 << 24;
        while (low + 1 < high) {
            limits = {};
            limits.maximumModelBytes = (low + high) / 2;
            const auto read = Read(file, {}, limits);
            if (read) high = limits.maximumModelBytes;
            else {
                Check(read.error == Error::model_limit, "unexpected failure under a model limit");
                low = limits.maximumModelBytes;
            }
        }
        Check(high > sizeof(Value) * nodes / 2, "model bytes are not charged");
    }
    for (const auto flavour : {Flavour::xml, Flavour::binary}) {
        plist::WriteOptions options;
        options.flavour = flavour;
        const auto size = Put(Everything(), flavour).bytes.size();
        for (std::uint64_t limit = 0; limit < size; limit += 13) {
            plist::Limits limits;
            limits.maximumOutputBytes = limit;
            const auto written = plist::Write(Everything(), options, limits);
            Check(written.error == Error::output_limit && written.bytes.empty(), "output limit ignored");
        }
        plist::Limits limits;
        limits.maximumOutputBytes = size;
        Check(bool(plist::Write(Everything(), options, limits)), "output limit rejects at the boundary");
        limits.maximumOutputBytes = size - 1;
        Check(!plist::Write(Everything(), options, limits), "output limit ignored by one byte");
        limits = {};
        limits.maximumNodes = 5;
        Check(plist::Write(Everything(), options, limits).error == Error::item_limit, "writer node limit ignored");
    }
}

void Sweeps() {
    const auto xml = Text(Put(Everything(), Flavour::xml).bytes), binary = Text(Put(Everything(), Flavour::binary).bytes);
    for (std::size_t cut = 0; cut + 1 < xml.size(); ++cut) // only the final line feed may go
        Check(!Read(std::string_view(xml).substr(0, cut)), "truncated XML accepted");
    for (std::size_t cut = 0; cut < binary.size(); ++cut)
        Check(!Read(std::string_view(binary).substr(0, cut)), "truncated binary accepted");
    std::uint64_t seed = 0x9e3779b97f4a7c15;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<std::size_t>(seed >> 11);
    };
    unsigned accepted = 0;
    plist::ReadOptions lenient;
    lenient.duplicateNames = plist::DuplicateNames::keepLast;
    lenient.replaceLoneSurrogates = true;
    for (int round = 0; round < 60000; ++round) {
        std::string copy = round % 2 ? xml : binary;
        for (std::size_t edits = 1 + next() % 4; edits; --edits) {
            const auto at = next() % copy.size();
            switch (next() % 5) {
                case 0: copy[at] = static_cast<char>(next()); break;
                case 1: copy[at] = static_cast<char>(copy[at] ^ (1 << next() % 8)); break;
                case 2: copy.erase(at, 1 + next() % 8); break;
                case 3: copy.insert(at, copy.substr(next() % copy.size(), 1 + next() % 16)); break;
                default: copy[copy.size() - 1 - next() % 40] = static_cast<char>(next() % 3 ? next() % 16 : next()); break;
            }
            if (copy.empty()) copy = "x";
        }
        const auto read = Read(copy, round % 4 < 2 ? lenient : plist::ReadOptions{});
        if (!read) {
            Check(read.value.kind == ValueKind::null && plist::ErrorCode(read.error) != "unknown", "failure without a type");
            continue;
        }
        ++accepted;
        const auto written = Put(read.value, Flavour::binary);
        Check(bool(written), "an accepted model could not be written");
        // -0 dates and NaN payloads are normalised, so compare models rather than bytes.
        Check(Dump(plist::Read(written.bytes).value) == Dump(read.value), "a mutated model did not round trip");
    }
    Check(accepted > 1000, "the mutation sweep never reached a valid file");
}

void Registry() {
    registry::Registry formats;
    arken_fmt_plist_register(formats);
    const auto* info = formats.format("plist");
    Check(info && formats.formatForFileName("Info.PLIST") == info && info->mediaType == "application/x-plist", "format lookup failed");
    Check(formats.samples().size() == 2, "samples missing");
    for (const auto& sample : formats.samples()) {
        Check(info->sniff(sample.bytes), "sniff rejected its own sample");
        registry::Options options;
        options.set("format", sample.name);
        const auto same = formats.convert("plist", "plist", sample.bytes, options);
        Check(bool(same) && same.bytes == sample.bytes && same.route == "decode:data:encode" && !same.lossy, "sample did not round trip");
        for (const auto* flavour : {"xml", "binary"})
            for (const auto* nulls : {"keep", "omit", "empty_string"})
                for (const auto* duplicates : {"error", "first", "last"})
                    for (const auto* sorted : {"true", "false"}) {
                        options = {};
                        options.set("format", flavour);
                        options.set("null_values", nulls);
                        options.set("duplicate_keys", duplicates);
                        options.set("sort_keys", sorted);
                        options.set("lone_surrogates", "replace");
                        options.set("control_characters", "raw");
                        const auto converted = formats.convert("plist", "plist", sample.bytes, options);
                        Check(bool(converted) && converted.mediaType == "application/x-plist", "option combination failed");
                    }
    }
    const auto& sample = formats.samples().front().bytes;
    for (const auto* name : {"format", "null_values", "control_characters", "sort_keys", "duplicate_keys", "lone_surrogates", "other"}) {
        registry::Options options;
        options.set(name, "bogus");
        Check(formats.convert("plist", "plist", sample, options).failure->code == "invalid_options", "bad option accepted");
    }
    registry::Limits limits;
    limits.maximumItems = 3;
    Check(formats.convert("plist", "plist", sample, {}, limits).failure->code == "item_limit", "registry item limit ignored");
    limits = {};
    limits.maximumOutputBytes = 100;
    Check(formats.convert("plist", "plist", sample, {}, limits).failure->code == "output_limit", "registry output limit ignored");
    const auto failure = formats.convert("plist", "plist", Raw("<plist>\n<foo/></plist>")).failure;
    Check(failure->code == "unknown_element" && failure->message.ends_with("(line 2, column 1)"), "failure message has no position");
    for (const auto text : {"<!-- x -->\n<!DOCTYPE plist><plist>"sv, "<?xml version=\"1.0\"?><plist version"sv, "\xef\xbb\xbf<plist>"sv})
        Check(plist::Sniff(Raw(text)), "sniff rejected a property list");
    for (const auto text : {""sv, "<"sv, "<plistx>"sv, "<html><plist>"sv, "<!DOCTYPE html>"sv, "{}"sv, "bplist"sv, "<!-- <plist> "sv})
        Check(!plist::Sniff(Raw(text)), "sniff accepted something else");
}

// --batch: "<xml|binary|dump> <options|-> <size>\n<bytes>" records on stdin,
// "<code> <size>\n<bytes>" records on stdout. Used by oracle.py.
int Batch() {
    std::string to, list;
    std::size_t size = 0;
    while (std::cin >> to >> list >> size) {
        std::cin.get();
        std::string source(size, '\0');
        std::cin.read(source.data(), static_cast<std::streamsize>(size));
        plist::ReadOptions read;
        if (list.find("last") != std::string::npos) read.duplicateNames = plist::DuplicateNames::keepLast;
        if (list.find("replace") != std::string::npos) read.replaceLoneSurrogates = true;
        const auto parsed = Read(source, read);
        std::string code(plist::ErrorCode(parsed.error)), out;
        if (parsed && to == "dump") out = Dump(parsed.value);
        else if (parsed) {
            const auto written = Put(parsed.value, to == "xml" ? Flavour::xml : Flavour::binary);
            code = plist::ErrorCode(written.error);
            out = Text(written.bytes);
        }
        std::cout << code << ' ' << out.size() << '\n' << out;
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(plist::revision).c_str());
            return 0;
        }
        if (!std::strcmp(argv[i], "--batch")) return Batch();
    }
    try {
        Xml();
        Encodings();
        Binary();
        Duplicates();
        Writing();
        Boundaries();
        Sweeps();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Property list checks passed: %u\n", checks);
    return 0;
}
