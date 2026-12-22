#include "arken_fmt_sql_v1/sql.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace sql = arken::fmt::sql;
sql::Limits Bounded(const registry::Limits& limits) {
    sql::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumTextBytes = std::min(bounded.maximumTextBytes, limits.maximumModelBytes);
    bounded.maximumCells = std::min(bounded.maximumCells, limits.maximumItems);
    return bounded;
}
bool DialectOption(const registry::Options& options, std::string_view name, sql::Dialect& out) {
    const auto value = options.text(name);
    if (!value) return true;
    for (const auto d : {sql::Dialect::automatic, sql::Dialect::ansi, sql::Dialect::sqlite, sql::Dialect::postgres, sql::Dialect::mysql, sql::Dialect::mssql})
        if (sql::DialectName(d) == *value) { out = d; return true; }
    return false;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    sql::ReadOptions read;
    const auto misuse = [](const char* message) { return registry::DecodeFailure("invalid_options", message); };
    if (const auto name = options.text("table")) {
        if (name->size() > 1024) return misuse("table must hold at most 1024 bytes.");
        read.table = std::string(*name);
    }
    if (!DialectOption(options, "source_dialect", read.dialect)) return misuse("source_dialect must be auto, ansi, sqlite, postgres, mysql or mssql.");
    std::string encoding = "auto", expressions = "text";
    if (!options.choice("source_encoding", {"auto", "utf-8", "utf-16le", "utf-16be", "windows-1252"}, encoding))
        return misuse("source_encoding must be auto, utf-8, utf-16le, utf-16be or windows-1252.");
    read.encoding = encoding == "utf-8" ? sql::Encoding::utf8 : encoding == "utf-16le" ? sql::Encoding::utf16le
        : encoding == "utf-16be" ? sql::Encoding::utf16be : encoding == "windows-1252" ? sql::Encoding::windows1252 : sql::Encoding::automatic;
    if (!options.choice("expressions", {"text", "reject"}, expressions)) return misuse("expressions must be text or reject.");
    read.rejectExpressions = expressions == "reject";
    if (!options.boolean("include_header", read.includeHeader)) return misuse("include_header must be true or false.");
    auto decoded = sql::Read(source, read, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(decoded.failure->code, decoded.failure->message);
    registry::Decoded result;
    result.report = std::move(decoded.report);
    result.model = registry::MakeModel(registry::kind::table, std::move(decoded.table));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    sql::WriteOptions write;
    const auto misuse = [](const char* message) { return registry::EncodeFailure("invalid_options", message); };
    if (const auto name = options.text("table_name")) write.table = std::string(*name);
    if (!DialectOption(options, "dialect", write.dialect) || write.dialect == sql::Dialect::automatic)
        return misuse("dialect must be ansi, sqlite, postgres, mysql or mssql.");
    if (!options.boolean("header_row", write.headerRow)) return misuse("header_row must be true or false.");
    if (!options.boolean("create_table", write.createTable)) return misuse("create_table must be true or false.");
    std::int64_t batch = write.batchSize;
    if (!options.integer("batch_size", 1, 100000, batch)) return misuse("batch_size must be a whole number from 1 to 100000.");
    write.batchSize = static_cast<std::uint32_t>(batch);
    auto encoded = sql::Write(registry::ModelAs<sql::Table>(model), write, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(encoded.failure->code, encoded.failure->message);
    registry::Encoded result;
    const auto* begin = reinterpret_cast<const std::byte*>(encoded.text.data());
    result.bytes.assign(begin, begin + encoded.text.size());
    result.report = std::move(encoded.report);
    return result;
}
void AddSample(registry::Registry& target, const char* name, std::string_view text) {
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    target.addSample({"sql", name, {begin, begin + text.size()}});
}
}

void arken_fmt_sql_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "sql"; info.name = "SQL script"; info.family = "table";
    info.extensions = {"sql"}; info.mediaType = "application/sql";
    info.sniff = [](registry::Bytes bytes) { return sql::Sniff(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "sql"; decoder.model = std::string(registry::kind::table);
    decoder.options = {
        {"table", "text", "", "Table to read (name or schema.name, any case, but quoted PostgreSQL names exactly); the first table with rows when absent."},
        {"source_dialect", "choice:auto|ansi|sqlite|postgres|mysql|mssql", "auto", "Lexical rules of the script: backslash escapes, comments, quoting."},
        {"source_encoding", "choice:auto|utf-8|utf-16le|utf-16be|windows-1252", "auto", "Text encoding; auto reads the byte order mark, else UTF-8."},
        {"include_header", "boolean", "true", "Put the column names in the first row."},
        {"expressions", "choice:text|reject", "text", "A value that is not a literal becomes its source text, or fails the conversion."}};
    decoder.notes = "One table from INSERT ... VALUES statements and COPY ... FROM stdin text blocks (sqlite3 .dump, mysqldump, pg_dump, SSMS and hand-written scripts). "
        "Column names and types come from the column lists and CREATE TABLE. Every other statement is skipped and counted; nothing is executed, so UPDATE, DELETE, "
        "ALTER and INSERT ... SELECT have no effect. COPY in CSV or binary form is rejected for the selected table.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "sql"; encoder.model = std::string(registry::kind::table);
    encoder.options = {
        {"table_name", "text", "data", "Table to create and fill; up to three parts separated by dots, each one quoted."},
        {"dialect", "choice:ansi|sqlite|postgres|mysql|mssql", "ansi", "Identifier quoting, literal and type names of the output."},
        {"header_row", "boolean", "true", "The first row holds the column names; otherwise they are column_1, column_2, ..."},
        {"create_table", "boolean", "true", "Write a CREATE TABLE statement before the rows."},
        {"batch_size", "integer:1..100000", "500", "Rows per INSERT statement (at most 1000 for mssql)."}};
    encoder.notes = "UTF-8 script with one CREATE TABLE and multi-row INSERT statements. Column types are inferred from the typed cells (integer, floating point, boolean, date, "
        "timestamp, time, text); empty cells become NULL. Display text and spreadsheet error types are not carried.";
    encoder.lossy = true;
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    AddSample(target, "typed-table", "CREATE TABLE \"items\" (\n  \"id\" INTEGER,\n  \"name\" TEXT,\n  \"price\" DOUBLE PRECISION,\n  \"active\" BOOLEAN,\n  \"added\" DATE\n);\n"
        "INSERT INTO \"items\" (\"id\", \"name\", \"price\", \"active\", \"added\") VALUES\n  (1, 'O''Brien; tea', 2.5, TRUE, DATE '2024-02-29'),\n  (2, NULL, -10, FALSE, NULL);\n");
    AddSample(target, "mysqldump", "-- MySQL dump 10.13\n/*!40101 SET NAMES utf8mb4 */;\nCREATE TABLE `t` (\n  `id` int NOT NULL AUTO_INCREMENT,\n  `note` varchar(40) DEFAULT NULL,\n"
        "  PRIMARY KEY (`id`)\n) ENGINE=InnoDB;\nLOCK TABLES `t` WRITE;\nINSERT INTO `t` VALUES (1,'it\\'s \\\"ok\\\"\\n'),(2,NULL);\nUNLOCK TABLES;\n");
    AddSample(target, "pg-copy", "--\n-- PostgreSQL database dump\n--\nSET standard_conforming_strings = on;\nCREATE TABLE public.t (\n    id integer NOT NULL,\n    note text\n);\n"
        "COPY public.t (id, note) FROM stdin;\n1\ta\\tb\n2\t\\N\n\\.\n");
}
