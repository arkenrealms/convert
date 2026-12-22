#include "arken_fmt_json_v1/json.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace json = arken::fmt::json;
using json::Dialect;

json::Limits Bounded(const registry::Limits& limits) {
    json::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumNodes = limits.maximumItems;
    return bounded;
}
std::string Message(json::Error error, std::uint64_t line = 0, std::uint64_t column = 0) {
    std::string message(json::ErrorMessage(error));
    if (line) message += " (line " + std::to_string(line) + ", column " + std::to_string(column) + ")";
    return message;
}

// ---- Options ------------------------------------------------------------------------------
const std::vector<registry::OptionSpec>& ReadSpecs() {
    static const std::vector<registry::OptionSpec> specs = {
        {"duplicate_keys", "choice:error|first|last", "error", "What to do when an object repeats a member name."},
        {"lone_surrogates", "choice:error|replace", "error", "Reject an escaped half surrogate pair, or replace it with U+FFFD."}};
    return specs;
}
registry::OptionSpec LargeIntegerSpec() {
    return {"large_integers", "choice:real|text|error", "real", "How to hold an integer beyond 64 bits: nearest double, its digits as text, or a failure."};
}
registry::OptionSpec IndentSpec() { return {"indent", "integer:0..8", "2", "Spaces per nesting level; 0 minifies."}; }
const std::vector<registry::OptionSpec>& LineSpecs() {
    static const std::vector<registry::OptionSpec> specs = {
        {"sort_keys", "boolean", "false", "Order object members by name at every level."},
        {"ascii_only", "boolean", "false", "Escape every character outside printable ASCII."}};
    return specs;
}
std::vector<registry::OptionSpec> Join(std::vector<registry::OptionSpec> a, const std::vector<registry::OptionSpec>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
// Each returns the name of the malformed option, or an empty string.
std::string Parse(const registry::Options& options, json::ReadOptions& out) {
    std::string choice = "error";
    if (!options.choice("duplicate_keys", {"error", "first", "last"}, choice)) return "duplicate_keys";
    out.duplicateNames = choice == "first" ? json::DuplicateNames::keepFirst
        : choice == "last" ? json::DuplicateNames::keepLast : json::DuplicateNames::reject;
    choice = "error";
    if (!options.choice("lone_surrogates", {"error", "replace"}, choice)) return "lone_surrogates";
    out.replaceLoneSurrogates = choice == "replace";
    choice = "real";
    if (!options.choice("large_integers", {"real", "text", "error"}, choice)) return "large_integers";
    out.largeIntegers = choice == "text" ? json::LargeIntegers::text
        : choice == "error" ? json::LargeIntegers::reject : json::LargeIntegers::real;
    return {};
}
std::string Parse(const registry::Options& options, json::WriteOptions& out) {
    std::int64_t indent = 2;
    if (!options.integer("indent", 0, 8, indent)) return "indent";
    out.indent = static_cast<std::uint32_t>(indent);
    if (!options.boolean("sort_keys", out.sortKeys)) return "sort_keys";
    if (!options.boolean("ascii_only", out.asciiOnly)) return "ascii_only";
    return {};
}
std::string BadOption(const std::string& name) { return "Option '" + name + "' has an unsupported value."; }

// ---- Reports ------------------------------------------------------------------------------
void Count(registry::Report& report, const char* name, std::uint64_t count) {
    if (count) report.push_back({name, std::to_string(count)});
}
registry::Report Describe(const json::ReadStatistics& read, Dialect dialect, const json::Value& root) {
    registry::Report report = {{"values", std::to_string(read.values)}, {"depth", std::to_string(read.depth)}};
    if (dialect == Dialect::ndjson) report.push_back({"records", std::to_string(root.array.size())});
    if (read.encoding != "utf-8") report.push_back({"source_encoding", std::string(read.encoding)});
    Count(report, "byte_order_mark_dropped", read.byteOrderMark);
    Count(report, "comments_dropped", read.comments);
    Count(report, "duplicate_keys_dropped", read.duplicateNames);
    Count(report, "lone_surrogates_replaced", read.loneSurrogates);
    Count(report, "large_integers_as_real", read.integersAsReal);
    Count(report, "large_integers_as_text", read.integersAsText);
    Count(report, "numbers_rounded_to_double", read.numbersRounded);
    Count(report, "numbers_underflowed_to_zero", read.numbersUnderflowed);
    Count(report, "blank_lines_skipped", read.blankLines);
    return report;
}
void Describe(const json::WriteResult& written, Dialect dialect, registry::Report& report) {
    Count(report, "bytes_as_base64", written.bytesAsBase64);
    Count(report, "timestamps_as_text", written.timestampsAsText);
    Count(report, "non_finite_numbers", written.nonFiniteNumbers);
    if (dialect == Dialect::ndjson) report.push_back({"lines_written", std::to_string(written.records)});
}

// ---- Routes -------------------------------------------------------------------------------
registry::Decoder MakeDecoder(std::string format, Dialect dialect, std::string notes) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(registry::kind::data);
    decoder.options = Join({LargeIntegerSpec()}, ReadSpecs());
    decoder.notes = std::move(notes);
    decoder.run = [dialect](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        json::ReadOptions read;
        read.dialect = dialect;
        if (const auto bad = Parse(options, read); !bad.empty()) return registry::DecodeFailure("invalid_options", BadOption(bad));
        auto parsed = json::Read(source, read, Bounded(limits));
        if (!parsed)
            return registry::DecodeFailure(std::string(json::ErrorCode(parsed.error)), Message(parsed.error, parsed.line, parsed.column));
        registry::Decoded result;
        result.report = Describe(parsed.statistics, dialect, parsed.value);
        result.model = registry::MakeModel(registry::kind::data, std::move(parsed.value));
        return result;
    };
    return decoder;
}
registry::Encoded Encode(const json::Value& value, const json::WriteOptions& write, const registry::Limits& limits) {
    auto written = json::Write(value, write, Bounded(limits));
    if (!written) return registry::EncodeFailure(std::string(json::ErrorCode(written.error)), Message(written.error));
    registry::Encoded result;
    Describe(written, write.dialect, result.report);
    result.bytes = std::move(written.bytes);
    return result;
}
registry::Encoder MakeEncoder(std::string format, Dialect dialect, std::string notes) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(registry::kind::data);
    encoder.options = dialect == Dialect::ndjson ? LineSpecs() : Join({IndentSpec()}, LineSpecs());
    encoder.notes = std::move(notes);
    encoder.run = [dialect](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        json::WriteOptions write;
        write.dialect = dialect;
        if (const auto bad = Parse(options, write); !bad.empty()) return registry::EncodeFailure("invalid_options", BadOption(bad));
        return Encode(registry::ModelAs<json::Value>(model), write, limits);
    };
    return encoder;
}
registry::Transcoder MakeFormatter() {
    registry::Transcoder transcoder;
    transcoder.from = transcoder.to = "json";
    transcoder.options = Join(Join({IndentSpec()}, LineSpecs()), ReadSpecs());
    transcoder.options.push_back({"numbers", "choice:preserve|normalize", "preserve",
        "Keep every number as written, or rewrite it as an exact 64-bit integer or the shortest double."});
    transcoder.notes = "Pretty-prints, minifies or normalises strict RFC 8259 JSON without going through a table. Member order, "
        "and by default every number literal, are kept; escapes are rewritten in their shortest form.";
    transcoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        json::ReadOptions read;
        json::WriteOptions write;
        std::string numbers = "preserve";
        auto bad = Parse(options, read);
        if (bad.empty()) bad = Parse(options, write);
        if (bad.empty() && !options.choice("numbers", {"preserve", "normalize"}, numbers)) bad = "numbers";
        if (!bad.empty()) return registry::EncodeFailure("invalid_options", BadOption(bad));
        read.literalNumbers = write.literalNumbers = numbers == "preserve";
        const auto parsed = json::Read(source, read, Bounded(limits));
        if (!parsed)
            return registry::EncodeFailure(std::string(json::ErrorCode(parsed.error)), Message(parsed.error, parsed.line, parsed.column));
        auto result = Encode(parsed.value, write, limits);
        if (result) {
            auto report = Describe(parsed.statistics, Dialect::json, parsed.value);
            result.report.insert(result.report.begin(), report.begin(), report.end());
        }
        return result;
    };
    return transcoder;
}

// ---- Detection ----------------------------------------------------------------------------
// The relaxed dialects have no signature: only a complete parse tells them from other text.
constexpr std::size_t kSniffBytes = 1024 * 1024;
bool Reads(registry::Bytes bytes, Dialect dialect) {
    json::ReadOptions options;
    options.dialect = dialect;
    options.duplicateNames = json::DuplicateNames::keepLast;
    options.replaceLoneSurrogates = true;
    json::Limits limits;
    limits.maximumNodes = 200'000;
    limits.maximumModelBytes = 64ull * 1024 * 1024;
    return bool(json::Read(bytes, options, limits));
}
bool SniffLines(registry::Bytes bytes) {
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), std::min(bytes.size(), kSniffBytes));
    const auto newline = text.find('\n');
    if (newline == std::string_view::npos) return false;
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos || first > newline || (text[first] != '{' && text[first] != '[')) return false;
    // A second record tells it from a one-line JSON file.
    const auto second = text.find_first_not_of(" \t\r\n", newline);
    if (second == std::string_view::npos || (text[second] != '{' && text[second] != '[')) return false;
    return Reads(bytes.first(newline), Dialect::json);
}
void AddFormat(registry::Registry& target, std::string id, std::string name, std::vector<std::string> extensions,
               std::string mediaType, std::function<bool(registry::Bytes)> sniff) {
    registry::FormatInfo info;
    info.id = std::move(id);
    info.name = std::move(name);
    info.family = "data";
    info.extensions = std::move(extensions);
    info.mediaType = std::move(mediaType);
    info.sniff = std::move(sniff);
    target.addFormat(std::move(info));
}
void AddSample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
    target.addSample(std::move(sample));
}
}

void arken_fmt_json_register(registry::Registry& target) {
    // The json format itself belongs to the built-in table owner; these add routes to it.
    target.addTranscoder(MakeFormatter());
    target.addDecoder(MakeDecoder("json", Dialect::json,
        "Strict RFC 8259 JSON in UTF-8, or UTF-16/32 with a byte order mark. Nesting up to 256. 64-bit integers stay exact, "
        "other numbers become doubles; numbers beyond the double range and repeated member names are rejected."));
    target.addEncoder(MakeEncoder("json", Dialect::json,
        "UTF-8 JSON with shortest round-trip numbers. Bytes become base64 text and timestamps text, both counted; "
        "NaN and infinities are rejected."));

    AddFormat(target, "json5", "JSON5", {"json5"}, "application/json5", [](registry::Bytes bytes) {
        return bytes.size() <= kSniffBytes && !Reads(bytes, Dialect::jsonc) && Reads(bytes, Dialect::json5);
    });
    target.addDecoder(MakeDecoder("json5", Dialect::json5,
        "JSON5 1.0.0: comments, trailing commas, unquoted and single-quoted names, every string escape and line continuation, "
        "hexadecimal, signed and abbreviated numbers, NaN and infinities. Comments are dropped and counted."));
    target.addEncoder(MakeEncoder("json5", Dialect::json5,
        "Plain JSON, which is valid JSON5; NaN and infinities use the JSON5 literals. Bytes become base64 text and timestamps text."));

    AddFormat(target, "jsonc", "JSON with comments", {"jsonc"}, "application/jsonc", [](registry::Bytes bytes) {
        return bytes.size() <= kSniffBytes && !Reads(bytes, Dialect::json) && Reads(bytes, Dialect::jsonc);
    });
    target.addDecoder(MakeDecoder("jsonc", Dialect::jsonc,
        "JSON with // and /* */ comments and one trailing comma per array or object; otherwise strict RFC 8259. Comments are dropped and counted."));
    target.addEncoder(MakeEncoder("jsonc", Dialect::jsonc,
        "Plain JSON, which is valid JSONC. Bytes become base64 text and timestamps text; NaN and infinities are rejected."));

    AddFormat(target, "ndjson", "Newline-delimited JSON", {"ndjson", "jsonl"}, "application/x-ndjson", SniffLines);
    target.addDecoder(MakeDecoder("ndjson", Dialect::ndjson,
        "One strict JSON value per line (LF or CR LF), read as an array. Blank lines are skipped and counted; a value may not span lines."));
    target.addEncoder(MakeEncoder("ndjson", Dialect::ndjson,
        "One minified JSON value per line for each element of an array; any other value becomes a single line. "
        "An empty array has no lines and is rejected. Bytes become base64 text and timestamps text."));

    AddSample(target, "json", "values", "{\"name\":\"caf\\u00e9\",\"n\":[1,-2.5,1e3,18446744073709551615],\"ok\":true,\"none\":null}");
    AddSample(target, "json5", "readme", "// comment\n{unquoted: 'single', hex: 0xFF, half: .5, plus: +1, list: [1, 2,],}\n");
    AddSample(target, "jsonc", "settings", "{\n  // comment\n  \"editor.tabSize\": 4, /* block */\n  \"files\": [\"a\", \"b\",],\n}\n");
    AddSample(target, "ndjson", "records", "{\"id\":1,\"tag\":\"a\"}\n{\"id\":2,\"tag\":\"b\"}\n");
}
