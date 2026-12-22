#include "arken_fmt_json_v1/json.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
namespace json = arken::fmt::json;
namespace registry = arken::file_conversion::v1::registry;
using json::Dialect;
using json::Error;
using json::Value;
using json::ValueKind;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::span<const std::byte> Raw(std::string_view text) { return std::as_bytes(std::span(text.data(), text.size())); }
std::string Text(const std::vector<std::byte>& bytes) { return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()); }
json::ReadResult Read(std::string_view text, Dialect dialect = Dialect::json) {
    json::ReadOptions options;
    options.dialect = dialect;
    return json::Read(Raw(text), options);
}
std::string Compact(const Value& value, Dialect dialect = Dialect::json) {
    json::WriteOptions options;
    options.dialect = dialect;
    options.indent = 0;
    const auto written = json::Write(value, options);
    return written ? Text(written.bytes) : "!" + std::string(json::ErrorCode(written.error));
}
// Expected is the minified output (as JSON5, so non-finite numbers show).
void Accept(std::string_view source, std::string_view expected, Dialect dialect = Dialect::json) {
    const auto read = Read(source, dialect);
    Check(bool(read), "rejected: " + std::string(source) + ": " + std::string(json::ErrorCode(read.error)));
    const auto written = Compact(read.value, Dialect::json5);
    Check(written == expected, "expected " + std::string(expected) + " got " + written);
}
void Reject(std::string_view source, Error expected, Dialect dialect = Dialect::json) {
    const auto read = Read(source, dialect);
    Check(read.error == expected, "expected " + std::string(json::ErrorCode(expected)) + " for " + std::string(source) + " got " + std::string(json::ErrorCode(read.error)));
    Check(read.value.kind == ValueKind::null && read.value.array.empty() && read.value.object.empty() && read.value.text.empty(), "failure carries a value");
    Check(!json::ErrorMessage(read.error).empty(), "no message");
}
std::string Nested(std::size_t depth) { return std::string(depth, '[') + std::string(depth, ']'); }

void Strict() {
    Accept(" \t\r\n[ ] ", "[]");
    Accept("{}", "{}");
    Accept("null", "null");
    Accept("[true,false,null]", "[true,false,null]");
    Accept("{\"b\":1,\"a\":{\"\":[]}}", "{\"b\":1,\"a\":{\"\":[]}}");
    Accept(R"("\"\\\/\b\f\n\r\t\u0041\u00e9\u20AC\uD83D\uDE00\u0000")", "\"\\\"\\\\/\\b\\f\\n\\r\\tA\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\\u0000\"");
    Accept("\"\x7f\xe2\x80\xa8\xf4\x8f\xbf\xbf\"", "\"\x7f\xe2\x80\xa8\xf4\x8f\xbf\xbf\"");
    Accept("\xef\xbb\xbf[1]", "[1]");
    for (const auto* bad : {"[1,]", "[,1]", "[1,,2]", "{\"a\":1,}", "{,}", "{a:1}", "{'a':1}", "{\"a\" 1}", "{\"a\"::1}", "[1 2]", "{1:1}", "['a']",
             "+1", ".5", "NaN", "Infinity", "[Infinity]", "[nan]", "[True]", "[trux]", "[/*c*/1]", "[1]//c\n]", "\v1", "]", "[}", "[\"a\":1]", "\xc2\xa0[]"})
        Check(!Read(bad), std::string("accepted: ") + bad);
    Reject("[1,]", Error::syntax_error);
    Reject("[1]x", Error::trailing_content);
    Reject("1 2", Error::trailing_content);
    Reject("", Error::empty_document);
    Reject(" \n", Error::empty_document);
    Reject("\xef\xbb\xbf", Error::empty_document);
    for (const auto* cut : {"[", "[1", "[1,", "{", "{\"a", "{\"a\"", "{\"a\":", "{\"a\":1", "{\"a\":1,", "\"", "\"\\", "\"\\u", "\"\\u12", "-", "1.", "1e", "1e+", "tru", "nul"})
        Reject(cut, Error::truncated);
    for (const auto* bad : {"[01]", "[-01]", "[1.]", "[-]", "[-a]", "[1.e1]", "[1e]", "[1e+]", "[-.5]", "[00]"}) Reject(bad, Error::invalid_number);
    Reject("[0x10]", Error::syntax_error);
    for (const auto* bad : {"\"\\x41\"", "\"\\'\"", "\"\\a\"", "\"\\u12G4\"", "\"\\U0041\"", "\"\\0\"", "\"\\\n\""}) Check(Read(bad).error == Error::invalid_escape || Read(bad).error == Error::invalid_string, bad);
    Reject("\"a\tb\"", Error::invalid_string);
    Reject("\"a\nb\"", Error::invalid_string);
    Reject(std::string_view("\"a\0b\"", 5), Error::invalid_string);
    for (const auto* bad : {"\"\xff\"", "\"\xc0\x80\"", "\"\xe0\x80\x80\"", "\"\xed\xa0\x80\"", "\"\xf4\x90\x80\x80\"", "\"\xf0\x80\x80\x80\"", "\"\xc3\"", "\"\xe2\x82\"", "\"\x80\"", "[]\xff"})
        Reject(bad, Error::invalid_utf8);
    const auto where = Read("{\n  \"\xc3\xa9\": 1,\r\n  \"b\": tru\n}");
    Check(where.line == 3 && where.column == 11, "position " + std::to_string(where.line) + ":" + std::to_string(where.column));
}
void Encodings() {
    const auto wide = [](std::u32string_view text, unsigned width, bool big, bool mark) {
        std::string out;
        const auto put = [&](std::uint32_t c) { for (unsigned i = 0; i < width; ++i) out.push_back(static_cast<char>(c >> (8 * (big ? width - 1 - i : i)))); };
        if (mark) put(0xfeff);
        for (const auto c : text) {
            if (width == 2 && c > 0xffff) { put(0xd800 + ((c - 0x10000) >> 10)); put(0xdc00 + ((c - 0x10000) & 0x3ff)); }
            else put(c);
        }
        return out;
    };
    for (const unsigned width : {2u, 4u})
        for (const bool big : {false, true}) {
            const auto source = wide(U"[\"\u00e9\u20ac\U0001f600\"]", width, big, true);
            Accept(source, "[\"\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\"]");
            const auto name = Read(source).statistics.encoding;
            Check(name == (width == 2 ? (big ? "utf-16be" : "utf-16le") : (big ? "utf-32be" : "utf-32le")), "encoding name");
            Reject(wide(U"[1]", width, big, false), Error::unsupported_encoding);
            Reject(wide(U"", width, big, true), Error::empty_document);
            for (std::size_t cut = 1; cut < source.size(); ++cut) Check(!Read(std::string_view(source).substr(0, cut)), "truncated wide text accepted");
        }
    Reject(std::string("\xff\xfe\"\0\0\xd8\"\0", 8), Error::invalid_utf8);
    Reject(std::string("\xff\xfe\0\0\0\0\x11\0", 8), Error::invalid_utf8);
}
void Numbers() {
    const auto one = [](std::string_view text) { auto read = Read(text); Check(bool(read), "number rejected: " + std::string(text)); return read.value; };
    Check(one("9223372036854775807").integer == INT64_MAX && one("9223372036854775807").kind == ValueKind::integer, "int64 max");
    Check(one("-9223372036854775808").integer == INT64_MIN && one("-9223372036854775808").kind == ValueKind::integer, "int64 min");
    Check(one("9223372036854775808").kind == ValueKind::unsignedInteger && one("9223372036854775808").unsignedInteger == 9223372036854775808ull, "uint64");
    Check(one("18446744073709551615").unsignedInteger == UINT64_MAX, "uint64 max");
    Check(one("18446744073709551616").kind == ValueKind::real && one("18446744073709551616").real == 18446744073709551616.0, "beyond uint64");
    Check(one("-9223372036854775809").kind == ValueKind::real && Read("-9223372036854775809").statistics.integersAsReal == 1, "below int64");
    Check(one("0").kind == ValueKind::integer && one("-0").kind == ValueKind::real && std::signbit(one("-0").real), "negative zero");
    Check(one("1.0").kind == ValueKind::real && one("1e2").real == 100 && one("1E-2").real == 0.01, "reals");
}
void NumberText() {
    Accept("[1.0,1e2,0.1,5e-324,1.7976931348623157e308,-0.0,1e21,123456.789]", "[1.0,100.0,0.1,5e-324,1.7976931348623157e+308,-0.0,1e+21,123456.789]");
    Reject("[1e309]", Error::number_range);
    Reject("[-1e99999999999999999999999999]", Error::number_range);
    Reject("[0." + std::string(400, '0') + "1e999]", Error::number_range);
    Reject("[1" + std::string(400, '0') + "]", Error::number_range);
    Accept("[1" + std::string(400, '0') + "e-400]", "[1.0]");
    Accept("[0." + std::string(400, '0') + "1e401]", "[1.0]");
    Accept("[0e99999999999999999999,0.0e-99999999999]", "[0.0,0.0]");
    auto read = Read("[1e-400,-1e-99999999999999999999,0.1000000000000000055511151231257827,10.00000000000000000000000]");
    Check(bool(read) && read.value.array[0].real == 0 && std::signbit(read.value.array[1].real), "underflow");
    Check(read.statistics.numbersUnderflowed == 2 && read.statistics.numbersRounded == 1, "number statistics");
    // Rounding is reported exactly when the double no longer yields the literal's digits.
    for (const auto* lossy : {"9007199254740993.0", "-9007199254740993e0", "0.12345678901234567", "1234567890123456.7", "9.9999999999999999", "0.0099999999999999999e2", "3e-324", "1.2345e-320", "-9.95e-323"})
        Check(Read(lossy).statistics.numbersRounded == 1, std::string("unreported rounding of ") + lossy);
    for (const auto* kept : {"9007199254740992.0", "0.10000000000000001", "0.30000000000000004", "123456789012345.6", "1200000000000000000000000.00", "5e-324", "1e-323", "2.2250738585072014e-308", "1.7976931348623157E308", "0.0", "1e2"})
        Check(bool(Read(kept)) && Read(kept).statistics.numbersRounded == 0, std::string("rounding reported for ") + kept);
    for (const auto* good : {"0", "-0", "10", "1.5", "1e5", "1E+05", "-0.0e-0"}) Check(json::IsNumber(good), good);
    for (const auto* bad : {"", "-", "01", "1.", ".5", "+1", "1e", "1e+", "0x1", "1 ", " 1", "NaN"}) Check(!json::IsNumber(bad), std::string("number ") + bad);
}
void LargeIntegers() {
    json::ReadOptions options;
    options.largeIntegers = json::LargeIntegers::text;
    auto read = json::Read(Raw("[-123456789012345678901,7]"), options);
    Check(bool(read) && Compact(read.value) == "[\"-123456789012345678901\",7]" && read.statistics.integersAsText == 1, "large integers as text");
    options.largeIntegers = json::LargeIntegers::reject;
    Check(json::Read(Raw("[123456789012345678901]"), options).error == Error::integer_range, "large integer rejected");
    Check(bool(json::Read(Raw("[18446744073709551615,1e30]"), options)), "64-bit integer rejected");
}
void Duplicates() {
    const std::string_view source = R"({"a":1,"b":{"x":1,"x":2},"a":[3],"c":4,"\u0061":5})";
    Reject(source, Error::duplicate_name);
    json::ReadOptions options;
    options.duplicateNames = json::DuplicateNames::keepLast;
    auto read = json::Read(Raw(source), options);
    Check(bool(read) && Compact(read.value) == R"({"a":5,"b":{"x":2},"c":4})" && read.statistics.duplicateNames == 3, "last duplicate: " + Compact(read.value));
    options.duplicateNames = json::DuplicateNames::keepFirst;
    read = json::Read(Raw(source), options);
    Check(bool(read) && Compact(read.value) == R"({"a":1,"b":{"x":1},"c":4})", "first duplicate");
    std::string many = "{";
    for (int i = 0; i < 5000; ++i) many += "\"key" + std::to_string(i) + "\":" + std::to_string(i) + ",";
    Accept(many + "\"z\":0}", many + "\"z\":0}");
    Reject(many + "\"key17\":0}", Error::duplicate_name);
}
void Surrogates() {
    for (const auto* bad : {R"("\ud800")", R"("\udc00")", R"("\ud800\u0041")", R"("\ud800\ud800")", R"("\ud800x")"}) Reject(bad, Error::lone_surrogate);
    json::ReadOptions options;
    options.replaceLoneSurrogates = true;
    const auto read = json::Read(Raw(R"("\ud800\ud83d\ude00\udc00\ud800a")"), options);
    Check(bool(read) && read.value.text == "\xef\xbf\xbd\xf0\x9f\x98\x80\xef\xbf\xbd\xef\xbf\xbd" "a" && read.statistics.loneSurrogates == 3, "replacement");
}
void Jsonc() {
    const auto d = Dialect::jsonc;
    Accept("// a\n/* b */{\"a\"/*c*/:/**/[1,2,/*d*/],//e\r\"b\":\"//no /*comment*/\",}// f", "{\"a\":[1,2],\"b\":\"//no /*comment*/\"}", d);
    Check(Read("// a\n/* b */[1]//c", d).statistics.comments == 3, "comment count");
    for (const auto* bad : {"[,]", "[1,,]", "{,}", "{\"a\":1,,}", "{a:1}", "['a']", "[+1]", "[.5]", "[0x1]", "[1]/", "[1]/x", "# c\n1"}) Check(!Read(bad, d), std::string("jsonc accepted ") + bad);
    Reject("[1]/* open", Error::unterminated_comment, d);
    Reject("[1]/*/", Error::unterminated_comment, d);
    Reject("// only", Error::empty_document, d);
    Reject("[1,", Error::truncated, d);
}
void Json5() {
    const auto d = Dialect::json5;
    Accept("{unquoted:'single \"q\"',$_a1:\"it's\",'q':1,\xc3\xa9t\xc3\xa9:2,\\u0061b:3,while:4,a\xe2\x80\x8c:5,}",
        "{\"unquoted\":\"single \\\"q\\\"\",\"$_a1\":\"it's\",\"q\":1,\"\xc3\xa9t\xc3\xa9\":2,\"ab\":3,\"while\":4,\"a\xe2\x80\x8c\":5}", d);
    Accept("[0xFf,-0xA,+0x10,.5,5.,-.5e1,5.e-1,+1,+0,-0,-0x0,0xffffffffffffffff,0x10000000000000000,0x0000000000000000001]",
        "[255,-10,16,0.5,5.0,-5.0,0.5,1,0,-0.0,-0.0,18446744073709551615,18446744073709551616.0,1]", d);
    Accept("[NaN,+NaN,-NaN,Infinity,+Infinity,-Infinity]", "[NaN,NaN,NaN,Infinity,Infinity,-Infinity]", d);
    Accept("'\\x41\\v\\0\\'\\\"\\q\\\nb\\\r\nc\\\rd\\\xe2\x80\xa8" "e\\\xc3\xa9\\u00e9\tz\xe2\x80\xa9'", "\"A\\u000b\\u0000'\\\"qbcde\xc3\xa9\xc3\xa9\\tz\xe2\x80\xa9\"", d);
    Accept("\v\f\xc2\xa0\xef\xbb\xbf\xe2\x80\xa8\xe3\x80\x80// c\xe2\x80\xa9[1]", "[1]", d);
    Accept("0x7" + std::string(255, '0'), "7.864907465022632e+307", d);
}
void Json5Rejections() {
    const auto d = Dialect::json5;
    for (const auto* bad : {"010", "-010", "0x", "0xg", ".", "+", "- 1", "+-1", "1e", ".e1", "1.2.3", "{10twenty:1}", "{a-b:1}", "{multi word:1}", "[,1]", "[1,,2]", "{,}", "{a:1,,}",
             "'a\nb'", "'\\1'", "'\\01'", "'\\x4'", "'\\u004'", "{\\x61:1}", "{\\u0031:1}", "{\\u002d:1}", "nan", "infinity", "INFINITY", "undefined", "'a\"", "/* c", "[1] [2]", "0x1.8", "0x1p3", "# c\n1", "1_000", "NaN1", "{\xe2\x82\xac:1}"})
        Check(!Read(bad, d), std::string("json5 accepted ") + bad);
    Reject("0x1" + std::string(256, '0'), Error::number_range, d);
    Reject("0x1" + std::string(100000, '0'), Error::number_range, d);
    Reject("0x" + std::string(256, 'f'), Error::number_range, d); // rounds up to 2^1024
    Reject("{a:1,'a':2}", Error::duplicate_name, d);
    Reject("'\\ud800'", Error::lone_surrogate, d);
    Reject("'a", Error::truncated, d);
}
void Ndjson() {
    const auto d = Dialect::ndjson;
    Accept("{\"a\":1}\n[2]\r\n\n  \n3\nnull", "[{\"a\":1},[2],3,null]", d);
    Check(Read("1\n\n \r\n2\n", d).statistics.blankLines == 2, "blank lines");
    Accept("\n", "[]", d);
    Reject("{\"a\":\n1}", Error::value_spans_lines, d);
    Reject("[1,\n2]\n", Error::value_spans_lines, d);
    Reject("1\n[1,", Error::truncated, d);
    Reject("1\n2 3\n", Error::trailing_content, d);
    Reject("1\n// c\n", Error::syntax_error, d);
    Check(Read("1\n2\n{x}\n", d).line == 3, "ndjson line");
    const auto read = Read("{\"b\":[1,{\"c\":\"x\\ny\"}]}\n\"t\"\n", d);
    Check(Compact(read.value, d) == "{\"b\":[1,{\"c\":\"x\\ny\"}]}\n\"t\"\n", "ndjson round trip");
    Check(Compact(Value::Array(), d) == "!empty_output", "empty ndjson");
    Check(Compact(Value::Integer(5), d) == "5\n", "single ndjson value");
}
void Writing() {
    auto value = Read("{\"b\":[1,[],{}],\"a\":{\"z\":\"\xc3\xa9\xf0\x9f\x98\x80\x7f\",\"y\":null}}").value;
    json::WriteOptions options;
    Check(Text(json::Write(value, options).bytes) == "{\n  \"b\": [\n    1,\n    [],\n    {}\n  ],\n  \"a\": {\n    \"z\": \"\xc3\xa9\xf0\x9f\x98\x80\x7f\",\n    \"y\": null\n  }\n}\n", "indented form");
    options.indent = 1;
    options.sortKeys = options.asciiOnly = true;
    Check(Text(json::Write(value, options).bytes) == "{\n \"a\": {\n  \"y\": null,\n  \"z\": \"\\u00e9\\ud83d\\ude00\\u007f\"\n },\n \"b\": [\n  1,\n  [],\n  {}\n ]\n}\n", "sorted ascii form");
    // Kinds without a JSON form.
    value = Value::Array();
    for (const std::string_view bytes : {"", "f", "fo", "foo", "\xff\xfe\xfd\xfc"}) {
        const auto raw = Raw(bytes);
        value.array.push_back(Value::Bytes({raw.begin(), raw.end()}));
    }
    value.array.push_back(Value::Timestamp("2026-01-31T12:00:00Z"));
    const auto written = json::Write(value, {Dialect::json, 0, false, false, false});
    Check(Text(written.bytes) == "[\"\",\"Zg==\",\"Zm8=\",\"Zm9v\",\"//79/A==\",\"2026-01-31T12:00:00Z\"]" && written.bytesAsBase64 == 5 && written.timestampsAsText == 1, "bytes and timestamps");
    for (const double bad : {std::nan(""), HUGE_VAL, -HUGE_VAL}) {
        Check(Compact(Value::Real(bad)) == "!non_finite_number", "non-finite JSON");
        Check(Compact(Value::Real(bad), Dialect::jsonc) == "!non_finite_number", "non-finite JSONC");
        Check(Compact(Value::Real(bad), Dialect::json5)[0] != '!', "non-finite JSON5");
    }
    Check(Compact(Value::Text("\xff")) == "!invalid_text", "invalid text");
    value = Value::Object();
    value.object.push_back({"a", Value::Null()});
    value.object.push_back({"\xc3", Value::Null()});
    Check(Compact(value) == "!invalid_text", "invalid name");
    value.object[1].name = "a";
    Check(Compact(value) == "!duplicate_name", "duplicate name written");
    value = Value::Null();
    for (int i = 0; i < 256; ++i) { auto outer = Value::Array(); outer.array.push_back(std::move(value)); value = std::move(outer); }
    Check(Compact(value) != "!depth_limit", "depth 256 rejected");
    { auto outer = Value::Object(); outer.object.push_back({"", std::move(value)}); value = std::move(outer); }
    Check(Compact(value) == "!depth_limit", "depth 257 written");
    // Shortest doubles survive a round trip bit for bit.
    std::uint64_t seed = 88172645463325252ull;
    for (int i = 0; i < 20000; ++i) {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        double number = 0;
        std::memcpy(&number, &seed, sizeof number);
        if (!std::isfinite(number)) continue;
        const auto back = Read(Compact(Value::Real(number)));
        if (!back || back.value.kind != ValueKind::real || std::memcmp(&back.value.real, &number, sizeof number)) Check(false, "double changed");
    }
}
void Boundaries() {
    Check(bool(Read(Nested(256))) && Read(Nested(256)).statistics.depth == 256, "depth 256");
    Reject(Nested(257), Error::depth_limit);
    Reject(std::string(100000, '['), Error::depth_limit);
    Reject([] { std::string s; for (int i = 0; i < 100000; ++i) s += "{\"a\":"; return s; }(), Error::depth_limit);
    Check(bool(Read(Nested(255), Dialect::ndjson)) && !Read(Nested(256), Dialect::ndjson), "ndjson depth");
    const std::string source = R"({"a":[1,2,3],"b":"0123456789abcdefghij"})";
    json::Limits limits;
    limits.maximumSourceBytes = source.size();
    limits.maximumNodes = 6;
    Check(bool(json::Read(Raw(source), {}, limits)), "exact limits rejected");
    limits.maximumNodes = 5;
    Check(json::Read(Raw(source), {}, limits).error == Error::item_limit, "item limit");
    limits = {};
    limits.maximumSourceBytes = source.size() - 1;
    Check(json::Read(Raw(source), {}, limits).error == Error::source_limit, "source limit");
    limits = {};
    limits.maximumDepth = 1;
    Check(json::Read(Raw(source), {}, limits).error == Error::depth_limit, "depth limit");
    bool accepted = false;
    for (std::uint64_t budget = 0; budget < 2000; ++budget) { // one threshold, every value below it fails
        limits = {};
        limits.maximumModelBytes = budget;
        const auto read = json::Read(Raw(source), {}, limits);
        Check(read ? true : !accepted && read.error == Error::model_limit, "model limit");
        accepted = accepted || bool(read);
    }
    Check(accepted, "model limit never satisfied");
    const auto value = Read(source).value;
    for (const std::uint32_t indent : {0u, 2u, 8u}) {
        json::WriteOptions options;
        options.indent = indent;
        const auto full = json::Write(value, options);
        for (std::size_t size = 0; size <= full.bytes.size(); ++size) {
            limits = {};
            limits.maximumOutputBytes = size;
            const auto written = json::Write(value, options, limits);
            Check(size == full.bytes.size() ? written.bytes == full.bytes : written.error == Error::output_limit && written.bytes.empty(), "output limit");
        }
    }
}
std::uint32_t Next(std::uint32_t& seed) { return seed = seed * 1664525u + 1013904223u, seed >> 8; }
void Sweeps() {
    const std::pair<Dialect, std::string> documents[] = {
        {Dialect::json, "\xef\xbb\xbf{\"name\":\"caf\\u00e9 \\ud83d\\ude00\",\"list\":[1,-2.5e3,true,null,{\"\":[]}],\"\xc3\xa9\":18446744073709551616}"},
        {Dialect::jsonc, "// c\n{\"a\":[1,2,/* x */],\"b\":\"\\\"//\",}"},
        {Dialect::json5, "/**/{un\\u0061:'s\\\n\\x41\\u00e9',h:-0xFF,f:.5e1,i:[-Infinity,NaN,+1.,],\xc3\xa9: \"\xe2\x80\xa8\",\xc2\xa0}"},
        {Dialect::ndjson, "{\"a\":[1,\"x\"]}\n\n[2]\r\n\"\\n\"\n"}};
    const std::string alphabet = "[]{}:,\"'\\/*0123456789eExX+-.unafrlstINy \n\r\t\xc3\xa9\xe2\x80\xa8\xff";
    std::uint32_t seed = 20261222;
    for (const auto& [dialect, document] : documents) {
        Check(bool(Read(document, dialect)), "sweep document rejected: " + std::string(json::ErrorCode(Read(document, dialect).error)));
        for (std::size_t cut = 0; cut < document.size(); ++cut) {
            const auto read = Read(std::string_view(document).substr(0, cut), dialect);
            if (dialect != Dialect::ndjson) Check(!read, "truncated document accepted");
        }
        unsigned accepted = 0;
        for (int round = 0; round < 40000; ++round) {
            auto mutated = document;
            for (std::uint32_t edits = 1 + Next(seed) % 3; edits; --edits) {
                const auto at = Next(seed) % mutated.size();
                switch (Next(seed) % 4) {
                    case 0: mutated[at] = alphabet[Next(seed) % alphabet.size()]; break;
                    case 1: mutated.insert(at, 1, alphabet[Next(seed) % alphabet.size()]); break;
                    case 2: if (mutated.size() > 1) mutated.erase(at, 1); break;
                    default: mutated[at] = static_cast<char>(Next(seed)); break;
                }
            }
            json::ReadOptions options;
            options.dialect = dialect;
            options.replaceLoneSurrogates = (round & 1) != 0;
            options.duplicateNames = (round & 2) ? json::DuplicateNames::keepLast : json::DuplicateNames::reject;
            options.literalNumbers = (round & 4) != 0;
            const auto read = json::Read(Raw(mutated), options);
            if (!read) {
                if (read.error == Error::allocation_failed || read.value.kind != ValueKind::null || !read.line) Check(false, "bad failure");
                continue;
            }
            ++accepted;
            // Whatever is accepted is written as JSON5-compatible text that reads back to the same text.
            const auto text = Compact(read.value, Dialect::json5);
            if (options.literalNumbers) continue;
            if (text[0] == '!') Check(false, "accepted value cannot be written: " + text);
            const auto again = Read(text, Dialect::json5);
            if (!again || Compact(again.value, Dialect::json5) != text) Check(false, "unstable output: " + text);
        }
        Check(accepted > 100, "mutation sweep accepted too little");
    }
}
registry::Registry Formats() {
    registry::Registry formats;
    registry::FormatInfo info; // the built-in owner registers this one in the product
    info.id = "json"; info.name = "JSON"; info.family = "data"; info.extensions = {"json"}; info.mediaType = "application/json";
    formats.addFormat(std::move(info));
    arken_fmt_json_register(formats);
    return formats;
}
std::string Convert(const registry::Registry& formats, std::string_view from, std::string_view to, std::string_view source,
                    std::initializer_list<std::pair<const char*, const char*>> pairs = {}, std::string* report = nullptr) {
    registry::Options options;
    for (const auto& [name, value] : pairs) options.set(name, value);
    const auto converted = formats.convert(from, to, Raw(source), options);
    if (report) for (const auto& [name, value] : converted.report) *report += name + "=" + value + ";";
    return converted ? Text(converted.bytes) : "!" + converted.failure->code;
}
void Registry() {
    const auto formats = Formats();
    Check(formats.formatForFileName("A.JSONL") == formats.format("ndjson") && formats.formatForFileName("a.json5") == formats.format("json5")
        && formats.formatForFileName("a.jsonc") == formats.format("jsonc") && formats.formatForFileName("a.ndjson") == formats.format("ndjson"), "extensions");
    Check(formats.samples().size() == 4, "samples");
    for (const auto& sample : formats.samples())
        for (const auto* to : {"json", "json5", "jsonc", "ndjson"}) {
            const auto converted = formats.convert(sample.format, to, sample.bytes);
            Check(bool(converted) && converted.mediaType == formats.format(to)->mediaType, "sample route " + sample.format + " to " + to);
            Check(formats.convert(to, "json", converted.bytes).failure == std::nullopt, "sample output does not read back");
            Check(converted.route == (sample.format == "json" && std::string(to) == "json" ? "transcode" : "decode:data:encode"), "route");
            Check(formats.convert(sample.format, to, sample.bytes).bytes == converted.bytes, "not deterministic");
        }
    for (const auto& sample : formats.samples())
        for (const auto* id : {"json5", "jsonc", "ndjson"}) Check(formats.format(id)->sniff(sample.bytes) == (sample.format == id), "sniff " + sample.format + " as " + id);
    Check(!formats.format("ndjson")->sniff(Raw("[1,\n[2]]")) && !formats.format("json5")->sniff(Raw("plain text")), "sniff accepts other text");

    // The direct route keeps literals; normalize applies the number policy.
    const std::string_view numbers = "[1.50, 1E400, 123456789012345678901234567890, -0, 1.0, 7]";
    Check(Convert(formats, "json", "json", numbers, {{"indent", "0"}}) == "[1.50,1E400,123456789012345678901234567890,-0,1.0,7]", "literals changed");
    Check(Convert(formats, "json", "json", numbers, {{"numbers", "normalize"}}) == "!number_range", "normalize admits 1E400");
    std::string report;
    Check(Convert(formats, "json", "json", "[1.50, 123456789012345678901234567890, -0]", {{"numbers", "normalize"}, {"indent", "0"}}, &report)
        == "[1.5,1.2345678901234568e+29,-0.0]", "normalize");
    Check(report == "values=4;depth=1;large_integers_as_real=1;", "report " + report);
    Check(Convert(formats, "json", "json", "{\"b\":1,\"a\":\"\xc3\xa9\"}", {{"indent", "0"}, {"sort_keys", "true"}, {"ascii_only", "true"}}) == "{\"a\":\"\\u00e9\",\"b\":1}", "options");
    Check(Convert(formats, "json", "json", "{\"a\":1,\"a\":2}") == "!duplicate_name", "duplicates");
    Check(Convert(formats, "json", "json", "{\"a\":1,\"a\":2}", {{"duplicate_keys", "last"}, {"indent", "0"}}) == "{\"a\":2}", "duplicate option");
    Check(Convert(formats, "ndjson", "json", "\"\\ud800\"\n99999999999999999999", {{"lone_surrogates", "replace"}, {"large_integers", "text"}, {"indent", "0"}}) == "[\"\xef\xbf\xbd\",\"99999999999999999999\"]", "decoder options");
    Check(Convert(formats, "json5", "json5", "[NaN]", {{"indent", "0"}}) == "[NaN]" && Convert(formats, "json5", "json", "[NaN]") == "!non_finite_number", "non-finite routes");
    Check(Convert(formats, "json", "ndjson", "[]") == "!empty_output", "empty array to ndjson");
    Check(Convert(formats, "json", "ndjson", "[1]", {{"indent", "2"}}) == "!invalid_options", "ndjson indent");
    for (const auto& [name, value] : {std::pair{"indent", "9"}, std::pair{"indent", "x"}, std::pair{"sort_keys", "yes"}, std::pair{"ascii_only", "1"},
             std::pair{"duplicate_keys", "all"}, std::pair{"lone_surrogates", "drop"}, std::pair{"numbers", "round"}, std::pair{"unknown", "1"}})
        Check(Convert(formats, "json", "json", "1", {{name, value}}) == "!invalid_options", std::string("option ") + name);
    Check(Convert(formats, "json5", "json", "1", {{"large_integers", "big"}}) == "!invalid_options", "large_integers option");
    const auto failure = formats.convert("jsonc", "json", Raw("{\n\"a\" 1}")).failure;
    Check(failure && failure->message.find("(line 2, column 5)") != std::string::npos, "failure position");
    registry::Limits limits;
    limits.maximumItems = 2;
    Check(formats.convert("json", "json", Raw("[1,2]"), {}, limits).failure->code == "item_limit", "registry item limit");
    limits = {};
    limits.maximumOutputBytes = 3;
    Check(formats.convert("json", "json", Raw("[1,2]"), {}, limits).failure->code == "output_limit", "registry output limit");
}
// Oracle support (tests/oracle.py): frames "<from> <to> <options|-> <bytes>\n<source>" on stdin,
// frames "<code> <bytes>\n<output>" on stdout. Options are name=value joined by commas.
int Batch() {
    const auto formats = Formats();
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream header(line);
        std::string from, to, list;
        std::size_t size = 0;
        header >> from >> to >> list >> size;
        std::string source(size, '\0');
        std::cin.read(source.data(), static_cast<std::streamsize>(size));
        registry::Options options;
        std::istringstream pairs(list == "-" ? "" : list);
        for (std::string pair; std::getline(pairs, pair, ',');) options.set(pair.substr(0, pair.find('=')), pair.substr(pair.find('=') + 1));
        const auto converted = formats.convert(from, to, Raw(source), options);
        const auto output = converted ? Text(converted.bytes) : converted.failure->message;
        std::cout << (converted ? "ok" : converted.failure->code) << ' ' << output.size() << '\n' << output;
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(json::revision).c_str()); return 0; }
        if (!std::strcmp(argv[i], "--batch")) return Batch();
    }
    try {
        Strict(); Encodings(); Numbers(); NumberText(); LargeIntegers(); Duplicates(); Surrogates(); Jsonc(); Json5();
        Json5Rejections(); Ndjson(); Writing(); Boundaries(); Sweeps(); Registry();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("JSON family checks passed: %u\n", checks);
    return 0;
}
