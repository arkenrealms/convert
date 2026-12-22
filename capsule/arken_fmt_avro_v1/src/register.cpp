#include "arken_fmt_avro_v1/avro.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace avro = arken::fmt::avro;
avro::Limits Bounded(const registry::Limits& limits) {
    avro::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems;
    bounded.maximumBlockBytes = std::min(bounded.maximumBlockBytes, limits.maximumModelBytes);
    return bounded;
}
registry::Decoded Refuse(avro::Error error, const std::string& detail) {
    std::string message(avro::ErrorMessage(error));
    if (!detail.empty()) {
        message.pop_back(); // the full stop
        message += ": " + detail + ".";
    }
    return registry::DecodeFailure(std::string(avro::ErrorCode(error)), std::move(message));
}
registry::Report Describe(const avro::Info& info) {
    registry::Report report = {{"schema_name", info.schemaName}, {"codec", info.codec},
        {"blocks", std::to_string(info.blocks)}, {"records", std::to_string(info.records)}};
    const auto count = [&](const char* name, std::uint64_t value) {
        if (value) report.push_back({name, std::to_string(value)});
    };
    count("columns", info.columns);
    count("flattened_fields", info.flattenedFields);
    count("binary_cells_base64", info.binaryCells);
    count("metadata_entries_dropped", info.metadataDropped);
    count("union_branch_names_dropped", info.unionBranchesDropped);
    count("logical_types_ignored", info.logicalTypesIgnored);
    count("dates_out_of_range_kept_as_integers", info.datesOutOfRange);
    count("decimals_over_precision", info.decimalsOverPrecision);
    count("nonstandard_schema_names", info.nonstandardNames);
    return report;
}

// ---- Samples: assembled here with a fixed sync marker, uncompressed.
using Buffer = std::vector<std::byte>;
void PutLong(Buffer& out, std::int64_t value) {
    auto v = (static_cast<std::uint64_t>(value) << 1) ^ (value < 0 ? ~std::uint64_t(0) : 0);
    for (; v >= 0x80; v >>= 7) out.push_back(std::byte((v & 0x7f) | 0x80));
    out.push_back(std::byte(v));
}
void PutText(Buffer& out, std::string_view text) {
    PutLong(out, static_cast<std::int64_t>(text.size()));
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
}
void PutSync(Buffer& out) {
    for (const char c : std::string_view("arken-avro-sync!")) out.push_back(static_cast<std::byte>(c));
}
registry::Sample File(std::string name, std::string_view schema, std::int64_t records, const Buffer& body) {
    registry::Sample sample;
    sample.format = "avro";
    sample.name = std::move(name);
    auto& out = sample.bytes;
    for (const unsigned char c : {0x4f, 0x62, 0x6a, 0x01}) out.push_back(std::byte{c});
    PutLong(out, 2);
    PutText(out, "avro.schema");
    PutText(out, schema);
    PutText(out, "avro.codec");
    PutText(out, "null");
    PutLong(out, 0);
    PutSync(out);
    PutLong(out, records);
    PutLong(out, static_cast<std::int64_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    PutSync(out);
    return sample;
}
registry::Sample FlatSample() {
    Buffer body;
    PutText(body, "Ada"); PutLong(body, 1); PutLong(body, 36); PutLong(body, 0); body.push_back(std::byte{1});
    PutText(body, "Grace"); PutLong(body, 0); PutLong(body, 19'723); body.push_back(std::byte{0});
    return File("flat-records", R"({"type":"record","name":"Person","namespace":"org.example","fields":[)"
        R"({"name":"name","type":"string"},{"name":"age","type":["null","int"]},)"
        R"({"name":"joined","type":{"type":"int","logicalType":"date"}},{"name":"active","type":"boolean"}]})", 2, body);
}
registry::Sample NestedSample() {
    Buffer body;
    PutLong(body, 7); PutText(body, "Oslo"); PutLong(body, 1);
    return File("nested-record", R"({"type":"record","name":"Place","fields":[{"name":"id","type":"long"},)"
        R"({"name":"city","type":{"type":"record","name":"City","fields":[{"name":"name","type":"string"},)"
        R"({"name":"size","type":{"type":"enum","name":"Size","symbols":["SMALL","LARGE"]}}]}}]})", 1, body);
}
}

void arken_fmt_avro_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "avro"; info.name = "Apache Avro object container"; info.family = "data";
    info.extensions = {"avro"}; info.mediaType = "application/avro";
    info.sniff = [](registry::Bytes bytes) {
        return bytes.size() >= 4 && bytes[0] == std::byte{'O'} && bytes[1] == std::byte{'b'}
            && bytes[2] == std::byte{'j'} && bytes[3] == std::byte{1};
    };
    target.addFormat(std::move(info));

    registry::Decoder data;
    data.format = "avro"; data.model = std::string(registry::kind::data);
    data.notes = "Container version 1 with null, deflate or snappy blocks; every schema type and the standard logical types, "
        "as an array of the file's values. bzip2, xz and zstandard blocks are rejected.";
    data.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        auto decoded = avro::Decode(source, Bounded(limits));
        if (!decoded) return Refuse(decoded.error, decoded.detail);
        registry::Decoded result;
        result.report = Describe(decoded.info);
        result.model = registry::MakeModel(registry::kind::data, std::move(decoded.value));
        return result;
    };
    target.addDecoder(std::move(data));

    registry::Decoder table;
    table.format = "avro"; table.model = std::string(registry::kind::table);
    table.options = {{"flatten", "boolean", "false", "Expand record fields one level deep into columns named outer.inner."}};
    table.notes = "Records whose fields are scalars or unions of scalars and null; one row per record under a header row. "
        "Arrays, maps and deeper records are rejected as nested_schema.";
    table.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        avro::TableOptions selected;
        if (!options.boolean("flatten", selected.flatten))
            return registry::DecodeFailure("invalid_options", "Option 'flatten' must be true or false.");
        auto decoded = avro::DecodeTable(source, selected, Bounded(limits));
        if (!decoded) return Refuse(decoded.error, decoded.detail);
        registry::Decoded result;
        result.report = Describe(decoded.info);
        result.model = registry::MakeModel(registry::kind::table, std::move(decoded.table));
        return result;
    };
    target.addDecoder(std::move(table));

    target.addSample(FlatSample());
    target.addSample(NestedSample());
}
