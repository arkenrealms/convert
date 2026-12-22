#include "arken_fmt_toml_v1/toml.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace toml = arken::fmt::toml;
toml::Limits Bounded(const registry::Limits& limits) {
    toml::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumNodes = limits.maximumItems;
    return bounded;
}
std::string BadOption(std::string_view name) { return "Option '" + std::string(name) + "' has an unsupported value."; }
void Count(registry::Report& report, const char* name, std::uint64_t count) {
    if (count) report.push_back({name, std::to_string(count)});
}
bool Sniff(registry::Bytes bytes) {
    // TOML has no signature: only a complete parse that finds a key tells it from other text.
    if (bytes.empty() || bytes.size() > 1024 * 1024) return false;
    toml::Limits limits;
    limits.maximumNodes = 200'000;
    limits.maximumModelBytes = 64ull * 1024 * 1024;
    const auto read = toml::Read(bytes, {toml::Version::v1_1}, limits);
    if (!read) return false;
    // "[1]" is a JSON array as well as a table header, so headers alone are no evidence.
    std::vector<const toml::Value*> open = {&read.value};
    while (!open.empty()) {
        const auto* value = open.back();
        open.pop_back();
        for (const auto& member : value->object) {
            if (member.value.kind == toml::ValueKind::object) open.push_back(&member.value);
            else if (member.value.kind != toml::ValueKind::array) return true;
            else if (member.value.array.empty()) return true;
            for (const auto& element : member.value.array) {
                if (element.kind != toml::ValueKind::object) return true;
                open.push_back(&element);
            }
        }
    }
    return false;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    std::string version = "1.0";
    if (!options.choice("toml_version", {"1.0", "1.1"}, version))
        return registry::DecodeFailure("invalid_options", BadOption("toml_version"));
    auto read = toml::Read(source, {version == "1.1" ? toml::Version::v1_1 : toml::Version::v1_0}, Bounded(limits));
    if (!read) {
        std::string message(toml::ErrorMessage(read.error));
        if (read.line) message += " (line " + std::to_string(read.line) + ", column " + std::to_string(read.column) + ")";
        return registry::DecodeFailure(std::string(toml::ErrorCode(read.error)), std::move(message));
    }
    registry::Decoded result;
    const auto& seen = read.statistics;
    result.report = {{"values", std::to_string(seen.values)}, {"depth", std::to_string(seen.depth)}};
    Count(result.report, "byte_order_mark_dropped", seen.byteOrderMark);
    Count(result.report, "comments_dropped", seen.comments);
    Count(result.report, "numbers_rounded_to_double", seen.numbersRounded);
    Count(result.report, "numbers_underflowed_to_zero", seen.numbersUnderflowed);
    Count(result.report, "line_endings_normalized", seen.lineEndingsNormalized);
    result.model = registry::MakeModel(registry::kind::data, std::move(read.value));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    toml::WriteOptions write;
    std::string nulls = "drop_members", large = "error";
    if (!options.choice("nulls", {"drop_members", "drop", "empty_text", "error"}, nulls))
        return registry::EncodeFailure("invalid_options", BadOption("nulls"));
    if (!options.choice("large_integers", {"error", "real", "text"}, large))
        return registry::EncodeFailure("invalid_options", BadOption("large_integers"));
    if (!options.boolean("sort_keys", write.sortKeys)) return registry::EncodeFailure("invalid_options", BadOption("sort_keys"));
    if (!options.boolean("multiline_strings", write.multilineStrings))
        return registry::EncodeFailure("invalid_options", BadOption("multiline_strings"));
    if (const auto key = options.text("root_key")) write.rootKey = std::string(*key);
    write.nulls = nulls == "drop" ? toml::Nulls::drop : nulls == "empty_text" ? toml::Nulls::emptyText
        : nulls == "error" ? toml::Nulls::reject : toml::Nulls::dropMembers;
    write.largeIntegers = large == "real" ? toml::LargeIntegers::real
        : large == "text" ? toml::LargeIntegers::text : toml::LargeIntegers::reject;
    auto written = toml::Write(registry::ModelAs<toml::Value>(model), write, Bounded(limits));
    if (!written)
        return registry::EncodeFailure(std::string(toml::ErrorCode(written.error)), std::string(toml::ErrorMessage(written.error)));
    registry::Encoded result;
    result.bytes = std::move(written.bytes);
    if (!written.rootKey.empty()) result.report.push_back({"root_wrapped_in_key", written.rootKey});
    Count(result.report, "nulls_dropped", written.nullsDropped);
    Count(result.report, "nulls_as_empty_text", written.nullsAsText);
    Count(result.report, "bytes_as_base64", written.bytesAsBase64);
    Count(result.report, "timestamps_as_text", written.timestampsAsText);
    Count(result.report, "large_integers_as_real", written.largeIntegersAsReal);
    Count(result.report, "large_integers_as_text", written.largeIntegersAsText);
    Count(result.report, "nan_payloads_dropped", written.nanPayloadsDropped);
    Count(result.report, "tables_moved_after_values", written.tablesReordered);
    if (written.nullsDropped || written.nullsAsText || written.largeIntegersAsReal || written.nanPayloadsDropped)
        result.report.push_back({"lossy_output", "true"});
    return result;
}
void AddSample(registry::Registry& target, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = "toml";
    sample.name = std::move(name);
    for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
    target.addSample(std::move(sample));
}
}

void arken_fmt_toml_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "toml";
    info.name = "TOML";
    info.family = "data";
    info.extensions = {"toml"};
    info.mediaType = "application/toml";
    info.sniff = Sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "toml";
    decoder.model = std::string(registry::kind::data);
    decoder.options = {{"toml_version", "choice:1.0|1.1", "1.0",
        "1.1 also admits line breaks and a trailing comma in inline tables, \\e and \\xHH escapes and times without seconds."}};
    decoder.notes = "All of TOML 1.0.0, or 1.1.0 on request, in UTF-8. Integers must fit 64 bits and floats the double range. "
        "Dates and times become RFC 3339 timestamps. Repeated keys and tables are rejected. Nesting up to 256. Comments are dropped and counted.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "toml";
    encoder.model = std::string(registry::kind::data);
    encoder.options = {
        {"nulls", "choice:drop_members|drop|empty_text|error", "drop_members",
            "TOML has no null: drop null members and reject nulls in arrays, drop both, write empty text, or reject."},
        {"large_integers", "choice:error|real|text", "error", "Integers above 9223372036854775807: reject, or write as a float or text."},
        {"root_key", "text", "", "Key that holds data which is not a table of keys; by default arrays go under 'items' and single values are rejected."},
        {"sort_keys", "boolean", "false", "Order the keys of every table by code point."},
        {"multiline_strings", "boolean", "false", "Write text that holds line breaks as a multi-line string."}};
    encoder.notes = "TOML 1.0.0: plain values first, then [tables] and [[arrays of tables]]; shortest round-trip floats. Null members are dropped, "
        "bytes become base64 text; both are counted. Data that is an array is wrapped in a key.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    AddSample(target, "manifest",
        "# A package manifest\n"
        "title = \"Caf\\u00e9 \\\"1\\\"\"\n"
        "enabled = true\n\n"
        "[package]\n"
        "name = 'demo'\n"
        "version = \"1.2.3\"\n"
        "released = 2026-01-31T12:00:00Z\n"
        "weight = 1.5\n"
        "ports = [8000, 8001, 0x1F90]\n"
        "limits.memory = 1_000_000\n\n"
        "[[dependency]]\n"
        "name = \"alpha\"\n"
        "options = { optional = true, features = [\"a\", \"b\"] }\n\n"
        "[[dependency]]\n"
        "name = \"beta\"\n");
    AddSample(target, "records",
        "[[row]]\nid = 1\nname = \"one\"\n\n[[row]]\nid = 2\nname = \"\"\"\ntwo\nlines\"\"\"\n");
}
