#include "arken_fmt_yaml_v1/yaml.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace yaml = arken::fmt::yaml;
yaml::Limits Bounded(const registry::Limits& limits) {
    yaml::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems < 0xffffffffull ? limits.maximumItems : 0xffffffffull; // 32-bit node indices
    return bounded;
}
std::string Message(yaml::Error error, std::uint64_t line, std::string_view detail) {
    std::string message(yaml::ErrorMessage(error));
    if (line) message.insert(message.size() - 1, " (line " + std::to_string(line) + (detail.empty() ? "" : ": " + std::string(detail)) + ")");
    return message;
}
// Conservative: a %YAML directive or an explicit document start, after a byte order mark,
// blank lines and comments. Most YAML has neither and is recognised by its extension.
bool Sniff(registry::Bytes bytes) {
    const auto window = bytes.first(bytes.size() < 4096 ? bytes.size() : 4096);
    std::string_view text(reinterpret_cast<const char*>(window.data()), window.size());
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    while (!text.empty()) {
        if (text[0] == '#' || text[0] == '\n' || text[0] == '\r') {
            const auto end = text.find('\n');
            if (end == std::string_view::npos) return false;
            text.remove_prefix(end + 1);
            continue;
        }
        if (text.starts_with("%YAML ")) return true;
        return text.starts_with("---") && (text.size() == 3 || text[3] == ' ' || text[3] == '\t' || text[3] == '\n' || text[3] == '\r');
    }
    return false;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    yaml::DecodeOptions selected;
    const auto document = options.text("document");
    selected.allDocuments = document && *document == "all";
    std::int64_t index = 0;
    std::string unknownTags = "ignore";
    if ((!selected.allDocuments && !options.integer("document", 0, 1'000'000'000, index))
        || !options.boolean("yaml11_booleans", selected.yaml11Booleans) || !options.boolean("merge_keys", selected.mergeKeys)
        || !options.boolean("timestamps", selected.timestamps) || !options.choice("unknown_tags", {"ignore", "reject"}, unknownTags))
        return registry::DecodeFailure("invalid_options", std::string(yaml::ErrorMessage(yaml::Error::invalid_options)));
    selected.document = static_cast<std::uint64_t>(index);
    selected.rejectUnknownTags = unknownTags == "reject";
    auto decoded = yaml::Decode(source, selected, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(yaml::ErrorCode(decoded.error)), Message(decoded.error, decoded.line, decoded.detail));
    registry::Decoded result;
    const auto& counts = decoded.counts;
    result.report = {{"documents", std::to_string(counts.documents)},
        {"document", selected.allDocuments ? std::string("all") : std::to_string(index)}};
    if (!selected.allDocuments && counts.documents > 1) result.report.push_back({"documents_not_converted", std::to_string(counts.documents - 1)});
    const auto count = [&](const char* name, std::uint64_t value) {
        if (value) result.report.push_back({name, std::to_string(value)});
    };
    count("comments_dropped", counts.comments);
    count("aliases_expanded", counts.aliases);
    count("merge_keys_expanded", counts.merges);
    count("non_string_keys_stringified", counts.nonStringKeys);
    count("unknown_tags_dropped", counts.unknownTags);
    count("numbers_approximated", counts.approximatedNumbers);
    result.model = registry::MakeModel(registry::kind::data, std::move(decoded.value));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    yaml::EncodeOptions selected;
    std::int64_t indent = 2;
    if (!options.integer("indent", 2, 8, indent) || !options.boolean("document_stream", selected.stream))
        return registry::EncodeFailure("invalid_options", std::string(yaml::ErrorMessage(yaml::Error::invalid_options)));
    selected.indent = static_cast<std::uint32_t>(indent);
    auto encoded = yaml::Encode(registry::ModelAs<yaml::Value>(model), selected, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(yaml::ErrorCode(encoded.error)), std::string(yaml::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    if (encoded.binaryValues) result.report.push_back({"binary_values", std::to_string(encoded.binaryValues)});
    if (encoded.timesAsText) result.report.push_back({"times_written_as_text", std::to_string(encoded.timesAsText)});
    return result;
}
}

void arken_fmt_yaml_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "yaml"; info.name = "YAML"; info.family = "data";
    info.extensions = {"yaml", "yml"}; info.mediaType = "application/yaml";
    info.sniff = Sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "yaml"; decoder.model = std::string(registry::kind::data);
    decoder.options = {
        {"document", "text", "0", "Which document of a multi-document stream to convert: a zero-based index, or 'all' for an array of every document."},
        {"yaml11_booleans", "boolean", "false", "Read plain yes, no, on and off as booleans, as YAML 1.1 did."},
        {"merge_keys", "boolean", "true", "Expand << merge keys. When false they are ordinary keys."},
        {"timestamps", "boolean", "false", "Read plain dates and date-times as timestamps instead of text."},
        {"unknown_tags", "choice:ignore|reject", "ignore", "Drop application-specific tags and keep the values, or reject the file."}};
    decoder.notes = "YAML 1.2 core schema in UTF-8/16/32: block and flow collections, every scalar style, anchors, aliases and merge keys "
                    "expanded within limits, !!str !!int !!float !!bool !!null !!binary !!timestamp !!set !!omap !!pairs. Non-string keys become "
                    "text. Comments and styles are not carried. Collections as keys, duplicate keys and recursive aliases are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "yaml"; encoder.model = std::string(registry::kind::data);
    encoder.options = {{"indent", "integer:2..8", "2", "Spaces per nesting level."},
        {"document_stream", "boolean", "false", "Write a top-level list as one YAML document per item."}};
    encoder.notes = "Block-style YAML 1.2 that YAML 1.1 readers type the same way: strings are quoted only when the plain form would change type or "
                    "meaning, multi-line text uses literal blocks, bytes use !!binary, timestamps are plain.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    const auto sample = [&](const char* name, std::string_view text) {
        registry::Sample item;
        item.format = "yaml"; item.name = name;
        for (const char c : text) item.bytes.push_back(static_cast<std::byte>(c));
        target.addSample(std::move(item));
    };
    sample("mapping", "---\nname: Arken\ncount: 3\nratio: 0.5\nitems:\n  - one\n  - two\n");
    sample("anchors", "%YAML 1.2\n---\nbase: &base {retries: 3, verbose: true}\njob:\n  <<: *base\n  verbose: false\n  note: |\n    first\n    second\n");
}
