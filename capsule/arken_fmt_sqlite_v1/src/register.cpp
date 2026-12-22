#include "arken_fmt_sqlite_v1/sqlite.hpp"
#include <algorithm>
#include <cstring>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace sqlite = arken::fmt::sqlite;

sqlite::Limits Bounded(const registry::Limits& limits) {
    sqlite::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumCells = std::min(bounded.maximumCells, limits.maximumItems);
    bounded.maximumNodes = limits.maximumItems;
    bounded.maximumEngineBytes = std::min(bounded.maximumEngineBytes, std::max<std::uint64_t>(limits.maximumModelBytes, 8ull * 1024 * 1024));
    return bounded;
}
const std::vector<registry::OptionSpec>& Specs() {
    static const std::vector<registry::OptionSpec> specs{
        {"table", "text", "", "Table or view to read; exact name, else ignoring ASCII case. Default: the first user table for a table output, every table for a data output."},
        {"row_limit", "integer:1..1048575", "", "Read at most this many rows of each table; the rest is counted in rows_omitted."}};
    return specs;
}
std::optional<registry::Failure> Parse(const registry::Options& options, sqlite::ReadOptions& out) {
    if (const auto table = options.text("table")) {
        if (table->empty() || table->size() > 1024 || table->find('\0') != std::string_view::npos)
            return registry::Failure{"invalid_options", "table must hold 1 to 1024 bytes."};
        out.table = std::string(*table);
    }
    if (options.has("row_limit")) {
        std::int64_t rows = 0;
        if (!options.integer("row_limit", 1, 1'048'575, rows)) return registry::Failure{"invalid_options", "row_limit must be a whole number from 1 to 1048575."};
        out.rowLimit = static_cast<std::uint64_t>(rows);
    }
    return std::nullopt;
}
registry::Report Describe(const sqlite::Summary& s, bool table) {
    const auto number = [](std::uint64_t value) { return std::to_string(value); };
    const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
    registry::Report report{{"rows", number(s.rows)}, {"table_count", number(s.tables.size())}};
    // Parallel lists in schema order: every ordinary table and its complete row count.
    for (const auto& entry : s.tables) report.push_back({"table_names", entry.name});
    for (const auto& entry : s.tables) report.push_back({"table_row_counts", number(entry.rows)});
    if (!s.selected.empty()) {
        report.push_back({"selected_table", s.selected});
        report.push_back({"selected_is_view", flag(s.selectedIsView)});
        report.push_back({"columns", number(s.columns)});
        const bool counted = std::any_of(s.tables.begin(), s.tables.end(), [&](const auto& entry) { return entry.name == s.selected; });
        report.push_back({"tables_not_converted", number(s.tables.size() - (counted ? 1 : 0))});
    }
    report.push_back({"view_count", number(s.views.size())});
    for (const auto& name : s.views) report.push_back({"view_names", name});
    if (!s.virtualTables.empty()) report.push_back({"virtual_tables_skipped", number(s.virtualTables.size())});
    for (const auto& name : s.virtualTables) report.push_back({"virtual_table_names", name});
    if (s.internalTables) report.push_back({"internal_tables", number(s.internalTables)});
    const registry::Report cells{{"integer_cells", number(s.integers)}, {"real_cells", number(s.reals)}, {"text_cells", number(s.texts)},
        {"null_cells", number(s.nulls)}, {table ? "blob_cells_as_hex" : "blob_cells", number(s.blobs)}, {"blob_bytes", number(s.blobBytes)}};
    report.insert(report.end(), cells.begin(), cells.end());
    if (s.nonFiniteReals) report.push_back({table ? "infinities_as_text" : "infinities", number(s.nonFiniteReals)});
    if (s.invalidTexts) report.push_back({"invalid_text_repaired", number(s.invalidTexts)});
    if (s.renamedNames) report.push_back({"renamed_names", number(s.renamedNames)});
    if (s.rowsOmitted) report.push_back({"rows_omitted", number(s.rowsOmitted)});
    if (s.rowsOmittedUnknown) report.push_back({"rows_omitted", "unknown"});
    report.push_back({"encoding", s.encoding});
    if (s.walMode) report.push_back({"wal_mode", "true"});
    if (!s.integrityChecked) report.push_back({"integrity_checked", "false"});
    if (s.constraintViolations) report.push_back({"constraint_violations", number(s.constraintViolations)});
    if (s.trailingBytes) report.push_back({"trailing_bytes_ignored", number(s.trailingBytes)});
    if (s.rowsOmitted || s.rowsOmittedUnknown || s.invalidTexts) report.push_back({"lossy_output", "true"});
    return report;
}
registry::Decoded Refuse(sqlite::Error error) {
    return registry::DecodeFailure(std::string(sqlite::ErrorCode(error)), std::string(sqlite::ErrorMessage(error)));
}

struct Piece { std::size_t offset; const char* hex; };
template <std::size_t N>
void AddSample(registry::Registry& target, std::string name, std::size_t size, const Piece (&pieces)[N]) {
    registry::Sample sample;
    sample.format = "sqlite"; sample.name = std::move(name);
    sample.bytes.resize(size);
    const auto digit = [](char c) { return static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10); };
    for (const auto& piece : pieces)
        for (std::size_t i = 0; piece.hex[i] && piece.hex[i + 1]; i += 2)
            sample.bytes[piece.offset + i / 2] = std::byte(digit(piece.hex[i]) << 4 | digit(piece.hex[i + 1]));
    target.addSample(std::move(sample));
}
// Databases of 512-byte pages written by SQLite itself; the bytes that are not listed are zero.
// item(id INTEGER PRIMARY KEY, name TEXT, price REAL, photo BLOB) with two rows, and tag(name TEXT)
// with one row; the second sample holds the item table in UTF-16be.
constexpr std::size_t sampleUtf8Size = 1536;
constexpr Piece sampleUtf8[] = {
    {0, "53514c69746520666f726d617420330002000101004020200000000200000003"},
    {43, "0200000004"},
    {59, "01"},
    {95, "02002e9d980d0000000201710001a00171"},
    {369, "2d020617131301437461626c6574616774616703435245415445205441424c4520746167286e616d652054455854295e010717151501811f7461626c656974656d6974656d02435245415445205441424c45206974656d28696420494e5445474552205052494d415259204b45592c6e616d6520544558542c7072696365205245414c2c70686f746f20424c4f42290d0000000201e20001ec01e2"},
    {994, "08020500000110ff00ff12010500170700636166c3a94004"},
    {1024, "0d0000000101f90001f9"},
    {1529, "050102136e6577"},
};
constexpr std::size_t sampleUtf16Size = 1024;
constexpr Piece sampleUtf16[] = {
    {0, "53514c69746520666f726d617420330002000101004020200000000200000002"},
    {43, "0100000004"},
    {59, "03"},
    {95, "02002e9d980d000000010149000149"},
    {329, "81340107211d1d018231007400610062006c0065006900740065006d006900740065006d020043005200450041005400450020005400410042004c00450020006900740065006d00280069006400200049004e005400450047004500520020005000520049004d0041005200590020004b00450059002c006e0061006d006500200054004500580054002c007000720069006300650020005200450041004c002c00700068006f0074006f00200042004c004f004200290d0000000201df0001e901df"},
    {991, "08020500000110ff00ff150105001d070000630061006600e94004"},
};
}

void arken_fmt_sqlite_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "sqlite"; info.name = "SQLite database"; info.family = "data";
    info.extensions = {"sqlite", "sqlite3", "db"}; info.mediaType = "application/vnd.sqlite3";
    info.sniff = [](registry::Bytes bytes) { return bytes.size() >= 16 && std::memcmp(bytes.data(), "SQLite format 3", 16) == 0; };
    target.addFormat(std::move(info));

    // The data decoder comes first: an output that takes both models (JSON) then holds the whole database.
    registry::Decoder data;
    data.format = "sqlite"; data.model = std::string(registry::kind::data); data.options = Specs();
    data.notes = "SQLite 3, any page size and text encoding: an object that maps each table to an array of row objects; blobs stay bytes. "
        "Views are read only when named by the table option. Virtual tables, encrypted databases and SQLite 2 are not read; a separate -wal file is not seen.";
    data.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        sqlite::ReadOptions settings;
        if (auto failure = Parse(options, settings)) return registry::DecodeFailure(failure->code, failure->message);
        auto read = sqlite::ReadData(source, settings, Bounded(limits));
        if (!read) return Refuse(read.error);
        registry::Decoded result;
        result.report = Describe(read.summary, false);
        result.model = registry::MakeModel(registry::kind::data, std::move(read.value));
        return result;
    };
    target.addDecoder(std::move(data));

    registry::Decoder table;
    table.format = "sqlite"; table.model = std::string(registry::kind::table); table.options = Specs();
    table.notes = "SQLite 3: one table or view, the column names as the first row; NULL is an empty cell and a blob is hexadecimal text. "
        "Virtual tables, encrypted databases and SQLite 2 are not read; a separate -wal file is not seen.";
    table.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        sqlite::ReadOptions settings;
        if (auto failure = Parse(options, settings)) return registry::DecodeFailure(failure->code, failure->message);
        auto read = sqlite::ReadTable(source, settings, Bounded(limits));
        if (!read) return Refuse(read.error);
        registry::Decoded result;
        result.report = Describe(read.summary, true);
        result.model = registry::MakeModel(registry::kind::table, std::move(read.table));
        return result;
    };
    target.addDecoder(std::move(table));

    AddSample(target, "two-tables", sampleUtf8Size, sampleUtf8);
    AddSample(target, "utf16", sampleUtf16Size, sampleUtf16);
}
