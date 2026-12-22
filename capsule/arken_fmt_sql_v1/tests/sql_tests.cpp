#include "arken_fmt_sql_v1/sql.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace sql = arken::fmt::sql;
namespace registry = arken::file_conversion::v1::registry;
using sql::CellKind;
using sql::Dialect;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::span<const std::byte> Raw(std::string_view s) { return std::as_bytes(std::span(s.data(), s.size())); }
constexpr Dialect dialects[] = {Dialect::ansi, Dialect::sqlite, Dialect::postgres, Dialect::mysql, Dialect::mssql};

sql::TableCell C(CellKind kind, std::string value) { sql::TableCell c; c.kind = kind; c.value = std::move(value); return c; }
sql::TableCell T(std::string v) { return C(CellKind::text, std::move(v)); }
sql::TableCell N(std::string v) { return C(CellKind::number, std::move(v)); }
sql::TableCell B(bool v) { return C(CellKind::boolean, v ? "true" : "false"); }
sql::TableCell D(std::string v) { return C(CellKind::date, std::move(v)); }
const sql::TableCell E{};
sql::Table Make(std::vector<std::vector<sql::TableCell>> rows) {
    sql::Table t;
    t.columns = rows.empty() ? 0 : rows[0].size();
    t.rows = std::move(rows);
    return t;
}
// "k:value|k:value\n..." with k one of e t n b d x.
std::string Show(const sql::Table& t) {
    std::string out;
    for (const auto& row : t.rows) {
        for (std::size_t i = 0; i < row.size(); ++i) {
            if (i) out += '|';
            out += "etnbdx"[static_cast<int>(row[i].kind)];
            out += ':' + row[i].value;
        }
        out += '\n';
    }
    return out;
}
std::string Entry(const sql::Report& report, std::string_view name) {
    for (const auto& [k, v] : report)
        if (k == name) return v;
    return "";
}
sql::ReadResult Good(std::string_view script, const sql::ReadOptions& options = {}) {
    auto r = sql::Read(Raw(script), options);
    Check(bool(r), "rejected: " + (r ? "" : r.failure->code + ": " + r.failure->message) + "\n" + std::string(script.substr(0, 300)));
    for (const auto& row : r.table.rows) Check(row.size() == r.table.columns, "not rectangular");
    return r;
}
void Rows(std::string_view script, const std::string& expected, const sql::ReadOptions& options = {}) {
    const auto shown = Show(Good(script, options).table);
    Check(shown == expected, "script:\n" + std::string(script) + "\nexpected:\n" + expected + "got:\n" + shown);
}
void Bad(std::string_view script, const std::string& code, const sql::ReadOptions& options = {}, const sql::Limits& limits = {}) {
    const auto r = sql::Read(Raw(script), options, limits);
    Check(!r && r.failure->code == code && r.table.rows.empty() && !r.failure->message.empty(),
        "expected " + code + ", got " + (r ? "success" : r.failure->code) + "\n" + std::string(script.substr(0, 300)));
}
sql::ReadOptions As(Dialect d) { sql::ReadOptions o; o.dialect = d; return o; }
sql::ReadOptions Named(std::string table) { sql::ReadOptions o; o.table = std::move(table); return o; }
std::string Text(const sql::Table& table, const sql::WriteOptions& options = {}) {
    const auto w = sql::Write(table, options);
    Check(bool(w), "write failed: " + (w ? "" : w.failure->code));
    Check(sql::Write(table, options).text == w.text, "encoding is not deterministic");
    return w.text;
}

// ---- Writer ----
const sql::Table& Typed() {
    static const auto table = Make({{T("id"), T("big"), T("price"), T("ok"), T("day"), T("at"), T("clock"), T("note"), T("mixed"), T("exact"), T("none")},
        {N("1"), N("9007199254740993"), N("1.50"), B(true), D("2024-02-29"), D("2024-02-29T10:11:12"), D("23:59:59"), T("it's"), N("7"), N("0.1234567890123456789"), E},
        {N("-2"), N("0"), N("1e3"), B(false), E, D("2024-03-01"), D("00:00:00.5"), T("a\\b\n"), T("x"), N("2"), E}});
    return table;
}
void Goldens() {
    sql::WriteOptions o;
    o.table = "dbo.we\"ird`]";
    Check(Text(Typed(), o) == "CREATE TABLE \"dbo\".\"we\"\"ird`]\" (\n  \"id\" INTEGER,\n  \"big\" BIGINT,\n  \"price\" DOUBLE PRECISION,\n  \"ok\" BOOLEAN,\n  \"day\" DATE,\n"
        "  \"at\" TIMESTAMP,\n  \"clock\" TIME(1),\n  \"note\" TEXT,\n  \"mixed\" TEXT,\n  \"exact\" TEXT,\n  \"none\" TEXT\n);\n"
        "INSERT INTO \"dbo\".\"we\"\"ird`]\" (\"id\", \"big\", \"price\", \"ok\", \"day\", \"at\", \"clock\", \"note\", \"mixed\", \"exact\", \"none\") VALUES\n"
        "  (1, 9007199254740993, 1.50, TRUE, DATE '2024-02-29', TIMESTAMP '2024-02-29 10:11:12', TIME '23:59:59', 'it''s', '7', '0.1234567890123456789', NULL),\n"
        "  (-2, 0, 1e3, FALSE, NULL, TIMESTAMP '2024-03-01 00:00:00', TIME '00:00:00.5', 'a\\b\n', 'x', '2', NULL);\n", "ansi golden");
    o.table = "t";
    o.dialect = Dialect::sqlite;
    Check(Text(Typed(), o).find("(1, 9007199254740993, 1.50, 1, '2024-02-29', '2024-02-29 10:11:12', '23:59:59', 'it''s', '7',") != std::string::npos, "sqlite golden");
    o.dialect = Dialect::postgres;
    Check(Text(Typed(), o).find("'00:00:00.5', E'a\\\\b\\n', 'x'") != std::string::npos, "postgres golden");
    o.dialect = Dialect::mysql;
    auto text = Text(Typed(), o);
    Check(text.find("CREATE TABLE `t` (\n  `id` INTEGER,\n  `big` BIGINT,\n  `price` DOUBLE,\n  `ok` BOOLEAN,\n  `day` DATE,\n  `at` DATETIME,\n  `clock` TIME(6),\n  `note` TEXT,") == 0
        && text.find("'a\\\\b\\n'") != std::string::npos && text.find("SET NAMES") == std::string::npos, "mysql golden");
    o.dialect = Dialect::mssql;
    text = Text(Typed(), o);
    Check(text.find("  [price] FLOAT(53) NULL,\n  [ok] BIT NULL,\n  [day] DATE NULL,\n  [at] DATETIME2 NULL,\n  [clock] TIME NULL,\n  [note] NVARCHAR(MAX) NULL,") != std::string::npos
        && text.find("1.50, 1, '2024-02-29', '2024-02-29T10:11:12', '23:59:59', N'it''s'") != std::string::npos, "mssql golden");

    // Names: trimmed, filled, de-duplicated without regard to case and never onto an existing name.
    const auto names = Make({{T(" a "), T("A"), E, T("a_2"), T("a\tb"), T("a")}, {N("1"), N("2"), N("3"), N("4"), N("5"), N("6")}});
    o = {};
    Check(Text(names, o).find("(\"a\", \"A_3\", \"column_3\", \"a_2\", \"a_b\", \"a_4\")") != std::string::npos, "column names: " + Text(names, o));
    Check(Entry(sql::Write(names, o).report, "columns_renamed") == "5", "renamed count");
    o.headerRow = false;
    o.createTable = false;
    o.batchSize = 1;
    text = Text(Make({{N("1"), T("x")}, {N("2"), E}}), o);
    Check(text == "INSERT INTO \"data\" (\"column_1\", \"column_2\") VALUES\n  (1, 'x');\nINSERT INTO \"data\" (\"column_1\", \"column_2\") VALUES\n  (2, NULL);\n", "batches");
    o.headerRow = true;
    Check(Text(Make({{T("x")}}), o) == "-- The table has no data rows.\n", "rowless script");
    // Long names stay unique and inside the dialect's limit.
    o = {};
    o.dialect = Dialect::postgres;
    const std::string longName(80, 'n');
    text = Text(Make({{T(longName), T(longName)}, {N("1"), N("2")}}), o);
    Check(text.find("\"" + std::string(63, 'n') + "\"") != std::string::npos && text.find("\"" + std::string(61, 'n') + "_2\"") != std::string::npos, "long names");
    // T-SQL: at most 1000 rows per INSERT.
    std::vector<std::vector<sql::TableCell>> many{{T("n")}};
    for (int i = 0; i < 1001; ++i) many.push_back({N(std::to_string(i))});
    o.dialect = Dialect::mssql;
    o.batchSize = 100000;
    const auto split = sql::Write(Make(many), o);
    Check(Entry(split.report, "batch_rows") == "1000" && split.text.find("INSERT", split.text.find("INSERT") + 1) != std::string::npos, "mssql batch cap");

    const auto rejected = [](const sql::Table& t, const sql::WriteOptions& w, const std::string& code, const sql::Limits& l = {}) {
        const auto r = sql::Write(t, w, l);
        Check(!r && r.failure->code == code && r.text.empty(), "writer should fail with " + code + (r ? "" : ", got " + r.failure->code));
    };
    for (const char* name : {"", ".", "a.", "a..b", "a.b.c.d", " a", "a ", "a\nb", "\xff"}) {
        o = {};
        o.table = name;
        rejected(Typed(), o, "invalid_options");
    }
    o = {};
    o.dialect = Dialect::sqlite;
    o.table = "SQLite_x";
    rejected(Typed(), o, "invalid_options");
    o = {};
    o.batchSize = 0;
    rejected(Typed(), o, "invalid_options");
    o = {};
    rejected({}, o, "empty_table");
    auto ragged = Typed();
    ragged.rows[1].pop_back();
    rejected(ragged, o, "invalid_table");
    rejected(Make({{T("a")}, {T("\xff")}}), o, "invalid_table");
    o.dialect = Dialect::postgres;
    rejected(Make({{T("a")}, {T(std::string("a\0b", 3))}}), o, "unsupported_character");
    std::vector<sql::TableCell> wide(1601, T("c"));
    rejected(Make({wide}), o, "column_limit");
    o = {};
    sql::Limits l;
    l.maximumOutputBytes = Text(Typed(), o).size();
    Check(bool(sql::Write(Typed(), o, l)), "exact output limit");
    --l.maximumOutputBytes;
    rejected(Typed(), o, "output_limit", l);
    l = {};
    l.maximumCells = 32;
    rejected(Typed(), o, "cell_limit", l);
    l = {};
    l.maximumRows = 2;
    rejected(Typed(), o, "row_limit", l);
}

const std::vector<std::string>& Nasty() {
    static const std::vector<std::string> list{"plain", "it's", "''", "'", "C:\\dir\\", "\\", "a\\'b", "a\\\nb", "a\\\r\nb", "\\N", "\\.", "tab\there", "line\nbreak", "cr\rx", "crlf\r\ny",
        "\x01\x02\x7f", "\x1a", "\b\f\v", "\xc3\xbc \xe6\xbc\xa2 \xf0\x9f\x98\x80", "\"dq\"", "`bt`", "[br]", "; -- no", "/* no */ /*!1 x */", "$(x)", "$$", "$a$b$a$", "%_", "", "  pad  ",
        "NULL", "1", "TRUE", "U&'\\0041'", "E'x'", "N'", "GO", "\nGO\n", "a' + N'b", "x','y'),('z", "2024-02-29", "0x41", "\\u0041", "\\x41"};
    return list;
}
void RoundTrips() {
    for (const auto d : dialects) {
        std::vector<std::vector<sql::TableCell>> rows{{T("n"), T("text value"), T("flag"), T("when"), T("real")}};
        for (std::size_t i = 0; i < Nasty().size(); ++i)
            rows.push_back({N(std::to_string(i)), T(Nasty()[i]), i % 3 ? B(i % 2) : E, i % 5 ? D(i % 2 ? "2024-02-29T01:02:03.25" : "1999-12-31T00:00:00") : E, i % 4 ? N("-1.5e-7") : E});
        if (d != Dialect::postgres) rows.push_back({N("99"), T(std::string("nul\0 'x' \0", 10)), E, E, E});
        const auto table = Make(rows);
        for (const std::uint32_t batch : {1u, 7u, 500u}) {
            sql::WriteOptions w;
            w.dialect = d;
            w.batchSize = batch;
            w.table = "My Table";
            const auto text = Text(table, w);
            const auto read = Good(text, As(d));
            Check(Show(read.table) == Show(table), std::string("explicit round trip ") + std::string(sql::DialectName(d)));
            Check(Show(Good(text).table) == Show(table), std::string("detected round trip ") + std::string(sql::DialectName(d)));
            Check(Entry(read.report, "selected_table") == "My Table", "selected table");
            Check(Text(read.table, w) == text, "second write differs");
        }
        // Header only.
        sql::WriteOptions w;
        w.dialect = d;
        Check(Show(Good(Text(Make({{T("a"), T("b")}}), w)).table) == "t:a|t:b\n", "header-only round trip");
    }
}

// Python's sqlite3 executes the sqlite dialect and must return the rows that were written.
void SqliteOracle() {
    if (std::system("python3 -I -c 'import sqlite3' >/dev/null 2>&1") != 0) {
        std::printf("note: python3 with sqlite3 not found, oracle skipped\n");
        return;
    }
    std::vector<std::vector<sql::TableCell>> rows{{T("n"), T("s"), T("f"), T("b"), T("d")}};
    std::string expected;
    const auto hex = [](const std::string& s) {
        std::string out;
        for (const char c : s) { char b[3]; std::snprintf(b, sizeof b, "%02x", static_cast<unsigned>(static_cast<unsigned char>(c))); out += b; }
        return out;
    };
    auto strings = Nasty();
    strings.push_back(std::string("a\0'b", 4));
    for (std::size_t i = 0; i < strings.size(); ++i) {
        rows.push_back({N(std::to_string(i * 100000000)), T(strings[i]), i % 2 ? N("0.1") : E, B(i % 3 == 0), D("2024-02-29T01:02:03")});
        expected += std::to_string(i * 100000000) + "," + hex(strings[i]) + "," + (i % 2 ? "0.1" : "None") + "," + (i % 3 == 0 ? "1" : "0") + ",2024-02-29 01:02:03\n";
    }
    sql::WriteOptions w;
    w.dialect = Dialect::sqlite;
    w.table = "main.q\"t";
    w.batchSize = 10;
    const std::string input = Text(Make(rows), w) + "\x1e" + expected;
    auto* pipe = popen("python3 -I -c '"
        "import sys,sqlite3\n"
        "script,want=sys.stdin.buffer.read().decode(\"utf-8\").split(\"\\x1e\")\n"
        "db=sqlite3.connect(\":memory:\"); db.executescript(script)\n"
        "got=\"\".join(\",\".join([str(n),s.encode().hex(),str(f),str(b),d])+\"\\n\" for n,s,f,b,d in db.execute(\"select * from \\\"q\\\"\\\"t\\\"\"))\n"
        "sys.exit(0 if got==want else 3)'", "w");
    Check(pipe != nullptr, "cannot start python3");
    Check(std::fwrite(input.data(), 1, input.size(), pipe) == input.size(), "cannot write to python3");
    Check(pclose(pipe) == 0, "sqlite3 returned other rows than were written");
}

// ---- Reader ----
void Reading() {
    // Column lists, reordered and partial; positional rows; union of lists.
    Rows("CREATE TABLE t (a INT, b TEXT, c BOOLEAN);\nINSERT INTO t (B, a) VALUES ('x', 1), ('y', 2);\nINSERT INTO t VALUES (3, 'z', 1);",
        "t:a|t:b|t:c\nn:1|t:x|e:\nn:2|t:y|e:\nn:3|t:z|b:true\n");
    Rows("INSERT INTO t (a) VALUES (1); INSERT INTO t (b, a) VALUES (2, 3);", "t:a|t:b\nn:1|e:\nn:3|n:2\n");
    Rows("INSERT INTO t VALUES (1, NULL, 'x')", "t:column_1|t:column_2|t:column_3\nn:1|e:|t:x\n");
    Rows("create table t(id int); alter table t add x int; insert into t values (1, 2);", "t:id|t:column_2\nn:1|n:2\n");
    // Numbers and their spelling.
    Rows("INSERT INTO t VALUES (+1, -2, .5, 5., 007, 1E5, -0.0, 12345678901234567890);", "n:1|n:-2|n:0.5|n:5|n:7|n:1E5|n:-0.0|n:12345678901234567890\n",
        [] { sql::ReadOptions o; o.includeHeader = false; return o; }());
    // Literals of every kind.
    Rows("INSERT INTO t VALUES (TRUE, false, X'0aFF', b'0101', 0x1f, N'n', 'a' 'b', DATE '2024-01-02', TIMESTAMP '2024-01-02 03:04:05', TIME '01:02:03', DEFAULT);",
        "b:true|b:false|t:0x0AFF|t:0b0101|t:0x1F|t:n|t:ab|d:2024-01-02|d:2024-01-02T03:04:05|d:01:02:03|e:\n", [] { sql::ReadOptions o; o.includeHeader = false; return o; }());
    // Declared types decide what quoted and bare values are.
    Rows("CREATE TABLE t (n NUMERIC(10,2), s VARCHAR(9), d DATE, ts TIMESTAMP, b BOOLEAN, raw BYTEA, KEY TEXT);\n"
         "INSERT INTO t VALUES ('1.50', 42, '2024-01-02', '2024-01-02 03:04:05.6', 't', 'q', 'k'), ('n/a', 'x', 'soon', '2024-1-2 3:04', '0', NULL, NULL);",
        "t:n|t:s|t:d|t:ts|t:b|t:raw|t:KEY\nn:1.50|t:42|d:2024-01-02|d:2024-01-02T03:04:05.6|b:true|t:q|t:k\nt:n/a|t:x|t:soon|d:2024-01-02T03:04:00|b:false|e:|e:\n");
    // Comments, table constraints, nested parentheses, semicolons in text.
    Rows("/* a; 'b */ -- it's\nCREATE TEMP TABLE IF NOT EXISTS \"s\".\"t;\" (\"a)\" INTEGER DEFAULT (1+(2)) CHECK (\"a)\" IN (1,2)), CONSTRAINT pk PRIMARY KEY (\"a)\"), UNIQUE (\"a)\"), FOREIGN KEY (x) REFERENCES y(z));"
         "INSERT INTO \"t;\" VALUES (1 /* ) */);", "t:a)\nn:1\n");
    // Table selection.
    const std::string_view two = "CREATE TABLE a (x INT); CREATE TABLE s.b (y INT); INSERT INTO sqlite_sequence VALUES ('a', 1); INSERT INTO a VALUES (1); INSERT INTO s.b VALUES (2),(3); INSERT INTO A VALUES (4);";
    Rows(two, "t:x\nn:1\nn:4\n");
    Rows(two, "t:y\nn:2\nn:3\n", Named("B"));
    Rows(two, "t:y\nn:2\nn:3\n", Named("S.b"));
    Rows(two, "t:column_1|t:column_2\nt:a|n:1\n", Named("sqlite_sequence"));
    auto r = Good(two);
    Check(Entry(r.report, "tables") == "3" && Entry(r.report, "table_rows") == "a: 2" && Entry(r.report, "rows_of_other_tables_not_read") == "3", "table report");
    Bad(two, "table_not_found", Named("c"));
    // Skipped statements are counted, never applied.
    r = Good("BEGIN; INSERT INTO t VALUES (1); UPDATE t SET a = 2; DELETE FROM t; INSERT INTO t SELECT * FROM u; COMMIT;");
    Check(r.table.rows.size() == 2 && Entry(r.report, "statements_skipped") == "5" && Entry(r.report, "data_changes_not_applied") == "2" && Entry(r.report, "inserts_without_literal_rows") == "1", "skip report");
    // Conflict clauses, modifiers.
    Rows("INSERT OR REPLACE INTO t (a) VALUES (1) ON CONFLICT (a) DO UPDATE SET a = 5 RETURNING a; REPLACE INTO t (a) VALUES (2);", "t:a\nn:1\nn:2\n");
    Rows("INSERT INTO t (id) OVERRIDING SYSTEM VALUE VALUES (1) RETURNING id;", "t:id\nn:1\n");
    // Constant expressions fold; others keep their text or are refused.
    Rows("INSERT INTO t (a,b,c,d,e,f) VALUES (CAST('1.5' AS DECIMAL(5,2)), 'x'||chr(10)||'y', replace('a\\nb','\\n',char(10)), ('p'), now(), a + 1);",
        "t:a|t:b|t:c|t:d|t:e|t:f\nn:1.5|t:x\ny|t:a\nb|t:p|t:now()|t:a + 1\n");
    r = Good("INSERT INTO t VALUES (f(1, ')'), 2);");
    Check(Show(r.table) == "t:column_1|t:column_2\nt:f(1, ')')|n:2\n" && Entry(r.report, "expressions_as_text") == "1", "expression text");
    sql::ReadOptions strict;
    strict.rejectExpressions = true;
    Bad("INSERT INTO t VALUES (now());", "unsupported_expression", strict);
    // No semicolons at all; the last statement may stay open when none was closed.
    Rows("INSERT INTO t (a) VALUES (1)\nINSERT INTO t (a) VALUES (2)", "t:a\nn:1\nn:2\n");
    // CREATE TABLE only: one table gives its header, several are ambiguous.
    Rows("CREATE TABLE t (a INT, b INT);", "t:a|t:b\n");
    Bad("CREATE TABLE t (a INT); CREATE TABLE u (b INT);", "no_rows");
    Rows("CREATE TABLE t (a INT); CREATE TABLE u (b INT);", "t:b\n", Named("u"));
}
void Sqlite() {
    Rows("PRAGMA foreign_keys=OFF;\nBEGIN TRANSACTION;\nCREATE TABLE [t x] (id INTEGER PRIMARY KEY AUTOINCREMENT, `s` , \"k\" TEXT);\n"
         "INSERT INTO \"t x\" VALUES(1,replace(replace('a\\r\\nb','\\r',char(13)),'\\n',char(10)),unistr('\\u0001\\\\x'));\nINSERT INTO \"t x\" VALUES(2,CAST(X'610062' AS TEXT),'C:\\');\n"
         "CREATE TRIGGER g AFTER INSERT ON [t x] BEGIN INSERT INTO log VALUES (CASE WHEN 1 THEN 2 ELSE 3 END); END;\nINSERT INTO [t x] VALUES(3,1,'z');\nCOMMIT;\n",
        std::string("t:id|t:s|t:k\nn:1|t:a\r\nb|t:\x01\\x\nn:2|t:a") + '\0' + "b|t:C:\\\nn:3|n:1|t:z\n");
    const auto r = Good(".mode csv\nPRAGMA x;\nINSERT INTO t VALUES(\"dq\");\n");
    Check(Show(r.table) == "t:column_1\nt:dq\n" && Entry(r.report, "client_commands_skipped") == "1" && Entry(r.report, "double_quoted_strings") == "1", "sqlite leniency");
}
void MySql() {
    const std::string script = "/*M!999999\\- enable the sandbox mode */ \n-- MySQL dump 10.13  Distrib 8.0\n/*!40101 SET NAMES utf8mb4 */;\nDROP TABLE IF EXISTS `t`;\n"
        "CREATE TABLE `t` (\n  `id` int unsigned NOT NULL AUTO_INCREMENT COMMENT 'a, b)',\n  `s` varchar(10) DEFAULT '',\n  `e` enum('x','y') DEFAULT NULL,\n  `ts` datetime DEFAULT NULL,\n"
        "  /*!50705 `loc` GEOMETRY NOT NULL,*/\n  `bin` varbinary(4),\n  PRIMARY KEY (`id`),\n  KEY `k` (`s`),\n  UNIQUE KEY `u` (`e`)\n) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;\n\nLOCK TABLES `t` WRITE;\n"
        "/*!40000 ALTER TABLE `t` DISABLE KEYS */;\nINSERT INTO `t` VALUES (1,'it\\'s \\\\ \\\"q\\\" \\n\\Z\\%','x','2024-01-02 03:04:05',/*!50705 0x01,*/_binary '\\0\xff'),(2,'a''b',NULL,'0000-00-00 00:00:00',/*!50705 '',*/_binary 'ok');\n"
        "UNLOCK TABLES;\nDELIMITER ;;\n/*!50003 CREATE*/ /*!50017 DEFINER=`root`@`%`*/ /*!50003 TRIGGER `g` BEFORE INSERT ON `t` FOR EACH ROW BEGIN\n  IF 1 THEN INSERT INTO log VALUES (1); END IF;\nEND */;;\nDELIMITER ;\n"
        "INSERT IGNORE INTO `t` SET `id` = 3, s = CONCAT('p', ',q');\n# comment 'x\nINSERT INTO `t` (`id`) VALUES (4) ON DUPLICATE KEY UPDATE `id` = `id` + 1;\n-- Dump completed\n";
    const auto r = Good(script);
    Check(Show(r.table) == "t:id|t:s|t:e|t:ts|t:loc|t:bin\nn:1|t:it's \\ \"q\" \n\x1a\\%|t:x|d:2024-01-02T03:04:05|t:0x01|t:0x00FF\nn:2|t:a'b|e:|t:0000-00-00 00:00:00|t:|t:ok\nn:3|t:p,q|e:|e:|e:|e:\nn:4|e:|e:|e:|e:|e:\n",
        "mysqldump:\n" + Show(r.table));
    Check(Entry(r.report, "inserts_inside_routines") == "1" && Entry(r.report, "insert_clauses_ignored") == "1" && Entry(r.report, "source_dialect") == "mysql", "mysqldump report");
    Rows("SET sql_mode='NO_BACKSLASH_ESCAPES';\nINSERT INTO `t` VALUES ('C:\\','x');", "t:column_1|t:column_2\nt:C:\\|t:x\n");
    Rows("INSERT INTO `t` VALUES (\"a\\\"b\", 1), ROW(\\N, 2);", "t:column_1|t:column_2\nt:a\"b|n:1\ne:|n:2\n");
    // No marker of the dialect: \' alone decides, after the standard reading failed.
    const auto g = Good("INSERT INTO t VALUES ('it\\'s, ok', 1);");
    Check(Show(g.table) == "t:column_1|t:column_2\nt:it's, ok|n:1\n" && Entry(g.report, "source_dialect") == "mysql", "backslash fallback");
    Rows("INSERT INTO t VALUES ('C:\\', 'x');", "t:column_1|t:column_2\nt:C:\\|t:x\n");
}
void Postgres() {
    const std::string script = "--\n-- PostgreSQL database dump\n--\n\\restrict abc'\nSET standard_conforming_strings = on;\nSELECT pg_catalog.set_config('search_path', '', false);\n"
        "CREATE FUNCTION public.f() RETURNS trigger LANGUAGE plpgsql AS $_$ BEGIN INSERT INTO x VALUES (';'); END; $_$;\n"
        "CREATE TABLE public.t (\n    id integer NOT NULL,\n    note character varying(20) DEFAULT 'a,b'::character varying,\n    ok boolean,\n    at timestamp without time zone,\n    CONSTRAINT c CHECK ((id > 0))\n);\n"
        "COPY public.t (id, note, ok, at) FROM stdin;\n1\ta\\tb\\\\c\\n\tt\t2024-01-02 03:04:05.5\n2\t\\N\tf\t\\N\n3\t\t\\N\t\\N\n4\t\\x41\\102\\N\t\\N\t2024-01-02 03:04:05+00\n\\.\n\n"
        "COPY public.empty (a) FROM stdin;\n\\.\nCOPY public.u (a) FROM stdin;\nINSERT INTO public.t VALUES (9);\n'\n\\.\nINSERT INTO public.t (id, note) VALUES (5, E'x\\ty\\x41\\u00e9'), (6, 'C:\\');\n"
        "SELECT pg_catalog.setval('public.s', 5, true);\n\\unrestrict abc\n";
    const auto r = Good(script);
    Check(Show(r.table) == "t:id|t:note|t:ok|t:at\nn:1|t:a\tb\\c\n|b:true|d:2024-01-02T03:04:05.5\nn:2|e:|b:false|e:\nn:3|t:|e:|e:\nn:4|t:ABN|e:|t:2024-01-02 03:04:05+00\nn:5|t:x\tyA\xc3\xa9|e:|e:\nn:6|t:C:\\|e:|e:\n",
        "pg_dump:\n" + Show(r.table));
    Check(Entry(r.report, "copy_blocks") == "3" && Entry(r.report, "rows_of_other_tables_not_read") == "2" && Entry(r.report, "client_commands_skipped") == "2", "pg_dump report");
    std::string crlf;
    for (const char c : script) { if (c == '\n') crlf += '\r'; crlf += c; }
    Check(Show(Good(crlf).table) == Show(r.table), "CRLF pg_dump");
    Rows("SET standard_conforming_strings = off;\nINSERT INTO t VALUES ('a\\'b');", "t:column_1\nt:a'b\n");
    Rows("COPY t FROM stdin WITH DELIMITER '|' NULL AS '';\n1|x|\n\\.\n", "t:column_1|t:column_2|t:column_3\nn:1|t:x|e:\n");
    Rows("COPY t (a) FROM stdin;\n\\.\nINSERT INTO t VALUES ('{1}'::integer[], 'x'::text, '5'::numeric(3,1), $$do'l$$, U&'\\00e9!0041' UESCAPE '!');",
        "t:a|t:column_2|t:column_3|t:column_4|t:column_5\nt:{1}|t:x|n:5|t:do'l|t:\\00e9A\n");
    Rows("SET client_encoding = 'UTF8';\nINSERT INTO \"T\" VALUES (1); INSERT INTO t VALUES (2); INSERT INTO T VALUES (3);", "t:column_1\nn:2\nn:3\n", Named("t"));
    Bad("COPY t (a) FROM stdin WITH (FORMAT csv);\n1\n\\.\n", "unsupported_variant");
    Bad("COPY t (a) FROM stdin;\n1\t2\n\\.\n", "column_count_mismatch");
    Bad("COPY t (a, b) FROM stdin;\n1\n\\.\n", "column_count_mismatch");
    Bad("COPY t (a) FROM stdin;\n1\n", "truncated");
}
void SqlServer() {
    Rows("USE [db]\nGO\nSET IDENTITY_INSERT [dbo].[T] ON \n\nINSERT [dbo].[T] ([Id], [N]]ame], [At], [M]) VALUES (1, N'O''Hara', CAST(0x0000901A00000000 AS DateTime), CAST(12.5000 AS Decimal(18, 4)))\n"
         "INSERT [dbo].[T] ([Id], [N]]ame], [At], [M]) VALUES (2, N'a\\\nb' + NCHAR(9) + N'c', CAST(N'2020-01-02T03:04:05.123' AS DateTime2), $1.5)\nSET IDENTITY_INSERT [dbo].[T] OFF\nGO\n"
         "CREATE PROCEDURE p AS BEGIN\nINSERT INTO [dbo].[T] ([Id]) VALUES (9);\nEND\nGO\nINSERT INTO T (Id) VALUES (3);\nGO 2\n",
        "t:Id|t:N]ame|t:At|t:M\nn:1|t:O'Hara|d:2001-01-01T00:00:00|n:12.5000\nn:2|t:ab\tc|d:2020-01-02T03:04:05.123|n:1.5\nn:3|e:|e:|e:\n");
    // SSMS saves UTF-16 with a byte order mark.
    const std::string_view text = "INSERT [T] ([a]) VALUES (N'\xc3\xa9\xf0\x9f\x98\x80')\r\nGO\r\n";
    for (const bool little : {true, false}) {
        std::string wide = little ? "\xff\xfe" : "\xfe\xff";
        const auto unit = [&](unsigned u) { const char low = static_cast<char>(u & 255), high = static_cast<char>(u >> 8); wide += little ? low : high; wide += little ? high : low; };
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto c = static_cast<unsigned char>(text[i]);
            if (c == 0xc3) { unit(0xe9); ++i; }
            else if (c == 0xf0) { unit(0xd83d); unit(0xde00); i += 3; }
            else unit(c);
        }
        Rows(wide, "t:a\nt:\xc3\xa9\xf0\x9f\x98\x80\n");
        Check(sql::Sniff(Raw(wide)), "UTF-16 sniff");
        Bad(std::string_view(wide).substr(0, wide.size() - 1), "truncated");
        std::string lone = wide.substr(0, 2);
        wide = lone;
        unit(0xd800);
        Bad(wide, "invalid_encoding");
    }
}
void Oracle() {
    Rows("REM it's\nSET DEFINE OFF;\nINSERT ALL\n INTO t (a, d) VALUES (1, TO_DATE('2024-01-02 03:04:05', 'YYYY-MM-DD HH24:MI:SS'))\n INTO t (a, d) VALUES (2, TO_DATE('02-01-2024','DD-MM-YYYY'))\nSELECT * FROM dual;\n"
         "INSERT INTO t (a, d) VALUES (3, q'[it's]');\nBEGIN\n  INSERT INTO t (a) VALUES (4);\nEND;\n/\nCOMMIT;\n",
        "t:a|t:d\nn:1|d:2024-01-02T03:04:05\nn:2|t:TO_DATE('02-01-2024','DD-MM-YYYY')\nn:3|t:it's\n");
}
void Encodings() {
    Bad("INSERT INTO t VALUES ('\xe9');", "invalid_encoding");
    sql::ReadOptions o;
    o.encoding = sql::Encoding::windows1252;
    Rows("INSERT INTO t VALUES ('\xe9\x80');", "t:column_1\nt:\xc3\xa9\xe2\x82\xac\n", o);
    const auto r = Good("SET client_encoding = 'LATIN1';\nINSERT INTO t VALUES ('\xe9');");
    Check(Show(r.table) == "t:column_1\nt:\xc3\xa9\n" && Entry(r.report, "source_encoding") == "windows-1252", "declared LATIN1");
    Rows("\xef\xbb\xbfINSERT INTO t VALUES (1);", "t:column_1\nn:1\n");
    // Bytes outside the selected table are never decoded.
    Rows("INSERT INTO t VALUES (1); INSERT INTO u VALUES ('\xe9');", "t:column_1\nn:1\n");
}
void Rejections() {
    Bad("", "no_tables");
    Bad("hello world", "no_tables");
    Bad("SELECT 1;", "no_tables");
    Bad("INSERT INTO t SELECT 1;", "no_rows");
    Bad("INSERT INTO t (a, b) VALUES (1);", "column_count_mismatch");
    Bad("INSERT INTO t (a) VALUES (1, 2);", "column_count_mismatch");
    Bad("INSERT INTO t (a, A) VALUES (1, 2);", "syntax_error");
    Bad("INSERT INTO t VALUES (1, , 2);", "syntax_error");
    Bad("INSERT INTO t VALUES (1) (2);", "syntax_error");
    Bad("INSERT INTO t VALUES 1;", "syntax_error");
    Bad("INSERT INTO t VALUES (1;", "syntax_error");
    Bad("INSERT INTO t VALUES (1", "truncated");
    Bad("INSERT INTO t VALUES ('a", "truncated");
    Bad("INSERT INTO t VALUES (1); /* open", "truncated");
    Bad("INSERT INTO t VALUES (1); INSERT INTO t VALUES (2)", "truncated");
    Bad("INSERT INTO t VALUES (X'0g');", "syntax_error");
    Bad("CREATE TABLE t (a INT", "truncated");
    Bad("INSERT INTO \"t VALUES (1);", "truncated");
    Bad("SET client_encoding = 'UTF8';\nDO $$ BEGIN", "truncated");
    Bad("SET client_encoding = 'UTF8';\nINSERT INTO t VALUES (E'\\ud800');", "invalid_encoding");
    Bad("INSERT INTO t VALUES (E'\\u12');", "syntax_error");
    // Deep nesting is no recursion problem: it stays source text.
    const std::string deep = "INSERT INTO t VALUES (" + std::string(200000, '(') + "1" + std::string(200000, ')') + ");";
    Check(Good(deep).table.rows[1][0].value.size() == 400001, "deep parentheses");
}
void Bounds() {
    const std::string_view script = "INSERT INTO t (a, b) VALUES (1, 'four'), (2, 'xx');";
    const auto edge = [&](auto member, std::uint64_t enough, const std::string& code) {
        sql::Limits l;
        l.*member = static_cast<std::remove_reference_t<decltype(l.*member)>>(enough);
        Check(bool(sql::Read(Raw(script), {}, l)), "limit " + code + " too tight");
        l.*member = static_cast<std::remove_reference_t<decltype(l.*member)>>(enough - 1);
        Bad(script, code, {}, l);
    };
    edge(&sql::Limits::maximumSourceBytes, script.size(), "source_limit");
    edge(&sql::Limits::maximumCells, 6, "cell_limit");
    edge(&sql::Limits::maximumRows, 3, "row_limit");
    edge(&sql::Limits::maximumColumns, 2, "column_limit");
    edge(&sql::Limits::maximumCellBytes, 4, "cell_size_limit");
    edge(&sql::Limits::maximumTextBytes, 1 + 2 + 8, "text_limit");
    edge(&sql::Limits::maximumTables, 1, "limit_exceeded");
    // One value in the last of many declared columns still counts every cell of its row.
    std::string wide = "CREATE TABLE t (c0 INT";
    for (int i = 1; i < 1000; ++i) wide += ", c" + std::to_string(i) + " INT";
    wide += "); INSERT INTO t (c999) VALUES (1)";
    for (int i = 0; i < 2000; ++i) wide += ",(1)";
    Bad(wide + ";", "cell_limit");
    // replace() cannot be used to blow up memory: 10^k growth stops at the cell bound.
    std::string bomb = "'aaaaaaaaaa'";
    for (int i = 0; i < 12; ++i) bomb = "replace(" + bomb + ",'a','aaaaaaaaaa')";
    Bad("INSERT INTO t VALUES (" + bomb + ");", "cell_size_limit");
    std::string repeat = "'aaaaaaaaaa'";
    for (int i = 0; i < 5; ++i) repeat = "replace(" + repeat + ",'a','aaaaaaaaaa')";
    std::string many = "INSERT INTO t VALUES (replace(" + repeat + ",'a','a'))";
    for (int i = 0; i < 400; ++i) many += ",(replace(replace(" + repeat + ",'aaaaa','b'),'b','c'))";
    sql::Limits l;
    l.maximumFoldBytes = 32 * 1024 * 1024;
    Bad(many + ";", "limit_exceeded", {}, l);
}

// Every cut either fails or falls after a complete statement, and then keeps whole rows.
void Truncations(const std::string& script, const sql::ReadOptions& options) {
    const auto full = Good(script, options);
    for (std::size_t cut = 0; cut < script.size(); ++cut) {
        const auto head = std::string_view(script).substr(0, cut);
        const auto r = sql::Read(Raw(head), options);
        if (!r) {
            Check(!r.failure->code.empty() && r.table.rows.empty(), "failure without a code");
            continue;
        }
        Check(r.table.rows.size() <= full.table.rows.size() && r.table.columns <= full.table.columns, "a prefix grew the table");
        // Text that follows the last terminator must be a comment or a statement without rows.
        const auto end = head.find_last_of(";.");
        if (Entry(r.report, "final_statement_unterminated") == "true") {
            Check(end == std::string_view::npos || head.find(';') == std::string_view::npos, "a truncated statement was accepted: " + std::string(head));
            continue;
        }
        Check(end != std::string_view::npos, "a truncated statement was accepted: " + std::string(head));
        auto rest = head.substr(end + 1);
        while (!rest.empty() && (rest.front() == '\n' || rest.front() == '\r' || rest.front() == ' ')) rest.remove_prefix(1);
        Check(rest.empty() || rest.substr(0, 2) == "--" || rest.substr(0, 6) == "COMMIT" || rest.front() == '\\', "accepted after a cut: " + std::string(rest));
    }
}
void Sweeps() {
    registry::Registry formats;
    arken_fmt_sql_register(formats);
    std::vector<std::string> scripts;
    for (const auto& s : formats.samples()) scripts.emplace_back(reinterpret_cast<const char*>(s.bytes.data()), s.bytes.size());
    for (const auto& s : scripts) Truncations(s, {});
    for (const auto d : dialects) {
        sql::WriteOptions w;
        w.dialect = d;
        w.batchSize = 1;
        scripts.push_back(Text(Typed(), w));
        Truncations(scripts.back(), As(d));
    }
    std::uint32_t seed = 20261222;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    constexpr std::string_view tokens[] = {"'", "\"", "`", "[", "]", "(", ")", ",", ";", "\\", "--", "/*", "*/", "/*!", "$$", "\n", "GO\n", "\\.\n", "INSERT INTO t VALUES (", "NULL", "E'", "U&'", "X'",
        "DELIMITER //\n", "COPY t FROM stdin;\n", "\0", "\xff", "BEGIN ", "END ", "||", "::text", "CAST(", "replace(", "q'[", "SET sql_mode='", "0x", "1e", "."};
    std::size_t accepted = 0, rejected = 0;
    for (int round = 0; round < 12000; ++round) {
        auto text = scripts[next() % scripts.size()];
        for (std::uint32_t edits = 1 + next() % 4; edits; --edits) {
            const auto at = next() % (text.size() + 1);
            switch (next() % 4) {
            case 0: if (at < text.size()) text[at] = static_cast<char>(next()); break;
            case 1: text.erase(at, next() % 20); break;
            case 2: text.insert(at, tokens[next() % std::size(tokens)]); break;
            default: text.insert(at, text.substr(next() % text.size(), next() % 60)); break;
            }
            if (text.empty()) text = ";";
        }
        const auto options = As(static_cast<Dialect>(next() % 6));
        const auto r = sql::Read(Raw(text), options);
        if (!r) { ++rejected; Check(!r.failure->code.empty() && !r.failure->message.empty(), "untyped failure"); continue; }
        ++accepted;
        for (const auto& row : r.table.rows) Check(row.size() == r.table.columns, "mutation: not rectangular");
        sql::WriteOptions w;
        w.dialect = dialects[next() % 5];
        const auto written = sql::Write(r.table, w);
        if (!written) { Check(written.failure->code == "unsupported_character", "mutation: write failed with " + written.failure->code); continue; }
        const auto again = sql::Read(Raw(written.text), As(w.dialect));
        Check(bool(again) && again.table.rows.size() == r.table.rows.size() && again.table.columns == r.table.columns, "mutation: rewritten script did not read back");
        (void)sql::Sniff(Raw(text));
    }
    Check(accepted > 500 && rejected > 500, "mutation sweep lost its balance");
    std::printf("mutations: %zu accepted, %zu rejected\n", accepted, rejected);
}

void Sniffing() {
    for (const char* yes : {"INSERT INTO t VALUES (1);", "-- x\n\n/* y */ create table t (a int);", "PRAGMA foreign_keys=OFF;\n", "/*!40101 SET x */;", "-- MySQL dump 10", "SET NAMES utf8;", "USE [db]\nGO\n",
             "\xef\xbb\xbf" "DROP TABLE t;", "BEGIN TRANSACTION;"})
        Check(sql::Sniff(Raw(yes)), std::string("not recognised: ") + yes);
    for (const char* no : {"", "a,b\n1,2\n", "---\nkey: value\n", "# Title\n\ncreate table\n", "{\"a\":1}", "Insert into the slot a coin.", "WEBVTT\n", "<html>", "/* css */ a { b: c; }", "select", "-- \n", "/*"})
        Check(!sql::Sniff(Raw(no)), std::string("wrongly recognised: ") + no);
    Check(!sql::Sniff(Raw(std::string_view("INSERT INTO t VALUES (\0);", 26))), "binary recognised");
}
// Found by independent review.
void Review() {
    // Two backslash quotes also read as one standard expression.
    Rows("INSERT INTO t VALUES ('it\\'s', 'b\\'c');", "t:column_1|t:column_2\nt:it's|t:b'c\n");
    sql::ReadOptions strict;
    strict.rejectExpressions = true;
    Rows("INSERT INTO t VALUES ('it\\'s', 'b\\'c');", "t:column_1|t:column_2\nt:it's|t:b'c\n", strict);
    Rows("INSERT INTO t VALUES (now(), 'c:\\');", "t:column_1|t:column_2\nt:now()|t:c:\\\n");
    // PostgreSQL names that differ only in case are two columns.
    const std::string pg = "SET client_encoding = 'UTF8';\n";
    Rows(pg + "CREATE TABLE t (\"a\" int, \"A\" int, b text);\nINSERT INTO t VALUES (1,2,'x');\n", "t:a|t:A|t:b\nn:1|n:2|t:x\n");
    Rows(pg + "INSERT INTO t (\"a\",\"A\") VALUES (1,2);\nINSERT INTO t (\"A\",a) VALUES (3,4);\n", "t:a|t:A\nn:1|n:2\nn:4|n:3\n");
    Rows("CREATE TABLE t (\"a\" int, \"A\" int);\nCOPY t (\"A\", a) FROM stdin;\n1\t2\n\\.\n", "t:a|t:A\nn:2|n:1\n");
    Bad("CREATE TABLE t (\"a\" int, \"A\" int, b text);\nINSERT INTO t VALUES (1,2,'x');\n", "syntax_error");
    // COPY options and line breaks escaped by a backslash.
    Rows("COPY t (a,b) FROM stdin WITH (FORMAT text, HEADER true);\na\tb\n1\tx\n\\.\n", "t:a|t:b\nn:1|t:x\n");
    Rows("COPY t (a,b) FROM stdin WITH (HEADER false);\na\tb\n\\.\n", "t:a|t:b\nt:a|t:b\n");
    Bad("COPY t (a) FROM stdin WITH (FORMAT 'csv');\n\"a\"\n\\.\n", "unsupported_variant");
    Rows("COPY t (a,b) FROM stdin;\n1\tx\\\ny\n2\tz\\\\\n\\.\n", "t:a|t:b\nn:1|t:x\ny\nn:2|t:z\\\n");
    Bad("COPY t (a) FROM stdin;\nx\\\n\\.\n", "truncated");
    // Rows of one statement or block are equally wide.
    Bad("INSERT INTO t VALUES (1,2),(3);", "column_count_mismatch");
    Bad("INSERT INTO t VALUES (1),(2,3);", "column_count_mismatch");
    Bad("COPY t FROM stdin;\n1\t2\n3\n\\.\n", "column_count_mismatch");
    // Dialect markers: # comments with an apostrophe, quoted names with one.
    Rows("# phpMyAdmin SQL Dump\n# Don't edit\nCREATE TABLE `t` (`a` int, `b` text) TYPE=MyISAM;\nINSERT INTO `t` VALUES (1, 'it\\'s');\n", "t:a|t:b\nn:1|t:it's\n");
    Rows("# Don't edit\nINSERT INTO `t` VALUES (1, 'it\\'s');\n", "t:column_1|t:column_2\nn:1|t:it's\n");
    Rows("BEGIN TRANSACTION;\nCREATE TABLE t (\"a'b\" text);\nINSERT INTO t VALUES ('x\\\ngo\ny');\nCOMMIT;\n", "t:a'b\nt:x\\\ngo\ny\n");
    // Rows read before a DROP TABLE are reported.
    Check(Entry(Good("DROP TABLE IF EXISTS t;\nINSERT INTO t VALUES (1);\n").report, "data_changes_not_applied").empty(), "drop before rows");
    Check(Entry(Good("INSERT INTO t VALUES (1);\nDROP TABLE IF EXISTS x, t;\nINSERT INTO t VALUES (2);\n").report, "data_changes_not_applied") == "1", "drop after rows");
    Rows("INSERT INTO t VALUES (date('2020-01-01 10:00:00'));", "t:column_1\nd:2020-01-01\n");
    Rows("INSERT INTO t VALUES (1-\n,UNISTR(-\r\n'a\\00e4'||-\n'b')-\n);", "t:column_1|t:column_2\nn:1|t:a\xc3\xa4" "b\n"); // SQL*Plus continuation
    // T-SQL cuts a concatenation of short literals at 4000 characters unless it starts as MAX.
    sql::WriteOptions o;
    o.dialect = Dialect::mssql;
    const auto table = Make({{T("a")}, {T(std::string(3000, 'x') + "$(" + std::string(3000, 'y'))}});
    const auto text = Text(table, o);
    Check(text.find("(CAST(N'' AS NVARCHAR(MAX)) + N'xxx") != std::string::npos, "long split literal");
    Check(Show(Good(text, As(Dialect::mssql)).table) == Show(table), "long split literal read back");
}

void Registry() {
    registry::Registry formats;
    arken_fmt_sql_register(formats);
    const auto* info = formats.format("sql");
    Check(info && formats.formatForFileName("Dump.SQL") == info && info->mediaType == "application/sql" && info->family == "table", "format lookup");
    for (const auto& sample : formats.samples()) {
        Check(info->sniff(sample.bytes), "sniff rejected its own sample " + sample.name);
        const auto once = formats.convert("sql", "sql", sample.bytes);
        Check(bool(once) && once.route == "decode:table:encode" && once.lossy, "sample failed: " + sample.name);
        const auto twice = formats.convert("sql", "sql", once.bytes);
        Check(bool(twice) && twice.bytes == once.bytes, "sample is not stable: " + sample.name);
        for (const auto* steps : {&formats.decoders()[0].options, &formats.encoders()[0].options})
            for (const auto& spec : *steps) {
                if (spec.type.rfind("choice:", 0) == 0) {
                    for (std::size_t at = 7; at < spec.type.size();) {
                        const auto end = std::min(spec.type.find('|', at), spec.type.size());
                        registry::Options o;
                        o.set(spec.name, spec.type.substr(at, end - at));
                        const auto r = formats.convert("sql", "sql", sample.bytes, o);
                        // A wrong encoding or dialect may fail, but only with a reason.
                        Check(bool(r) || !r.failure->code.empty(), "option " + spec.name);
                        if (spec.name == "dialect") Check(bool(r), "dialect option failed");
                        at = end + 1;
                    }
                }
                registry::Options bad;
                bad.set(spec.name, spec.type == "text" ? std::string(2000, 'x') : "?");
                const auto r = formats.convert("sql", "sql", sample.bytes, bad);
                Check(!r && r.failure->code == "invalid_options", "bad value accepted for " + spec.name);
            }
    }
    const auto& sample = formats.samples()[1];
    registry::Options o;
    o.set("table_name", "x");
    o.set("dialect", "mssql");
    o.set("create_table", "false");
    o.set("table", "t");
    const auto r = formats.convert("sql", "sql", sample.bytes, o);
    Check(bool(r) && std::string(reinterpret_cast<const char*>(r.bytes.data()), r.bytes.size())
        == "INSERT INTO [x] ([id], [note]) VALUES\n  (1, N'it''s \"ok\"\n'),\n  (2, NULL);\n", "registry options");
    registry::Options unknown;
    unknown.set("quality", "5");
    Check(formats.convert("sql", "sql", sample.bytes, unknown).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumItems = 3;
    Check(formats.convert("sql", "sql", sample.bytes, {}, limits).failure->code == "cell_limit", "registry item limit ignored");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(sql::revision).c_str()); return 0; }
    int failures = 0;
    const auto run = [&](const char* name, void (*test)()) {
        try { test(); } catch (const std::exception& error) { ++failures; std::fprintf(stderr, "FAILED %s: %s\n", name, error.what()); }
    };
    run("goldens", Goldens); run("round trips", RoundTrips); run("sqlite oracle", SqliteOracle); run("reading", Reading);
    run("sqlite", Sqlite); run("mysql", MySql); run("postgres", Postgres); run("sql server", SqlServer); run("oracle", Oracle);
    run("encodings", Encodings); run("rejections", Rejections); run("bounds", Bounds); run("sweeps", Sweeps); run("sniffing", Sniffing); run("review", Review); run("registry", Registry);
    if (failures) return 1;
    std::printf("SQL format checks passed: %u\n", checks);
    return 0;
}
