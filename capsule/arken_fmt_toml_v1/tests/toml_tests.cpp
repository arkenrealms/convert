#include "arken_fmt_toml_v1/toml.hpp"
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace toml = arken::fmt::toml;
namespace registry = arken::file_conversion::v1::registry;
using toml::Error;
using toml::Value;
using toml::ValueKind;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::span<const std::byte> Bytes(std::string_view text) { return {reinterpret_cast<const std::byte*>(text.data()), text.size()}; }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
toml::ReadResult Read(std::string_view text, toml::Version version = toml::Version::v1_0) { return toml::Read(Bytes(text), {version}); }
bool Same(const Value& a, const Value& b) {
    if (a.kind != b.kind || a.boolean != b.boolean || a.integer != b.integer || a.text != b.text || a.bytes != b.bytes
        || std::bit_cast<std::uint64_t>(a.real) != std::bit_cast<std::uint64_t>(b.real)
        || a.array.size() != b.array.size() || a.object.size() != b.object.size()) return false;
    for (std::size_t i = 0; i < a.array.size(); ++i)
        if (!Same(a.array[i], b.array[i])) return false;
    for (std::size_t i = 0; i < a.object.size(); ++i)
        if (a.object[i].name != b.object[i].name || !Same(a.object[i].value, b.object[i].value)) return false;
    return true;
}
// Tagged JSON as toml-test defines it.
void Quote(std::string& out, std::string_view text) {
    out.push_back('"');
    for (const char c : text) {
        if (static_cast<unsigned char>(c) < 0x20 || c == '"' || c == '\\') {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += buffer;
        } else out.push_back(c);
    }
    out.push_back('"');
}
void Tagged(std::string& out, const Value& v) {
    const auto tag = [&](const char* type, std::string_view text) {
        out += std::string("{\"type\":\"") + type + "\",\"value\":";
        Quote(out, text);
        out += "}";
    };
    char buffer[40];
    bool first = true;
    switch (v.kind) {
        case ValueKind::boolean: return tag("bool", v.boolean ? "true" : "false");
        case ValueKind::integer: return tag("integer", std::to_string(v.integer));
        case ValueKind::real:
            std::snprintf(buffer, sizeof buffer, "%.17g", v.real);
            return tag("float", std::isnan(v.real) ? "nan" : buffer);
        case ValueKind::text: return tag("string", v.text);
        case ValueKind::timestamp: {
            const auto zone = v.text.size() > 10 && v.text.find_first_of("Z+-", 10) != std::string::npos;
            return tag(v.text[2] == ':' ? "time-local" : v.text.size() == 10 ? "date-local" : zone ? "datetime" : "datetime-local", v.text);
        }
        case ValueKind::array:
            out += "[";
            for (const auto& x : v.array) {
                if (!first) out += ",";
                first = false;
                Tagged(out, x);
            }
            out += "]";
            return;
        case ValueKind::object:
            out += "{";
            for (const auto& x : v.object) {
                if (!first) out += ",";
                first = false;
                Quote(out, x.name);
                out += ":";
                Tagged(out, x.value);
            }
            out += "}";
            return;
        default: out += "null"; return;
    }
}
std::string Tagged(std::string_view source, toml::Version version = toml::Version::v1_0) {
    const auto read = Read(source, version);
    if (!read) return "!" + std::string(toml::ErrorCode(read.error));
    std::string out;
    Tagged(out, read.value);
    return out;
}
const Value& Only(const toml::ReadResult& read, const std::string& what) {
    Check(bool(read) && read.value.kind == ValueKind::object && read.value.object.size() == 1, what);
    return read.value.object[0].value;
}
void Fails(std::string_view source, Error error, toml::Version version = toml::Version::v1_0) {
    const auto read = Read(source, version);
    Check(!read && read.value.kind == ValueKind::null, "accepted: " + std::string(source));
    Check(read.error == error, "expected " + std::string(toml::ErrorCode(error)) + ", got " + std::string(toml::ErrorCode(read.error))
        + ": " + std::string(source));
    Check(read.line >= 1 && read.column >= 1, "no position: " + std::string(source));
}

void Scalars() {
    const auto text = [](std::string_view literal, std::string_view expected, toml::Version version = toml::Version::v1_0) {
        const auto read = Read("a = " + std::string(literal), version);
        const Value v = Only(read, "string rejected: " + std::string(literal));
        Check(v.kind == ValueKind::text && v.text == expected, "wrong text: " + std::string(literal));
    };
    text("\"\"", "");
    text("''", "");
    text("\"\"\"\"\"\"", "");
    text("''''''", "");
    text(R"("\b\t\n\f\r\"\\ \u00e9 \U0001F600 \u0000")", std::string_view("\b\t\n\f\r\"\\ \xc3\xa9 \xf0\x9f\x98\x80 \0", 17));
    text("'C:\\x \"q\"'", "C:\\x \"q\"");
    text("\"\"\"\nline\r\n  two\\\n   \n\t three \\  \r\n four\"\"\"", "line\n  twothree four");
    text("\"\"\"\"a\"\" b\"\"\"\"\"", "\"a\"\" b\"\"");
    text("'''\n'a''\n\\'''''", "'a''\n\\''");
    text(R"("\e\x7f\xe9")", "\x1b\x7f\xc3\xa9", toml::Version::v1_1);
    Check(Read("a = \"\"\"x\r\ny\"\"\"").statistics.lineEndingsNormalized == 1, "line endings not counted");

    const auto integer = [](std::string_view literal, std::int64_t expected) {
        const auto read = Read("a = " + std::string(literal) + " # c");
        const Value v = Only(read, "integer rejected: " + std::string(literal));
        Check(v.kind == ValueKind::integer && v.integer == expected, "wrong integer: " + std::string(literal));
    };
    integer("0", 0);
    integer("+0", 0);
    integer("-0", 0);
    integer("+1_000", 1000);
    integer("9223372036854775807", INT64_MAX);
    integer("-9223372036854775808", INT64_MIN);
    integer("0x7FFF_ffff_ffff_ffff", INT64_MAX);
    integer("0o777777777777777777777", INT64_MAX);
    integer("0b0001_0000", 16);
    integer("0x00000000000000000000001", 1);
    for (const auto literal : {"9223372036854775808", "-9223372036854775809", "0x8000000000000000", "0xffffffffffffffffff", "0o1777777777777777777777"})
        Fails("a = " + std::string(literal), Error::integer_range);

    const auto real = [](std::string_view literal, double expected) {
        const auto read = Read("a = " + std::string(literal));
        const Value v = Only(read, "float rejected: " + std::string(literal));
        Check(v.kind == ValueKind::real && std::bit_cast<std::uint64_t>(v.real) == std::bit_cast<std::uint64_t>(expected), "wrong float: " + std::string(literal));
    };
    real("1.0", 1.0);
    real("-0.0", -0.0);
    real("+3.1415", 3.1415);
    real("5e+22", 5e22);
    real("1e06", 1e6);
    real("-2E-2", -0.02);
    real("6.626e-34", 6.626e-34);
    real("224_617.445_991_228", 224617.445991228);
    real("0e999999999999999999999999", 0.0);
    real("1.7976931348623157e308", std::numeric_limits<double>::max());
    real("5e-324", std::numeric_limits<double>::denorm_min());
    real("0." + std::string(500, '0') + "1e501", 1.0);
    real("1" + std::string(500, '0') + "e-500", 1.0);
    real("inf", std::numeric_limits<double>::infinity());
    real("+inf", std::numeric_limits<double>::infinity());
    real("-inf", -std::numeric_limits<double>::infinity());
    real("nan", std::numeric_limits<double>::quiet_NaN());
    real("-nan", -std::numeric_limits<double>::quiet_NaN());
    real("1e-400", 0.0);
    real("1e-99999999999999999999999", 0.0);
    Check(Read("a = 1e-400").statistics.numbersUnderflowed == 1, "underflow not counted");
    Check(Read("a = 0.1234567890123456789").statistics.numbersRounded == 1, "rounding not counted");
    for (const auto literal : {"1e309", "-1.8e308", "1e99999999999999999999999"}) Fails("a = " + std::string(literal), Error::number_range);
    for (const auto literal : {"01", "+01", "1_", "_1", "1__0", "0x", "0x_1", "0x1_", "-0x1", "+0b1", "0b2", "0o8", "0xg", "1.", ".5", "+.5", "1._5",
             "1.5_", "1_.5", "1e", "1e+", "1e_1", "1.e5", "01.5", "00.5", "1.2.3", "1e5.0", "1-2", "--1", "+", "-", "+true", "0X1", "1f"})
        Fails("a = " + std::string(literal), Error::invalid_number);
    for (const auto literal : {"True", "TRUE", "truer", "Inf", "NaN", "infinity", "text", "null", "=", "@"})
        Fails("a = " + std::string(literal), Error::invalid_value);

    const auto time = [](std::string_view literal, std::string_view expected, toml::Version version = toml::Version::v1_0) {
        const auto read = Read("a = " + std::string(literal), version);
        const Value v = Only(read, "timestamp rejected: " + std::string(literal));
        Check(v.kind == ValueKind::timestamp && v.text == expected, "wrong timestamp: " + std::string(literal) + " -> " + v.text);
    };
    time("1979-05-27T07:32:00Z", "1979-05-27T07:32:00Z");
    time("1979-05-27t07:32:00z", "1979-05-27T07:32:00Z");
    time("1979-05-27 00:32:00.999999-07:00", "1979-05-27T00:32:00.999999-07:00");
    time("1979-05-27 07:32:00 # c", "1979-05-27T07:32:00");
    time("1979-05-27", "1979-05-27");
    time("1979-05-27 # c", "1979-05-27");
    time("07:32:00.5", "07:32:00.5");
    time("2000-02-29", "2000-02-29");
    time("1990-12-31T23:59:60Z", "1990-12-31T23:59:60Z");
    time("1979-05-27 07:32Z", "1979-05-27T07:32:00Z", toml::Version::v1_1);
    time("07:32", "07:32:00", toml::Version::v1_1);
    for (const auto literal : {"1979-02-29", "1900-02-29", "1979-13-01", "1979-00-01", "1979-04-31", "1979-01-00", "1979-1-01", "1979-05-27T", "1979-05-27T07:32",
             "07:32", "24:00:00", "07:60:00", "07:32:61", "07:32:00.", "07:32:00Z", "1979-05-27T07:32:00+24:00", "1979-05-27T07:32:00+01:60",
             "1979-05-27T07:32:00+0100", "1979-05-27T07:32:00.Z", "1979-05-27Z", "1979-05-27T07:32:00Zx", "1979-05-27 7:32:00"})
        Fails("a = " + std::string(literal), Error::invalid_date_time);
}

void Structure() {
    const auto is = [](std::string_view source, std::string_view expected, toml::Version version = toml::Version::v1_0) {
        const auto got = Tagged(source, version);
        std::string wanted;
        for (std::size_t i = 0; i < expected.size(); ++i) { // #n abbreviates a tagged integer
            if (expected[i] == '#') wanted += std::string("{\"type\":\"integer\",\"value\":\"") + expected[++i] + "\"}";
            else wanted.push_back(expected[i]);
        }
        Check(got == wanted, "unexpected structure for: " + std::string(source) + "\n got " + got);
    };
    is("", "{}");
    is("\xef\xbb\xbf# only a comment", "{}");
    is("a=1\r\n\r\nb=2", R"({"a":#1,"b":#2})");
    is("a.b.c=1\na.b.d=2\n'a'.\"e f\" = 3", R"({"a":{"b":{"c":#1,"d":#2},"e f":#3}})");
    is("a = 1\n[t]\nb=2\n[t.u]\nc=3\n[x.y.z]\n[x]\nd=4", R"({"a":#1,"t":{"b":#2,"u":{"c":#3}},"x":{"y":{"z":{}},"d":#4}})");
    is("[[a]]\nb=1\n[a.c]\nd=2\n[[a]]\n[[a.e]]\n[[a.e]]\nf=3\n[a.c]", R"({"a":[{"b":#1,"c":{"d":#2}},{"e":[{},{"f":#3}],"c":{}}]})");
    is("a=[1, [2,\n 3], # c\n {b=4},]", R"({"a":[#1,[#2,#3],{"b":#4}]})");
    is("a={ b.c=1, b.d = {} , e=[\n] }", R"({"a":{"b":{"c":#1,"d":{}},"e":[]}})");
    is("[f]\na.b=1\n[f.a.c]\nd=2", R"({"f":{"a":{"b":#1,"c":{"d":#2}}}})");
    is("[a.b.c]\nx=1\n[a]\nb.y=2", R"({"a":{"b":{"c":{"x":#1},"y":#2}}})");
    is("1 = 1\n-_ = 2\n\"\" = 3\n1.2 = 4", "!key_conflict");
    is("[ a . 'b' ]\n[ [", "!invalid_key");
    is("a = { b = 1,\n # c\n c = 2, }", R"({"a":{"b":#1,"c":#2}})", toml::Version::v1_1);

    // Every redefinition TOML 1.0.0 rules out.
    for (const auto source : {"a=1\na=2", "a=1\n'a'=2", "a.b=1\na.b=2", "a={}\na=1", "[t]\na=1\na=2", "a={b=1,b=2}", "[a]\n[b]\n[a.c]\n[b.c]\nd=1\nd=2",
             "a.b=1\na=2", "[a]\nb.c=1\nb=2"})
        Fails(source, Error::duplicate_key);
    for (const auto source : {"[a]\n[a]", "[a.b]\n[a]\n[a.b]", "a.b=1\n[a]", "[f]\na.b=1\n[f.a]", "[f]\na.b.c=1\n[f.a.b]", "[[a]]\n[a]", "[a]\n[[a]]",
             "[a.b]\n[[a]]", "[a.b.c]\nz=9\n[a]\nb.c.t=1", "[a.b]\nc.d=1\n[a]\nb.e=2", "[[a]]\n[a.b]\n[a.b]", "[a.b.c]\n[a]\nb.x=1\n[a.b]"})
        Fails(source, Error::duplicate_table);
    for (const auto source : {"a=1\na.b=2", "a=1\n[a]", "a=1\n[a.b]", "a={}\na.b=1", "a={}\n[a]", "a={}\n[a.b]", "a={b={}}\n[a.b.c]", "a=[]\n[[a]]", "a=[{}]\n[a.b]",
             "a=[{}]\n[[a]]", "a={b=1,b.c=2}", "a={b={},b.c=2}", "[[a.b]]\n[a]\nb.c=1", "a={}\n[[a]]"})
        Fails(source, Error::key_conflict);
}
void Syntax() {
    for (const auto source : {"a = 1 b = 2", "a = \"x\"\"y\"", "a = [1 2]", "a = {b=1\n}", "a = {b=1 c=2}", "a = {\n}", "a = \"x\ny\"", "[a] b=1", "[[a] ]", "a = [1,,2]x",
             "a = \"\"\"x\"\"\"\"\"\"", "a = [1]]", "a = 1 }"})
        Check(!Read(source), "accepted: " + std::string(source));
    Fails("a = 1 b = 2", Error::syntax_error);
    Fails("a = {b=1\n}", Error::syntax_error);
    Fails("a = 'x\n'", Error::syntax_error);
    Fails("a = { b = 1, }", Error::invalid_key);
    for (const auto source : {"= 1", "a b = 1", "a\n= 1", "a.\n= 1", ".a = 1", "a..b = 1", "\xc3\xa9 = 1", "[]", "[a.]", "[a b]", "[.a]", "[a\n]", "a, = 1", "a:1", "a"
             "\n", "{}", "[a]]"})
        Check(!Read(source), "accepted: " + std::string(source));
    Fails("\xc3\xa9 = 1", Error::invalid_key);
    for (const auto source : {"a", "a =", "a = \"x", "a = \"\"\"x\"\"", "a = 'x", "a = [", "a = [1", "a = [1,", "a = {", "a = {b=1", "a = {b=1,", "[a", "[[a]", "a = \"\\", "a = \"\\u12",
             "a = \"\"\"x\\\n  ", "a."})
        Fails(source, Error::truncated);
    for (const auto source : {R"(a = "\q")", R"(a = "\e")", R"(a = "\x41")", R"(a = "\ud800")", R"(a = "\U00110000")", R"(a = "\u12g4")", R"(a = "\UFFFFFFFF")", "a = \"\"\"\\ x\"\"\""})
        Fails(source, Error::invalid_escape);
    for (const auto source : {"a = \"\x01\"", "a = \"\x7f\"", "a = '\x1f'", "# \x02", "# a\rb", "a = 1\rb = 2", "a = \"\"\"x\ry\"\"\"", "a = '''\r'''"})
        Fails(source, Error::invalid_character);
    Fails(std::string_view("# \0", 3), Error::invalid_character);
    for (const auto source : {"a = \"\xff\"", "# \xc0\x80", "a = \"\xed\xa0\x80\"", "# \xf4\x90\x80\x80", "# \xc3"}) Fails(source, Error::invalid_utf8);
    Check(Read("\xff\xfe" "a").error == Error::unsupported_encoding, "UTF-16 accepted");
    Check(Read("\xfe\xff" "a").error == Error::unsupported_encoding, "UTF-16 accepted");
    const auto where = Read("a = 1\nb = \"\xc3\xa9\" x");
    Check(where.line == 2 && where.column == 9, "wrong position");
}

std::string Written(const Value& value, const toml::WriteOptions& options = {}) {
    const auto written = toml::Write(value, options);
    return written ? Text(written.bytes) : "!" + std::string(toml::ErrorCode(written.error));
}
Value Object(std::initializer_list<toml::Member> members) {
    auto v = Value::Object();
    v.object = members;
    return v;
}
Value Array(std::initializer_list<Value> values) {
    auto v = Value::Array();
    v.array = values;
    return v;
}
void Writing() {
    const auto is = [](const Value& v, std::string_view expected, const toml::WriteOptions& options = {}) {
        const auto got = Written(v, options);
        Check(got == expected, "unexpected output:\n" + got + "\nexpected:\n" + std::string(expected));
        if (got[0] != '!') Check(bool(Read(got)), "own output rejected: " + got);
    };
    is(Value::Object(), "\n");
    is(Object({{"t", Object({{"x", Value::Integer(1)}})}, {"a", Value::Boolean(true)}, {"e", Value::Object()},
           {"list", Array({Object({{"n", Value::Integer(1)}, {"sub", Object({{"y", Value::Real(1)}})}}), Value::Object()})},
           {"deep", Object({{"er", Object({{"z", Array({})}})}})}}),
        "a = true\n\n[t]\nx = 1\n\n[e]\n\n[[list]]\nn = 1\n\n[list.sub]\ny = 1.0\n\n[[list]]\n\n[deep.er]\nz = []\n");
    is(Object({{"m", Array({Value::Integer(1), Object({{"a b", Array({Value::Text("x")})}, {"", Value::Object()}})})}}), "m = [1, { \"a b\" = [\"x\"], \"\" = {} }]\n");
    is(Object({{"s", Value::Text(std::string("\"\\\b\t\n\f\r\x01\x7f\xc3\xa9\0", 12))}}), "s = \"\\\"\\\\\\b\\t\\n\\f\\r\\u0001\\u007F\xc3\xa9\\u0000\"\n");
    is(Object({{"k.\"\n", Object({{"v", Value::Integer(1)}})}}), "[\"k.\\\"\\n\"]\nv = 1\n");
    is(Object({{"r", Array({Value::Real(1e22), Value::Real(0.1), Value::Real(-0.0), Value::Real(1e15), Value::Real(5e-324), Value::Real(INFINITY), Value::Real(-INFINITY)})}}),
        "r = [1e+22, 0.1, -0.0, 1000000000000000.0, 5e-324, inf, -inf]\n");
    is(Object({{"b", Value::Bytes({std::byte{1}, std::byte{2}, std::byte{3}, std::byte{255}})}}), "b = \"AQID/w==\"\n");
    is(Object({{"b", Value::Bytes({std::byte{1}, std::byte{2}})}}), "b = \"AQI=\"\n");
    is(Object({{"t", Array({Value::Timestamp("2026-01-31t12:00z"), Value::Timestamp("12:00:00"), Value::Timestamp("2026-W05")})}}),
        "t = [2026-01-31T12:00:00Z, 12:00:00, \"2026-W05\"]\n");
    Check(toml::Write(Object({{"t", Value::Timestamp("2026-02-30")}})).timestampsAsText == 1, "text timestamp not counted");

    // Nulls.
    const auto nulls = Object({{"a", Value::Null()}, {"b", Array({Object({{"c", Value::Null()}})})}});
    is(nulls, "[[b]]\n");
    Check(toml::Write(nulls).nullsDropped == 2, "null members not counted");
    const auto inner = Object({{"a", Array({Value::Null(), Object({{"x", Value::Integer(1)}})})}, {"b", Array({Value::Null()})}});
    is(inner, "!null_in_array");
    toml::WriteOptions options;
    options.nulls = toml::Nulls::drop;
    is(inner, "b = []\n\n[[a]]\nx = 1\n", options);
    Check(toml::Write(inner, options).nullsDropped == 2, "dropped nulls not counted");
    options.nulls = toml::Nulls::emptyText;
    is(inner, "a = [\"\", { x = 1 }]\nb = [\"\"]\n", options);
    Check(toml::Write(inner, options).nullsAsText == 2, "text nulls not counted");
    options.nulls = toml::Nulls::reject;
    is(nulls, "!null_value", options);

    // Unsigned integers above int64.
    const auto large = Object({{"u", Value::Unsigned(UINT64_MAX)}});
    is(large, "!integer_range");
    options = {};
    options.largeIntegers = toml::LargeIntegers::text;
    is(large, "u = \"18446744073709551615\"\n", options);
    options.largeIntegers = toml::LargeIntegers::real;
    is(large, "u = 1.8446744073709552e+19\n", options);

    // Roots.
    is(Array({Object({{"x", Value::Integer(1)}}), Object({{"x", Value::Integer(2)}})}), "[[items]]\nx = 1\n\n[[items]]\nx = 2\n");
    is(Array({Value::Integer(1)}), "items = [1]\n");
    is(Value::Integer(1), "!unsupported_root");
    options = {};
    options.rootKey = "the value";
    is(Value::Integer(1), "\"the value\" = 1\n", options);
    Check(toml::Write(Value::Integer(1), options).rootKey == "the value", "wrapping not reported");
    Check(toml::Write(large).rootKey.empty(), "wrapping reported for an object");

    // NaN.
    const auto payload = std::bit_cast<double>(0x7ff8000000000001ull);
    is(Object({{"n", Array({Value::Real(NAN), Value::Real(payload), Value::Real(-std::numeric_limits<double>::quiet_NaN())})}}), "n = [nan, nan, -nan]\n");
    Check(toml::Write(Object({{"n", Value::Real(payload)}})).nanPayloadsDropped == 1, "NaN payload not counted");

    // Order, layout and multi-line strings.
    options = {};
    options.sortKeys = true;
    is(Object({{"b", Value::Integer(1)}, {"a", Value::Integer(2)}}), "a = 2\nb = 1\n", options);
    Check(toml::Write(Object({{"t", Value::Object()}, {"a", Value::Integer(2)}})).tablesReordered == 1, "reordering not counted");
    Check(toml::Write(Object({{"a", Value::Integer(2)}, {"t", Value::Object()}})).tablesReordered == 0, "reordering miscounted");
    auto numbers = Value::Array();
    for (int i = 0; i < 24; ++i) numbers.array.push_back(Value::Integer(10 + i)); // "[10, ... 33]": 24 * 4 characters
    Check(Written(Object({{"n", numbers}})).find("\n    ") == std::string::npos, "short array was broken up");
    for (int i = 0; i < 2; ++i) numbers.array.push_back(Value::Integer(10 + i));
    const auto wide = Written(Object({{"n", numbers}}));
    Check(wide.starts_with("n = [\n    10,\n    11,\n") && wide.ends_with("    11,\n]\n") && Same(Read(wide).value.object[0].value, numbers), "wide array layout");
    options = {};
    options.multilineStrings = true;
    is(Object({{"s", Value::Text("a\n\"\"\"\"b\\\r\n\"")}}), "s = \"\"\"\na\n\"\"\\\"\"b\\\\\\r\n\\\"\"\"\"\n", options);
    for (const auto text : {"\n", "\n\n", "a\n\"\"", "\"\"\"\"\"\"\n\"", "x\n \t\\\n", "\"\"\n\"\"\""}) {
        const auto value = Object({{"s", Value::Text(text)}});
        Check(Same(Read(Written(value, options)).value, value), "multi-line text changed");
    }

    // Models that break the data contract.
    is(Object({{"a", Value::Integer(1)}, {"a", Value::Integer(1)}}), "!duplicate_name");
    is(Object({{"i", Array({Value::Integer(0), Object({{"a", Value::Integer(1)}, {"a", Value::Integer(1)}})})}}), "!duplicate_name");
    is(Object({{"a", Value::Text("\xff")}}), "!invalid_text");
    is(Object({{"\xff", Value::Null()}}), "!invalid_text");
    auto unknown = Value::Integer(1);
    unknown.kind = static_cast<ValueKind>(77);
    is(Object({{"a", unknown}}), "!invalid_model");
}

void LimitChecks() {
    const std::string source = "a = 1\nb.c = [1, 2]\n"; // root, a, b, c, 1, 2
    toml::Limits limits;
    limits.maximumNodes = 6;
    Check(bool(toml::Read(Bytes(source), {}, limits)), "item limit off by one");
    limits.maximumNodes = 5;
    Check(toml::Read(Bytes(source), {}, limits).error == Error::item_limit, "item limit ignored");
    limits.maximumNodes = 0;
    Check(toml::Read(Bytes(source), {}, limits).error == Error::item_limit, "zero item limit ignored");
    limits = {};
    limits.maximumSourceBytes = source.size();
    Check(bool(toml::Read(Bytes(source), {}, limits)), "source limit off by one");
    --limits.maximumSourceBytes;
    Check(toml::Read(Bytes(source), {}, limits).error == Error::source_limit, "source limit ignored");
    limits = {};
    std::uint64_t low = 0, high = 1 << 20;
    while (low + 1 < high) { // the smallest model budget that admits the source
        limits.maximumModelBytes = (low + high) / 2;
        const auto read = toml::Read(Bytes(source), {}, limits);
        Check(read || read.error == Error::model_limit, "unexpected failure under a model limit");
        (read ? high : low) = limits.maximumModelBytes;
    }
    Check(high > 6 * sizeof(toml::Member) && high < 6 * 1024, "model accounting is implausible");
    limits.maximumModelBytes = 10'000;
    Check(toml::Read(Bytes("a = \"" + std::string(20'000, 'x') + "\""), {}, limits).error == Error::model_limit, "text is not charged");

    // Nesting: the root is level 1, so 255 more containers fit.
    const auto arrays = [](std::size_t n) { return "a = " + std::string(n, '[') + std::string(n, ']'); };
    const auto dotted = [](std::size_t n) {
        std::string s;
        for (std::size_t i = 0; i < n; ++i) s += "a.";
        return s + "b = 1";
    };
    const auto inlined = [](std::size_t n) {
        std::string s = "a = 1";
        for (std::size_t i = 0; i < n; ++i) s = "a = {" + s + "}";
        return s;
    };
    const auto headers = [](std::size_t n) {
        std::string s = "[a";
        for (std::size_t i = 1; i < n; ++i) s += ".a";
        return s + "]";
    };
    const auto deep = [&](const auto& make, const char* what) {
        const auto read = Read(make(255));
        Check(bool(read) && read.statistics.depth == 256, std::string(what) + ": 256 levels rejected");
        Check(Same(Read(Written(read.value)).value, read.value), std::string(what) + ": deep value changed");
        Check(Read(make(256)).error == Error::depth_limit, std::string(what) + ": 257 levels accepted");
        Check(Read(make(200'000)).error == Error::depth_limit, std::string(what) + ": hostile depth accepted");
    };
    deep(arrays, "arrays");
    deep(dotted, "dotted keys");
    deep(headers, "headers");
    Check(bool(Read(inlined(255))) && Read(inlined(256)).error == Error::depth_limit, "inline table depth");
    auto value = Value::Integer(1);
    for (int i = 0; i < 256; ++i) value = i % 2 ? Array({value}) : Object({{"a", value}});
    toml::WriteOptions options;
    options.rootKey = "r";
    Check(toml::Write(value, options).error == Error::depth_limit, "257 levels written");
    Check(bool(toml::Write(value.array[0])), "255 levels not written");

    const auto model = Object({{"a", Value::Text("xy")}, {"t", Object({{"b", Value::Integer(1)}})}});
    const auto size = Written(model).size();
    for (std::size_t n = 0; n <= size; ++n) {
        toml::Limits output;
        output.maximumOutputBytes = n;
        const auto written = toml::Write(model, {}, output);
        Check(n == size ? bool(written) : written.error == Error::output_limit && written.bytes.empty(), "output limit");
    }
    // Many keys, tables and array elements stay fast.
    std::string many;
    for (int i = 0; i < 100'000; ++i) many += "key" + std::to_string(i) + " = 1\n";
    for (int i = 0; i < 50'000; ++i) many += "[[t.u]]\nx.y = " + std::to_string(i) + "\n";
    const auto read = Read(many);
    Check(bool(read) && Same(Read(Written(read.value)).value, read.value), "large document changed");
}

struct Random {
    std::uint64_t state;
    std::uint64_t next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    }
    std::uint64_t below(std::uint64_t n) { return next() % n; }
};
Value Generated(Random& random, int depth) {
    static const std::vector<std::string> pieces = {"a", "\"", "\\", "\n", "\r", "\t", " ", "'", "\xc3\xa9", "\xf0\x9f\x98\x80", "\x01", "=", "#", ".", "]", std::string(1, '\0')};
    const auto text = [&] {
        std::string s;
        for (auto n = random.below(8); n; --n) s += pieces[random.below(pieces.size())];
        return s;
    };
    switch (random.below(depth > 0 ? 8 : 6)) {
        case 0: return Value::Boolean(random.below(2));
        case 1: return Value::Integer(static_cast<std::int64_t>(random.next() >> random.below(64)));
        case 2: {
            const auto v = std::bit_cast<double>(random.next());
            return Value::Real(std::isnan(v) ? 0.5 : v);
        }
        case 3: return Value::Timestamp("2026-01-0" + std::to_string(1 + random.below(9)) + "T00:00:00.120+01:00");
        case 4:
        case 5: return Value::Text(text());
        case 6: {
            auto v = Value::Array();
            const bool tables = random.below(2);
            for (auto n = random.below(5); n; --n) {
                v.array.push_back(Generated(random, depth - 1));
                if (tables) v.array.back() = Object({{text(), v.array.back()}});
            }
            return v;
        }
        default: {
            auto v = Value::Object();
            for (auto n = random.below(5); n; --n) {
                const auto name = text() + std::to_string(n);
                v.object.push_back({name, Generated(random, depth - 1)});
            }
            return v;
        }
    }
}
// Equality after TOML's reordering: compare the member order-insensitive canonical text.
std::string Canonical(const Value& v) {
    toml::WriteOptions options;
    options.sortKeys = true;
    return Written(v, options);
}
// AddressSanitizer keeps the stack frames a throw skips and searches them on later calls, so a
// debug build of the full sweeps outlasts the CTest timeout; there they are a tenth as long.
#if defined(__SANITIZE_ADDRESS__)
#define ARKEN_TOML_SHORT_SWEEPS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define ARKEN_TOML_SHORT_SWEEPS 1
#endif
#endif
#ifdef ARKEN_TOML_SHORT_SWEEPS
constexpr int sweepDivisor = 10;
#else
constexpr int sweepDivisor = 1;
#endif
void Sweeps(const std::string& source) {
    Random random{0x9e3779b97f4a7c15ull};
    for (int i = 0; i < 20'000 / sweepDivisor; ++i) {
        auto v = Value::Object();
        for (auto n = random.below(5); n; --n) v.object.push_back({"k" + std::to_string(n), Generated(random, 4)});
        toml::WriteOptions options;
        options.multilineStrings = random.below(2);
        const auto once = Written(v, options);
        const auto read = Read(once);
        Check(bool(read), "own output rejected (" + std::string(toml::ErrorCode(read.error)) + "):\n" + once);
        Check(Canonical(read.value) == Canonical(v), "generated value changed:\n" + once);
        Check(Written(read.value, options) == once && Written(v, options) == once, "writing is not stable");
    }
    // Truncation at every byte: a typed failure, or a document that ended between two lines.
    std::size_t accepted = 0;
    for (std::size_t cut = 0; cut < source.size(); ++cut) {
        const auto read = Read(std::string_view(source).substr(0, cut));
        if (read) ++accepted;
        else Check(read.value.kind == ValueKind::null && read.error != Error::allocation_failed, "partial value on failure");
    }
    Check(accepted < source.size(), "every truncation accepted");
    std::size_t survivors = 0;
    static constexpr std::string_view alphabet = "\"'\\[]{}=.,#\n\r\t -_+:0123456789abxouUeTZ\x80\xff";
    for (int i = 0; i < 100'000 / sweepDivisor; ++i) {
        auto mutated = source;
        for (auto n = 1 + random.below(4); n; --n) {
            const auto at = random.below(mutated.size());
            const auto c = random.below(3) ? alphabet[random.below(alphabet.size())] : static_cast<char>(random.below(256));
            switch (random.below(4)) {
                case 0: mutated.insert(at, 1, c); break;
                case 1: mutated.erase(at, 1 + random.below(6)); break;
                case 2: mutated.insert(at, mutated.substr(random.below(mutated.size()), random.below(30))); break;
                default: mutated[at] = c;
            }
        }
        const auto read = Read(mutated, i % 2 ? toml::Version::v1_1 : toml::Version::v1_0);
        if (!read) {
            Check(read.line > 0 || read.error == Error::unsupported_encoding, "failure without a position");
            continue;
        }
        ++survivors;
        const auto again = Read(Written(read.value));
        Check(bool(again) && Canonical(again.value) == Canonical(read.value), "mutated document does not round trip");
    }
    Check(survivors > 100, "mutations never survive");
}

std::string ReportValue(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
void Registry() {
    registry::Registry formats;
    arken_fmt_toml_register(formats);
    const auto* info = formats.format("toml");
    Check(info && formats.formatForFileName("Cargo.TOML") == info && info->mediaType == "application/toml", "format lookup failed");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert("toml", "toml", sample.bytes);
        Check(bool(converted) && converted.route == "decode:data:encode" && converted.mediaType == "application/toml", "sample rejected: " + sample.name);
        const auto again = formats.convert("toml", "toml", converted.bytes);
        Check(bool(again) && again.bytes == converted.bytes, "output is not a fixed point: " + sample.name);
        Check(info->sniff(sample.bytes) && info->sniff(converted.bytes), "sniff rejected its own sample");
        for (const auto* list : {&formats.decoders()[0].options, &formats.encoders()[0].options})
            for (const auto& spec : *list) {
                std::vector<std::string> values = {"true", "false"};
                if (spec.type == "text") values = {"rows"};
                if (spec.type.starts_with("choice:")) {
                    values.clear();
                    std::string_view rest = std::string_view(spec.type).substr(7);
                    while (true) {
                        const auto bar = rest.find('|');
                        values.emplace_back(rest.substr(0, bar));
                        if (bar == std::string_view::npos) break;
                        rest.remove_prefix(bar + 1);
                    }
                }
                for (const auto& value : values) {
                    registry::Options options;
                    options.set(spec.name, value);
                    Check(bool(formats.convert("toml", "toml", sample.bytes, options)), "option rejected: " + spec.name + "=" + value);
                }
                if (spec.type == "text") continue;
                registry::Options options;
                options.set(spec.name, "bogus");
                Check(formats.convert("toml", "toml", sample.bytes, options).failure->code == "invalid_options", "bad option accepted: " + spec.name);
            }
    }
    const auto manifest = formats.convert("toml", "toml", formats.samples()[0].bytes);
    Check(ReportValue(manifest.report, "comments_dropped") == "1" && ReportValue(manifest.report, "depth") == "5", "report");
    for (const auto text : {"[1]", "[\"a\"]", "{\"a\": 1}", "# heading\n\ntext", "a: 1", "a,b\n1,2", "", "[section]\nkey = plain text"})
        Check(!info->sniff(Bytes(text)), "sniff accepted: " + std::string(text));
    Check(info->sniff(Bytes("[a]\nb = {c = 1,\n}")), "sniff rejected TOML 1.1");
    registry::Options options;
    options.set("quality", "5");
    Check(formats.convert("toml", "toml", Bytes("a=1"), options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumItems = 1;
    Check(formats.convert("toml", "toml", Bytes("a=1"), {}, limits).failure->code == "item_limit", "registry item limit ignored");
    const auto failed = formats.convert("toml", "toml", Bytes("a = 1\na = 2"));
    Check(failed.failure->code == "duplicate_key" && failed.failure->message.ends_with("(line 2, column 1)"), "failure text");
    // Lossy steps are flagged.
    const auto encoded = formats.encoders()[0].run(registry::MakeModel(registry::kind::data, Object({{"a", Value::Null()}})), {}, {});
    Check(bool(encoded) && ReportValue(encoded.report, "lossy_output") == "true" && ReportValue(encoded.report, "nulls_dropped") == "1", "lossy step not reported");
}

// Oracle bridge: reads file names from stdin. Per file prints "OK <tagged JSON>" or "ERR <code>";
// with an output directory also writes what the writer makes of it to <directory>/<n>.toml.
int Bridge(toml::Version version, const char* directory, bool multiline) {
    std::string name;
    for (std::size_t n = 0; std::getline(std::cin, name); ++n) {
        std::ifstream file(name, std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const auto read = Read(source, version);
        if (!read) {
            std::printf("ERR %s\n", std::string(toml::ErrorCode(read.error)).c_str());
            continue;
        }
        std::string out;
        Tagged(out, read.value);
        std::printf("OK %s\n", out.c_str());
        if (!directory) continue;
        toml::WriteOptions options;
        options.multilineStrings = multiline;
        const auto written = toml::Write(read.value, options);
        std::ofstream(std::string(directory) + "/" + std::to_string(n) + ".toml", std::ios::binary) << Text(written.bytes);
    }
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) {
        std::printf("%s\n", std::string(toml::revision).c_str());
        return 0;
    }
    if (argc > 2 && !std::strcmp(argv[1], "--bridge"))
        return Bridge(!std::strcmp(argv[2], "1.1") ? toml::Version::v1_1 : toml::Version::v1_0, argc > 3 ? argv[3] : nullptr, argc > 4);
    try {
        Scalars();
        Structure();
        Syntax();
        Writing();
        LimitChecks();
        registry::Registry formats;
        arken_fmt_toml_register(formats);
        Sweeps(Text(formats.samples()[0].bytes) + Text(formats.samples()[1].bytes) + "[z]\nt = [07:32:00, 1979-05-27 07:32:00Z, -1.5e-3, inf, '''\nq\\''']\n");
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("TOML format checks passed: %u\n", checks);
    return 0;
}
