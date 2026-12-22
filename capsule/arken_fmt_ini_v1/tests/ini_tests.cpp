#include "arken_fmt_ini_v1/ini.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
namespace ini = arken::fmt::ini;
namespace registry = arken::file_conversion::v1::registry;
using ini::Error;
using Value = ini::Value;
using Kind = arken::file_conversion::v1::models::ValueKind;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
ini::Bytes Raw(std::string_view text) { return std::as_bytes(std::span(text)); }

// ---- A JSON rendering of the model: the expected values below, and the oracle protocol ----
void Quote(std::string& out, std::string_view text) {
    out += '"';
    char buffer[8];
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (byte < 0x20) { std::snprintf(buffer, sizeof buffer, "\\u%04x", byte); out += buffer; }
        else out += c;
    }
    out += '"';
}
std::string Json(const Value& v) {
    std::string out;
    char buffer[40];
    switch (v.kind) {
        case Kind::null: return "null";
        case Kind::boolean: return v.boolean ? "true" : "false";
        case Kind::integer: return std::to_string(v.integer);
        case Kind::unsignedInteger: return std::to_string(v.unsignedInteger);
        case Kind::real: std::snprintf(buffer, sizeof buffer, "%gr", v.real); return buffer;
        case Kind::array:
            for (const auto& item : v.array) out += (out.empty() ? "" : ",") + Json(item);
            return "[" + out + "]";
        case Kind::object:
            for (const auto& member : v.object) {
                if (!out.empty()) out += ',';
                Quote(out, member.name);
                out += ":" + Json(member.value);
            }
            return "{" + out + "}";
        default: Quote(out, v.text); return out;
    }
}
std::string Entry(const ini::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "";
}
enum class Format { ini, properties, env };
ini::DecodeResult Decode(Format format, std::string_view text, ini::Duplicates duplicates = ini::Duplicates::last, const ini::Limits& limits = {}) {
    if (format == Format::ini) {
        ini::IniReadOptions options;
        options.duplicates = duplicates;
        return ini::DecodeIni(Raw(text), options, limits);
    }
    const ini::TextReadOptions options{ini::Encoding::automatic, duplicates};
    return format == Format::properties ? ini::DecodeProperties(Raw(text), options, limits) : ini::DecodeEnv(Raw(text), options, limits);
}
ini::EncodeResult Encode(Format format, const Value& value, const ini::WriteOptions& options = {}, const ini::Limits& limits = {}) {
    return format == Format::ini ? ini::EncodeIni(value, options, limits)
        : format == Format::properties ? ini::EncodeProperties(value, options, limits) : ini::EncodeEnv(value, options, limits);
}
void Reads(const ini::DecodeResult& result, const std::string& json) {
    Check(bool(result), "rejected (" + std::string(ini::ErrorCode(result.error)) + "), expected " + json);
    Check(Json(result.value) == json, "read " + Json(result.value) + ", expected " + json);
}
void Ini(std::string_view text, const std::string& json, const ini::IniReadOptions& options = {}) { Reads(ini::DecodeIni(Raw(text), options), json); }
void Refuses(const ini::DecodeResult& result, Error error, std::uint64_t line) {
    Check(result.error == error && result.line == line && result.value.object.empty() && result.report.empty(),
          "expected " + std::string(ini::ErrorCode(error)) + " at line " + std::to_string(line) + ", got "
              + std::string(ini::ErrorCode(result.error)) + " at line " + std::to_string(result.line));
}

void IniSyntax() {
    Ini("a=1\nb : 2\n[S 1]\nc = x = y\nd: k=v\ne=\n[t]\n", R"({"a":"1","b":"2","S 1":{"c":"x = y","d":"k=v","e":""},"t":{}})");
    Ini("\xEF\xBB\xBF; c\r\n# c\r\n[s] ; note\r\nk = v ; not a comment\r\nK=2\r", R"({"s":{"k":"v ; not a comment","K":"2"}})");
    Ini("[a]b]\nx=1\n[a] ;b]\ny=1\n[remote \"origin\"]\n\turl = u\n\tfetch = f\n", R"({"a]b":{"x":"1"},"a":{"y":"1"},"remote \"origin\"":{"url":"u","fetch":"f"}})");
    // Continuations follow Python's configparser: indentation, blank lines and comments inside.
    Ini("[o]\nreq =\n\tone\n\n\t  two>=1 # x\n; c\n\tthree\n\nnext=1\n", R"({"o":{"req":"\u000aone\u000a\u000atwo>=1 # x\u000athree","next":"1"}})");
    ini::IniReadOptions o;
    o.multiline = false;
    Ini("a=1\n  b=2\n", R"({"a":"1","b":"2"})", o);
    // Quotes.
    Ini(R"(a = "x\ty\"z\\ \u00e9 \ud83d\ude00 \x41" ; c
b = ' it is \n '
c = "C:\Users\me"
d = "C:\dir\"
e = "a" "b"
f = 'tis
"k = 1" = v
"C:\\dir"="q"
"" = z
g = ""
"bare")", "{\"a\":\"x\\u0009y\\\"z\\\\ \xC3\xA9 \xF0\x9F\x98\x80 A\",\"b\":\" it is \\\\n \",\"c\":\"C:\\\\Users\\\\me\",\"d\":\"C:\\\\dir\\\\\","
         R"("e":"\"a\" \"b\"","f":"'tis","k = 1":"v","C:\\dir":"q","":"z","g":"","bare":null})");
    o = {};
    o.quotes = ini::Quotes::literal;
    Ini("a=\"C:\\new\"\n", R"({"a":"C:\\new"})", o);
    o.quotes = ini::Quotes::keep;
    Ini("\"a\"=\"C:\\new\"\n", R"({"\"a\"":"\"C:\\new\""})", o);
    o = {};
    o.inlineComments = true;
    Ini("a = 1 ; x\nb=x;y\nc=;z\nd = # e\nskip ; a = b\nf = one # 1\n  two ; 2\n", R"({"a":"1","b":"x;y","c":";z","d":"","skip":null,"f":"one\u000atwo"})", o);
    o = {};
    o.delimiters = ini::Delimiters::equals;
    Ini("C:\\a = 1\n", R"({"C:\\a":"1"})", o);
    o.delimiters = ini::Delimiters::colon;
    Ini("a=b : 1\n", R"({"a=b":"1"})", o);
    o = {};
    o.typedValues = true;
    Ini("a=TRUE\nb=no\nc=-12\nd=1.5e3\ne=007\nf=18446744073709551615\ng=18446744073709551616\nh=\"1\"\ni=1.\nj=-0\nk=1e999\nl=0x1\nm=-9223372036854775808\nn=Off\no=-1.5\n",
        R"({"a":true,"b":false,"c":-12,"d":1500r,"e":"007","f":18446744073709551615,"g":"18446744073709551616","h":"1","i":"1.","j":-0r,"k":"1e999","l":"0x1","m":-9223372036854775808,"n":false,"o":-1.5r})", o);
    // Duplicates.
    o = {};
    Refuses(ini::DecodeIni(Raw("a=1\n[s]\nb=1\n b2\nb=2\n")), Error::duplicate_key, 5);
    Refuses(ini::DecodeIni(Raw("[s]\n[t]\n[s]\n")), Error::duplicate_section, 3);
    const std::string_view repeated = "[s]\na=1\n[t]\nb=1\n[s]\na=2\nc=3\na=4\n";
    o.duplicates = ini::Duplicates::last;
    Ini(repeated, R"({"s":{"a":"4","c":"3"},"t":{"b":"1"}})", o);
    const auto last = ini::DecodeIni(Raw(repeated), o);
    Check(Entry(last.report, "duplicate_values_dropped") == "2" && Entry(last.report, "merged_sections") == "1", "duplicate report");
    o.duplicates = ini::Duplicates::array;
    Ini(repeated, R"({"s":{"a":["1","2","4"],"c":"3"},"t":{"b":"1"}})", o);
    Refuses(ini::DecodeIni(Raw("a=1\n[a]\n"), o), Error::name_conflict, 2);
    o = {};
    o.bracketArrays = true;
    Ini("a[]=1\na[]=2\nb[]=3\n", R"({"a":["1","2"],"b":["3"]})", o);
}
void IniRejections() {
    const auto refuses = [](std::string_view text, Error error, std::uint64_t line, const ini::IniReadOptions& options = {}) { Refuses(ini::DecodeIni(Raw(text), options), error, line); };
    refuses("a=1\n[]\n", Error::invalid_section, 2);
    refuses("[open\n", Error::invalid_section, 1);
    refuses("[a] b=1\n", Error::invalid_section, 1);
    refuses("\n = 1\n", Error::missing_key, 2);
    refuses("key\n  more\n", Error::invalid_continuation, 2);
    refuses(std::string_view("a=1\n\0", 5), Error::invalid_character, 0);
    refuses("a=\xE9\n", Error::invalid_encoding, 0);
    ini::IniReadOptions o;
    o.allowNoValue = false;
    refuses("a=1\nkey\n", Error::missing_value, 2, o);
    o = {};
    o.bracketArrays = true;
    refuses("a=1\na[]=2\n", Error::name_conflict, 2, o);
    refuses("a[]=1\na=2\n", Error::duplicate_key, 2, o);
}
void Encodings() {
    ini::IniReadOptions o;
    o.encoding = ini::Encoding::latin1;
    Ini("a=\xE9\n", "{\"a\":\"\xC3\xA9\"}", o);
    o.encoding = ini::Encoding::utf8;
    Refuses(ini::DecodeIni(Raw("a=\xE9\n"), o), Error::invalid_encoding, 0);
    using namespace std::string_view_literals;
    Ini("\xFF\xFE" "a\0=\0\x3D\xD8\0\xDE\n\0"sv, "{\"a\":\"\xF0\x9F\x98\x80\"}");
    Ini("\xFE\xFF\0a\0=\x20\xAC"sv, "{\"a\":\"\xE2\x82\xAC\"}");
    for (const auto bad : {"\xFF\xFE" "a"sv, "\xFF\xFE\0\xDE"sv, "\xFF\xFE\x3D\xD8"sv, "\xFF\xFE\x3D\xD8" "a\0"sv})
        Refuses(ini::DecodeIni(Raw(bad)), Error::invalid_encoding, 0);
    for (const auto bad : {"\xC0\x80"sv, "\xE0\x80\x80"sv, "\xED\xA0\x80"sv, "\xF4\x90\x80\x80"sv, "\xF5\x80\x80\x80"sv, "\xE2\x82"sv, "\x80"sv})
        Refuses(ini::DecodeEnv(Raw(std::string("a=") + std::string(bad))), Error::invalid_encoding, 0);
    // Properties: UTF-8 first, ISO-8859-1 when it is not UTF-8.
    const auto latin = ini::DecodeProperties(Raw("a=\xE9\n"));
    Reads(latin, "{\"a\":\"\xC3\xA9\"}");
    Check(Entry(latin.report, "source_encoding") == "iso-8859-1", "encoding report");
    Reads(ini::DecodeProperties(Raw("a=\xC3\xA9\n")), "{\"a\":\"\xC3\xA9\"}");
    Reads(ini::DecodeProperties(Raw("a=\xC3\xA9\n"), {ini::Encoding::latin1, ini::Duplicates::last}), "{\"a\":\"\xC3\x83\xC2\xA9\"}");
}
void Properties() {
    const auto reads = [](std::string_view text, const std::string& json) { Reads(ini::DecodeProperties(Raw(text)), json); };
    reads("a=1\nb : 2\nc 3\nd\ne=\n f = = x\n  # c\n! c\n", R"({"a":"1","b":"2","c":"3","d":"","e":"","f":"= x"})");
    reads("k\\ e\\=y\\:=v\\\n   w\\\\\nnext\\", R"({"k e=y:":"vw\\","next":""})");
    reads("a=\\t\\n\\r\\f\\q\\u00e9\\uD83D\\uDE00 \r\nb=x \r", "{\"a\":\"\\u0009\\u000a\\u000d\\u000cq\xC3\xA9\xF0\x9F\x98\x80 \",\"b\":\"x \"}");
    reads("\\\n#c\n\\\n  k=v\n=empty\nx=1\\\n\ny=2\nz=1\\\n#no\n", R"({"k":"v","":"empty","x":"1","y":"2","z":"1#no"})");
    const auto dup = ini::DecodeProperties(Raw("a=1\nb=2\na=3\n"));
    Reads(dup, R"({"a":"3","b":"2"})");
    Check(Entry(dup.report, "duplicate_values_dropped") == "1", "duplicate report");
    Reads(Decode(Format::properties, "a=1\na=3\n", ini::Duplicates::array), R"({"a":["1","3"]})");
    Refuses(Decode(Format::properties, "a=1\na=3\n", ini::Duplicates::error), Error::duplicate_key, 2);
    for (const auto bad : {"a=\\u12", "a=\\u12g4", "a=\\uD83D\\u12"}) Refuses(ini::DecodeProperties(Raw(bad)), Error::invalid_escape, 1);
    for (const auto bad : {"\na=\\uD83D", "\na=\\uDE00", "\na=\\uD83D\\u0041", "\na=\\uD83Dx"}) Refuses(ini::DecodeProperties(Raw(bad)), Error::invalid_unicode, 2);
}
void Env() {
    const auto reads = [](std::string_view text, const std::string& json) { Reads(ini::DecodeEnv(Raw(text)), json); };
    reads("A=1\n export B = two words # c\nC=x#y\nD= # c\nE=#v\nF\nexport\nexport=1\n", R"({"A":"1","B":"two words","C":"x#y","D":"","E":"#v","F":null,"export":"1"})");
    reads("A='a\\'b\\\\ \\n $X'\nB=\"l1\r\nl2\\n\\\"\\$\\z\" # c\r\n'q k' = \"\"\r\rC.d-e=${A}\n", R"({"A":"a'b\\ \\n $X","B":"l1\u000al2\u000a\"\\$\\z","q k":"","C.d-e":"${A}"})");
    const auto report = ini::DecodeEnv(Raw("# c\nexport A=$B # d\nC='$D'\nE=\"$(x)\"\nA=2\n")).report;
    Check(Entry(report, "comments_dropped") == "2" && Entry(report, "export_prefixes_dropped") == "1" && Entry(report, "references_not_expanded") == "2"
        && Entry(report, "keys") == "4" && Entry(report, "duplicate_values_dropped") == "1", "env report");
    Refuses(ini::DecodeEnv(Raw("A=1\nB='x\ny")), Error::unterminated_quote, 2);
    Refuses(ini::DecodeEnv(Raw("A=\"x\" y\n")), Error::unexpected_text, 1);
    Refuses(ini::DecodeEnv(Raw("A=1\ntwo words\n")), Error::unexpected_text, 2);
    Refuses(ini::DecodeEnv(Raw("=1\n")), Error::missing_key, 1);
    Refuses(ini::DecodeEnv(Raw("''=1\n")), Error::missing_key, 1);
}

Value Object(std::initializer_list<std::pair<const char*, Value>> members) {
    auto value = Value::Object();
    for (const auto& [name, member] : members) value.object.push_back({name, member});
    return value;
}
Value Array(std::initializer_list<Value> items) {
    auto value = Value::Array();
    value.array = items;
    return value;
}
Value T(const char* text) { return Value::Text(text); }
void Writes(const ini::EncodeResult& result, const std::string& text) {
    Check(bool(result), "write failed: " + std::string(ini::ErrorCode(result.error)) + ", expected " + text);
    Check(result.text == text, "wrote:\n" + result.text + "expected:\n" + text);
}
void Writers() {
    const auto deep = Object({{"name", T("demo")}, {"server", Object({{"port", Value::Integer(80)}, {"tls", Object({{"on", Value::Boolean(true)}, {"n", Value::Null()}})},
        {"tags", Array({T("a"), T("b c")})}, {"none", Value::Array()}})}, {"ratio", Value::Real(1)}, {"users", Array({Object({{"id", Value::Unsigned(~0ull)}}), T("x")})}});
    const auto out = Encode(Format::ini, deep);
    Writes(out, "name = demo\nratio = 1.0\nusers.1 = x\n\n[server]\nport = 80\ntls.on = true\ntls.n =\ntags.0 = a\ntags.1 = b c\n\n[users.0]\nid = 18446744073709551615\n");
    Check(Entry(out.report, "lossy_output") == "true" && Entry(out.report, "empty_containers_dropped") == "1" && Entry(out.report, "root_keys_moved_first") == "2"
        && Entry(out.report, "array_items_indexed") == "4" && Entry(out.report, "typed_values_as_text") == "4" && Entry(out.report, "null_values_as_empty") == "1", "write report");
    Writes(Encode(Format::properties, deep), "name=demo\nserver.port=80\nserver.tls.on=true\nserver.tls.n=\nserver.tags.0=a\nserver.tags.1=b c\nratio=1.0\nusers.0.id=18446744073709551615\nusers.1=x\n");
    ini::WriteOptions o;
    o.separator = "__";
    o.exported = true;
    o.nulls = ini::Nulls::bare;
    Writes(Encode(Format::env, deep, o), "export name=demo\nexport server__port=80\nexport server__tls__on=true\nexport server__tls__n\nexport server__tags__0=a\nexport server__tags__1='b c'\n"
        "export ratio=1.0\nexport users__0__id=18446744073709551615\nexport users__1=x\n");
    o = {};
    o.arrays = ini::Arrays::repeat;
    o.compact = true;
    o.nulls = ini::Nulls::omit;
    Writes(Encode(Format::ini, Object({{"s", Object({{"a", Array({T("1"), Value::Null(), T("2")})}})}}), o), "[s]\na=1\na=2\n");
    // Quoting.
    Writes(Encode(Format::ini, Object({{"a", T(" x")}, {"b", T("\"q\"")}, {"c", T("l1\nl2")}, {"d", T("l1\n l2\t")}, {"e", T("\nx\n\ny")}, {"f", T("\x01\r")}, {"g=h", T("a\tb;c")},
        {"", T("z")}, {";k", T("'")}, {"[k", T("x\n#y")}, {"n", T("\\")}, {"o", T("\n")}})),
        "a = \" x\"\nb = \"\\\"q\\\"\"\nc = l1\n\tl2\nd = \"l1\\n l2\\t\"\ne =\n\tx\n\n\ty\nf = \"\\x01\\r\"\n\"g=h\" = a\tb;c\n\"\" = z\n\";k\" = \"'\"\n\"[k\" = \"x\\n#y\"\nn = \\\no = \"\\n\"\n");
    Writes(Encode(Format::properties, Object({{"a b:c", T("  x =\\\n")}, {"\xC3\xA9", T("\xF0\x9F\x98\x80\x7F")}, {"", T("")}})),
        "a\\ b\\:c=\\  x \\=\\\\\\n\n\\u00E9=\\uD83D\\uDE00\\u007F\n=\n");
    o = {};
    o.ascii = false;
    Writes(Encode(Format::properties, Object({{"\xC3\xA9", T("\xF0\x9F\x98\x80")}}), o), "\xC3\xA9=\xF0\x9F\x98\x80\n");
    Writes(Encode(Format::env, Object({{"A", T("")}, {"B", T("it's $5\n")}, {"C", T("two\nlines $X")}, {"D", T("a\\b\r")}, {"e f", T("x")}, {"B64", Value::Bytes({std::byte{0xFB}, std::byte{1}, std::byte{2}, std::byte{3}})}})),
        "A=\nB=\"it's $5\\n\"\nC='two\nlines $X'\nD=\"a\\\\b\\r\"\n'e f'=x\nB64=+wECAw==\n");

    const auto fails = [](Format format, const Value& value, Error error, const ini::WriteOptions& options = {}, const ini::Limits& limits = {}) {
        const auto result = Encode(format, value, options, limits);
        Check(result.error == error && result.text.empty(), "expected write failure " + std::string(ini::ErrorCode(error)) + ", got " + std::string(ini::ErrorCode(result.error)));
    };
    ini::WriteOptions flat;
    flat.flatten = false;
    const auto nested = Object({{"a", Object({{"b", T("1")}})}});
    for (const auto format : {Format::ini, Format::properties, Format::env}) {
        fails(format, T("x"), Error::unsupported_root);
        fails(format, Array({T("x")}), Error::unsupported_root);
        fails(format, Value::Object(), Error::empty_output);
        fails(format, Object({{"a", Value::Real(std::nan(""))}}), Error::non_finite_number);
        fails(format, Object({{"a", Value::Real(std::numeric_limits<double>::infinity())}}), Error::non_finite_number);
        fails(format, Object({{"a", T("\xFF")}}), Error::invalid_model);
        fails(format, Object({{"\xFF", T("")}}), Error::invalid_model);
        fails(format, Object({{"a", T("1")}, {"a", T("2")}}), Error::name_conflict);
        fails(format, Object({{"a", Value::Null()}}), Error::null_unsupported, [] { ini::WriteOptions w; w.nulls = ini::Nulls::error; return w; }());
        fails(format, Object({{"a", Array({T("1")})}}), Error::array_unsupported, [] { ini::WriteOptions w; w.arrays = ini::Arrays::error; return w; }());
        fails(format, Object({{"a", Array({T("1")})}}), Error::nesting_unsupported, flat);
        const auto text = Encode(format, nested).text;
        ini::Limits limits;
        limits.maximumOutputBytes = text.size();
        Check(Encode(format, nested, {}, limits).text == text, "output limit boundary");
        --limits.maximumOutputBytes;
        fails(format, nested, Error::output_limit, {}, limits);
        limits = {};
        limits.maximumItems = 1;
        fails(format, Object({{"a", T("")}, {"b", T("")}}), Error::item_limit, {}, limits);
        for (const bool arrays : {false, true}) { // 256 levels are written, one more is refused
            const auto wrap = [&](std::uint32_t levels) {
                auto v = T("x");
                for (std::uint32_t i = 0; i < levels; ++i) {
                    auto outer = arrays ? Value::Array() : Value::Object();
                    if (arrays) outer.array.push_back(std::move(v));
                    else outer.object.push_back({"k", std::move(v)});
                    v = std::move(outer);
                }
                auto root = Value::Object();
                root.object.push_back({"r", std::move(v)});
                return root;
            };
            Check(bool(Encode(format, wrap(255))), "depth 256 refused");
            fails(format, wrap(257), Error::depth_limit);
        }
    }
    Check(bool(Encode(Format::ini, nested, flat)), "ini allows one level");
    fails(Format::properties, nested, Error::nesting_unsupported, flat);
    fails(Format::env, nested, Error::nesting_unsupported, flat);
    fails(Format::ini, Object({{"s", nested}}), Error::nesting_unsupported, flat);
    fails(Format::properties, Object({{"a", Object({{"b", T("")}})}, {"a.b", T("")}}), Error::name_conflict);
    fails(Format::ini, Object({{"a", Array({Object({})})}, {"a.0", T("")}}), Error::name_conflict);
    for (const auto name : {"", "a\nb", "a] ;b"}) fails(Format::ini, Object({{name, Value::Object()}}), Error::unsupported_name);
    fails(Format::env, Object({{"", T("")}}), Error::unsupported_name);
    fails(Format::env, Object({{"a 'b'", T("")}}), Error::unsupported_name);
    fails(Format::env, Object({{"a", Value::Text(std::string(1, '\0'))}}), Error::unsupported_value);
}

struct Random {
    std::uint32_t state;
    std::uint32_t operator()(std::uint32_t bound) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state % bound;
    }
};
// Arbitrary text survives writing and reading, in every quoting mode.
// A name starting with U+FEFF at the start of the file must not turn into a byte order mark.
void LeadingMark() {
    const auto root = Object({{"\xEF\xBB\xBFk", Value::Text("v")}, {"\xEF\xBB\xBFl", Value::Text("w")}});
    for (const auto format : {Format::ini, Format::properties, Format::env})
        for (const bool option : {false, true}) {
            ini::WriteOptions options;
            options.ascii = option;
            options.exported = option;
            const auto written = Encode(format, root, options);
            Check(bool(written), "a name starting with U+FEFF was refused");
            Reads(Decode(format, written.text), Json(root));
        }
    ini::WriteOptions bare;
    bare.nulls = ini::Nulls::bare;
    const auto null = Object({{"\xEF\xBB\xBFk", Value::Null()}});
    Reads(Decode(Format::ini, Encode(Format::ini, null, bare).text), Json(null));
}
// 30000 empty elements under a 4 MiB name: 120 GB of copies when each element copies the name.
void LongArrayName() {
    auto items = Value::Array();
    items.array.resize(30000, Value::Array());
    items.array[0] = Value::Object();
    const std::string name(4u << 20, 'n');
    auto root = Value::Object();
    root.object.push_back({name, std::move(items)});
    const auto result = Encode(Format::ini, root);
    Check(bool(result) && result.text == "[" + name + ".0]\n", "a long array name was written wrongly");
    Check(Entry(result.report, "empty_containers_dropped") == "29999", "empty array elements were not counted");
}
// Sections, keys and nested arrays of one top-level array keep their own names.
void MixedRootArray() {
    const auto inner = Array({Object({{"b", Value::Text("2")}}), Value::Text("3")});
    Writes(Encode(Format::ini, Object({{"r", Array({Object({{"a", Value::Text("1")}}), inner, Value::Text("4")})}})),
           "r.1.1 = 3\nr.2 = 4\n\n[r.0]\na = 1\n\n[r.1.0]\nb = 2\n");
}
void BracketReplacement() {
    ini::IniReadOptions options;
    options.bracketArrays = true;
    options.duplicates = ini::Duplicates::last;
    const auto result = ini::DecodeIni(Raw("a[] = 1\na[] = 2\na = 3\n"), options);
    Reads(result, R"({"a":"3"})");
    Check(Entry(result.report, "duplicate_values_dropped") == "2", "replaced array items were not all counted");
}

void RoundTrips() {
    Random random{2463534242u};
    const std::string_view pieces[] = {"a", "B7", " ", "\t", "\n", "\r", "\f", "\v", "\"", "'", "\\", "\\n", ";", "#", "=", ":", "[", "]", "!", "$", "${X}", "\xC3\xA9", "\xF0\x9F\x98\x80", "\x01", "\x7F", "export ", "%", "."};
    const auto text = [&](std::uint32_t most) {
        std::string out;
        for (auto n = random(most + 1); n > 0; --n) out += pieces[random(std::size(pieces))];
        return out;
    };
    unsigned written = 0;
    for (int round = 0; round < 6000; ++round) {
        const auto format = static_cast<Format>(round % 3);
        auto root = Value::Object();
        const auto fill = [&](Value& object, const std::string& prefix) {
            for (auto n = random(4) + 1; n > 0; --n) object.object.push_back({prefix + std::to_string(n) + text(4), Value::Text(text(9))});
        };
        fill(root, text(2));
        if (format == Format::ini)
            for (auto n = random(3); n > 0; --n) {
                auto section = Value::Object();
                fill(section, text(2));
                root.object.push_back({"s" + std::to_string(n) + (random(2) ? "" : text(3)), std::move(section)});
            }
        ini::WriteOptions options;
        options.quoteAll = random(3) == 0;
        options.compact = random(2);
        options.indentedLines = random(2);
        options.ascii = random(2);
        options.exported = random(2);
        const auto encoded = Encode(format, root, options);
        if (!encoded) {
            Check(encoded.error == Error::unsupported_name, "round trip write: " + std::string(ini::ErrorCode(encoded.error)));
            continue;
        }
        ++written;
        const auto decoded = Decode(format, encoded.text, ini::Duplicates::error);
        Check(bool(decoded), "round trip read: " + std::string(ini::ErrorCode(decoded.error)) + "\n" + encoded.text);
        Check(Json(decoded.value) == Json(root), "round trip changed the data\n" + encoded.text + "\n" + Json(root) + "\n" + Json(decoded.value));
        Check(Encode(format, decoded.value, options).text == encoded.text, "writing is not deterministic");
    }
    Check(written > 4000, "too few round trips: " + std::to_string(written));
}
constexpr std::string_view seeds[] = {
    "; c\na = 1\n[s] # x\nq = \"a\\tb\\u00e9\" ; c\nl =\n\tone\n\n\ttwo\nbare\n\"k\\\"\" : 'v'\n[s t]\nx[]=1\nx[]=2\n",
    "# c\na=1\nb\\ c : x\\\n   y\\\\\n! z\nu=\\u00e9\\uD83D\\uDE00\n\\\nd e\n",
    "# c\nexport A=1 # x\nB=\"a\\n${C}\nb\"\n'k' = 'it\\'s'\nD\nE= # y\n"};
void Damage() {
    const auto exercise = [](std::string_view text) {
        for (const auto format : {Format::ini, Format::properties, Format::env}) {
            auto decoded = Decode(format, text);
            if (!decoded) {
                Check(decoded.value.object.empty() && ini::ErrorCode(decoded.error) != "allocation_failed", "failure carries data");
                continue;
            }
            for (const auto target : {Format::ini, Format::properties, Format::env}) {
                const auto encoded = Encode(target, decoded.value);
                if (!encoded) {
                    Check(encoded.text.empty(), "failed write carries text");
                } else if (target == format) { // text values and nulls: what is written reads back
                    const auto again = Decode(target, encoded.text, ini::Duplicates::error);
                    Check(bool(again), "output does not read back: " + std::string(ini::ErrorCode(again.error)));
                }
            }
        }
        ini::IniReadOptions o;
        o.inlineComments = o.typedValues = o.bracketArrays = true;
        o.duplicates = ini::Duplicates::array;
        const auto other = ini::DecodeIni(Raw(text), o);
        if (other) {
            ini::WriteOptions w;
            w.arrays = ini::Arrays::repeat;
            w.nulls = ini::Nulls::bare;
            (void)ini::EncodeIni(other.value, w);
        }
    };
    for (const auto seed : seeds)
        for (std::size_t cut = 0; cut <= seed.size(); ++cut) exercise(seed.substr(0, cut));
    Refuses(ini::DecodeEnv(Raw(seeds[2].substr(0, 28))), Error::unterminated_quote, 3);
    Random random{88172645u};
    constexpr std::string_view alphabet = "\n\r\t \\\"'=:;#![]{}$uxDd08a\f\v\xC3\xA9\xFF\0";
    for (int round = 0; round < 20000; ++round) {
        std::string text(seeds[random(std::size(seeds))]);
        for (auto edits = random(6) + 1; edits > 0; --edits) {
            const auto at = random(static_cast<std::uint32_t>(text.size()));
            const auto kind = random(4);
            if (kind == 0) text.erase(at, random(5) + 1);
            else if (kind == 1) text.insert(at, 1, alphabet[random(static_cast<std::uint32_t>(alphabet.size()))]);
            else if (kind == 2) text[at] = static_cast<char>(random(256));
            else text.insert(at, text.substr(random(static_cast<std::uint32_t>(text.size())), random(20)));
            if (text.empty()) text = "a";
        }
        exercise(text);
    }
}
void LimitsAtBoundaries() {
    for (const auto format : {Format::ini, Format::properties, Format::env}) {
        const std::string_view text = "a=1\nb=2\nc=3\n";
        ini::Limits limits;
        limits.maximumItems = 3;
        limits.maximumSourceBytes = text.size();
        limits.maximumModelBytes = 3 * (2 + sizeof(arken::file_conversion::v1::models::Member));
        Check(bool(Decode(format, text, ini::Duplicates::last, limits)), "limits at the boundary refused");
        auto tight = limits;
        --tight.maximumItems;
        Refuses(Decode(format, text, ini::Duplicates::last, tight), Error::item_limit, 3);
        tight = limits;
        --tight.maximumModelBytes;
        Refuses(Decode(format, text, ini::Duplicates::last, tight), Error::model_limit, 3);
        tight = limits;
        --tight.maximumSourceBytes;
        Refuses(Decode(format, text, ini::Duplicates::last, tight), Error::source_limit, 0);
        limits.maximumModelBytes = 5;
        Refuses(Decode(format, std::string_view("\xFF\xFE" "a\0=\0b\0", 8), ini::Duplicates::last, limits), Error::model_limit, 0);
        // Long inputs stay linear: many blanks, quotes, brackets, backslashes and comments.
        for (const auto unit : {"\n", " ", "\"", "]", "[a]", "\\", "\\\n", "# \n", "' ", "\\u0041", "a ;", "\r"}) {
            std::string big = "k=\"";
            while (big.size() < 2'000'000) big += unit;
            (void)Decode(format, big);
            (void)Decode(format, big.substr(3));
            (void)Decode(format, "[" + big);
        }
    }
    ini::Limits limits;
    limits.maximumModelBytes = 7;
    const ini::TextReadOptions latin{ini::Encoding::latin1, ini::Duplicates::last};
    Refuses(ini::DecodeProperties(Raw("a=\xE9\xE9\xE9"), latin, limits), Error::model_limit, 0);
}
void Registry() {
    registry::Registry formats;
    arken_fmt_ini_register(formats);
    Check(formats.formatForFileName("Setup.CFG") == formats.format("ini") && formats.formatForFileName(".env") == formats.format("env")
        && formats.formatForFileName("log4j.properties") == formats.format("properties"), "format lookup");
    for (const auto& sample : formats.samples())
        for (const auto& target : formats.formats()) {
            const auto converted = formats.convert(sample.format, target.id, sample.bytes);
            Check(bool(converted) && converted.mediaType == target.mediaType && converted.route == "decode:data:encode", sample.format + " to " + target.id);
            Check(formats.convert(sample.format, target.id, sample.bytes).bytes == converted.bytes, "conversion is not deterministic");
            Check(bool(formats.convert(target.id, sample.format, converted.bytes)), sample.format + " to " + target.id + " and back");
        }
    // Every declared option takes its default and each choice, and refuses anything else.
    const auto& sample = formats.samples()[0];
    const auto exercise = [&](const registry::OptionSpec& spec, const std::string& from, const std::string& to) {
        std::vector<std::string> values;
        if (spec.type == "boolean") values = {"true", "false"};
        else for (std::size_t at = 7; at <= spec.type.size();) {
            const auto end = std::min(spec.type.find('|', at), spec.type.size());
            values.push_back(spec.type.substr(at, end - at));
            at = end + 1;
        }
        std::vector<std::byte> source = sample.bytes;
        for (const auto& s : formats.samples())
            if (s.format == from) source = s.bytes;
        bool hasDefault = false;
        for (const auto& value : values) {
            hasDefault = hasDefault || value == spec.defaultValue;
            registry::Options options;
            options.set(spec.name, value);
            const auto result = formats.convert(from, to, source, options);
            Check(result || result.failure->code != "invalid_options", spec.name + "=" + value + " refused");
            if (value == spec.defaultValue) Check(result.bytes == formats.convert(from, to, source).bytes, spec.name + " default differs");
        }
        Check(hasDefault, spec.name + " default is not a choice");
        registry::Options options;
        options.set(spec.name, "maybe");
        Check(formats.convert(from, to, source, options).failure->code == "invalid_options", spec.name + " accepts anything");
    };
    for (const auto& decoder : formats.decoders())
        for (const auto& spec : decoder.options) exercise(spec, decoder.format, "ini");
    for (const auto& encoder : formats.encoders())
        for (const auto& spec : encoder.options) exercise(spec, "ini", encoder.format);
    const auto bad = formats.convert("env", "ini", Raw("A=1\nB C\n"));
    Check(bad.failure && bad.failure->code == "unexpected_text" && bad.failure->message.starts_with("Line 2: "), "failure message");
    registry::Limits limits;
    limits.maximumOutputBytes = 4;
    Check(formats.convert("ini", "ini", sample.bytes, {}, limits).failure->code == "output_limit", "registry output limit");
}

// ---- Oracle protocol (tests/oracle.py): one hexadecimal case per input line ----
std::string FromHex(std::string_view hex) {
    std::string out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<char>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
    return out;
}
int Serve(std::string_view mode, std::string_view name) {
    const auto format = name == "ini" ? Format::ini : name == "properties" ? Format::properties : Format::env;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (mode == "--read") {
            const auto result = Decode(format, FromHex(line));
            std::cout << (result ? Json(result.value) : "!" + std::string(ini::ErrorCode(result.error)) + " " + std::to_string(result.line)) << '\n';
            continue;
        }
        // --write: "section/key/value" triples in hexadecimal, separated by spaces.
        auto root = Value::Object();
        for (std::size_t at = 0; at < line.size();) {
            const auto end = std::min(line.find(' ', at), line.size());
            const auto item = line.substr(at, end - at);
            at = end + 1;
            const auto a = item.find('/'), b = item.find('/', a + 1);
            const auto section = FromHex(item.substr(0, a));
            auto* object = &root;
            if (!section.empty()) {
                if (root.object.empty() || root.object.back().name != section) root.object.push_back({section, Value::Object()});
                object = &root.object.back().value;
            }
            object->object.push_back({FromHex(item.substr(a + 1, b - a - 1)), Value::Text(FromHex(item.substr(b + 1)))});
        }
        const auto result = Encode(format, root);
        std::string out;
        if (result) Quote(out, result.text);
        std::cout << (result ? out : "!" + std::string(ini::ErrorCode(result.error))) << '\n';
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(ini::revision).c_str());
            return 0;
        }
    if (argc == 3) return Serve(argv[1], argv[2]);
    try {
        IniSyntax();
        IniRejections();
        Encodings();
        Properties();
        Env();
        Writers();
        LeadingMark();
        LongArrayName();
        MixedRootArray();
        BracketReplacement();
        RoundTrips();
        Damage();
        LimitsAtBoundaries();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Configuration text checks passed: %u\n", checks);
    return 0;
}
