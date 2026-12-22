#include "dump.hpp"
#include <ctime>
#include <limits>
#include <stdexcept>

namespace {
namespace yaml = arken::fmt::yaml;
namespace registry = arken::file_conversion::v1::registry;
using yaml::Error;
using yaml::Value;
using yaml_test::Dump;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
yaml::DecodeResult Read(std::string_view text, const yaml::DecodeOptions& options = {}, const yaml::Limits& limits = {}) {
    return yaml::Decode(std::as_bytes(std::span(text.data(), text.size())), options, limits);
}
std::string Write(const Value& value, const yaml::EncodeOptions& options = {}) {
    const auto encoded = yaml::Encode(value, options);
    if (!encoded) return "!" + std::string(yaml::ErrorCode(encoded.error));
    return std::string(reinterpret_cast<const char*>(encoded.bytes.data()), encoded.bytes.size());
}
// The typed JSON view (dump.hpp) of the first document must be `expected`.
void Gives(std::string_view text, std::string_view expected, const yaml::DecodeOptions& options = {}) {
    const auto decoded = Read(text, options);
    const auto got = decoded ? Dump(decoded.value) : "!" + std::string(yaml::ErrorCode(decoded.error)) + " " + std::string(decoded.detail);
    Check(got == expected, "reading <" + std::string(text) + "> gave " + got + ", expected " + std::string(expected));
}
void Fails(std::string_view text, Error error, std::uint64_t line = 0, const yaml::DecodeOptions& options = {}, const yaml::Limits& limits = {}) {
    const auto decoded = Read(text, options, limits);
    Check(decoded.error == error, "reading <" + std::string(text.substr(0, 80)) + "> gave " + std::string(yaml::ErrorCode(decoded.error)) + ", expected " + std::string(yaml::ErrorCode(error)));
    Check(!line || decoded.line == line, "wrong failure line " + std::to_string(decoded.line) + " for " + std::string(text.substr(0, 80)));
    Check(decoded.value.kind == yaml_test::Kind::null && decoded.value.array.empty(), "a failure returned data");
}

void Resolution() {
    for (const auto* text : {"null", "Null", "NULL", "~", ""}) Gives(std::string("- ") + text, "[null]");
    Gives("[true, True, TRUE, false, False, FALSE, tRUE]", "[true,true,true,false,false,false,\"tRUE\"]");
    Gives("[yes, No, on, OFF, y, n]", R"(["yes","No","on","OFF","y","n"])");
    yaml::DecodeOptions old; old.yaml11Booleans = true;
    Gives("[yes, No, on, OFF, y, 'yes', yEs]", R"([true,false,true,false,"y","yes","yEs"])", old);
    Gives("[0, -0, 007, +12, -19, 0o17, 0x1fF, 0b11, 1_000, 0o8, 0x, -0x1, 12:30:45]",
        R"([0,0,7,12,-19,15,511,"0b11","1_000","0o8","0x","-0x1","12:30:45"])");
    Gives("[9223372036854775807, 9223372036854775808, 18446744073709551615, -9223372036854775808, 0xffffffffffffffff]",
        "[9223372036854775807,9223372036854775808,18446744073709551615,-9223372036854775808,18446744073709551615]");
    Gives("[1.5, .5, 1., +1e3, 1E-2, -0.0, .inf, -.INF, +.Inf, .NaN, ., 1e, .e1, 1.2.3, +, -.nan]",
        R"([{"$real":"1.5"},{"$real":"0.5"},{"$real":"1"},{"$real":"1000"},{"$real":"0.01"},{"$real":"-0"},{"$real":"inf"},{"$real":"-inf"},{"$real":"inf"},{"$real":"nan"},".","1e",".e1","1.2.3","+","-.nan"])");
    auto wide = Read("[18446744073709551616, -9223372036854775809, 0x10000000000000000, 1e999, -1e999, 1e-999, 0e999, 0.0001e-400]");
    Check(wide && Dump(wide.value) == R"([{"$real":"18446744073709551616"},{"$real":"-9223372036854775808"},{"$real":"18446744073709551616"},{"$real":"inf"},{"$real":"-inf"},{"$real":"0"},{"$real":"0"},{"$real":"0"}])"
        && wide.counts.approximatedNumbers >= 6, "wide numbers: " + Dump(wide.value));
    // Tags.
    Gives("[!!str 1, !!str , !!int '3', !!float 3, !!bool yes, !!null '', ! 12, &a ! 12, !!int 0x10]",
        R"(["1","",3,{"$real":"3"},true,null,"12","12",16])");
    Gives("!!binary aGk=", R"({"$bytes":"6869"})");
    Gives("!!binary |\n  aG\n  kh\n", R"({"$bytes":"686921"})");
    Gives("[!!timestamp 2001-12-14t21:59:43.10-05:00, !!timestamp 2001-12-14 21:59:43.10 -5, !!timestamp 2002-1-4 1:02:03, !!timestamp 2002-12-14]",
        R"([{"$timestamp":"2001-12-14T21:59:43.10-05:00"},{"$timestamp":"2001-12-14T21:59:43.10-05:00"},{"$timestamp":"2002-01-04T01:02:03"},{"$timestamp":"2002-12-14"}])");
    Gives("[2002-12-14, 2001-12-15T02:59:43.1Z]", R"(["2002-12-14","2001-12-15T02:59:43.1Z"])");
    yaml::DecodeOptions dates; dates.timestamps = true;
    Gives("[2002-12-14, 2001-12-15T02:59:43.1Z, '2002-12-14', 2002-02-30, 2002-1-1]",
        R"([{"$timestamp":"2002-12-14"},{"$timestamp":"2001-12-15T02:59:43.1Z"},"2002-12-14","2002-02-30","2002-1-1"])", dates);
    Gives("!!set {a, b}", R"({"a":null,"b":null})");
    Gives("!!omap [a: 1, b: 2]", R"([{"a":1},{"b":2}])");
    Gives("%TAG !e! tag:yaml.org,2002:\n--- !e!int '5'", "5");
    Gives("!<tag:yaml.org,2002:str> 5", "\"5\"");
    auto unknown = Read("a: !Ref Bucket\nb: !Sub [x, 1]\nc: !!python/tuple [2]\n");
    Check(unknown && unknown.counts.unknownTags == 3 && Dump(unknown.value) == R"({"a":"Bucket","b":["x",1],"c":[2]})", "unknown tags");
    yaml::DecodeOptions strict; strict.rejectUnknownTags = true;
    Fails("a: 1\nb: !Ref x\n", Error::unsupported_tag, 2, strict);
    Fails("a: !Ref [x]\n", Error::unsupported_tag, 1, strict);
    for (const auto* text : {"!!int x", "!!int 1.5", "!!float x", "!!bool 1", "!!null x", "!!binary a", "!!binary '*'", "!!binary aGl=", "!!binary aGk", "!!timestamp x",
                             "!!timestamp 2001-02-29", "!!timestamp 2001-01-01T24:00:00Z", "!!map x", "!!map [a]", "!!seq {a: 1}", "!!str [a]", "!!set [a]", "!!omap {a: 1}"})
        Fails(text, Error::invalid_tagged_value, 1);
}

void Structure() {
    Gives("a: 1\nb:\n- x\n- - y\n  - z\n- k: v\n  l: w\nc: {d: [e, {f: g}], 'h': \"i\"}\n", R"({"a":1,"b":["x",["y","z"],{"k":"v","l":"w"}],"c":{"d":["e",{"f":"g"}],"h":"i"}})");
    Gives("plain: a\n  b\n\n  c\nsingle: 'it''s\n  folded'\ndouble: \"a\\tb\\x41\\u00e9\\U0001F600 \\\n  joined\"\n",
        "{\"plain\":\"a b\\u000ac\",\"single\":\"it's folded\",\"double\":\"a\\u0009bA\xc3\xa9\xf0\x9f\x98\x80 joined\"}");
    Gives("a: |\n  x\n   y\n\n  z\n\nb: >\n  x\n  y\n\n  z\nc: |-\n  x\nd: |+\n  x\n\ne: |2\n    x\nf: >-\n  a\n    b\n  c\n",
        R"({"a":"x\u000a y\u000a\u000az\u000a","b":"x y\u000az\u000a","c":"x","d":"x\u000a\u000a","e":"  x\u000a","f":"a\u000a  b\u000ac"})");
    Gives("? a\n: 1\n? b\n", R"({"a":1,"b":null})");
    Gives("{a, b: , c: 1, \"d\":2, ? e : 3}", R"({"a":null,"b":null,"c":1,"d":2,"e":3})");
    Gives("[a: 1, : x, {b: :c}, ?d, -e]", R"([{"a":1},{"null":"x"},{"b":":c"},"?d","-e"])");
    Gives("{\"a\"\n  :b, c\n  : d, e\n  f: g}", R"({"a":"b","c":"d","e f":"g"})");
    Gives("{\"json\":{\"n\":[1,2.5,true,null,\"\\ud83d\"]}}", "!syntax_error found invalid Unicode character escape code");
    Gives("\"\\ud83d\\ude00\\/\\uD83D\\uDE00\"", "\"\xf0\x9f\x98\x80/\xf0\x9f\x98\x80\"");
    for (const auto* text : {"\"\\ud83d\\u0041\"", "\"\\ud83d\\n\"", "\"\\ude00\"", "\"\\ud83d\\ude0\""}) Fails(text, Error::syntax_error);
    Gives("# c\n\xef\xbb\xbf" "a: 1\nb: 2\n", R"({"a":1,"b":2})"); // a late byte order mark
    Gives("\t{\n\t\"a\": 1,\n\t\"b\": [\n\t\t2\n\t]\n}\n", R"({"a":1,"b":[2]})"); // tab-indented JSON
    Gives("key: [\n  a,\n]\nother: {\n}\n", R"({"key":["a"],"other":{}})");
    Gives("--- |\nzero\n indented\n...\n", R"("zero\u000a indented\u000a")");
    Gives("a: \"x\xe2\x80\xa8y\"\nb: x\xc2\x85y\n", "{\"a\":\"x\xe2\x80\xa8y\",\"b\":\"x\xc2\x85y\"}"); // not line breaks in YAML 1.2
    Gives("a: 1\r\nb: |\r\n  x\r\n  y\r\nc: 2\r", R"({"a":1,"b":"x\u000ay\u000a","c":2})");
    Gives("&a:b x", "\"x\"");
    Gives("[&a:b x, *a:b ]", R"(["x","x"])");
    Gives("%YAML 1.3\n%RESERVED x y\n---\na", "\"a\"");
    for (const auto* text : {"", "# only\n", "\n\n", "---\n", "...\n", "\xef\xbb\xbf"}) Gives(text, "null");
    // Encodings.
    const std::string_view source = "k: \xc3\xa9\xf0\x9f\x98\x80\n";
    const std::u32string points = U"k: \u00e9\U0001F600\n";
    for (const int width : {2, 4})
        for (const bool big : {false, true})
            for (const bool mark : {false, true}) {
                std::string bytes;
                const auto unit = [&](std::uint32_t v) {
                    for (int i = 0; i < width; ++i) bytes += static_cast<char>((v >> (8 * (big ? width - 1 - i : i))) & 0xff);
                };
                if (mark) unit(0xfeff);
                for (const char32_t c : points)
                    if (width == 2 && c > 0xffff) { unit(0xd800 + ((c - 0x10000) >> 10)); unit(0xdc00 + ((c - 0x10000) & 0x3ff)); }
                    else unit(c);
                Gives(bytes, Dump(Read(source).value));
                Fails(std::string_view(bytes).substr(0, bytes.size() - 1), Error::invalid_encoding);
            }
    for (const std::string_view text : {"a: \xff", "a: \xc3", "a: \xed\xa0\x80", "a: \xc0\x80", "a: \xf4\x90\x80\x80"}) Fails(text, Error::invalid_encoding, 1);
    // Syntax errors carry the parser's reason and line.
    Fails("a: 1\nb: [1, 2\n", Error::syntax_error, 3);
    Fails("a: b: c\n", Error::syntax_error, 1);
    Fails("a: 1\nb: 2\r\nc: 3\rd: \x01\n", Error::syntax_error, 4); // reader errors have a line too
    Fails("a: 1\n\tb: 2\n", Error::syntax_error, 2);
    for (const auto* text : {"- a\nb: 1\n", "'open", "\"\\q\"", "a: 'x' y\n", "[a]]", "[a}", "@a", "`a", "%YAML 2.0\n--- a", "%YAML 1.2\n%YAML 1.2\n--- a", "%YAML 1.2\na", "'a'\n%YAML 1.2\n---\nb",
                             "[a #b\n", "{a", "{a\n", "{a: [b\n", "{a: {b: [{x\n", "\"a\"#b", "[-]", "... x", "a: |0\n x\n", "a: >\n   \n x\n", "!x!y z", "-\t- a", "? \t- a", "a: \x01"})
        Fails(text, Error::syntax_error);
}

void AnchorsAndKeys() {
    Gives("- &a [1, &b two]\n- *a\n- *b\n- &a 3\n- *a\n", R"([[1,"two"],[1,"two"],"two",3,3])");
    Fails("[*x]", Error::undefined_alias, 1);
    Fails("--- &x 1\n--- *x\n", Error::undefined_alias, 2);
    Fails("a: 1\nb: &x [1, *x]\n", Error::recursive_alias, 2);
    Fails("&x {a: {b: *x}}", Error::recursive_alias);
    Fails("a: 1\nb: 2\na: 3\n", Error::duplicate_key, 3);
    Fails("{a: 1, 'a': 2}", Error::duplicate_key);
    Fails("{1: 1, '1': 2}", Error::duplicate_key);
    std::string many;
    for (int i = 0; i < 2000; ++i) many += "k" + std::to_string(i) + ": " + std::to_string(i) + "\n";
    Check(Read(many).value.object.size() == 2000, "large mapping");
    Fails(many + "k77: 0\n", Error::duplicate_key, 2001);
    Fails("? [a]\n: 1\n", Error::complex_key, 1);
    Fails("a: &x {b: 1}\n*x : 2\n", Error::complex_key);
    Fails("{{a: 1}: 2}", Error::complex_key);
    const auto keys = Read("{1: a, 2.50: b, true: c, ~: d, 0x1: e, !!binary aGk=: f, !!str 3: g}");
    Check(keys && keys.counts.nonStringKeys == 6 && Dump(keys.value) == R"({"1":"a","2.50":"b","true":"c","null":"d","0x1":"e","aGk=":"f","3":"g"})", "scalar keys: " + Dump(keys.value));
    // Merge keys: own values win and keep their place; the first listed source wins.
    const std::string_view base = "- &a {x: 1, y: 2}\n- &b {y: 3, z: 4}\n- ";
    const auto third = [&](std::string_view mapping) {
        const auto decoded = Read(std::string(base) + std::string(mapping));
        return decoded ? Dump(decoded.value.array.at(2)) : std::string(yaml::ErrorCode(decoded.error));
    };
    const auto merge = [&](std::string_view mapping, std::string_view expected) {
        const auto got = third(mapping);
        Check(got == expected, "merge " + std::string(mapping) + " gave " + got);
    };
    merge("{<<: *a, y: 9}", R"({"x":1,"y":9})");
    merge("{y: 9, <<: *a}", R"({"y":9,"x":1})");
    merge("{<<: [*a, *b]}", R"({"x":1,"y":2,"z":4})");
    merge("{<<: [*b, *a], q: 0}", R"({"y":3,"z":4,"x":1,"q":0})");
    merge("{<<: *a, <<: *b}", R"({"x":1,"y":3,"z":4})");
    merge("{<<: {<<: *a, w: 5}, x: 7}", R"({"x":7,"y":2,"w":5})");
    merge("{'<<': 1}", R"({"<<":1})");
    merge("{!!merge x: *a}", R"({"x":1,"y":2})");
    merge("{<<: []}", "{}");
    merge("{<<: 1}", "invalid_merge");
    merge("{<<: [*a, 1]}", "invalid_merge");
    merge("{<<: *a, k: 1, k: 2}", "duplicate_key");
    yaml::DecodeOptions plain; plain.mergeKeys = false;
    Gives("{<<: 1}", R"({"<<":1})", plain);
    const auto counts = Read("# one\na: &x 1 # two\nb: *x\nc: 'x # no'\nd: | # three\n  # text\n  y\n# four\ne: [1, # five\n  2]\n").counts;
    Check(Read("a: &x # one\n  v\nb: !!str # two\n  # three\n  'w'\nc: &z # four | five\n  !!str | # six\n  # text\n").counts.comments == 5, "comments between properties and content");
    Gives("[&a # c\n ! 12, ! &b 12]", R"(["12","12"])");
    Check(counts.comments == 5 && counts.aliases == 1 && counts.documents == 1, "comment count " + std::to_string(counts.comments));
}

void Documents() {
    const std::string_view stream = "a: 1\n---\n- 2\n...\n# c\n---\n...\nbare\n";
    yaml::DecodeOptions options;
    Gives(stream, R"({"a":1})");
    Check(Read(stream).counts.documents == 4, "document count");
    options.document = 1; Gives(stream, "[2]", options);
    options.document = 2; Gives(stream, "null", options);
    options.document = 3; Gives(stream, "\"bare\"", options);
    options.document = 4; Fails(stream, Error::document_missing, 0, options);
    Fails("", Error::document_missing, 0, options);
    options.allDocuments = true;
    Gives(stream, R"([{"a":1},[2],null,"bare"])", options);
    Gives("# none\n", "[]", options);
    Fails("a: 1\n---\n[", Error::syntax_error); // later documents are still checked
    yaml::EncodeOptions encode; encode.stream = true;
    const auto written = Write(Read(stream, options).value, encode);
    Check(written == "---\na: 1\n---\n- 2\n---\nnull\n---\nbare\n", "stream output: " + written);
    Gives(written, R"([{"a":1},[2],null,"bare"])", options);
    Check(Write(Value::Array(), encode) == "!invalid_value", "empty stream");
}

void Limits() {
    const auto nest = [](std::size_t depth) { return std::string(depth, '[') + std::string(depth, ']'); };
    Check(bool(Read(nest(256))), "256 levels rejected");
    Fails(nest(257), Error::nesting_limit);
    Fails(std::string(200000, '['), Error::nesting_limit);
    std::string dashes, maps;
    for (int i = 0; i < 100000; ++i) dashes += "- ";
    Fails(dashes, Error::nesting_limit);
    for (int i = 0; i < 300; ++i) maps += std::string(static_cast<std::size_t>(i), ' ') + "a:\n";
    Fails(maps, Error::nesting_limit);
    yaml::DecodeOptions all; all.allDocuments = true;
    Fails(nest(256), Error::nesting_limit, 0, all);
    // Alias chains deepen without nested syntax.
    std::string chain = "- &a0 [x]\n", merges = "- &a0 {k: 1}\n";
    for (int i = 1; i < 300; ++i) {
        const auto name = std::to_string(i), previous = std::to_string(i - 1);
        chain += "- &a" + name + " [*a" + previous + "]\n";
        merges += "- &a" + name + " {<<: *a" + previous + "}\n";
    }
    Fails(chain, Error::nesting_limit);
    Fails(merges, Error::nesting_limit);
    // Billion laughs, with values and with merges.
    std::string laughs = "a0: &a0 [x, x, x, x, x, x, x, x, x, x]\n", merged = "- &a0 {k: 1}\n";
    for (int i = 1; i < 12; ++i) {
        laughs += "a" + std::to_string(i) + ": &a" + std::to_string(i) + " [";
        merged += "- &a" + std::to_string(i) + " {<<: [";
        for (int j = 0; j < 10; ++j) {
            laughs += (j ? ", *a" : "*a") + std::to_string(i - 1);
            merged += (j ? ", *a" : "*a") + std::to_string(i - 1);
        }
        laughs += "]\n"; merged += "]}\n";
    }
    Fails(laughs, Error::item_limit);
    Fails(merged, Error::item_limit);
    std::string big = "- &t " + std::string(1000, 'x') + "\n";
    for (int i = 0; i < 1000; ++i) big += "- *t\n";
    yaml::Limits limits; limits.maximumModelBytes = 1002 * sizeof(Value) + 1001 * 1000;
    Check(bool(Read(big, {}, limits)), "model limit boundary");
    --limits.maximumModelBytes;
    Fails(big, Error::model_limit, 0, {}, limits);
    limits = {}; limits.maximumItems = 4;
    Check(bool(Read("[1, 2, 3]", {}, limits)), "item limit boundary");
    Fails("[1, 2, 3, 4]", Error::item_limit, 0, {}, limits);
    Fails("- &a [1]\n- *a\n", Error::item_limit, 0, {}, limits); // five nodes after expansion
    Fails("--- 1\n--- 2\n--- 3\n--- 4\n--- 5\n", Error::item_limit, 5, {}, limits);
    limits = {}; limits.maximumSourceBytes = 4;
    Check(bool(Read("a: 1", {}, limits)), "source limit boundary");
    Fails("a: 11", Error::source_limit, 0, {}, limits);
    std::string directives;
    for (int i = 0; i < 64; ++i) directives += "%TAG !t" + std::to_string(i) + "! x\n";
    Check(bool(Read(directives + "--- 1\n" + directives.substr(0, 0))), "64 directives rejected");
    Fails(directives + "%YAML 1.2\n--- 1\n", Error::directive_limit, 65);
    // A byte order mark hides no directive; long directives are not multiplied by the tags that use them.
    std::string marked;
    for (int i = 0; i < 65; ++i) marked += "\xef\xbb\xbf%TAG !t" + std::to_string(i) + "! x\n";
    Fails(marked + "--- 1\n", Error::directive_limit, 65);
    Check(bool(Read("%TAG !e! " + std::string(4087, 'x') + "\n--- !e!a 1\n")), "4096-byte directive rejected");
    Fails("%TAG !e! " + std::string(4088, 'x') + "\n--- !e!a 1\n", Error::directive_limit, 1);
    std::string percent; // text, not directives
    for (int i = 0; i < 100; ++i) percent += "%x\n";
    Check(Read("--- |\n" + percent).value.text == percent && bool(Read("a: \"\n" + percent + "\"")), "text lines counted as directives");
    // Work stays proportional to the size (CPU time: other load on the machine does not count).
    const auto start = std::clock();
    std::string keys(1 << 20, 'a'), spaces = "a: 'x" + std::string(1 << 20, ' ') + "y'", flat = "{";
    for (int i = 0; i < 100000; ++i) flat += "k" + std::to_string(i) + ": [a, b],\n";
    Check(bool(Read(keys)) && bool(Read(spaces)) && bool(Read(flat + "}")), "large inputs rejected");
    Check(Read("- " + std::string(1 << 20, '1')).counts.approximatedNumbers == 1, "long number");
    Check(std::clock() - start < 60 * CLOCKS_PER_SEC, "large inputs are slow");
}

void Writing() {
    const auto text = [](std::string_view value) { return Write(Value::Text(std::string(value))); };
    const auto plain = [&](std::string_view value) { Check(text(value) == std::string(value) + "\n", "not plain: " + text(value)); };
    const auto quoted = [&](std::string_view value) { Check(text(value) == "'" + std::string(value) + "'\n", "not single-quoted: " + text(value)); };
    for (const auto* value : {"a", "a b", "1.2.3", "10.0.0.1", "-a", "a:b", "a#b", "it's", "http://x/?y=1#z", "x-", "a, b", "/p*", "2001-12", "0xZZ", "1a", "e3", ".", "..", "null!", "tRUE",
                              "\xc3\xa9", "\xf0\x9f\x98\x80", "v1.0", "+x", "12:3x"}) plain(value);
    for (const auto* value : {"", " ", " a", "a ", "null", "~", "true", "FALSE", "yes", "off", "n", "Y", "0", "-1", "+1", "0o7", "0x1f", "0b1", "1_0", "017", "1.5", "1.", ".5", "1e3", ".inf",
                              "-.INF", ".nan", "12:30:45", "2001-12-14", "2001-12-14 1:02:03", "2001-99-99", "=", "<<", "-", "- a", "---", "--- a", "...", "?", "? a", ":", ": a", ":a", "a: b", "a:",
                              "a #b", "#a", "&a", "*a", "!a", "|", ">", "%a", "@a", "`a", "\"a", "[a", "{a", "]", "}", ",a"}) quoted(value);
    Check(text("'a") == "'''a'\n", "quote doubling");
    Check(text("a\tb") == "\"a\\tb\"\n" && text(std::string_view("\0\x07\x1b\x7f\r\\\"", 7)) == "\"\\0\\x07\\e\\x7F\\r\\\\\\\"\"\n", "escapes: " + text(std::string_view("\0\x07\x1b\x7f\r\\\"", 7)));
    Check(text("\xe2\x80\xa8\xc2\x85\xef\xbb\xbf") == "\"\\u2028\\x85\\uFEFF\"\n", "special breaks");
    Check(text("a\nb") == "|-\n  a\n  b\n" && text("a\nb\n") == "|\n  a\n  b\n" && text("a\n\n\n") == "|+\n  a\n\n\n", "literal blocks");
    Check(text("\n") == "\"\\n\"\n" && text(" a\nb") == "\" a\\nb\"\n" && text("a\n ") == "\"a\\n \"\n", "texts a block cannot hold");
    auto root = Value::Object();
    auto list = Value::Array();
    list.array = {Value::Integer(1), Value::Array(), Value::Object(), Value::Text(" x\ny\n")};
    auto inner = Value::Object();
    inner.object = {{"k", Value::Text("l1\nl2")}, {"yes", Value::Null()}};
    list.array.push_back(inner);
    auto nested = Value::Array(); nested.array = {Value::Boolean(true), Value::Boolean(false)};
    list.array.push_back(nested);
    root.object = {{"list", list}, {"map", inner}, {"", Value::Real(1e16)}};
    Check(Write(root) == "list:\n  - 1\n  - []\n  - {}\n  - |2\n     x\n    y\n  - k: |-\n      l1\n      l2\n    'yes': null\n  - - true\n    - false\n"
        "map:\n  k: |-\n    l1\n    l2\n  'yes': null\n'': 1.0e+16\n", "block layout:\n" + Write(root));
    for (std::uint32_t indent = 2; indent <= 8; ++indent) {
        yaml::EncodeOptions options; options.indent = indent;
        const auto written = Write(root, options);
        Gives(written, Dump(root));
        Check(written.find("\n" + std::string(indent, ' ') + "- 1\n") != std::string::npos, "indent ignored");
    }
    for (const std::uint32_t indent : {0u, 1u, 9u}) { yaml::EncodeOptions options; options.indent = indent; Check(Write(root, options) == "!invalid_options", "bad indent accepted"); }
    const auto real = [](double v) { return Write(Value::Real(v)); };
    Check(real(1) == "1.0\n" && real(-0.0) == "-0.0\n" && real(0.1) == "0.1\n" && real(5e-324) == "5.0e-324\n" && real(1.5e300) == "1.5e+300\n"
        && real(std::numeric_limits<double>::infinity()) == ".inf\n" && real(-std::numeric_limits<double>::infinity()) == "-.inf\n" && real(std::nan("")) == ".nan\n", "real spelling");
    Check(Write(Value::Integer(std::numeric_limits<std::int64_t>::min())) == "-9223372036854775808\n" && Write(Value::Unsigned(~0ull)) == "18446744073709551615\n", "integer spelling");
    Check(Write(Value::Timestamp("2026-01-31T12:00:00Z")) == "2026-01-31T12:00:00Z\n" && Write(Value::Timestamp("12:00:00.5")) == "'12:00:00.5'\n"
        && Write(Value::Timestamp("soon")) == "!invalid_value", "timestamps");
    for (std::size_t size = 0; size < 200; ++size) {
        std::vector<std::byte> bytes;
        for (std::size_t i = 0; i < size; ++i) bytes.push_back(static_cast<std::byte>(i * 37 + size));
        auto holder = Value::Array(); holder.array.push_back(Value::Bytes(bytes));
        const auto encoded = yaml::Encode(holder);
        Check(encoded && encoded.binaryValues == 1 && yaml::Decode(encoded.bytes).value.array.at(0).bytes == bytes, "bytes round trip");
    }
    Check(Write(Value::Text("\xff")) == "!invalid_text", "invalid UTF-8 written");
    auto twice = Value::Object(); twice.object = {{"a", Value::Null()}, {"a", Value::Null()}};
    Check(Write(twice) == "!duplicate_key", "duplicate names written");
    for (const std::size_t size : {990u, 998u, 1000u, 1001u, 1024u, 5000u}) { // long keys need the explicit form
        auto object = Value::Object();
        object.object = {{std::string(size, 'k'), inner}, {" " + std::string(size, 'q'), Value::Integer(1)}};
        auto outer = Value::Array(); outer.array.push_back(object);
        Gives(Write(outer), Dump(outer));
    }
    Value deep = Value::Integer(1);
    for (int i = 0; i < 256; ++i) { auto outer = Value::Array(); outer.array.push_back(std::move(deep)); deep = std::move(outer); }
    Gives(Write(deep), Dump(deep));
    auto deeper = Value::Array(); deeper.array.push_back(deep);
    Check(Write(deeper) == "!nesting_limit", "257 levels written");
    const auto size = yaml::Encode(root).bytes.size();
    yaml::Limits limits;
    for (std::size_t maximum = 0; maximum <= size; ++maximum) {
        limits.maximumOutputBytes = maximum;
        const auto encoded = yaml::Encode(root, {}, limits);
        Check(maximum == size ? bool(encoded) : encoded.error == Error::output_limit && encoded.bytes.empty(), "output limit at " + std::to_string(maximum));
    }
}

struct Random {
    std::uint32_t state;
    std::uint32_t operator()(std::uint32_t bound) { state = state * 1664525u + 1013904223u; return (state >> 8) % bound; }
};
std::string RandomText(Random& random) {
    static constexpr std::string_view pieces[] = {"a", "b", " ", "  ", "\n", "\n\n", "\t", ":", ": ", "#", " #", "-", "- ", "'", "\"", "\\", ",", "[", "]", "{", "}", "&", "*", "!", "|", ">", "%", "?", "1", "0x", ".", "e",
        "---", "...", "\r", "\xc2\x85", "\xe2\x80\xa8", "\xef\xbb\xbf", "\xc3\xa9", "\xf0\x9f\x98\x80", "~", "yes", "null", "=", "<<", "2001-01-01"};
    std::string text;
    for (auto n = random(6); n > 0; --n) text += pieces[random(static_cast<std::uint32_t>(std::size(pieces)))];
    return text;
}
Value RandomValue(Random& random, int depth) {
    switch (random(depth < 5 ? 9 : 6)) {
        case 0: return random(2) ? Value::Null() : Value::Boolean(random(2) != 0);
        case 1: return Value::Integer(static_cast<std::int64_t>(random(1u << 24)) - (1 << 23));
        case 2: return Value::Real(std::ldexp(static_cast<double>(random(1u << 24)), static_cast<int>(random(200)) - 100));
        case 6: case 7: { auto v = Value::Array(); for (auto n = random(5); n > 0; --n) v.array.push_back(RandomValue(random, depth + 1)); return v; }
        case 8: {
            auto v = Value::Object();
            for (auto n = random(5); n > 0; --n) {
                auto name = RandomText(random);
                bool used = false;
                for (const auto& member : v.object) used = used || member.name == name;
                if (!used) v.object.push_back({std::move(name), RandomValue(random, depth + 1)});
            }
            return v;
        }
        default: return Value::Text(RandomText(random));
    }
}
void RandomRoundTrips() {
    Random random{2026};
    for (int i = 0; i < 20000; ++i) {
        const auto value = RandomValue(random, 0);
        yaml::EncodeOptions options; options.indent = 2 + random(7);
        const auto written = Write(value, options);
        Check(written == Write(value, options), "writing is not deterministic");
        const auto back = Read(written);
        Check(back && Dump(back.value) == Dump(value), "round trip changed " + Dump(value) + "\n" + written + "\n-> " + std::string(back.detail) + Dump(back.value));
    }
}

const std::string_view everything =
    "%YAML 1.2\n%TAG !e! tag:example.com,2026:\n--- # start\nbase: &base {a: 1, 'b': \"two\\n\\u00e9\", c: [x, ~, {d: e}]}\n"
    "job:\n  <<: *base\n  a: 0x1F\n  text: |+\n    one\n     two\n\n  fold: >-\n    three\n    four\n  ? long key\n  : - - 1.5\n      - .inf\n    - !!binary aGVsbG8=\n    - !!timestamp 2026-01-31T12:00:00Z\n"
    "    - !e!thing plain text\n      over lines\n2: true\n...\n---\n- second\n- *none\n";

void Sweeps() {
    yaml::DecodeOptions all; all.allDocuments = true; all.timestamps = true;
    const std::string valid(everything.substr(0, everything.find("- *none")));
    Check(bool(Read(valid, all)), "the sweep document is invalid");
    Fails(everything, Error::undefined_alias);
    const auto survive = [&](std::string_view source) {
        const auto decoded = Read(source, all);
        if (!decoded) { Check(decoded.value.array.empty() && decoded.counts.documents == 0, "failure with data"); return; }
        const auto written = Write(decoded.value);
        Check(written[0] != '!' || written[1] == '!', "accepted data cannot be written: " + written);
        yaml::DecodeOptions again; again.timestamps = true; // timestamps are written plain
        const auto back = Read(written, again);
        Check(back && Dump(back.value) == Dump(decoded.value), "rewriting <" + std::string(source) + "> changed\n" + written);
    };
    for (std::size_t cut = 0; cut <= valid.size(); ++cut) survive(std::string_view(valid).substr(0, cut));
    Random random{77};
    static constexpr std::string_view interesting = "\n\t :-?,[]{}#&*!|>'\"%@`\\<~.0a\r\x80\xff\xc2";
    for (int i = 0; i < 15000; ++i) {
        std::string bytes = valid;
        for (auto n = 1 + random(4); n > 0; --n) {
            const auto at = random(static_cast<std::uint32_t>(bytes.size()));
            const char c = random(4) ? interesting[random(static_cast<std::uint32_t>(interesting.size()))] : static_cast<char>(random(256));
            switch (random(3)) {
                case 0: bytes[at] = c; break;
                case 1: bytes.insert(at, 1 + random(3), c); break;
                default: bytes.erase(at, 1 + random(6)); break;
            }
        }
        survive(bytes);
    }
    for (int i = 0; i < 10000; ++i) { // unstructured text from the indicator alphabet
        std::string bytes;
        for (auto n = random(24); n > 0; --n) bytes += interesting[random(static_cast<std::uint32_t>(interesting.size() - 3))];
        survive(bytes);
    }
}

void Registry() {
    registry::Registry formats;
    arken_fmt_yaml_register(formats);
    const auto* info = formats.format("yaml");
    Check(info && formats.formatForFileName("Compose.YML") == info && formats.formatForFileName("a.yaml") == info, "format lookup failed");
    Check(formats.canConvert("yaml", "yaml"), "route missing");
    Check(formats.samples().size() == 2, "samples missing");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert("yaml", "yaml", sample.bytes);
        Check(bool(converted) && converted.mediaType == "application/yaml" && !converted.lossy && converted.route == "decode:data:encode", "sample failed");
        Check(formats.convert("yaml", "yaml", converted.bytes).bytes == converted.bytes, "sample output is not stable");
        Check(info->sniff(sample.bytes), "sniff rejected its own sample");
    }
    const auto bytes = [](std::string_view text) { return std::as_bytes(std::span(text.data(), text.size())); };
    Check(info->sniff(bytes("# c\n\n--- a")) && !info->sniff(bytes("----")) && !info->sniff(bytes("a: 1")) && !info->sniff(bytes("# c")) && !info->sniff({}), "sniff");
    const auto run = [&](std::string_view text, std::initializer_list<std::pair<const char*, const char*>> pairs) {
        registry::Options options;
        for (const auto& [name, value] : pairs) options.set(name, value);
        return formats.convert("yaml", "yaml", bytes(text), options);
    };
    const auto output = [](const registry::Registry::Conversion& c) {
        return c ? std::string(reinterpret_cast<const char*>(c.bytes.data()), c.bytes.size()) : "!" + c.failure->code;
    };
    const auto reported = [](const registry::Registry::Conversion& c, std::string_view name) {
        for (const auto& [key, value] : c.report)
            if (key == name) return value;
        return std::string();
    };
    const auto stream = run("a: yes # c\n---\n- 1: !x 2\n", {});
    Check(output(stream) == "a: 'yes'\n" && reported(stream, "documents") == "2" && reported(stream, "documents_not_converted") == "1" && reported(stream, "comments_dropped") == "1", "stream report");
    const auto second = run("a: yes # c\n---\n- 1: !x 2\n", {{"document", "1"}, {"indent", "4"}});
    Check(output(second) == "- '1': '2'\n" && reported(second, "non_string_keys_stringified") == "1" && reported(second, "unknown_tags_dropped") == "1", "second document " + output(second));
    Check(output(run("a: yes\n--- b", {{"document", "all"}, {"yaml11_booleans", "true"}, {"document_stream", "true"}})) == "---\na: true\n---\nb\n", "all documents");
    Check(output(run("2001-01-01", {{"timestamps", "true"}})) == "2001-01-01\n" && output(run("2001-01-01", {})) == "'2001-01-01'\n", "timestamps option");
    Check(output(run("<<: 1", {{"merge_keys", "false"}})) == "'<<': 1\n", "merge option");
    Check(output(run("!x 1", {{"unknown_tags", "reject"}})) == "!unsupported_tag", "unknown tag option");
    for (const auto& [name, value] : {std::pair{"document", "-1"}, {"document", "x"}, {"document", ""}, {"indent", "1"}, {"indent", "9"}, {"yaml11_booleans", "1"}, {"merge_keys", "no"},
                                      {"timestamps", "x"}, {"unknown_tags", "keep"}, {"document_stream", "2"}, {"quality", "5"}})
        Check(output(run("a", {{name, value}})) == "!invalid_options", std::string("bad option accepted: ") + name);
    const auto failed = run("a: 1\nb: ]\n", {});
    Check(failed.failure && failed.failure->code == "syntax_error" && failed.failure->message.find("line 2") != std::string::npos, "syntax message");
    registry::Limits limits; limits.maximumSourceBytes = 8;
    Check(formats.convert("yaml", "yaml", formats.samples().front().bytes, {}, limits).failure->code == "source_limit", "registry source limit ignored");
    limits = {}; limits.maximumItems = 3;
    Check(formats.convert("yaml", "yaml", formats.samples().front().bytes, {}, limits).failure->code == "item_limit", "registry item limit ignored");
}
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(yaml::revision).c_str()); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "--tool")) return yaml_test::Tool(argc, argv);
    try { Resolution(); Structure(); AnchorsAndKeys(); Documents(); Limits(); Writing(); RandomRoundTrips(); Sweeps(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("YAML format checks passed: %u\n", checks);
    return 0;
}
