#include "detail.hpp"
#include <algorithm>
#include <new>

namespace arken::fmt::parquet {
namespace detail {
void Raise(Error error, std::string text) { throw Stop{error, std::move(text)}; }

namespace {
// A column name that is safe inside a message: short, valid UTF-8, no controls.
std::string Label(std::string_view name) {
    std::string out;
    for (const auto c : name.substr(0, 64)) out += static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == '\'' ? '?' : c;
    const auto bytes = [&] { return Bytes(reinterpret_cast<const std::uint8_t*>(out.data()), out.size()); };
    for (int i = 0; i < 4 && !ValidUtf8(bytes()); ++i) out.pop_back(); // a sequence cut at 64 bytes
    if (!ValidUtf8(bytes()))
        for (auto& c : out)
            if (static_cast<unsigned char>(c) >= 0x80) c = '?';
    if (out.size() < name.size()) out += "...";
    return out;
}

Annotation FromConverted(const SchemaElement& element) {
    Annotation out;
    const auto set = [&](Logical kind, unsigned fraction = 0) {
        out.kind = kind;
        out.fraction = fraction;
        out.utc = fraction != 0; // the converted types are defined as UTC-adjusted
    };
    const auto integer = [&](unsigned bits, bool isSigned) {
        out.kind = Logical::integer;
        out.bits = bits;
        out.isSigned = isSigned;
    };
    if (!element.converted) return out;
    switch (*element.converted) {
        case 0: case 4: set(Logical::string); break; // UTF8, ENUM
        case 5:
            set(Logical::decimal);
            out.scale = element.scale.value_or(0);
            out.precision = element.precision.value_or(0);
            break;
        case 6: set(Logical::date); break;
        case 7: set(Logical::time, 3); break;
        case 8: set(Logical::time, 6); break;
        case 9: set(Logical::timestamp, 3); break;
        case 10: set(Logical::timestamp, 6); break;
        case 11: case 12: case 13: case 14: integer(8u << (*element.converted - 11), false); break;
        case 15: case 16: case 17: case 18: integer(8u << (*element.converted - 15), true); break;
        case 19: set(Logical::json); break;
        case 20: set(Logical::binary); break; // BSON
        case 21: set(Logical::interval); break;
        default: set(Logical::ignored); break;
    }
    return out;
}
bool Fits(const Annotation& a, Physical type, std::size_t length) {
    switch (a.kind) {
        case Logical::none: case Logical::ignored: return true;
        case Logical::string: case Logical::json: case Logical::binary: return type == Physical::byte_array;
        case Logical::decimal: return type == Physical::int32 || type == Physical::int64 || type == Physical::byte_array || type == Physical::fixed;
        case Logical::date: return type == Physical::int32;
        case Logical::time: return type == (a.fraction == 3 ? Physical::int32 : Physical::int64);
        case Logical::timestamp: return type == Physical::int64 || (type == Physical::fixed && length == 12);
        case Logical::integer: return type == (a.bits == 64 ? Physical::int64 : Physical::int32);
        case Logical::uuid: return type == Physical::fixed && length == 16;
        case Logical::float16: return type == Physical::fixed && length == 2;
        case Logical::interval: return type == Physical::fixed && length == 12;
    }
    return false;
}

std::vector<Column> FlatColumns(const FileMetadata& file, const Options& options, const Limits& limits, ReadReport& report) {
    const auto& schema = file.schema;
    if (schema.empty()) Raise(Error::malformed_metadata);
    const auto children = schema[0].children.value_or(0);
    if (children < 0) Raise(Error::invalid_schema);
    if (children == 0) Raise(schema.size() == 1 ? Error::no_columns : Error::invalid_schema);
    const auto count = static_cast<std::size_t>(children);
    if (count >= schema.size()) Raise(Error::invalid_schema);
    if (count > limits.maximumColumns) Raise(Error::column_limit);
    std::vector<Column> columns;
    columns.reserve(count);
    for (std::size_t i = 1; i <= count; ++i) {
        const auto& element = schema[i];
        Column column;
        column.name = element.name;
        column.label = Label(element.name);
        if (!ValidUtf8(Bytes(reinterpret_cast<const std::uint8_t*>(element.name.data()), element.name.size())))
            Raise(Error::invalid_schema, "Column " + std::to_string(i) + " has a name that is not UTF-8.");
        if (element.name.size() > limits.maximumCellBytes) Raise(Error::cell_size_limit);
        const auto nested = [&](const char* what) {
            Raise(Error::nested_schema, "Column '" + column.label + "' is " + what + "; only flat columns can be converted to a table.");
        };
        const auto repetition = element.repetition.value_or(-1);
        if (element.children.value_or(0) > 0) nested(repetition == 2 ? "a repeated group" : "nested (a list, map or struct)");
        if (repetition == 2) nested("repeated");
        if (repetition != 0 && repetition != 1) Raise(Error::invalid_schema, "Column '" + column.label + "' does not say whether it is required.");
        if (!element.type || *element.type < 0 || *element.type > 7) Raise(Error::invalid_schema, "Column '" + column.label + "' has no known storage type.");
        column.optional = repetition == 1;
        column.type = static_cast<Physical>(*element.type);
        if (column.type == Physical::fixed) {
            const auto length = element.typeLength.value_or(0);
            if (length <= 0) Raise(Error::invalid_schema, "Column '" + column.label + "' has a fixed length that is not positive.");
            if (static_cast<std::uint64_t>(length) > limits.maximumCellBytes)
                Raise(Error::cell_size_limit, "Column '" + column.label + "' holds values larger than this conversion admits.");
            column.fixedLength = static_cast<std::size_t>(length);
        }
        const auto usable = [&](const Annotation& a) {
            return a.kind != Logical::none && a.kind != Logical::ignored && Fits(a, column.type, column.fixedLength);
        };
        const auto converted = FromConverted(element);
        if (usable(element.logical)) column.annotation = element.logical;
        else if (usable(converted)) column.annotation = converted;
        else if (element.logical.kind != Logical::none || converted.kind != Logical::none) {
            // MAP, MAP_KEY_VALUE and LIST land here too: they never describe a flat column.
            column.annotation.kind = Logical::ignored;
            ++report.ignoredAnnotations;
        }
        auto& a = column.annotation;
        if (a.kind == Logical::decimal && (a.precision <= 0 || a.precision > 1024 || a.scale < 0 || a.scale > a.precision))
            Raise(Error::invalid_schema, "Column '" + column.label + "' has an invalid decimal precision or scale.");
        if (a.kind == Logical::time && a.utc) ++report.utcTimeColumns;
        if (column.type == Physical::int96) ++report.int96Columns;
        column.deferredBinary = options.binary == Binary::automatic && column.type == Physical::byte_array && a.kind == Logical::none;
        columns.push_back(std::move(column));
    }
    if (schema.size() != count + 1) Raise(Error::invalid_schema);
    return columns;
}

class Decoder {
public:
    Decoder(Bytes source, const Options& options, const Limits& limits, DecodeResult& result)
        : source_(source), options_(options), limits_(limits), result_(result), budget_(limits.maximumExpandedBytes) {}

    void run() {
        const auto size = source_.size();
        if (size > limits_.maximumSourceBytes) Raise(Error::source_limit);
        const auto magic = [&](std::size_t at, char last) {
            return source_[at] == 'P' && source_[at + 1] == 'A' && source_[at + 2] == 'R' && source_[at + 3] == last;
        };
        if (size < 4 || (!magic(0, '1') && !magic(0, 'E'))) Raise(size < 4 ? Error::truncated : Error::wrong_magic);
        if (magic(0, 'E')) Raise(Error::encrypted);
        if (size < 12 || !magic(size - 4, '1')) Raise(Error::truncated);
        const std::uint64_t footer = Le32(source_.data() + size - 8);
        if (footer > size - 12) Raise(Error::truncated);
        if (footer > limits_.maximumMetadataBytes) Raise(Error::metadata_limit);
        dataEnd_ = size - 8 - static_cast<std::size_t>(footer);
        const auto file = ParseMetadata(source_.subspan(dataEnd_, static_cast<std::size_t>(footer)), limits_);
        columns_ = FlatColumns(file, options_, limits_, result_.report);
        const auto rows = CheckRowGroups(file);
        // Releases before parquet-mr 1.2.9 left the dictionary page header out of the chunk size.
        chunkSlack_ = file.createdBy.starts_with("parquet-mr") ? 100 : 0;

        auto& report = result_.report;
        report.rows = rows;
        report.columns = columns_.size();
        report.rowGroups = file.rowGroups.size();
        report.keyValueMetadata = file.keyValues;
        auto& table = result_.table;
        table.columns = columns_.size();
        table.rows.reserve(static_cast<std::size_t>(rows) + 1);
        table.rows.emplace_back(columns_.size());
        for (std::size_t c = 0; c < columns_.size(); ++c) {
            auto& cell = table.rows[0][c];
            cell.kind = CellKind::text;
            cell.value = std::string(columns_[c].name);
            account(cell.value.size());
        }
        for (std::uint64_t r = 0; r < rows; ++r) table.rows.emplace_back(columns_.size());
        std::size_t base = 1;
        for (const auto& group : file.rowGroups) {
            for (std::size_t c = 0; c < columns_.size(); ++c) {
                if (group.rows) readChunk(columns_[c], group.chunks[c], base, c);
            }
            base += static_cast<std::size_t>(group.rows);
        }
        for (std::size_t c = 0; c < columns_.size(); ++c) finishBinary(c);
    }

private:
    [[noreturn]] void fail(Error error, const Column& column, const std::string& what) const {
        Raise(error, "Column '" + column.label + "' " + what + ".");
    }
    void account(std::uint64_t bytes) {
        textBytes_ += bytes;
        if (textBytes_ > limits_.maximumTextBytes) Raise(Error::text_limit);
        if (bytes > 15) modelBytes_ += bytes + 1;
        if (modelBytes_ > limits_.maximumModelBytes) Raise(Error::model_limit);
    }
    // Every count is cross-checked before the table is allocated.
    std::uint64_t CheckRowGroups(const FileMetadata& file) {
        std::uint64_t rows = 0;
        std::string codecs;
        std::uint32_t seen = 0;
        for (const auto& group : file.rowGroups) {
            if (group.rows < 0) Raise(Error::malformed_metadata);
            if (static_cast<std::uint64_t>(group.rows) > limits_.maximumRows - rows) Raise(Error::row_limit);
            rows += static_cast<std::uint64_t>(group.rows);
            if (group.chunks.size() != columns_.size())
                Raise(Error::malformed_metadata, "A row group does not hold exactly one chunk per column.");
            for (std::size_t c = 0; c < columns_.size(); ++c) {
                const auto& chunk = group.chunks[c];
                const auto& column = columns_[c];
                if (chunk.encrypted) fail(Error::encrypted, column, "is encrypted");
                if (chunk.external) fail(Error::external_column_data, column, "is stored in another file");
                if (!chunk.hasMetadata) fail(file.encrypted ? Error::encrypted : Error::malformed_metadata, column, "has no readable metadata");
                if (chunk.type != static_cast<std::int32_t>(column.type) || chunk.pathParts != 1 || chunk.path != column.name)
                    fail(Error::malformed_metadata, column, "does not match its column chunk");
                if (chunk.values != group.rows) fail(Error::malformed_metadata, column, "has a different number of values than its row group has rows");
                if (chunk.codec < 0) fail(Error::malformed_metadata, column, "does not name its compression");
                const auto bit = 1u << std::min(chunk.codec, 31);
                if (!(seen & bit)) {
                    seen |= bit;
                    codecs += (codecs.empty() ? "" : ",") + std::string(CodecName(chunk.codec));
                }
            }
        }
        if (file.rows < 0 || static_cast<std::uint64_t>(file.rows) != rows)
            Raise(Error::malformed_metadata, "The Parquet footer and its row groups disagree about the number of rows.");
        const auto width = std::uint64_t(columns_.size());
        if ((rows + 1) > limits_.maximumCells / width) Raise(Error::cell_limit);
        modelBytes_ = (rows + 1) * (width * sizeof(TableCell) + sizeof(std::vector<TableCell>) + 16);
        if (modelBytes_ > limits_.maximumModelBytes) Raise(Error::model_limit);
        result_.report.compression = std::move(codecs);
        return rows;
    }

    Bytes expand(const Column& column, const ColumnChunk& chunk, Bytes stored, std::size_t expected, std::vector<std::uint8_t>& buffer) {
        if (chunk.codec == 0) {
            if (stored.size() != expected) fail(Error::malformed_page, column, "has a page whose sizes disagree");
            return stored;
        }
        if (expected == 0) return {}; // nothing to expand, whatever the codec
        if (chunk.codec != 1 && chunk.codec != 2)
            fail(Error::unsupported_compression, column, "uses " + std::string(CodecName(chunk.codec)) + " compression, which this converter does not read");
        if (chunk.codec == 1) DecompressSnappy(stored, expected, buffer);
        else DecompressGzip(stored, expected, buffer);
        return buffer;
    }

    void readChunk(const Column& column, const ColumnChunk& chunk, std::size_t row, std::size_t index) {
        try {
            readPages(column, chunk, row, index);
        } catch (Stop& stop) {
            // Low-level decoders know what went wrong but not where.
            if (stop.detail.starts_with("Column") || stop.detail.starts_with("Text column")) throw;
            if (stop.detail.empty()) {
                std::string message(ErrorMessage(stop.error));
                if (message.ends_with('.')) message.pop_back();
                Raise(stop.error, message + " (column '" + column.label + "').");
            }
            fail(stop.error, column, stop.detail);
        }
    }

    void readPages(const Column& column, const ColumnChunk& chunk, std::size_t row, std::size_t index) {
        auto start = chunk.dataOffset;
        if (chunk.dictionaryOffset > 0 && chunk.dictionaryOffset < start) start = chunk.dictionaryOffset;
        const auto dataEnd = static_cast<std::int64_t>(dataEnd_);
        if (start < 4 || start > dataEnd || chunk.compressedBytes < 0 || chunk.compressedBytes > dataEnd - start)
            fail(Error::malformed_metadata, column, "lies outside the file");
        auto at = static_cast<std::size_t>(start);
        const auto declaredEnd = at + static_cast<std::size_t>(chunk.compressedBytes);
        const auto end = std::min(dataEnd_, declaredEnd + chunkSlack_);
        auto left = static_cast<std::size_t>(chunk.values);
        std::vector<std::uint8_t> dictionaryBuffer, pageBuffer;
        Values dictionary;
        bool hasDictionary = false, first = true;
        while (left) {
            if (at >= end) fail(Error::malformed_page, column, "ends before its last value");
            std::size_t headerBytes = 0;
            const auto header = ParsePageHeader(source_.subspan(at, end - at), headerBytes);
            at += headerBytes;
            if (header.compressed < 0 || header.uncompressed < 0 || static_cast<std::size_t>(header.compressed) > end - at)
                fail(Error::malformed_page, column, "has a page that lies outside its column chunk");
            const auto stored = source_.subspan(at, static_cast<std::size_t>(header.compressed));
            at += stored.size();
            // Chunks do not overlap, so all pages together cannot exceed the file.
            visited_ += headerBytes + stored.size();
            if (visited_ > source_.size()) fail(Error::malformed_metadata, column, "overlaps other columns");
            if (header.type == 1) { // INDEX_PAGE: no values
                ++result_.report.indexPages;
                continue;
            }
            if (header.type != 0 && header.type != 2 && header.type != 3) fail(Error::malformed_page, column, "has a page of an unknown type");
            if (!header.hasBody || header.values < 0) fail(Error::malformed_page, column, "has an incomplete page header");
            const auto expected = static_cast<std::size_t>(header.uncompressed);
            if (expected > limits_.maximumPageBytes) Raise(Error::page_limit);
            if (header.crc) {
                if (*header.crc != Crc32(stored)) fail(Error::checksum_mismatch, column, "has a page whose checksum does not match its bytes");
                ++result_.report.checkedPages;
            }
            const auto count = static_cast<std::size_t>(header.values);
            if (header.type == 2) {
                if (!first || (header.encoding != 0 && header.encoding != 2) || column.type == Physical::boolean)
                    fail(Error::malformed_page, column, "has a misplaced or unknown dictionary page");
                budget_.charge(expected);
                const auto data = expand(column, chunk, stored, expected, dictionaryBuffer);
                DecodeValues(0, column.type, column.fixedLength, data, count, dictionary, budget_);
                hasDictionary = true;
                first = false;
                ++result_.report.dictionaryPages;
                continue;
            }
            first = false;
            ++result_.report.dataPages;
            if (count > left) fail(Error::malformed_page, column, "has more values than its row group has rows");
            if (count == 0) continue;
            budget_.charge(expected);
            const auto data = header.type == 0 ? levelsV1(column, header, expand(column, chunk, stored, expected, pageBuffer), count)
                                               : levelsV2(column, chunk, header, stored, expected, pageBuffer, count);
            const auto present = column.optional ? static_cast<std::size_t>(std::count(levels_.begin(), levels_.end(), 1u)) : count;
            if (header.type == 3 && (header.nulls < 0 || static_cast<std::size_t>(header.nulls) != count - present))
                fail(Error::malformed_page, column, "has a page whose null count is wrong");
            readValues(column, header, data, count, present, hasDictionary ? &dictionary : nullptr, row, index);
            row += count;
            left -= count;
        }
        if (at < declaredEnd) result_.report.unreadChunkBytes += declaredEnd - at;
    }

    // Leaves the definition levels in levels_ (optional columns) and returns the value bytes.
    Bytes levelsV1(const Column& column, const PageHeader& header, Bytes data, std::size_t count) {
        if (!column.optional) return data;
        if (header.definitionEncoding == 4) { // BIT_PACKED, most significant bit first
            const auto bytes = (count + 7) / 8;
            if (data.size() < bytes) fail(Error::malformed_page, column, "has a page without its definition levels");
            levels_.resize(count);
            for (std::size_t i = 0; i < count; ++i) levels_[i] = (data[i / 8] >> (7 - i % 8)) & 1;
            return data.subspan(bytes);
        }
        if (header.definitionEncoding != 3) fail(Error::unsupported_encoding, column, "encodes its definition levels as " + EncodingName(header.definitionEncoding));
        const std::size_t bytes = data.size() < 4 ? 0 : Le32(data.data());
        if (data.size() < 4 || bytes > data.size() - 4) fail(Error::malformed_page, column, "has a page without its definition levels");
        levels(column, data.subspan(4, bytes), count);
        return data.subspan(4 + bytes);
    }
    Bytes levelsV2(const Column& column, const ColumnChunk& chunk, const PageHeader& header, Bytes stored, std::size_t expected,
                   std::vector<std::uint8_t>& buffer, std::size_t count) {
        // A flat page has one row per value; parquet-go leaves the row count at zero.
        if (header.rows != header.values && header.rows != 0) fail(Error::malformed_page, column, "has a page whose row count is wrong");
        if (header.definitionBytes < 0 || header.repetitionBytes < 0) fail(Error::malformed_page, column, "has a page with invalid level sizes");
        // Some writers store repetition levels for flat columns too; they can only be zero.
        const auto repetition = static_cast<std::size_t>(header.repetitionBytes);
        const auto bytes = repetition + static_cast<std::size_t>(header.definitionBytes);
        if (bytes > stored.size() || bytes > expected) fail(Error::malformed_page, column, "has a page with invalid level sizes");
        if (column.optional) levels(column, stored.subspan(repetition, bytes - repetition), count);
        // A page of nulls needs nothing from its value section, so any codec will do.
        if (column.optional && chunk.codec > 2 && std::find(levels_.begin(), levels_.end(), 1u) == levels_.end()) return {};
        const auto data = stored.subspan(bytes);
        if (!header.isCompressed) {
            if (data.size() != expected - bytes) fail(Error::malformed_page, column, "has a page whose sizes disagree");
            return data;
        }
        return expand(column, chunk, data, expected - bytes, buffer);
    }
    void levels(const Column& column, Bytes data, std::size_t count) {
        try {
            DecodeHybrid(data, 1, count, levels_);
        } catch (const Stop&) {
            fail(Error::malformed_page, column, "has fewer definition levels than values");
        }
    }

    void readValues(const Column& column, const PageHeader& header, Bytes data, std::size_t count, std::size_t present,
                    const Values* dictionary, std::size_t row, std::size_t index) {
        const bool indexed = header.encoding == 2 || header.encoding == 8;
        Values values;
        if (!indexed) DecodeValues(header.encoding, column.type, column.fixedLength, data, present, values, budget_);
        else if (present) {
            if (!dictionary) fail(Error::malformed_page, column, "refers to a dictionary that is missing");
            if (data.empty() || data[0] > 32) Raise(Error::corrupt_values);
            DecodeHybrid(data.subspan(1), data[0], present, indices_);
        }
        std::size_t next = 0;
        for (std::size_t i = 0; i < count; ++i) {
            if (column.optional && !levels_[i]) {
                ++result_.report.nullCells;
                continue; // the cell stays empty
            }
            Bytes value;
            if (indexed) {
                const auto at = indices_[next++];
                if (at >= dictionary->count) Raise(Error::corrupt_values);
                value = dictionary->at(at);
            } else value = values.at(next++);
            auto& cell = result_.table.rows[row + i][index];
            Render(column, value, options_, limits_.maximumCellBytes, cell, result_.report);
            if (cell.value.size() > limits_.maximumCellBytes) Raise(Error::cell_size_limit);
            account(cell.value.size());
        }
    }

    // Unannotated byte arrays: text when the whole column reads as text, hexadecimal otherwise.
    void finishBinary(std::size_t index) {
        const auto& column = columns_[index];
        auto& rows = result_.table.rows;
        const bool plainBinary = (column.type == Physical::byte_array || column.type == Physical::fixed)
            && (column.annotation.kind == Logical::none || column.annotation.kind == Logical::ignored || column.annotation.kind == Logical::binary);
        if (!plainBinary) return;
        if (options_.binary == Binary::base64) ++result_.report.base64Columns;
        if (options_.binary == Binary::text || options_.binary == Binary::base64) return;
        const auto bytes = [](const std::string& s) { return Bytes(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()); };
        if (column.deferredBinary) {
            bool text = true;
            for (std::size_t r = 1; r < rows.size() && text; ++r) text = PrintableUtf8(bytes(rows[r][index].value));
            if (text) return;
            for (std::size_t r = 1; r < rows.size(); ++r) {
                auto& value = rows[r][index].value;
                if (value.size() * 2 > limits_.maximumCellBytes) fail(Error::cell_size_limit, column, "holds a value larger than this conversion admits");
                account(value.size()); // the raw bytes are already counted
                value = Hex(bytes(value));
            }
        }
        ++result_.report.hexColumns;
    }

    Bytes source_;
    const Options& options_;
    const Limits& limits_;
    DecodeResult& result_;
    Budget budget_;
    std::vector<Column> columns_;
    std::size_t dataEnd_ = 0, chunkSlack_ = 0;
    std::uint64_t textBytes_ = 0, modelBytes_ = 0, visited_ = 0;
    std::vector<std::uint32_t> levels_, indices_;
};
} // namespace
} // namespace detail

DecodeResult Decode(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    const auto failed = [](Error error, std::string text) {
        DecodeResult result;
        result.error = error;
        result.detail = std::move(text);
        return result;
    };
    try { // the outer handler also covers building the message of a failure
        try {
            DecodeResult result;
            if (options.binary > Binary::base64) return failed(Error::invalid_options, std::string(ErrorMessage(Error::invalid_options)));
            detail::Decoder(detail::Bytes(reinterpret_cast<const std::uint8_t*>(source.data()), source.size()), options, limits, result).run();
            return result;
        } catch (detail::Stop& stop) {
            if (stop.detail.empty()) stop.detail = std::string(ErrorMessage(stop.error));
            return failed(stop.error, std::move(stop.detail));
        }
    } catch (...) {
        DecodeResult result;
        result.error = Error::allocation_failed; // no text: it could need memory
        return result;
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_options: return "invalid_options";
        case Error::source_limit: return "source_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::encrypted: return "encrypted";
        case Error::malformed_metadata: return "malformed_metadata";
        case Error::metadata_limit: return "metadata_limit";
        case Error::invalid_schema: return "invalid_schema";
        case Error::nested_schema: return "nested_schema";
        case Error::no_columns: return "no_columns";
        case Error::column_limit: return "column_limit";
        case Error::row_limit: return "row_limit";
        case Error::cell_limit: return "cell_limit";
        case Error::cell_size_limit: return "cell_size_limit";
        case Error::text_limit: return "text_limit";
        case Error::model_limit: return "model_limit";
        case Error::page_limit: return "page_limit";
        case Error::expansion_limit: return "expansion_limit";
        case Error::external_column_data: return "external_column_data";
        case Error::malformed_page: return "malformed_page";
        case Error::checksum_mismatch: return "checksum_mismatch";
        case Error::unsupported_compression: return "unsupported_compression";
        case Error::corrupt_compressed_data: return "corrupt_compressed_data";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::corrupt_values: return "corrupt_values";
        case Error::invalid_text: return "invalid_text";
        case Error::invalid_value: return "invalid_value";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Parquet table read.";
        case Error::invalid_options: return "The Parquet options are invalid.";
        case Error::source_limit: return "The Parquet file is larger than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::truncated: return "The Parquet file is truncated.";
        case Error::wrong_magic: return "The file is not Apache Parquet.";
        case Error::encrypted: return "The Parquet file is encrypted.";
        case Error::malformed_metadata: return "The Parquet footer is damaged or inconsistent.";
        case Error::metadata_limit: return "The Parquet footer is larger than this conversion admits.";
        case Error::invalid_schema: return "The Parquet schema is invalid.";
        case Error::nested_schema: return "The Parquet schema has nested columns; only flat columns can be converted to a table.";
        case Error::no_columns: return "The Parquet file has no columns.";
        case Error::column_limit: return "The Parquet file has more columns than this conversion admits.";
        case Error::row_limit: return "The Parquet file has more rows than this conversion admits.";
        case Error::cell_limit: return "The Parquet table has more cells than this conversion admits.";
        case Error::cell_size_limit: return "A Parquet value is larger than this conversion admits.";
        case Error::text_limit: return "The Parquet table holds more text than this conversion admits.";
        case Error::model_limit: return "The Parquet table needs more memory than this conversion admits.";
        case Error::page_limit: return "A Parquet page is larger than this conversion admits.";
        case Error::expansion_limit: return "The Parquet pages expand to more data than this conversion admits.";
        case Error::external_column_data: return "The Parquet file keeps its data in other files.";
        case Error::malformed_page: return "A Parquet page is damaged or inconsistent.";
        case Error::checksum_mismatch: return "A Parquet page does not match its checksum.";
        case Error::unsupported_compression: return "Only uncompressed, Snappy and GZIP Parquet pages are supported.";
        case Error::corrupt_compressed_data: return "The compressed data of a Parquet page is damaged.";
        case Error::unsupported_encoding: return "A Parquet page uses an unsupported encoding.";
        case Error::corrupt_values: return "The encoded values of a Parquet page are damaged.";
        case Error::invalid_text: return "A Parquet text column holds bytes that are not UTF-8.";
        case Error::invalid_value: return "A Parquet value is outside the range of its type.";
    }
    return "Parquet conversion failed.";
}
} // namespace arken::fmt::parquet
