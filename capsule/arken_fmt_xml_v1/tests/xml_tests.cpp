#include "arken_fmt_xml_v1/xml.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
namespace xml = arken::fmt::xml;
namespace registry = arken::file_conversion::v1::registry;
using arken::file_conversion::v1::models::Value;
using arken::file_conversion::v1::models::ValueKind;
using xml::Error;
using namespace std::string_view_literals;

unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
xml::Bytes In(std::string_view text) { return std::as_bytes(std::span(text)); }
std::string Out(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

void DumpText(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        char buffer[8];
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) {
            std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(c));
            out += buffer;
        } else {
            out += c;
        }
    }
    out += '"';
}
void Dump(std::string& out, const Value& v) {
    switch (v.kind) {
        case ValueKind::text: DumpText(out, v.text); return;
        case ValueKind::array:
            out += '[';
            for (std::size_t i = 0; i < v.array.size(); ++i) {
                if (i) out += ',';
                Dump(out, v.array[i]);
            }
            out += ']';
            return;
        case ValueKind::object:
            out += '{';
            for (std::size_t i = 0; i < v.object.size(); ++i) {
                if (i) out += ',';
                DumpText(out, v.object[i].name);
                out += ':';
                Dump(out, v.object[i].value);
            }
            out += '}';
            return;
        default: throw std::runtime_error("the reader produced a value that is neither text, array nor object");
    }
}
std::string Json(std::string_view source, const xml::ReadOptions& options = {}, const xml::Limits& limits = {}) {
    const auto decoded = xml::Decode(In(source), options, limits);
    if (!decoded) return "!" + std::string(xml::ErrorCode(decoded.failure.error));
    std::string out;
    Dump(out, decoded.value);
    return out;
}
void Reads(std::string_view source, const std::string& json, const xml::ReadOptions& options = {}) {
    const auto found = Json(source, options);
    Check(found == json, "read of " + std::string(source.substr(0, 200)) + "\n  gave     " + found + "\n  expected " + json);
}
void Rejects(std::string_view source, Error error) {
    const auto decoded = xml::Decode(In(source));
    Check(decoded.failure.error == error && decoded.value.kind == ValueKind::null,
        "expected " + std::string(xml::ErrorCode(error)) + " but got " + std::string(xml::ErrorCode(decoded.failure.error)) + " for "
            + std::string(source.substr(0, 200)));
    Check(xml::Reformat(In(source)).failure.error == error, "the transcoder disagrees with the reader on " + std::string(source.substr(0, 200)));
}
std::string Pretty(std::string_view source, std::uint32_t indent, bool declaration = false, bool drop = false) {
    const auto written = xml::Reformat(In(source), {indent, declaration, drop});
    Check(bool(written), "reformat failed: " + xml::ErrorMessage(written.failure));
    return Out(written.bytes);
}
std::string Write(const Value& value, xml::WriteOptions options = {}) {
    options.declaration = false;
    options.indent = 0;
    const auto written = xml::Encode(value, options);
    return written ? Out(written.bytes) : "!" + std::string(xml::ErrorCode(written.failure.error));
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

void Mapping() {
    Reads("<a/>", R"({"a":""})");
    Reads("<a></a>", R"({"a":""})");
    Reads("<a>  </a>", R"({"a":"  "})");
    Reads("<a>x</a>", R"({"a":"x"})");
    Reads("<a b='1' c=\"2\"/>", R"({"a":{"@b":"1","@c":"2"}})");
    Reads("<a b='1'>x</a>", R"({"a":{"@b":"1","#text":"x"}})");
    Reads("<a>\n <b>1</b>\n <c/>\n <b>2</b>\n <b>3</b>\n</a>", R"({"a":{"b":["1","2","3"],"c":""}})");
    Reads("<a>x<b/>y<b>z</b> </a>", R"({"a":{"#mixed":["x",{"b":""},"y",{"b":"z"}," "]}})");
    Reads("<a>one<!-- c -->two<?p i?>three</a>", R"({"a":"onetwothree"})");
    Reads("<a>\n <!-- c -->\n</a>", R"({"a":""})");
    Reads("<a>&#32;<b/>\n</a>", "{\"a\":{\"#mixed\":[\" \",{\"b\":\"\"},\"\\u000a\"]}}");
    Reads("<a><![CDATA[ ]]><b/></a>", R"({"a":{"#mixed":[" ",{"b":""}]}})");
    Reads("<a><![CDATA[]]>\n<b/></a>", R"({"a":{"b":""}})");
    Reads("<a xml:space='preserve'> <b/></a>", R"({"a":{"@xml:space":"preserve","#mixed":[" ",{"b":""}]}})");
    Reads("<a xml:space='preserve'> <b xml:space='default'> <c/> </b></a>",
        R"({"a":{"@xml:space":"preserve","#mixed":[" ",{"b":{"@xml:space":"default","c":""}}]}})");
    Reads("<n:a xmlns:n='u' n:b='1'><n:c/></n:a>", R"({"n:a":{"@xmlns:n":"u","@n:b":"1","n:c":""}})");
    Reads("<a>&lt;&gt;&amp;&quot;&apos;&#65;&#x42;&#x1F600;</a>", "{\"a\":\"<>&\\\"'AB\xF0\x9F\x98\x80\"}");
    Reads("<a>1\r\n2\r3&#13;</a>", "{\"a\":\"1\\u000a2\\u000a3\\u000d\"}");
    Reads("<a b='1\r\n2\t3&#10;4'/>", "{\"a\":{\"@b\":\"1 2 3\\u000a4\"}}");
    Reads("<a><![CDATA[<&>\r\n]]]]><![CDATA[>]]></a>", "{\"a\":\"<&>\\u000a]]>\"}");
    Reads("<!DOCTYPE a PUBLIC \"-//X//Y\" 'z.dtd'><a/>", R"({"a":""})");
    Reads("<!DOCTYPE a SYSTEM \"http://x/z.dtd\" ><a/>", R"({"a":""})");
    Reads("<!DOCTYPE a><a/><!-- end --><?pi?>\n", R"({"a":""})");
    Reads("<?xml version='1.1' encoding='utf-8' standalone='yes' ?><a/>", R"({"a":""})");
    Reads("<\xC3\xA9t\xC3\xA9>x</\xC3\xA9t\xC3\xA9>", "{\"\xC3\xA9t\xC3\xA9\":\"x\"}");
    xml::ReadOptions options;
    options.alwaysArray = {"b"};
    Reads("<a><b>1</b><c/></a>", R"({"a":{"b":["1"],"c":""}})", options);
    Reads("<b><b/><b/></b>", R"({"b":{"b":["",""]}})", options);
    options = {};
    options.preserveOrder = true;
    Reads("<a><b/><c/><b/></a>", R"({"a":{"#mixed":[{"b":""},{"c":""},{"b":""}]}})", options);
    Reads("<a><b/><b/><c/></a>", R"({"a":{"b":["",""],"c":""}})", options);
    options = {};
    options.preserveWhitespace = true;
    Reads("<a> <b/></a>", R"({"a":{"#mixed":[" ",{"b":""}]}})", options);
    options = {};
    options.attributePrefix = "_";
    options.textKey = "value";
    Reads("<a b='1'>x</a>", R"({"a":{"_b":"1","value":"x"}})", options);
    Reads("<a><value/></a>", "!name_collision", options);
    Reads("<a>t<_b/></a>", "!name_collision", options);
    options.attributePrefix = "";
    Reads("<a b='1'><c/></a>", R"({"a":{"b":"1","c":""}})", options);
    Reads("<a b='1'><b/></a>", "!name_collision", options);
    Reads("<a value='1'>x</a>", "!name_collision", options);
    options.textKey = "#mixed";
    Reads("<a/>", "!invalid_options", options);

    const auto counted = xml::Decode(In("<!DOCTYPE r><!--1--><r q='1'><!--2--><a/><?x y?><b/><a/><z:c/><![CDATA[]]></r>")).statistics;
    Check(counted.comments == 2 && counted.instructions == 1 && counted.doctype && counted.elements == 5 && counted.attributes == 1
            && counted.reorderedElements == 1 && counted.undeclaredPrefixes == 1 && counted.cdataSections == 1 && counted.encoding == "UTF-8",
        "statistics are wrong");
    // More than sixteen members switches to the indexed lookup.
    std::string many = "<a>", expected = "{\"a\":{";
    for (int i = 0; i < 200; ++i) {
        many += "<n" + std::to_string(i % 100) + ">" + std::to_string(i) + "</n" + std::to_string(i % 100) + ">";
        if (i < 100) expected += (i ? ",\"n" : "\"n") + std::to_string(i) + "\":[\"" + std::to_string(i) + "\",\"" + std::to_string(i + 100) + "\"]";
    }
    Reads(many + "</a>", expected + "}}");
}

std::string Utf16(std::string_view ascii, bool little, bool mark) {
    std::string out = mark ? (little ? "\xFF\xFE" : "\xFE\xFF") : "";
    for (const char c : ascii) {
        if (little) out += c;
        out += '\0';
        if (!little) out += c;
    }
    return out;
}
void Encodings() {
    for (const bool little : {true, false}) {
        for (const auto text : {"<a>x</a>", "<?xml version='1.0' encoding='UTF-16'?><a>x</a>"}) {
            Reads(Utf16(text, little, true), R"({"a":"x"})");
            Reads(Utf16(text, little, false), R"({"a":"x"})");
            Rejects(Utf16(text, little, true) + "x", Error::truncated);
        }
        Rejects(Utf16("<?xml version='1.0' encoding='UTF-8'?><a>x</a>", little, true), Error::encoding_mismatch);
        Reads(Utf16(little ? "<?xml version='1.0' encoding='utf-16le'?><a/>" : "<?xml version='1.0' encoding='utf-16be'?><a/>", little, true), R"({"a":""})");
    }
    Reads("<\0a\0>\0\x3D\xD8\x00\xDE<\0/\0a\0>\0"sv, "{\"a\":\"\xF0\x9F\x98\x80\"}");
    Rejects("<\0a\0>\0\x3D\xD8<\0/\0a\0>\0"sv, Error::invalid_encoding);
    Rejects("<\0a\0>\0\x00\xDE<\0/\0a\0>\0"sv, Error::invalid_encoding);
    Rejects("<\0a\0>\0\x3D\xD8"sv, Error::truncated);
    Rejects("\xFF\xFE\0\0<\0\0\0"sv, Error::unsupported_encoding);
    Reads("\xEF\xBB\xBF<a>\xC3\xA9</a>", "{\"a\":\"\xC3\xA9\"}");
    Reads("<?xml version='1.0' encoding='ISO-8859-1'?><a>\xE9</a>", "{\"a\":\"\xC3\xA9\"}");
    Reads("<?xml version='1.0' encoding='windows-1252'?><a>\x80\x92</a>", "{\"a\":\"\xE2\x82\xAC\xE2\x80\x99\"}");
    Reads("<?xml version='1.0' encoding='US-ASCII'?><a>&#233;</a>", "{\"a\":\"\xC3\xA9\"}");
    Rejects("<?xml version='1.0' encoding='US-ASCII'?><a>\xE9</a>", Error::invalid_encoding);
    Rejects("<?xml version='1.0' encoding='windows-1252'?><a>\x81</a>", Error::invalid_encoding);
    Rejects("<?xml version='1.0' encoding='Shift_JIS'?><a/>", Error::unsupported_encoding);
    Rejects("<?xml version='1.0' encoding='UTF-16'?><a/>", Error::encoding_mismatch);
    Rejects("\xEF\xBB\xBF<?xml version='1.0' encoding='ISO-8859-1'?><a/>", Error::encoding_mismatch);
    for (const auto bad : {"\xE9"sv, "\xC0\x80"sv, "\xE0\x80\x80"sv, "\xED\xA0\x80"sv, "\xF4\x90\x80\x80"sv, "\xF0\x8F\xBF\xBF"sv, "\xF8\x88\x80\x80\x80"sv, "\x80"sv})
        Rejects("<a>" + std::string(bad) + "</a>", Error::invalid_encoding);
    for (const auto bad : {"\x01"sv, "\0"sv, "\x1F"sv, "\xEF\xBF\xBE"sv, "\xEF\xBF\xBF"sv}) Rejects("<a>" + std::string(bad) + "</a>", Error::invalid_character);
}

void Rejections() {
    for (const auto text : {"<a><b></a></b>", "<a></b>"}) Rejects(text, Error::mismatched_tag);
    for (const auto text : {"<a/><b/>", "<a/>x", "<a>x</a>y", "<a b=1/>", "<a b/>", "<a b='<'/>", "<a b='1'c='2'/>", "<a>]]></a>",
             "<a><!-- -- --></a>", "<a><!-- ---></a>", "<a>& b</a>", "<a>&#;</a>", "<a>&#x;</a>", "<a>&#65</a>", "<a>&amp</a>", "<a>&;</a>",
             "\n<?xml version='1.0'?><a/>", "<a><?xml version='1.0'?></a>", "<?xml version='1.0'?><?XML?><a/>", "<?xml encoding='utf-8'?><a/>",
             "<?xml version='1.0' standalone='maybe'?><a/>", "<?xml version='1.0' encoding=''?><a/>", "<a/><!DOCTYPE a>",
             "<!DOCTYPE a><!DOCTYPE a><a/>", "<!DOCTYPE a PUBLIC 'x'><a/>", "<!DOCTYPE a SYSTEM><a/>", "<!DOCTYPE a PUBLIC '{' 'y'><a/>",
             "<!doctype a><a/>", "<a><!DOCTYPE a></a>", "<![CDATA[x]]><a/>", "<a/ >", "<a></a b>", "<a><?p+?></a>", "&amp;<a/>"}) {
        const auto error = xml::Decode(In(text)).failure.error;
        Check(error == Error::malformed || (error == Error::not_xml && text[0] != '<'), std::string("not rejected as malformed: ") + text + " " + std::string(xml::ErrorCode(error)));
    }
    Rejects("PK\x03\x04", Error::invalid_character);
    Rejects("{\"a\":1}", Error::not_xml);
    for (const auto text : {"", " ", "<!-- only -->", "<", "<!", "<!-", "<!DOC", "<a", "<a b", "<a b=", "<a b='", "<a>", "<a>x", "<a>&am", "<a>&#6", "<a><![CDA",
             "<a><![CDATA[]]", "<a><!--", "<a><!-- --", "<a><?p", "<a/", "<a></", "<a></a", "<?xml", "<?xml version='1.0'", "<!DOCTYPE a", "<!DOCTYPE a SYSTEM 'x"})
        Rejects(text, Error::truncated);
    for (const auto text : {"< a/>", "<1/>", "<-a/>", "<a><!x></a>"}) {
        const auto error = xml::Decode(In(text)).failure.error;
        Check(error == Error::invalid_name || error == Error::malformed, std::string("bad name accepted: ") + text);
    }
    Rejects("<a b='1' c='2' b='3'/>", Error::duplicate_attribute);
    Rejects("<?xml version='2.0'?><a/>", Error::unsupported_version);
    for (const auto text : {"&#0;", "&#x1;", "&#xD800;", "&#xFFFE;", "&#x110000;", "&#99999999999999999999;"}) Rejects("<a>" + std::string(text) + "</a>", Error::invalid_character);
    Rejects("<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"x.dtd\"><html>&nbsp;</html>", Error::undefined_entity);
    Rejects("<a b='&x;'/>", Error::undefined_entity);
    // Entity expansion and external entity attacks stop at the internal subset.
    Rejects("<!DOCTYPE l [<!ENTITY a \"ha\"><!ENTITY b \"&a;&a;\">]><l>&b;</l>", Error::dtd_internal_subset);
    Rejects("<!DOCTYPE r [<!ENTITY x SYSTEM \"file:///etc/passwd\">]><r>&x;</r>", Error::dtd_internal_subset);
    Rejects("<!DOCTYPE r SYSTEM 'x' []><r/>", Error::dtd_internal_subset);
    Check(xml::ErrorMessage(xml::Decode(In("<a>\r\n<b>\n</a>")).failure).ends_with("(line 3)."), "the failure does not name its line");
    for (unsigned i = 0; i <= static_cast<unsigned>(Error::invalid_model); ++i) {
        const auto error = static_cast<Error>(i);
        Check(xml::ErrorCode(error) != "unknown" && !xml::ErrorMessage({error, 0}).starts_with("XML conversion failed"), "an error has no text");
    }
}

void LimitChecks() {
    const auto nested = [](int depth) {
        std::string text;
        for (int i = 0; i < depth; ++i) text += "<a>";
        for (int i = 0; i < depth; ++i) text += "</a>";
        return text;
    };
    Check(bool(xml::Reformat(In(nested(256)))) && xml::Reformat(In(nested(257))).failure.error == Error::depth_limit, "element depth boundary");
    // Value depth: the document object, one object per level and the innermost text.
    Check(bool(xml::Decode(In(nested(255)))) && xml::Decode(In(nested(256))).failure.error == Error::depth_limit, "value depth boundary");
    Check(xml::Decode(In(nested(200000))).failure.error == Error::depth_limit, "deep nesting");
    std::string arrays; // every level contributes an object and an array
    for (int i = 0; i < 127; ++i) arrays += "<a><a/>";
    for (int i = 0; i < 127; ++i) arrays += "</a>";
    Check(bool(xml::Decode(In(arrays))), "127 grouped levels rejected");
    Check(xml::Decode(In("<a><a/>" + arrays + "</a>")).failure.error == Error::depth_limit, "128 grouped levels accepted");
    const auto late = [](int depth) { // the deep child comes first and is wrapped in an array afterwards
        std::string text;
        for (int i = 0; i < depth; ++i) text += "<a>";
        for (int i = 1; i < depth; ++i) text += "</a><a/>";
        return text + "</a>";
    };
    Check(bool(xml::Decode(In(late(128)))) && xml::Decode(In(late(129))).failure.error == Error::depth_limit, "late grouping depth boundary");

    std::string attributes = "<a";
    for (int i = 0; i < 1024; ++i) attributes += " b" + std::to_string(i) + "=''";
    Check(bool(xml::Decode(In(attributes + "/>"))) && xml::Decode(In(attributes + " c=''/>")).failure.error == Error::attribute_limit, "attribute boundary");
    const std::string name(1024, 'n');
    Check(bool(xml::Decode(In("<" + name + "/>"))) && xml::Decode(In("<" + name + "n/>")).failure.error == Error::name_limit, "name boundary");
    const auto source = "<a b='1'>x<c/></a>"sv; // two elements, an attribute and a text run
    xml::Limits limits;
    limits.maximumItems = 4;
    Check(bool(xml::Decode(In(source), {}, limits)), "item boundary");
    limits.maximumItems = 3;
    Check(xml::Decode(In(source), {}, limits).failure.error == Error::item_limit, "item limit ignored");
    Check(xml::Encode(Object({{"a", Object({{"@b", T("1")}, {"#text", T("x")}, {"c", T("")}})}}), {}, limits).failure.error == Error::item_limit, "writer item limit ignored");
    limits = {};
    limits.maximumSourceBytes = source.size();
    Check(bool(xml::Decode(In(source), {}, limits)), "source boundary");
    limits.maximumSourceBytes = source.size() - 1;
    Check(xml::Decode(In(source), {}, limits).failure.error == Error::source_limit, "source limit ignored");
    limits = {};
    const auto size = Pretty(source, 2).size();
    limits.maximumOutputBytes = size;
    Check(bool(xml::Reformat(In(source), {2, false, false}, limits)), "output boundary");
    limits.maximumOutputBytes = size - 1;
    Check(xml::Reformat(In(source), {2, false, false}, limits).failure.error == Error::output_limit, "output limit ignored");
    bool accepted = false;
    for (std::uint64_t bytes = 0; bytes < 8192; bytes += 16) {
        limits = {};
        limits.maximumModelBytes = bytes;
        const auto decoded = xml::Decode(In(source), {}, limits);
        Check(decoded ? true : decoded.failure.error == Error::model_limit && !accepted, "model limit is not monotonic");
        accepted = accepted || bool(decoded);
    }
    Check(accepted, "model limit never satisfied");
    limits = {}; // indentation cannot amplify beyond the output budget
    limits.maximumOutputBytes = 100000;
    std::string wide;
    for (int i = 0; i < 200; ++i) wide += "<a>";
    for (int i = 0; i < 1000; ++i) wide += "<b/>";
    for (int i = 0; i < 200; ++i) wide += "</a>";
    Check(xml::Reformat(In(wide), {8, false, false}, limits).failure.error == Error::output_limit, "indentation escaped the output limit");
    auto deep = Value::Text("x");
    for (int i = 0; i < 300; ++i) deep = Array({deep});
    xml::WriteOptions write;
    write.root = "r";
    Check(xml::Encode(deep, write).failure.error == Error::depth_limit, "deep tree accepted by the writer");
}

void Reformatting() {
    const auto source = "<?xml version=\"1.0\" standalone='yes'?><?s t?><!DOCTYPE a PUBLIC \"p\" 's\"q'><!--c--><a x='1\"'>\n<b>t</b><c>m<d/>n</c><e> </e>"
                        "<f><!--k--></f><g><![CDATA[<x>]]></g><h></h><i xml:space='preserve'> <j/></i></a><!--z-->"sv;
    const std::string pretty = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<?s t?>\n<!DOCTYPE a PUBLIC \"p\" 's\"q'>\n<!--c-->\n"
        "<a x=\"1&quot;\">\n  <b>t</b>\n  <c>m<d/>n</c>\n  <e> </e>\n  <f>\n    <!--k-->\n  </f>\n  <g><![CDATA[<x>]]></g>\n  <h/>\n"
        "  <i xml:space=\"preserve\"> <j/></i>\n</a>\n<!--z-->\n";
    Check(Pretty(source, 2, true) == pretty, "pretty-print differs:\n" + Pretty(source, 2, true));
    Check(Pretty(source, 0) == "<?s t?><!DOCTYPE a PUBLIC \"p\" 's\"q'><!--c--><a x=\"1&quot;\"><b>t</b><c>m<d/>n</c><e> </e><f><!--k--></f>"
        "<g><![CDATA[<x>]]></g><h/><i xml:space=\"preserve\"> <j/></i></a><!--z-->", "minified text differs:\n" + Pretty(source, 0));
    Check(Pretty(source, 0, false, true).find("<!--") == std::string::npos && Pretty(source, 2, false, true).find("<f/>") != std::string::npos, "comments kept");
    for (std::uint32_t indent = 0; indent <= 8; ++indent) {
        const auto once = Pretty(source, indent, true);
        Check(Pretty(once, indent, true) == once && Pretty(once, 0, true) == Pretty(source, 0, true), "reformatting is not idempotent");
        Check(Json(once) == Json(source), "reformatting changed the data");
    }
    Check(xml::Reformat(In(source), {9, true, false}).failure.error == Error::invalid_options, "indent 9 accepted");
    Check(Pretty("<a><b>&#32;<c/></b>&#9;<b/></a>", 2) == "<a><b>&#32;<c/></b>&#9;<b/></a>\n", "deliberate whitespace lost");
}

void Writing() {
    Check(Write(Object({{"a", T("x<&>\"\r\n")}})) == "<a>x&lt;&amp;&gt;\"&#13;\n</a>", "text escaping");
    Check(Write(Object({{"a", Object({{"@b", T("<&>\"'\t\r\n")}})}})) == "<a b=\"&lt;&amp;&gt;&quot;'&#9;&#13;&#10;\"/>", "attribute escaping");
    Check(Write(Object({{"a", Object({{"c", T("1")}, {"@b", T("2")}, {"d", Array({T("3"), T("4")})}})}})) == "<a b=\"2\"><c>1</c><d>3</d><d>4</d></a>", "object layout");
    Check(Write(Object({{"a", Object({{"#mixed", Array({T(" "), Object({{"b", T("")}}), T("\t")})}})}})) == "<a>&#32;<b/>&#9;</a>", "blank mixed text");
    // An item that writes nothing must not stop the blank text beside it from being marked as content.
    Check(Write(Object({{"a", Object({{"#mixed", Array({Value::Null(), T(" "), Object({{"b", T("")}}), Value::Bytes({})})}})}})) == "<a>&#32;<b/></a>", "blank mixed text beside null");
    const auto big = Value::Unsigned(std::numeric_limits<std::uint64_t>::max());
    const auto typed = Object({{"r", Object({{"n", Value::Null()}, {"t", Value::Boolean(true)}, {"i", Value::Integer(std::numeric_limits<std::int64_t>::min())}, {"u", big},
        {"d", Value::Real(0.1)}, {"nan", Value::Real(std::nan(""))}, {"inf", Value::Real(-INFINITY)}, {"when", Value::Timestamp("2026-01-31T12:00:00Z")},
        {"b", Value::Bytes({std::byte{1}, std::byte{2}, std::byte{255}, std::byte{4}})}, {"ea", Value::Array()}, {"eo", Value::Object()},
        {"aa", Array({Array({T("1"), T("2")}), Array({})})}})}});
    Check(Write(typed) == "<r><n/><t>true</t><i>-9223372036854775808</i><u>18446744073709551615</u><d>0.1</d><nan>NaN</nan><inf>-INF</inf>"
        "<when>2026-01-31T12:00:00Z</when><b>AQL/BA==</b><eo/><aa><item>1</item><item>2</item></aa><aa/></r>", "typed values: " + Write(typed));
    const auto counted = xml::Encode(typed).statistics;
    Check(counted.typedScalars == 7 && counted.nulls == 1 && counted.base64Values == 1 && counted.emptyArrays == 2 && counted.emptyObjects == 1 && counted.unnamedArrays == 2, "writer counts");
    xml::WriteOptions options;
    for (const auto& value : {T("x"), Value::Array(), Value::Object(), Object({{"a", T("")}, {"b", T("")}}), Object({{"a", Array({T("x")})}}), Object({{"@a", T("x")}}), Object({{"#text", T("x")}})})
        Check(Write(value) == "!missing_root", "a tree without a document element was written: " + Write(value));
    options.root = "root";
    options.itemName = "row";
    Check(Write(T("x"), options) == "<root>x</root>" && Write(Array({T("1"), Object({{"a", T("2")}})}), options) == "<root><row>1</row><row><a>2</a></row></root>"
        && Write(Object({{"a", T("1")}}), options) == "<root><a>1</a></root>" && Write(Object({{"@a", T("1")}, {"b", T("")}}), options) == "<root a=\"1\"><b/></root>", "root option");
    options.root = "1x";
    Check(Write(T("x"), options) == "!invalid_options", "invalid root accepted");
    options = {};
    const auto odd = Object({{"a b", Object({{"1", T("x")}, {"_x0020_", T("")}, {"@c d", T("y")}, {"\xF0\x9F\x98\x80/", T("")}})}});
    Check(Write(odd) == "!unrepresentable_name", "invalid name written");
    options.encodeNames = true;
    Check(Write(odd, options) == "<a_x0020_b c_x0020_d=\"y\"><_x0031_>x</_x0031_><_x005F_x0020_/><\xF0\x9F\x98\x80_x002F_/></a_x0020_b>", "encoded names: " + Write(odd, options));
    Check(Write(Object({{"", T("")}}), options) == "!unrepresentable_name", "empty name written");
    for (const auto text : {"\x01", "\xEF\xBF\xBF"}) Check(Write(Object({{"a", T(text)}})) == "!unrepresentable_character", "forbidden character written");
    Check(Write(Object({{"a", T("\xFF")}})) == "!invalid_model", "invalid UTF-8 written");
    Check(Write(Object({{"a", Object({{"@b", Array({})}})}})) == "!unsupported_value" && Write(Object({{"a", Object({{"#text", Object({})}})}})) == "!unsupported_value"
        && Write(Object({{"a", Object({{"#mixed", T("")}})}})) == "!unsupported_value" && Write(Object({{"a", Object({{"#mixed", Array({})}, {"b", T("")}})}})) == "!unsupported_value"
        && Write(Object({{"a", Object({{"#mixed", Array({Object({{"b", T("")}, {"c", T("")}})})}})}})) == "!unsupported_value", "misplaced value written");
    Check(Write(Object({{"a", Object({{"@b", T("")}, {"@b", T("")}})}})) == "!invalid_model", "repeated attribute written");
    options = {};
    options.indent = 3;
    const auto laid = xml::Encode(Object({{"a", Object({{"b", T("1")}, {"c", Object({{"#mixed", Array({T("x"), Object({{"d", T("")}})})}})}})}}), options);
    Check(Out(laid.bytes) == "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<a>\n   <b>1</b>\n   <c>x<d/></c>\n</a>\n", "indented output");
}

// One pass of everything a hostile file can reach. Returns false when it was rejected.
bool Exercise(std::string_view source) {
    const auto decoded = xml::Decode(In(source));
    const auto pretty = xml::Reformat(In(source));
    if (!pretty) {
        Check(!decoded && pretty.bytes.empty() && pretty.failure.error != Error::none, "a rejected source left output");
        return false;
    }
    const auto again = xml::Reformat(pretty.bytes);
    Check(bool(again) && again.bytes == pretty.bytes, "reformatted output is not stable");
    if (!decoded) {
        Check(decoded.failure.error == Error::depth_limit || decoded.failure.error == Error::name_collision, "reader and transcoder disagree");
        return true;
    }
    std::string before, after;
    Dump(before, decoded.value);
    for (const std::uint32_t indent : {0u, 2u}) {
        xml::WriteOptions options;
        options.indent = indent;
        const auto written = xml::Encode(decoded.value, options);
        Check(bool(written), "the reader's own tree was not written: " + xml::ErrorMessage(written.failure));
        const auto back = xml::Decode(written.bytes);
        Check(bool(back), "the writer's own output was not read: " + xml::ErrorMessage(back.failure));
        after.clear();
        Dump(after, back.value);
        Check(after == before, "round trip changed the data\n  " + before + "\n  " + after);
    }
    return true;
}
void Hostile() {
    const std::string rich = "<?xml version='1.0' encoding='UTF-8'?>\n<!-- c --><!DOCTYPE r SYSTEM 'x'>\n<r xmlns:n=\"u\" a='1&lt;'>\n <n:i k=\"v\">t&#233;xt</n:i>"
        "<i>m <b>x</b>&#32;<b/><![CDATA[ <z> ]]></i><?p d?>\n <e xml:space='preserve'> <q/> </e>\xE2\x82\xAC\n</r>\n<!-- end -->";
    Check(Exercise(rich), "the rich document was rejected");
    const auto body = rich.rfind("</r>") + 4;
    for (std::size_t cut = 0; cut < rich.size(); ++cut) {
        const bool accepted = Exercise(std::string_view(rich).substr(0, cut));
        Check(cut < body ? !accepted : true, "truncated input accepted at " + std::to_string(cut));
    }
    const auto wide = Utf16("<?xml version='1.0'?><r a='1'><b>x</b>y</r>", true, true);
    for (std::size_t cut = 0; cut < wide.size(); ++cut) Check(!Exercise(std::string_view(wide).substr(0, cut)), "truncated UTF-16 accepted");
    std::uint32_t seed = 20261;
    const auto next = [&](std::uint32_t bound) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed % bound;
    };
    constexpr std::string_view interesting = "<>/&;'\"=!-[]?# \n\r\tax:1\0\xFF\xC3\xE2"sv;
    std::size_t accepted = 0;
    for (int round = 0; round < 40000; ++round) {
        auto text = round % 4 ? rich : wide;
        for (std::uint32_t edits = 1 + next(4); edits; --edits) {
            const auto at = next(static_cast<std::uint32_t>(text.size()));
            switch (next(4)) {
                case 0: text[at] = interesting[next(static_cast<std::uint32_t>(interesting.size()))]; break;
                case 1: text.erase(at, 1 + next(8)); break;
                case 2: text.insert(at, 1, interesting[next(static_cast<std::uint32_t>(interesting.size()))]); break;
                default: text.insert(next(static_cast<std::uint32_t>(text.size())), text.substr(at, next(24))); break;
            }
            if (text.empty()) text = "<";
        }
        accepted += Exercise(text);
    }
    Check(accepted > 1000 && accepted < 39000, "the mutation sweep is not balanced: " + std::to_string(accepted));
}

void Registry() {
    registry::Registry formats;
    arken_fmt_xml_register(formats);
    Check(formats.format("xml") && formats.formatForFileName("Pom.XML") == formats.format("xml") && formats.samples().size() == 3, "format lookup");
    for (const auto& sample : formats.samples()) {
        const auto direct = formats.convert("xml", "xml", sample.bytes);
        Check(bool(direct) && direct.route == "transcode" && direct.mediaType == "application/xml", "sample not transcoded: " + sample.name);
        registry::Options options;
        options.set("root", "wrapped");
        options.set("indent", "0");
        const auto modelled = formats.convert("xml", "xml", sample.bytes, options);
        Check(bool(modelled) && modelled.route == "decode:data:encode" && Out(modelled.bytes).find("<wrapped><") != std::string::npos, "sample not converted: " + sample.name);
        Check(formats.convert("xml", "xml", sample.bytes, options).bytes == modelled.bytes, "not deterministic");
        Check(formats.format("xml")->sniff(sample.bytes), "sniff rejected " + sample.name);
    }
    for (const auto text : {"<?xml version='1.0'?><svg xmlns='x'/>", "<?xml version='1.0'?><!--a--><rss>", "<html>", "{}", "", "<?xml", "<?xml version='1.0'?><atom:feed>"})
        Check(!formats.format("xml")->sniff(In(text)), std::string("sniff claims ") + text);
    const auto fails = [&](std::initializer_list<std::pair<const char*, const char*>> values, const char* code) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        const auto result = formats.convert("xml", "xml", formats.samples().front().bytes, options);
        Check(!result && result.failure->code == code, std::string("option accepted: ") + values.begin()->first + "=" + values.begin()->second);
    };
    fails({{"quality", "5"}}, "invalid_options");
    fails({{"indent", "9"}}, "invalid_options");
    fails({{"declaration", "yes"}}, "invalid_options");
    fails({{"drop_comments", "1"}}, "invalid_options");
    fails({{"names", "loose"}}, "invalid_options");
    fails({{"always_array", "a,,b"}}, "invalid_options");
    fails({{"always_array", "a b"}}, "invalid_options");
    fails({{"preserve_order", "x"}}, "invalid_options");
    fails({{"text_key", ""}}, "invalid_options");
    fails({{"root", "a b"}}, "invalid_options");
    registry::Options options;
    options.set("always_array", "title , note");
    const auto lists = formats.decoders().front().run(formats.samples().front().bytes, options, {});
    std::string dumped;
    Dump(dumped, registry::ModelAs<Value>(lists.model));
    Check(dumped == R"({"catalog":{"@xmlns:m":"urn:meta","book":[{"@id":"b1","title":["XML & you"],"m:pages":"120"},{"@id":"b2","title":["a < b"],"m:pages":"80","note":[""]}]}})", dumped);
    const auto encoded = formats.encoders().front().run(registry::MakeModel(registry::kind::data, Object({{"a", Value::Integer(1)}})), {}, {});
    Check(encoded.report == registry::Report{{"typed_values_as_text", "1"}, {"lossy_output", "true"}}, "typed values not reported");
    // <a><b>1</b></a> no longer says that b was an array.
    const auto single = formats.encoders().front().run(registry::MakeModel(registry::kind::data, Object({{"a", Object({{"b", Array({T("1")})}, {"c", Array({T("1"), T("2")})}})}})), {}, {});
    Check(single.report == registry::Report{{"single_item_arrays", "1"}, {"lossy_output", "true"}}, "single-item array not reported");
    registry::Limits limits;
    limits.maximumItems = 3;
    Check(formats.convert("xml", "xml", formats.samples().front().bytes, {}, limits).failure->code == "item_limit", "registry limits ignored");
}

// Oracle interface: a value tree written by the Python side, one token per line.
std::string Unhex(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) out.push_back(static_cast<char>(std::stoi(text.substr(i, 2), nullptr, 16)));
    return out;
}
Value Tree(std::istream& in) {
    std::string line;
    std::getline(in, line);
    const auto rest = line.substr(1);
    switch (line.at(0)) {
        case 's': return Value::Text(Unhex(rest));
        case 'i': return Value::Integer(std::stoll(rest));
        case 'd': return Value::Real(std::stod(rest));
        case 'b': return Value::Boolean(rest == "1");
        case 'a': {
            auto value = Value::Array();
            for (int n = std::stoi(rest); n; --n) value.array.push_back(Tree(in));
            return value;
        }
        case 'o': {
            auto value = Value::Object();
            for (int n = std::stoi(rest); n; --n) {
                std::getline(in, line);
                value.object.push_back({Unhex(line), Tree(in)});
            }
            return value;
        }
        default: return Value::Null();
    }
}
// Each line of the list: mode, input path and output path separated by tabs. A failure writes "!code".
int Batch(const char* list) {
    std::ifstream lines(list);
    std::string line;
    registry::Registry formats;
    arken_fmt_xml_register(formats);
    while (std::getline(lines, line)) {
        std::istringstream fields(line);
        std::string mode, input, output, result;
        std::getline(fields, mode, '\t');
        std::getline(fields, input, '\t');
        std::getline(fields, output, '\t');
        std::ifstream file(input, std::ios::binary);
        const std::string source{std::istreambuf_iterator<char>(file), {}};
        const auto written = [](const xml::WriteResult& r) { return r ? Out(r.bytes) : "!" + std::string(xml::ErrorCode(r.failure.error)); };
        xml::ReadOptions read;
        xml::WriteOptions write;
        if (mode == "json") result = Json(source);
        else if (mode == "ordered") {
            read.preserveOrder = true;
            result = Json(source, read);
        } else if (mode == "spaces") {
            read.preserveWhitespace = true;
            result = Json(source, read);
        } else if (mode == "pretty" || mode == "minify") result = written(xml::Reformat(In(source), {mode == "minify" ? 0u : 2u, true, false}));
        else if (mode == "through" || mode == "through0") {
            read.preserveOrder = true;
            write.indent = mode == "through" ? 4 : 0;
            const auto decoded = xml::Decode(In(source), read);
            result = decoded ? written(xml::Encode(decoded.value, write)) : "!" + std::string(xml::ErrorCode(decoded.failure.error));
        } else if (mode == "build") {
            std::istringstream tokens(source);
            write.root = "r";
            write.encodeNames = true;
            result = written(xml::Encode(Tree(tokens), write));
        } else return 2;
        if (mode == "json" && !source.empty()) Exercise(source);
        std::ofstream(output, std::ios::binary) << result;
    }
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 3 && !std::strcmp(argv[1], "--batch")) return Batch(argv[2]);
        for (int i = 1; i < argc; ++i)
            if (!std::strcmp(argv[i], "--version")) {
                std::printf("%s\n", std::string(xml::revision).c_str());
                return 0;
            }
        Mapping();
        Encodings();
        Rejections();
        LimitChecks();
        Reformatting();
        Writing();
        Hostile();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("XML format checks passed: %u\n", checks);
    return 0;
}
