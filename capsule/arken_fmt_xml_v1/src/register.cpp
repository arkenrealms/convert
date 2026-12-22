#include "arken_fmt_xml_v1/xml.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace xml = arken::fmt::xml;

xml::Limits Bounded(const registry::Limits& limits) {
    xml::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
constexpr const char* optionMessage = "An XML option has an invalid value.";
std::string Code(const xml::Failure& failure) { return std::string(xml::ErrorCode(failure.error)); }
const char* Flag(bool value) { return value ? "true" : "false"; }

void Keys(const registry::Options& options, std::string& prefix, std::string& textKey) {
    if (const auto value = options.text("attribute_prefix")) prefix = std::string(*value);
    if (const auto value = options.text("text_key")) textKey = std::string(*value);
}
bool Names(std::string_view list, std::vector<std::string>& out) {
    if (list.size() > 65536) return false;
    while (!list.empty()) {
        const auto comma = list.find(',');
        auto name = list.substr(0, comma);
        while (name.starts_with(' ')) name.remove_prefix(1);
        while (name.ends_with(' ')) name.remove_suffix(1);
        if (name.empty()) return false;
        out.emplace_back(name);
        if (comma == std::string_view::npos) break;
        list.remove_prefix(comma + 1);
        if (list.empty()) return false;
    }
    return true;
}
bool Layout(const registry::Options& options, std::uint32_t& indent, bool& declaration) {
    std::int64_t width = indent;
    if (!options.integer("indent", 0, 8, width) || !options.boolean("declaration", declaration)) return false;
    indent = static_cast<std::uint32_t>(width);
    return true;
}
// Counts that are zero say nothing and are left out.
void Count(registry::Report& report, const char* name, std::uint64_t value) {
    if (value) report.push_back({name, std::to_string(value)});
}
registry::Report Common(const xml::Statistics& s) {
    registry::Report report{{"xml_encoding", s.encoding}, {"elements", std::to_string(s.elements)}, {"attributes", std::to_string(s.attributes)}};
    if (s.version != "1.0") report.push_back({"xml_version", s.version});
    Count(report, "undeclared_prefixes", s.undeclaredPrefixes);
    return report;
}
void AddKeyOptions(std::vector<registry::OptionSpec>& options) {
    options.push_back({"attribute_prefix", "text", "@", "Prefix of the members that hold attributes. An empty prefix cannot be written back as attributes."});
    options.push_back({"text_key", "text", "#text", "Member that holds the text of an element that also has attributes or children."});
}
void AddLayoutOptions(std::vector<registry::OptionSpec>& options) {
    options.push_back({"indent", "integer:0..8", "2", "Spaces per nesting level; 0 writes everything on one line."});
    options.push_back({"declaration", "boolean", "true", "Write the XML declaration."});
}
} // namespace

void arken_fmt_xml_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "xml";
    info.name = "XML (generic)";
    info.family = "data";
    info.extensions = {"xml"};
    info.mediaType = "application/xml";
    info.sniff = [](registry::Bytes bytes) { return xml::Sniff(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "xml";
    decoder.model = std::string(registry::kind::data);
    AddKeyOptions(decoder.options);
    decoder.options.push_back({"always_array", "text", "", "Comma-separated element names that become arrays even when they occur once."});
    decoder.options.push_back({"preserve_whitespace", "boolean", "false", "Keep whitespace-only text between elements instead of treating it as formatting."});
    decoder.options.push_back({"preserve_order", "boolean", "false", "Use a #mixed array for elements whose differently named children interleave."});
    decoder.notes = "XML 1.0 in UTF-8, UTF-16, US-ASCII, ISO-8859-1 or windows-1252, up to 256 levels. An element becomes an object, "
        "attributes @name, text #text (or a plain string when there is nothing else; an empty element is an empty string), repeated "
        "names an array, mixed content a #mixed array. Prefixed names are kept. No DTD processing: an internal subset and entities "
        "other than the predefined five are rejected, external DTDs are never loaded. Comments and processing instructions are "
        "dropped and counted; every value is text. lossy_output=true when interleaved siblings lose their relative order.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        xml::ReadOptions read;
        Keys(options, read.attributePrefix, read.textKey);
        if (!Names(options.text("always_array").value_or(""), read.alwaysArray) || !options.boolean("preserve_whitespace", read.preserveWhitespace)
            || !options.boolean("preserve_order", read.preserveOrder))
            return registry::DecodeFailure("invalid_options", optionMessage);
        auto decoded = xml::Decode(source, read, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(Code(decoded.failure), xml::ErrorMessage(decoded.failure));
        registry::Decoded result;
        const auto& s = decoded.statistics;
        result.report = Common(s);
        Count(result.report, "comments_dropped", s.comments);
        Count(result.report, "processing_instructions_dropped", s.instructions);
        if (s.doctype) result.report.push_back({"doctype_dropped", "true"});
        Count(result.report, "cdata_sections_merged", s.cdataSections);
        Count(result.report, "whitespace_runs_dropped", s.whitespaceDropped);
        Count(result.report, "mixed_elements", s.mixedElements);
        Count(result.report, "reordered_elements", s.reorderedElements);
        if (s.reorderedElements) result.report.push_back({"lossy_output", "true"});
        result.model = registry::MakeModel(registry::kind::data, std::move(decoded.value));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "xml";
    encoder.model = std::string(registry::kind::data);
    AddKeyOptions(encoder.options);
    encoder.options.push_back({"root", "text", "", "Element that wraps the whole tree. Required unless the data is an object with one member that is not an array."});
    encoder.options.push_back({"item_name", "text", "item", "Element for the items of arrays that have no member name of their own."});
    encoder.options.push_back({"names", "choice:strict|encode", "strict", "strict rejects member names XML cannot hold; encode writes them as _xHHHH_."});
    AddLayoutOptions(encoder.options);
    encoder.notes = "UTF-8, deterministic, the inverse of the reader's mapping. Numbers, booleans, null, timestamps, base64 of binary "
        "values, empty arrays and empty objects have no XML type: they are written as text or nothing, counted, and reported as "
        "lossy_output=true, as are arrays with a single item, which look like a plain element. Characters XML 1.0 forbids are rejected.";
    encoder.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        xml::WriteOptions write;
        Keys(options, write.attributePrefix, write.textKey);
        std::string names = "strict";
        if (!options.choice("names", {"strict", "encode"}, names) || !Layout(options, write.indent, write.declaration))
            return registry::EncodeFailure("invalid_options", optionMessage);
        write.encodeNames = names == "encode";
        if (const auto value = options.text("root")) write.root = std::string(*value);
        if (const auto value = options.text("item_name")) write.itemName = std::string(*value);
        auto encoded = xml::Encode(registry::ModelAs<xml::models::Value>(model), write, Bounded(limits));
        if (!encoded) return registry::EncodeFailure(Code(encoded.failure), xml::ErrorMessage(encoded.failure));
        registry::Encoded result;
        const auto& s = encoded.statistics;
        Count(result.report, "typed_values_as_text", s.typedScalars);
        Count(result.report, "nulls_as_empty_elements", s.nulls);
        Count(result.report, "base64_values", s.base64Values);
        Count(result.report, "empty_arrays_dropped", s.emptyArrays);
        Count(result.report, "empty_objects_as_empty_elements", s.emptyObjects);
        Count(result.report, "arrays_as_items", s.unnamedArrays);
        Count(result.report, "single_item_arrays", s.singleItemArrays);
        Count(result.report, "encoded_names", s.encodedNames);
        Count(result.report, "undeclared_prefixes_written", s.undeclaredPrefixes);
        if (s.typedScalars || s.nulls || s.base64Values || s.emptyArrays || s.emptyObjects || s.unnamedArrays || s.singleItemArrays
            || s.encodedNames)
            result.report.push_back({"lossy_output", "true"});
        result.bytes = std::move(encoded.bytes);
        return result;
    };
    target.addEncoder(std::move(encoder));

    registry::Transcoder transcoder;
    transcoder.from = transcoder.to = "xml";
    AddLayoutOptions(transcoder.options);
    transcoder.options.push_back({"drop_comments", "boolean", "false", "Leave comments out."});
    transcoder.notes = "Pretty-print (indent 1-8) or minify (indent 0) without the data model: sibling order, comments, processing "
        "instructions, CDATA and the DOCTYPE name are kept, output is UTF-8. Only whitespace between tags changes; mixed content, "
        "text-only elements and xml:space=\"preserve\" are left alone.";
    transcoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        xml::ReformatOptions reformat;
        if (!Layout(options, reformat.indent, reformat.declaration) || !options.boolean("drop_comments", reformat.dropComments))
            return registry::EncodeFailure("invalid_options", optionMessage);
        auto written = xml::Reformat(source, reformat, Bounded(limits));
        if (!written) return registry::EncodeFailure(Code(written.failure), xml::ErrorMessage(written.failure));
        registry::Encoded result;
        const auto& s = written.statistics;
        result.report = Common(s);
        Count(result.report, "comments", s.comments);
        if (reformat.dropComments) result.report.push_back({"comments_dropped", std::to_string(s.comments)});
        Count(result.report, "processing_instructions", s.instructions);
        if (s.doctype) result.report.push_back({"doctype_kept", Flag(true)});
        Count(result.report, "whitespace_runs_reformatted", s.whitespaceDropped);
        result.bytes = std::move(written.bytes);
        return result;
    };
    target.addTranscoder(std::move(transcoder));

    const auto sample = [&](const char* name, std::string_view text) {
        registry::Sample item;
        item.format = "xml";
        item.name = name;
        const auto bytes = std::as_bytes(std::span(text));
        item.bytes.assign(bytes.begin(), bytes.end());
        target.addSample(std::move(item));
    };
    sample("records", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- two books -->\n<catalog xmlns:m=\"urn:meta\">\n"
        "  <book id=\"b1\"><title>XML &amp; you</title><m:pages>120</m:pages></book>\n"
        "  <book id=\"b2\"><title><![CDATA[a < b]]></title><m:pages>80</m:pages><note/></book>\n</catalog>\n");
    sample("mixed", "<?xml version=\"1.0\"?>\n<p class=\"lead\">Ship <b>today</b>, <i lang=\"fr\">s&#8217;il vous pla&#xEE;t</i>.</p>");
    using namespace std::string_view_literals;
    sample("utf16le", "\xFF\xFE<\0?\0x\0m\0l\0 \0v\0e\0r\0s\0i\0o\0n\0=\0\"\0" "1\0.\0" "0\0\"\0?\0>\0<\0""a\0>\0\xE9\0<\0/\0""a\0>\0"sv);
}
