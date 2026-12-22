#include "arken_fmt_dbf_v1/dbf.hpp"
#include <algorithm>
#include <cstdio>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace dbf = arken::fmt::dbf;
dbf::Limits Bounded(const registry::Limits& limits) {
    dbf::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumCells = limits.maximumItems;
    return bounded;
}
std::string Choices(bool writable) {
    std::string type = "choice:auto";
    for (const auto name : dbf::CodePageNames(writable)) type += '|' + std::string(name);
    return type;
}
bool Choice(const registry::Options& options, std::string_view name, bool writable, std::string& out) {
    const auto value = options.text(name);
    if (!value) return true;
    const auto names = dbf::CodePageNames(writable);
    if (*value != "auto" && std::find(names.begin(), names.end(), *value) == names.end()) return false;
    out = std::string(*value);
    return true;
}
bool Date(const registry::Options& options, dbf::EncodeOptions& out) {
    const auto value = options.text("last_update");
    if (!value) return true;
    if (value->size() != 10 || (*value)[4] != '-' || (*value)[7] != '-') return false;
    std::uint32_t part[3] = {};
    for (std::size_t i = 0, p = 0; i < 10; ++i) {
        const char c = (*value)[i];
        if (i == 4 || i == 7) { ++p; continue; }
        if (c < '0' || c > '9') return false;
        part[p] = part[p] * 10 + static_cast<std::uint32_t>(c - '0');
    }
    out.year = part[0]; out.month = part[1]; out.day = part[2];
    return true; // the encoder checks the calendar and the year range
}
std::string Number(std::uint64_t value) { return std::to_string(value); }
std::string Flag(bool value) { return value ? "true" : "false"; }
registry::Decoded Read(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    dbf::DecodeOptions settings;
    if (!Choice(options, "encoding", false, settings.encoding))
        return registry::DecodeFailure("invalid_options", "encoding must be auto, utf-8 or one of the listed code pages.");
    if (!options.boolean("include_deleted", settings.includeDeleted) || !options.boolean("header", settings.header))
        return registry::DecodeFailure("invalid_options", "include_deleted and header must be true or false.");
    auto decoded = dbf::Decode(source, settings, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(dbf::ErrorCode(decoded.error)), std::string(dbf::ErrorMessage(decoded.error)));
    const auto& r = decoded.report;
    char version[8];
    std::snprintf(version, sizeof version, "0x%02x", static_cast<unsigned>(r.version));
    registry::Decoded result;
    result.report = {{"dbf_version", version}, {"records", Number(r.records)}, {"columns", Number(r.columns)},
        {"deleted_records", Number(r.deletedRecords)}, {"deleted_records_included", Flag(settings.includeDeleted)},
        {"encoding", r.encoding}, {"encoding_source", r.encodingSource},
        {"memo_fields", Number(r.memoFields)}, {"memo_values_blank", Number(r.memoValuesBlank)}};
    if (!r.lastUpdate.empty()) result.report.push_back({"last_update", r.lastUpdate});
    const auto some = [&](const char* name, std::uint64_t count) {
        if (count) result.report.push_back({name, Number(count)});
    };
    some("null_values", r.nullValues);
    some("overflow_values_blank", r.overflowValues);
    some("invalid_values_as_text", r.invalidValues);
    some("replaced_characters", r.replacedCharacters);
    some("bytes_after_nul_dropped", r.bytesAfterNul);
    some("binary_values_as_hex", r.hexValues);
    some("system_fields_skipped", r.systemFields);
    some("record_padding_bytes", r.recordPaddingBytes);
    some("nul_record_flags", r.nulRecordFlags);
    some("trailing_bytes_ignored", r.trailingBytes);
    if (!r.endMarker) result.report.push_back({"end_marker_missing", "true"});
    if (!r.headerTerminator) result.report.push_back({"header_terminator_missing", "true"});
    if (r.incompleteTransaction) result.report.push_back({"incomplete_transaction", "true"});
    result.model = registry::MakeModel(registry::kind::table, std::move(decoded.table));
    return result;
}
registry::Encoded Write(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    dbf::EncodeOptions settings;
    if (!Choice(options, "code_page", true, settings.codePage))
        return registry::EncodeFailure("invalid_options", "code_page must be auto, utf-8 or one of the listed code pages.");
    if (!options.boolean("header", settings.header)) return registry::EncodeFailure("invalid_options", "header must be true or false.");
    if (!Date(options, settings)) return registry::EncodeFailure("invalid_options", "last_update must be a date such as 2024-01-31.");
    auto encoded = dbf::Encode(registry::ModelAs<dbf::Table>(model), settings, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(dbf::ErrorCode(encoded.error)), std::string(dbf::ErrorMessage(encoded.error)));
    const auto& r = encoded.report;
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"dbf_code_page", r.codePage}, {"records_written", Number(r.records)},
        {"character_fields", Number(r.characterFields)}, {"numeric_fields", Number(r.numericFields)},
        {"logical_fields", Number(r.logicalFields)}, {"date_fields", Number(r.dateFields)},
        {"mixed_columns_as_text", Number(r.mixedColumnsAsText)}, {"numeric_columns_as_text", Number(r.numericColumnsAsText)},
        {"truncated_values", Number(r.truncatedValues)}, {"trailing_blanks_lost", Number(r.trailingBlanks)},
        {"nul_characters_replaced", Number(r.replacedNulCharacters)}, {"renamed_fields", Number(r.renamedFields)}};
    return result;
}
template <std::size_t Size> void Append(std::vector<std::byte>& out, const char (&text)[Size]) {
    for (std::size_t i = 0; i + 1 < Size; ++i) out.push_back(static_cast<std::byte>(text[i]));
}
void Zero(std::vector<std::byte>& out, std::size_t count) { out.insert(out.end(), count, std::byte{0}); }
void Descriptor(std::vector<std::byte>& out, std::string_view name, char type, unsigned length, unsigned decimals) {
    for (std::size_t i = 0; i < 11; ++i) out.push_back(i < name.size() ? static_cast<std::byte>(name[i]) : std::byte{0});
    out.push_back(static_cast<std::byte>(type));
    Zero(out, 4);
    out.push_back(static_cast<std::byte>(length)); out.push_back(static_cast<std::byte>(decimals));
    Zero(out, 14);
}
}

void arken_fmt_dbf_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "dbf"; info.name = "dBASE table"; info.family = "table";
    info.extensions = {"dbf"}; info.mediaType = "application/x-dbf";
    info.sniff = [](registry::Bytes bytes) { return dbf::LooksLikeDbf(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "dbf"; decoder.model = std::string(registry::kind::table);
    decoder.options = {
        {"encoding", Choices(false), "auto", "Text encoding. auto uses the file's language driver; without one, UTF-8 when all text is valid UTF-8, else cp1252."},
        {"include_deleted", "boolean", "false", "Also read records marked as deleted."},
        {"header", "boolean", "true", "Put the field names in the first row (reading) and take them from the first row (writing)."}};
    decoder.notes = "dBASE II, III, IV, V and 7, FoxPro and Visual FoxPro. Field types C, N, F, L, D, I, Y, T, B, O, V, Q and autoincrement; "
        "dates become ISO 8601. Memo and OLE fields live in a separate file, so their cells are blank and counted. Deleted records are skipped and counted. "
        "Encrypted files, East Asian code pages with non-ASCII text, dBASE 7 timestamps and MiraMon extended files are rejected.";
    decoder.run = Read;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "dbf"; encoder.model = std::string(registry::kind::table);
    encoder.options = {
        {"code_page", Choices(true), "auto", "Text encoding written; auto is cp1252 when it holds all text, else utf-8. Characters outside an explicit code page are an error."},
        {"header", "boolean", "true", "Put the field names in the first row (reading) and take them from the first row (writing)."},
        {"last_update", "text", "1980-01-01", "Date stored in the file header, 1900-01-01 to 2155-12-31; never the current date."}};
    encoder.notes = "dBASE III without memo. Each column becomes L, D, N (up to 20 characters, 18 decimals) or C from its cells; mixed columns become C. "
        "Text is cut at 254 bytes and names at 10 bytes, both counted. Up to 255 columns.";
    encoder.lossy = true;
    encoder.run = Write;
    target.addEncoder(std::move(encoder));

    {
        // dBASE III, cp850: one field of each written type and a deleted record.
        registry::Sample sample;
        sample.format = "dbf"; sample.name = "dbase3";
        auto& out = sample.bytes;
        Append(out, "\x03\x7c\x01\x1f\x03\x00\x00\x00\xa1\x00\x18\x00");
        Zero(out, 17); Append(out, "\x02"); Zero(out, 2);
        Descriptor(out, "NAME", 'C', 8, 0); Descriptor(out, "AMOUNT", 'N', 6, 2);
        Descriptor(out, "ACTIVE", 'L', 1, 0); Descriptor(out, "SINCE", 'D', 8, 0);
        Append(out, "\x0d");
        Append(out, " Zo\x89     " " 12.50" "T" "20240131");
        Append(out, "*Gone    " "  0.00" "F" "19991231");
        Append(out, " Bob     " " -3.25" "?" "        ");
        Append(out, "\x1a");
        target.addSample(std::move(sample));
    }
    {
        // Visual FoxPro: integer, currency, date-time, double and memo fields.
        registry::Sample sample;
        sample.format = "dbf"; sample.name = "visual-foxpro";
        auto& out = sample.bytes;
        Append(out, "\x30\x18\x01\x1f\x01\x00\x00\x00\xc8\x01\x21\x00");
        Zero(out, 17); Append(out, "\x03"); Zero(out, 2);
        Descriptor(out, "ID", 'I', 4, 0); Descriptor(out, "PRICE", 'Y', 8, 4); Descriptor(out, "WHEN", 'T', 8, 0);
        Descriptor(out, "RATIO", 'B', 8, 2); Descriptor(out, "NOTE", 'M', 4, 0);
        Append(out, "\x0d"); Zero(out, 263);
        Append(out, " \xff\xff\xff\xff" "\x39\x30\x00\x00\x00\x00\x00\x00" "\x8c\x3d\x25\x00\x00\x2e\x93\x02"
            "\x00\x00\x00\x00\x00\x00\xf8\x3f" "\x08\x00\x00\x00");
        Append(out, "\x1a");
        target.addSample(std::move(sample));
    }
}
