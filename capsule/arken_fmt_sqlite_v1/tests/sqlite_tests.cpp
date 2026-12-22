#include "arken_fmt_sqlite_v1/sqlite.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace sqlite = arken::fmt::sqlite;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace tabular = arken::document::v1::tabular;
using sqlite::Error;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }

Buffer Load(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot read " + path.string());
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Buffer bytes(text.size());
    if (!text.empty()) std::memcpy(bytes.data(), text.data(), text.size());
    return bytes;
}
template <class Container> std::string HexOf(const Container& bytes) {
    std::string out;
    char digits[3];
    for (const auto b : bytes) { std::snprintf(digits, sizeof digits, "%02x", static_cast<unsigned>(static_cast<unsigned char>(b))); out += digits; }
    return out;
}
std::string Token(const models::Value& value) {
    switch (value.kind) {
    case models::ValueKind::null: return "N";
    case models::ValueKind::integer: return "I" + std::to_string(value.integer);
    case models::ValueKind::real: {
        char text[24];
        std::snprintf(text, sizeof text, "R%016llx", static_cast<unsigned long long>(std::bit_cast<std::uint64_t>(value.real)));
        return text;
    }
    case models::ValueKind::text: return "S" + HexOf(value.text);
    case models::ValueKind::bytes: return "B" + HexOf(value.bytes);
    default: throw std::runtime_error("unexpected value kind");
    }
}
// The table model of the same cell.
bool Same(const tabular::TableCell& cell, const models::Value& value) {
    using tabular::CellKind;
    switch (value.kind) {
    case models::ValueKind::null: return cell.kind == CellKind::empty && cell.value.empty();
    case models::ValueKind::integer: return cell.kind == CellKind::number && cell.value == std::to_string(value.integer);
    case models::ValueKind::real:
        if (!std::isfinite(value.real)) return cell.kind == CellKind::text && cell.value == (value.real < 0 ? "-Infinity" : "Infinity");
        return cell.kind == CellKind::number && std::strtod(cell.value.c_str(), nullptr) == value.real && cell.value.find_first_of(".e") != std::string::npos;
    case models::ValueKind::text: return cell.kind == CellKind::text && cell.value == value.text;
    case models::ValueKind::bytes: {
        auto hex = HexOf(value.bytes);
        for (auto& c : hex) if (c >= 'a') c = static_cast<char>(c - 'a' + 'A');
        return cell.kind == CellKind::text && cell.value == hex;
    }
    default: return false;
    }
}
// Reads every table through both models, requires them to agree, and prints the oracle's dump.
std::string Dump(const Buffer& bytes, Error& error, sqlite::Limits limits = {}) {
    limits.maximumNodes = 100'000'000; limits.maximumCells = 100'000'000; limits.maximumModelBytes = 8ull << 30;
    const auto data = sqlite::ReadData(bytes, {}, limits);
    error = data.error;
    if (!data) return {};
    std::string out;
    Check(data.value.object.size() == data.summary.tables.size(), "data tables and catalogue disagree");
    for (std::size_t i = 0; i < data.value.object.size(); ++i) {
        const auto& [name, rows] = data.value.object[i];
        Check(rows.array.size() == data.summary.tables[i].rows, "row count and rows disagree");
        const auto table = sqlite::ReadTable(bytes, {name, 0}, limits);
        if (table.error == Error::table_not_found || table.error == Error::row_limit) { error = table.error; return {}; }
        Check(bool(table), "table read failed: " + std::string(sqlite::ErrorCode(table.error)));
        Check(table.table.rows.size() == rows.array.size() + 1 && table.table.columns == table.table.rows[0].size(), "table shape");
        out += "T " + HexOf(name) + " " + std::to_string(rows.array.size());
        for (const auto& column : table.table.rows[0]) out += " " + HexOf(column.value);
        out += "\n";
        for (std::size_t r = 0; r < rows.array.size(); ++r) {
            const auto& object = rows.array[r].object;
            const auto& cells = table.table.rows[r + 1];
            Check(object.size() == cells.size() && cells.size() == table.table.columns, "row width");
            for (std::size_t c = 0; c < object.size(); ++c) {
                Check(object[c].name == table.table.rows[0][c].value && Same(cells[c], object[c].value), "table and data models disagree");
                out += (c ? " " : "") + Token(object[c].value);
            }
            out += "\n";
        }
    }
    return out;
}
std::string Cell(const sqlite::TableResult& result, std::size_t row, std::size_t column) { return result.table.rows.at(row).at(column).value; }

registry::Registry Formats() {
    registry::Registry formats;
    arken_fmt_sqlite_register(formats);
    // Stand-ins for the CSV and JSON writers, which belong to other capsules.
    for (const auto* id : {"celldump", "treedump"}) {
        registry::FormatInfo info;
        info.id = id; info.name = id; info.family = "data"; info.extensions = {id}; info.mediaType = "text/plain";
        formats.addFormat(std::move(info));
    }
    const auto encoded = [](const std::string& text) {
        registry::Encoded result;
        result.bytes.resize(text.size());
        std::memcpy(result.bytes.data(), text.data(), text.size());
        return result;
    };
    registry::Encoder cells;
    cells.format = "celldump"; cells.model = "table";
    cells.run = [encoded](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        std::string text;
        for (const auto& row : registry::ModelAs<tabular::Table>(model).rows) {
            for (const auto& cell : row) text += std::to_string(static_cast<unsigned>(cell.kind)) + ":" + cell.value + "|";
            text += "\n";
        }
        return encoded(text);
    };
    formats.addEncoder(std::move(cells));
    registry::Encoder tree;
    tree.format = "treedump"; tree.model = "data";
    tree.run = [encoded](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        std::string text;
        for (const auto& table : registry::ModelAs<models::Value>(model).object) {
            text += table.name + "\n";
            for (const auto& row : table.value.array) {
                for (const auto& member : row.object) text += member.name + "=" + Token(member.value) + ";";
                text += "\n";
            }
        }
        return encoded(text);
    };
    formats.addEncoder(std::move(tree));
    return formats;
}
std::string Find(const registry::Report& report, std::string_view name) {
    std::string found;
    for (const auto& [key, value] : report)
        if (key == name) found += (found.empty() ? "" : ",") + value;
    return found;
}

void Route() {
    const auto formats = Formats();
    const auto* info = formats.format("sqlite");
    Check(info && formats.formatForFileName("Chinook.DB") == info && formats.formatForFileName("a.sqlite3") == info, "format lookup failed");
    Check(formats.samples().size() == 2, "sample count");
    const auto text = [](const registry::Registry::Conversion& c) { return std::string(reinterpret_cast<const char*>(c.bytes.data()), c.bytes.size()); };
    const std::string item = "1:id|1:name|1:price|1:photo|\n2:1|1:caf\xc3\xa9|2:2.5|0:|\n2:2|0:|2:-1.0|1:00FF|\n";
    const std::string tree = "item\nid=I1;name=S636166c3a9;price=R4004000000000000;photo=N;\nid=I2;name=N;price=Rbff0000000000000;photo=B00ff;\n";
    for (const auto& sample : formats.samples()) {
        Check(info->sniff(sample.bytes), "sniff rejected its own sample");
        const auto cells = formats.convert("sqlite", "celldump", sample.bytes);
        Check(bool(cells), "table route failed: " + (cells.failure ? cells.failure->code : ""));
        Check(text(cells) == item, "table route bytes: " + text(cells));
        const auto data = formats.convert("sqlite", "treedump", sample.bytes);
        Check(bool(data) && text(data) == (sample.name == "utf16" ? tree : tree + "tag\nname=S6e6577;\n"), "data route: " + text(data));
        Check(formats.convert("sqlite", "treedump", sample.bytes).bytes == data.bytes, "not deterministic");
    }
    const auto& sample = formats.samples().front().bytes;
    const auto cells = formats.convert("sqlite", "celldump", sample);
    Check(Find(cells.report, "table_names") == "item,tag" && Find(cells.report, "table_row_counts") == "2,1" && Find(cells.report, "selected_table") == "item"
        && Find(cells.report, "tables_not_converted") == "1" && Find(cells.report, "blob_cells_as_hex") == "1" && Find(cells.report, "null_cells") == "2", "table report");
    const auto with = [](std::string name, std::string value) { registry::Options o; o.set(std::move(name), std::move(value)); return o; };
    Check(text(formats.convert("sqlite", "celldump", sample, with("table", "TAG"))) == "1:name|\n1:new|\n", "table option");
    Check(text(formats.convert("sqlite", "treedump", sample, with("table", "tag"))) == "tag\nname=S6e6577;\n", "table option on data");
    const auto cut = formats.convert("sqlite", "treedump", sample, with("row_limit", "1"));
    Check(bool(cut) && Find(cut.report, "rows_omitted") == "1" && Find(cut.report, "rows") == "2" && Find(cut.report, "lossy_output") == "true", "row_limit");
    for (const auto& [name, value] : std::vector<std::pair<std::string, std::string>>{{"table", ""}, {"row_limit", "0"}, {"row_limit", "x"}, {"row_limit", "1048576"}, {"sql", "1"}})
        Check(formats.convert("sqlite", "celldump", sample, with(name, value)).failure->code == "invalid_options", "bad option accepted: " + name);
    Check(formats.convert("sqlite", "celldump", sample, with("table", "nope")).failure->code == "table_not_found", "unknown table");
    registry::Limits limits;
    limits.maximumItems = 12;
    Check(bool(formats.convert("sqlite", "celldump", sample, {}, limits)), "cell limit at the boundary");
    limits.maximumItems = 11;
    Check(formats.convert("sqlite", "celldump", sample, {}, limits).failure->code == "cell_limit", "cell limit ignored");
    limits.maximumItems = 1 + 2 + 2 * 5 + 2;
    Check(bool(formats.convert("sqlite", "treedump", sample, {}, limits)), "node limit at the boundary");
    --limits.maximumItems;
    Check(formats.convert("sqlite", "treedump", sample, {}, limits).failure->code == "cell_limit", "node limit ignored");
}

void Rejections() {
    const auto formats = Formats();
    const auto& sample = formats.samples().front().bytes;
    const auto expect = [&](Error want, const std::function<void(Buffer&)>& change, const std::string& what) {
        auto bytes = sample;
        change(bytes);
        Check(sqlite::ReadTable(bytes).error == want && sqlite::ReadData(bytes).error == want, what + ": " + std::string(sqlite::ErrorCode(sqlite::ReadTable(bytes).error)));
    };
    const auto set = [](std::size_t at, unsigned value) { return [=](Buffer& b) { b[at] = std::byte(value); }; };
    for (std::size_t size = 0; size < sample.size(); ++size)
        expect(Error::truncated, [size](Buffer& b) { b.resize(size); }, "prefix accepted");
    expect(Error::not_sqlite, set(0, 'X'), "magic");
    expect(Error::unsupported_version, [](Buffer& b) { std::memcpy(b.data(), "** This file contains an SQLite 2.1 database **", 47); }, "SQLite 2");
    expect(Error::unsupported_version, set(19, 3), "read version");
    expect(Error::unsupported_version, set(59, 4), "encoding");
    expect(Error::unsupported_version, set(47, 5), "schema format");
    expect(Error::invalid_header, set(16, 3), "page size");
    expect(Error::invalid_header, set(20, 200), "reserved bytes");
    expect(Error::invalid_header, set(21, 65), "payload fraction");
    expect(Error::corrupt_database, set(100, 0x07), "schema page type");
    expect(Error::corrupt_database, set(512, 0x02), "table page type");
    expect(Error::corrupt_database, set(1024, 0x00), "unread table page type"); // the whole file is verified
    expect(Error::none, [](Buffer& b) { b[18] = b[19] = std::byte{2}; }, "WAL-mode header");
    expect(Error::none, [](Buffer& b) { b.resize(b.size() + 700); }, "trailing bytes");
    expect(Error::none, [](Buffer& b) { std::fill_n(b.begin() + 28, 4, std::byte{0}); }, "legacy page count");

    sqlite::Limits limits;
    const auto table = [&] { return sqlite::ReadTable(sample, {}, limits).error; };
    const auto data = [&] { return sqlite::ReadData(sample, {}, limits).error; };
    limits.maximumSourceBytes = sample.size(); Check(table() == Error::none, "source boundary");
    --limits.maximumSourceBytes; Check(table() == Error::source_limit && data() == Error::source_limit, "source limit");
    limits = {}; limits.maximumRows = 2; Check(table() == Error::none, "row boundary");
    limits.maximumRows = 1; Check(table() == Error::row_limit, "row limit");
    limits = {}; limits.maximumTables = 2; Check(table() == Error::none, "table boundary");
    limits.maximumTables = 1; Check(table() == Error::table_limit && data() == Error::table_limit, "table limit");
    limits = {}; limits.maximumModelBytes = 200; Check(table() == Error::model_limit && data() == Error::model_limit, "model limit");
    limits = {}; limits.maximumSteps = 100; Check(table() == Error::step_limit, "step limit");
    limits = {}; limits.maximumEngineBytes = 20'000; Check(table() == Error::engine_memory_limit, "engine memory limit");
    limits = {}; Check(table() == Error::none, "engine memory limit was sticky");
    limits.maximumCellBytes = 600; Check(table() == Error::none, "cell boundary");
}

// Typed failure or valid model, never a crash; an accepted database is read twice with one result.
unsigned accepted = 0, mutated = 0;
void Mutate(const Buffer& source, unsigned rounds, std::uint64_t seed) {
    const auto next = [&seed] { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
    sqlite::Limits limits;
    limits.maximumSteps = 3'000'000; limits.maximumViewSteps = 300'000; limits.maximumFunctionWork = 1 << 24;
    limits.maximumCells = limits.maximumNodes = 200'000; limits.maximumModelBytes = 64 << 20;
    for (unsigned round = 0; round < rounds; ++round) {
        auto bytes = source;
        const auto edits = 1 + next() % 6;
        for (std::uint64_t i = 0; i < edits; ++i) {
            // Half of the edits hit the header, the schema page and the page headers.
            const auto page = 512 * (next() % std::max<std::size_t>(bytes.size() / 512, 1));
            const auto at = next() % 2 ? next() % bytes.size() : std::min<std::uint64_t>(next() % 2 ? next() % 512 : page + next() % 24, bytes.size() - 1);
            bytes[at] = next() % 3 ? std::byte(next() & 0xff) : bytes[at] ^ std::byte(1u << (next() % 8));
        }
        ++mutated;
        const auto table = sqlite::ReadTable(bytes, {}, limits);
        const auto data = sqlite::ReadData(bytes, {}, limits);
        Check(table || (table.table.rows.empty() && !sqlite::ErrorMessage(table.error).empty()), "partial table");
        Check(data || data.value.object.empty(), "partial data");
        if (table) { ++accepted; Check(sqlite::ReadTable(bytes, {}, limits).table.rows == table.table.rows, "mutation not deterministic"); }
        for (const auto& view : table.summary.views) (void)sqlite::ReadTable(bytes, {view, 0}, limits);
    }
}

void Views(const Buffer& bytes) {
    const auto read = [&](const std::string& name, std::uint64_t rows = 0) { return sqlite::ReadTable(bytes, {name, rows}); };
    const auto good = read("good");
    Check(bool(good) && good.summary.selectedIsView && good.table.rows.size() == 8, "view good: " + std::string(sqlite::ErrorCode(good.error)));
    Check(Cell(good, 1, 1) == "TEXT 0" && Cell(good, 1, 2) == "5" && Cell(good, 1, 3) == "TexT 0" && Cell(good, 1, 4) == "ext 0"
        && good.table.rows[1][5].kind == tabular::CellKind::text, "view functions");
    const auto nested = read("nested");
    Check(bool(nested) && Cell(nested, 1, 0) == "21" && Cell(nested, 1, 1) == "TEXT 0/TEXT 1/TEXT 2/TEXT 3/TEXT 4/TEXT 5/TEXT 6", "nested view");
    Check(Cell(read("win"), 1, 1) == "1", "window view");
    const auto dates = read("dates");
    Check(bool(dates) && Cell(dates, 1, 0) == "2025-03-01" && Cell(dates, 1, 1) == "1970", "date functions");
    const auto dup = read("dup");
    Check(bool(dup) && Cell(dup, 0, 0) == "a" && Cell(dup, 0, 1) != "a", "duplicate view columns");
    Check(Cell(read("big"), 1, 0).size() == 200'000, "long view value");
    const auto endless = read("endless_rows", 5);
    Check(bool(endless) && endless.table.rows.size() == 6 && endless.summary.rowsOmittedUnknown, "row_limit on a view");
    const std::vector<std::pair<std::string, Error>> refused{{"endless", Error::step_limit}, {"costly", Error::step_limit}, {"alike", Error::step_limit},
        {"cartesian", Error::step_limit}, {"huge", Error::cell_size_limit}, {"clock", Error::clock_refused},
        {"stamp", Error::function_refused}, {"localt", Error::unsupported_schema}, {"rnd", Error::function_refused}, {"rndb", Error::function_refused},
        {"each", Error::view_refused}, {"eachcount", Error::view_refused}, {"pragcount", Error::unsupported_schema}, {"prag", Error::unsupported_schema}, {"jobj", Error::function_refused}, {"jgroup", Error::function_refused},
        {"missing", Error::unsupported_schema}, {"nofunc", Error::unsupported_schema}, {"loop", Error::unsupported_schema}};
    for (const auto& [name, error] : refused) {
        const auto result = read(name);
        Check(result.error == error && result.table.rows.empty(), "view " + name + ": " + std::string(sqlite::ErrorCode(result.error)));
        Check(sqlite::ReadData(bytes, {name, 0}).error == error, "view as data " + name);
    }
    const auto endlessError = read("endless_rows").error;
    Check(endlessError == Error::row_limit || endlessError == Error::step_limit || endlessError == Error::cell_limit, "endless rows");
    const auto data = sqlite::ReadData(bytes);
    Check(bool(data) && data.value.object.size() == 1 && data.summary.views.size() == 26, "views are listed, not read: " + std::to_string(data.summary.views.size()));
}

bool Oracle() {
    if (std::system("python3 -I -c 'import sqlite3' >/dev/null 2>&1") != 0) {
        std::printf("SKIPPED: python3 with sqlite3 is not available, the oracle fixtures were not built\n");
        return false;
    }
    std::string pattern = (std::filesystem::temp_directory_path() / "arken-fmt-sqlite-XXXXXX").string();
    Check(mkdtemp(pattern.data()) != nullptr, "no temporary directory");
    const std::filesystem::path directory(pattern);
    struct Remove { std::filesystem::path path; ~Remove() { std::error_code ignored; std::filesystem::remove_all(path, ignored); } } remove{directory};
    const std::string command = "python3 -I '" ARKEN_FMT_CAPSULE_DIR "/tests/oracle.py' fixtures '" + directory.string() + "'";
    Check(std::system(command.c_str()) == 0, "the oracle failed");
    unsigned compared = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() != ".expect") continue;
        auto path = entry.path();
        const auto want = Load(path);
        Error error = Error::none;
        const auto got = Dump(Load(path.replace_extension(".db")), error);
        Check(error == Error::none, path.filename().string() + ": " + std::string(sqlite::ErrorCode(error)));
        Check(got.size() == want.size() && std::memcmp(got.data(), want.data(), got.size()) == 0, path.filename().string() + " differs from Python");
        ++compared;
    }
    Check(compared == 18, "missing fixtures");
    const auto load = [&](const char* name) { return Load(directory / (std::string(name) + ".db")); };
    const auto shapes = sqlite::ReadData(load("shapes"));
    Check(bool(shapes) && shapes.summary.internalTables >= 2 && shapes.summary.views.size() == 1 && shapes.summary.integrityChecked, "shapes summary");
    Check(bool(sqlite::ReadTable(load("shapes"), {"sqlite_sequence", 0})), "internal table by name");
    Check(sqlite::ReadData(load("wal")).summary.walMode, "WAL flag");
    Check(sqlite::ReadData(load("badtext")).summary.invalidTexts == 2, "invalid text count");
    const auto fts = load("fts");
    const auto plain = sqlite::ReadTable(fts);
    Check(bool(plain) && plain.summary.selected == "plain" && plain.summary.virtualTables.size() == 1, "shadow tables are not the default");
    Check(sqlite::ReadTable(fts, {"docs", 0}).error == Error::virtual_table, "virtual table");
    Check(Cell(sqlite::ReadTable(fts, {"docs_content", 0}), 1, 2) == "hello world", "shadow table");
    const auto collated = load("nocollation");
    Check(sqlite::ReadData(collated).summary.integrityChecked, "unknown collation stops the check");
    Check(sqlite::ReadTable(collated, {"sorted", 0}).error == Error::unsupported_schema, "unknown collation in a view");
    Check(sqlite::ReadTable(collated, {"plain", 0}).table.rows.size() == 3, "view over an unknown collation");
    Views(load("zviews"));
    for (const auto* name : {"recount", "chain"}) Check(sqlite::ReadTable(load("zcost"), {name, 0}).error == Error::step_limit, "page work of a view");
    Check(sqlite::ReadTable(load("zempty")).error == Error::no_tables && sqlite::ReadData(load("zempty")).error == Error::no_tables, "no tables");
    Check(bool(sqlite::ReadTable(load("zempty"), {"v", 0})), "view of a database without tables");
    const auto violation = sqlite::ReadTable(load("znullviolation"));
    Check(bool(violation) && violation.summary.constraintViolations == 1, "constraint violation: " + std::string(sqlite::ErrorCode(violation.error)));
    Check(sqlite::ReadTable(load("zrefusedcolumn")).error == Error::function_refused, "refused generated column");
    const auto bomb = sqlite::ReadTable(load("zbomb")).error;
    Check(bomb == Error::cell_size_limit || bomb == Error::step_limit, "generated column bomb: " + std::string(sqlite::ErrorCode(bomb)));
    const auto longCell = sqlite::ReadTable(load("zlongcell"));
    Check(bool(longCell) && longCell.table.rows.size() == 30002 && Cell(longCell, 30001, 1).size() == 100000 && Cell(longCell, 30001, 2) == "100000", "long value beside a generated column: " + std::string(sqlite::ErrorCode(longCell.error)));
    Check(bool(sqlite::ReadData(load("zlongcell"))), "long value beside a generated column, data");
    // The page check cannot run: an endless tree must not be counted.
    for (const auto* name : {"t", "g"}) Check(sqlite::ReadTable(load("zunchecked"), {name, 0}).error == Error::unsupported_schema, "unverified pages were read");
    Check(sqlite::ReadData(load("zunchecked")).error == Error::unsupported_schema, "unverified pages were read, data");
    sqlite::Limits limits;
    limits.maximumCellBytes = 100'000;
    Check(sqlite::ReadTable(load("overflow"), {}, limits).error == Error::cell_size_limit, "cell size limit");
    // Truncation of a database without a trustworthy page count: whole pages are missing.
    auto legacy = load("zindex");
    std::fill_n(legacy.begin() + 28, 4, std::byte{0});
    Check(bool(sqlite::ReadTable(legacy)), "legacy header");
    for (std::size_t size = legacy.size() - 1; size > 512; size -= std::min<std::size_t>(size, 333)) {
        auto cut = legacy;
        cut.resize(size);
        const auto error = sqlite::ReadTable(cut).error;
        Check(error == Error::truncated || error == Error::corrupt_database, "legacy truncation: " + std::string(sqlite::ErrorCode(error)));
    }
    for (const auto* name : {"page512", "utf-16le", "shapes", "fts", "zviews", "zindex", "autovacuum", "zrefusedcolumn"}) Mutate(load(name), 150, 0x9e3779b97f4a7c15ull);
    std::printf("Oracle: %u databases equal to Python sqlite3\n", compared);
    return true;
}
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(sqlite::revision).c_str()); return 0; }
    try {
        if (argc == 3 && !std::strcmp(argv[1], "--dump")) {
            Error error = Error::none;
            const auto text = Dump(Load(argv[2]), error);
            if (error != Error::none) { std::fprintf(stderr, "%s\n", std::string(sqlite::ErrorCode(error)).c_str()); return 2; }
            std::fwrite(text.data(), 1, text.size(), stdout);
            return 0;
        }
        Route();
        Rejections();
        const auto formats = Formats();
        for (const auto& sample : formats.samples()) Mutate(sample.bytes, 2000, 0x2545f4914f6cdd1dull);
        Oracle();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Mutations: %u, still valid: %u\nSQLite format checks passed: %u\n", mutated, accepted, checks);
    return 0;
}
