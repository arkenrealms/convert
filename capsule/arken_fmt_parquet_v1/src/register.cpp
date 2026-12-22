#include "arken_fmt_parquet_v1/parquet.hpp"
#include <algorithm>
#include <cstring>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace parquet = arken::fmt::parquet;
#include "samples.inc"

parquet::Limits Bounded(const registry::Limits& limits) {
    parquet::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumMetadataBytes = std::min(bounded.maximumMetadataBytes, limits.maximumSourceBytes);
    bounded.maximumRows = std::min(bounded.maximumRows, limits.maximumItems);
    bounded.maximumCells = std::min(bounded.maximumCells, limits.maximumItems);
    bounded.maximumModelBytes = std::min(bounded.maximumModelBytes, limits.maximumModelBytes);
    bounded.maximumTextBytes = std::min(bounded.maximumTextBytes, limits.maximumModelBytes);
    return bounded;
}
template <std::size_t N> void AddSample(registry::Registry& target, const char* name, const unsigned char (&bytes)[N]) {
    registry::Sample sample;
    sample.format = "parquet";
    sample.name = name;
    sample.bytes.resize(N);
    std::memcpy(sample.bytes.data(), bytes, N);
    target.addSample(std::move(sample));
}
}

void arken_fmt_parquet_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "parquet";
    info.name = "Apache Parquet";
    info.family = "table";
    info.extensions = {"parquet"};
    info.mediaType = "application/vnd.apache.parquet";
    info.sniff = [](registry::Bytes bytes) { // PARE is an encrypted footer, reported as such
        return bytes.size() >= 4 && (!std::memcmp(bytes.data(), "PAR1", 4) || !std::memcmp(bytes.data(), "PARE", 4));
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "parquet";
    decoder.model = std::string(registry::kind::table);
    decoder.options = {{"binary", "choice:auto|text|hex|base64", "auto",
        "How binary columns without a text type are written; auto keeps printable UTF-8 columns as text and writes the rest as hexadecimal."}};
    decoder.notes = "Flat schemas, required and optional columns; data pages V1 and V2; every standard encoding; uncompressed, Snappy and GZIP. "
        "The first row holds the column names; null cells are empty. Lists, maps, structs, repeated columns, encryption and "
        "ZSTD, LZ4, BROTLI or LZO data are rejected.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        parquet::Options settings;
        std::string binary = "auto";
        if (!options.choice("binary", {"auto", "text", "hex", "base64"}, binary))
            return registry::DecodeFailure("invalid_options", "binary must be auto, text, hex or base64.");
        settings.binary = binary == "text" ? parquet::Binary::text : binary == "hex" ? parquet::Binary::hex
            : binary == "base64" ? parquet::Binary::base64 : parquet::Binary::automatic;
        auto decoded = parquet::Decode(source, settings, Bounded(limits));
        if (!decoded) {
            if (decoded.detail.empty()) decoded.detail = std::string(parquet::ErrorMessage(decoded.error));
            return registry::DecodeFailure(std::string(parquet::ErrorCode(decoded.error)), std::move(decoded.detail));
        }
        registry::Decoded result;
        const auto& r = decoded.report;
        result.report = {{"rows", std::to_string(r.rows)}, {"columns", std::to_string(r.columns)}, {"row_groups", std::to_string(r.rowGroups)},
            {"data_pages", std::to_string(r.dataPages)}, {"null_cells", std::to_string(r.nullCells)}};
        if (!r.compression.empty()) result.report.push_back({"compression", r.compression});
        const auto note = [&](const char* name, std::uint64_t value) {
            if (value) result.report.push_back({name, std::to_string(value)});
        };
        note("pages_with_verified_checksum", r.checkedPages);
        note("key_value_metadata_dropped", r.keyValueMetadata);
        note("non_finite_numbers_as_text", r.nonFiniteNumbers);
        note("integers_reduced_to_declared_width", r.wrappedIntegers);
        note("utc_times_wrapped_at_midnight", r.wrappedTimes);
        note("logical_types_ignored", r.ignoredAnnotations);
        note("binary_columns_as_hex", r.hexColumns);
        note("binary_columns_as_base64", r.base64Columns);
        note("time_columns_utc_flag_dropped", r.utcTimeColumns);
        note("int96_timestamp_columns_without_zone", r.int96Columns);
        note("unread_chunk_bytes", r.unreadChunkBytes);
        result.model = registry::MakeModel(registry::kind::table, std::move(decoded.table));
        return result;
    };
    target.addDecoder(std::move(decoder));

    AddSample(target, "plain", plain);
    AddSample(target, "snappy-dictionary", snappy_dictionary);
    AddSample(target, "gzip-v2-delta", gzip_v2_delta);
}
