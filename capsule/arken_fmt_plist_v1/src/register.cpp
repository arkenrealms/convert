#include "arken_fmt_plist_v1/plist.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace plist = arken::fmt::plist;

plist::Limits Bounded(const registry::Limits& limits) {
    plist::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumNodes = limits.maximumItems;
    return bounded;
}
std::string BadOption(const char* name) { return "Option '" + std::string(name) + "' has an unsupported value."; }
void Count(registry::Report& report, const char* name, std::uint64_t count) {
    if (count) report.push_back({name, std::to_string(count)});
}

registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    plist::ReadOptions read;
    std::string choice = "error";
    if (!options.choice("duplicate_keys", {"error", "first", "last"}, choice))
        return registry::DecodeFailure("invalid_options", BadOption("duplicate_keys"));
    if (choice != "error") read.duplicateNames = choice == "first" ? plist::DuplicateNames::keepFirst : plist::DuplicateNames::keepLast;
    choice = "error";
    if (!options.choice("lone_surrogates", {"error", "replace"}, choice))
        return registry::DecodeFailure("invalid_options", BadOption("lone_surrogates"));
    read.replaceLoneSurrogates = choice == "replace";

    auto parsed = plist::Read(source, read, Bounded(limits));
    if (!parsed) {
        std::string message(plist::ErrorMessage(parsed.error));
        if (parsed.line) message += " (line " + std::to_string(parsed.line) + ", column " + std::to_string(parsed.column) + ")";
        else if (parsed.offset) message += " (byte offset " + std::to_string(*parsed.offset) + ")";
        return registry::DecodeFailure(std::string(plist::ErrorCode(parsed.error)), std::move(message));
    }
    const auto& s = parsed.statistics;
    registry::Decoded result;
    auto& report = result.report;
    report.push_back({"source_flavour", s.flavour == plist::Flavour::xml ? "xml" : "binary"});
    if (!s.encoding.empty()) report.push_back({"source_encoding", std::string(s.encoding)});
    report.push_back({"values", std::to_string(s.values)});
    report.push_back({"depth", std::to_string(s.depth)});
    Count(report, "duplicate_keys_dropped", s.duplicateNames);
    Count(report, "comments_dropped", s.comments);
    Count(report, "processing_instructions_dropped", s.instructions);
    Count(report, "attributes_dropped", s.attributes);
    if (s.internalSubset) report.push_back({"internal_dtd_ignored", "true"});
    Count(report, "control_characters_read", s.controlCharacters);
    Count(report, "numbers_rounded_to_double", s.realsRounded);
    Count(report, "numbers_underflowed_to_zero", s.realsUnderflowed);
    Count(report, "base64_padding_repaired", s.paddingRepaired);
    Count(report, "dates_completed", s.datesCompleted);
    Count(report, "dates_rounded", s.datesRounded);
    Count(report, "sets_as_arrays", s.sets);
    Count(report, "uids_as_objects", s.uids);
    Count(report, "utf8_in_ascii_strings", s.mislabelledStrings);
    Count(report, "lone_surrogates_replaced", s.loneSurrogates);
    Count(report, "unreferenced_objects_dropped", s.unreferencedObjects);
    result.model = registry::MakeModel(registry::kind::data, std::move(parsed.value));
    return result;
}

registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    plist::WriteOptions write;
    std::string choice = "xml";
    if (!options.choice("format", {"xml", "binary"}, choice)) return registry::EncodeFailure("invalid_options", BadOption("format"));
    write.flavour = choice == "binary" ? plist::Flavour::binary : plist::Flavour::xml;
    choice = "keep";
    if (!options.choice("null_values", {"keep", "omit", "empty_string"}, choice))
        return registry::EncodeFailure("invalid_options", BadOption("null_values"));
    write.nullValues = choice == "omit" ? plist::NullValues::omit : choice == "keep" ? plist::NullValues::keep : plist::NullValues::emptyText;
    choice = "error";
    if (!options.choice("control_characters", {"error", "raw"}, choice))
        return registry::EncodeFailure("invalid_options", BadOption("control_characters"));
    write.rawControlCharacters = choice == "raw";
    if (!options.boolean("sort_keys", write.sortKeys)) return registry::EncodeFailure("invalid_options", BadOption("sort_keys"));

    auto written = plist::Write(registry::ModelAs<plist::Value>(model), write, Bounded(limits));
    if (!written)
        return registry::EncodeFailure(std::string(plist::ErrorCode(written.error)), std::string(plist::ErrorMessage(written.error)));
    registry::Encoded result;
    result.bytes = std::move(written.bytes);
    auto& report = result.report;
    report.push_back({"output_flavour", write.flavour == plist::Flavour::xml ? "xml" : "binary"});
    Count(report, "objects_written", written.objects);
    Count(report, "uids_written", written.uids);
    Count(report, "nulls_omitted", written.nullsOmitted);
    Count(report, "nulls_as_empty_string", written.nullsAsText);
    Count(report, "date_fractions_dropped", written.dateFractions);
    Count(report, "dates_rounded", written.datesRounded);
    Count(report, "dates_assumed_utc", written.datesAssumedUtc);
    Count(report, "timestamps_as_text", written.timestampsAsText);
    Count(report, "control_characters_written", written.controlCharacters);
    if (written.nullsOmitted || written.nullsAsText || written.dateFractions || written.datesRounded || written.datesAssumedUtc
        || written.timestampsAsText) report.push_back({"lossy_output", "true"});
    return result;
}

void AddSample(registry::Registry& target, const char* name, std::string_view bytes) {
    registry::Sample sample;
    sample.format = "plist";
    sample.name = name;
    for (const char c : bytes) sample.bytes.push_back(std::byte(static_cast<unsigned char>(c)));
    target.addSample(std::move(sample));
}
}

void arken_fmt_plist_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "plist";
    info.name = "Apple property list";
    info.family = "data";
    info.extensions = {"plist"};
    info.mediaType = "application/x-plist";
    info.sniff = plist::Sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "plist";
    decoder.model = std::string(registry::kind::data);
    decoder.options = {
        {"duplicate_keys", "choice:error|first|last", "error", "What to do when a dictionary repeats a key."},
        {"lone_surrogates", "choice:error|replace", "error", "Reject half a surrogate pair in a binary UTF-16 string, or replace it with U+FFFD."}};
    decoder.notes = "XML (UTF-8, UTF-16, UTF-32, US-ASCII, ISO-8859-1) and binary (bplist00) property lists, detected from the content. "
        "UIDs become {\"CF$UID\": n}, sets become arrays. The DOCTYPE is never processed. Integers beyond 64 bits, dates outside "
        "the years 0000-9999, cyclic binary references and OpenStep text or JSON property lists are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "plist";
    encoder.model = std::string(registry::kind::data);
    encoder.options = {
        {"format", "choice:xml|binary", "xml", "Write an XML or a binary (bplist00) property list."},
        {"null_values", "choice:keep|omit|empty_string", "keep", "Nulls: keep (binary only; XML has none and fails), leave out, or write an empty string."},
        {"control_characters", "choice:error|raw", "error", "XML only: reject control characters in strings, or write them unescaped as Apple's writer does."},
        {"sort_keys", "boolean", "false", "Order dictionary keys by code point at every level."}};
    encoder.notes = "XML in the layout of Apple's tools, or bplist00 with equal scalars stored once. {\"CF$UID\": n} becomes a UID in "
        "binary output. XML dates have whole seconds; dropped fractions are reported.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    AddSample(target, "xml",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n\t<key>Name</key>\n\t<string>caf\xc3\xa9 &amp; co</string>\n\t<key>Count</key>\n"
        "\t<integer>42</integer>\n\t<key>Ratio</key>\n\t<real>0.5</real>\n\t<key>Enabled</key>\n\t<true/>\n\t<key>Created</key>\n"
        "\t<date>2026-01-31T12:00:00Z</date>\n\t<key>Blob</key>\n\t<data>\n\tAAEC\n\t</data>\n\t<key>Items</key>\n\t<array>\n"
        "\t\t<string>a</string>\n\t\t<false/>\n\t</array>\n</dict>\n</plist>\n");
    // {"a": [1, True, 0.5], "b": "\u00e9"}
    using namespace std::string_view_literals;
    AddSample(target, "binary",
        "bplist00"
        "\xd2\x01\x02\x03\x07" "Qa" "Qb" "\xa3\x04\x05\x06" "\x10\x01" "\x09" "\x23\x3f\xe0\0\0\0\0\0\0" "\x61\0\xe9"
        "\x08\x0d\x0f\x11\x15\x17\x18\x21"
        "\0\0\0\0\0\0\x01\x01" "\0\0\0\0\0\0\0\x08" "\0\0\0\0\0\0\0\0" "\0\0\0\0\0\0\0\x24"sv);
}
