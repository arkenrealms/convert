#include "stubs.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>

namespace {
using namespace stubs;
using bridge::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Equal(const std::string& actual, const std::string& expected, const std::string& what) {
    Check(actual == expected, what + "\n  expected: " + expected + "\n  actual:   " + actual);
}
std::string Json(const Value& value) { std::string out; WriteJson(out, value); return out; }
Value Parse(std::string_view s) { return JsonParser(s).run(); }
std::string Entry(const bridge::Report& report, std::string_view name) {
    for (const auto& [key, value] : report) if (key == name) return value;
    return "";
}
TableCell Cell(CellKind kind, std::string value, std::string formatted = {}) { return {kind, std::move(value), std::move(formatted)}; }
Table MakeTable(std::vector<std::vector<TableCell>> rows) {
    Table table;
    for (const auto& row : rows) table.columns = std::max<std::uint64_t>(table.columns, row.size());
    table.rows = std::move(rows);
    return table;
}
// One typed cell under a header, through table -> data.
Value One(CellKind kind, std::string value, const bridge::TableToDataOptions& options = {}) {
    const auto result = bridge::TableToData(MakeTable({{Cell(CellKind::text, "h")}, {Cell(kind, std::move(value))}}), options);
    Check(bool(result) && result.value.array.size() == 1 && result.value.array[0].object.size() == 1, "one cell");
    return result.value.array[0].object[0].value;
}

void CellTyping() {
    const auto number = [](const std::string& text) { return One(CellKind::number, text); };
    for (const auto& [text, expected] : std::vector<std::pair<std::string, std::int64_t>>{
             {"0", 0}, {"-7", -7}, {"007", 7}, {"+5", 5}, {"9223372036854775807", INT64_MAX}, {"-9223372036854775808", INT64_MIN}}) {
        const auto v = number(text);
        Check(v.kind == ValueKind::integer && v.integer == expected, "integer " + text);
    }
    const auto large = number("18446744073709551615");
    Check(large.kind == ValueKind::unsignedInteger && large.unsignedInteger == UINT64_MAX, "unsigned");
    for (const auto& [text, expected] : std::vector<std::pair<std::string, double>>{
             {"1.5", 1.5}, {"1.50", 1.5}, {".5", .5}, {"5.", 5}, {"1e3", 1000}, {"1E-7", 1e-7}, {"-2.5E+3", -2500}, {"0.00", 0},
             {"0.1", 0.1}, {"0.10000000000000001", 0.1}, {"0.1000000000000000000000000", 0.1}, {"1e23", 1e23},
             {"100000000000000000000", 1e20}, {"5e-324", 5e-324}, {"1.7976931348623157e308", 1.7976931348623157e308},
             {"0.1000000000000000055511151231257827", 0.1}}) {
        const auto v = number(text);
        Check(v.kind == ValueKind::real && v.real == expected, "real " + text);
    }
    const auto zero = number("-0");
    Check(zero.kind == ValueKind::real && zero.real == 0 && std::signbit(zero.real), "negative zero");
    for (const std::string text : {"18446744073709551617", "123456789012345678901234", "3.14159265358979323846", "1e400", "1e-400",
             "3e-324", "inf", "nan", "-inf", "+-1", "--1", "+", "-", ".", "1e", "0x10", "1,5", " 1", "1 ", ""}) {
        const auto v = number(text);
        Check(v.kind == ValueKind::text && v.text == text, "number that must stay text: " + text);
    }
    Check(number("0." + std::string(900, '1')).kind == ValueKind::text, "very long decimal must stay text");
    for (const std::string text : {"true", "TRUE", "True"}) Check(One(CellKind::boolean, text).boolean, "true");
    const auto no = One(CellKind::boolean, "FALSE");
    Check(no.kind == ValueKind::boolean && !no.boolean, "false");
    Check(One(CellKind::boolean, "maybe").kind == ValueKind::text, "odd boolean");
    for (const std::string text : {"2024-02-29", "2000-02-29", "1999-12-31T23:59:59", "2024-01-01T00:00:00.123", "2024-01-01T00:00:00Z",
             "2024-01-01T00:00:00.5+05:30", "12:34:56", "00:00:00.000001"}) {
        const auto v = One(CellKind::date, text);
        Check(v.kind == ValueKind::timestamp && v.text == text, "timestamp " + text);
    }
    for (const std::string text : {"2023-02-29", "1900-02-29", "2024-13-01", "2024-00-10", "2024-04-31", "2024-01-00", "24:00:00", "25:10:00",
             "12:60:00", "12:00:60", "2024-01-01 00:00:00", "2024-01-01T", "2024-01-01T10:00", "12:34:56Z", "12:34:56.", "2024-1-1",
             "2024-01-01T00:00:00+24:00", "2024-01-01T00:00:00+0530", "-0044-03-15", "2024-01-01x", ""}) {
        const auto v = One(CellKind::date, text);
        Check(v.kind == ValueKind::text && v.text == text, "date that must stay text: " + text);
    }
    Check(One(CellKind::error, "#DIV/0!").text == "#DIV/0!", "error literal");
    Check(One(CellKind::text, "12").kind == ValueKind::text, "numeric text was retyped");
    Check(One(CellKind::empty, "").kind == ValueKind::null, "empty is null");
}

void TableToData() {
    using K = CellKind;
    const auto table = MakeTable({{Cell(K::text, "id"), Cell(K::text, "when"), Cell(K::text, "id"), Cell(K::empty, ""), Cell(K::text, "id_2"), Cell(K::number, "2024")},
        {Cell(K::number, "1"), Cell(K::date, "2024-05-06", "45418"), Cell(K::boolean, "TRUE", "1"), Cell(K::empty, ""), Cell(K::error, "#N/A"), Cell(K::number, "1.50")},
        {Cell(K::text, "x")}});
    auto result = bridge::TableToData(table);
    Check(bool(result), "table to data");
    Equal(Json(result.value), R"([{"id":1,"when":"2024-05-06","id_2":true,"column_4":null,"id_2_2":"#N/A","2024":1.5},)"
        R"({"id":"x","when":null,"id_2":null,"column_4":null,"id_2_2":null,"2024":null}])", "objects");
    const auto& report = result.report;
    Check(Entry(report, "table_shape") == "objects" && Entry(report, "data_rows") == "2" && Entry(report, "columns") == "6"
        && Entry(report, "column_names_renamed") == "3" && Entry(report, "ragged_rows_padded") == "1" && Entry(report, "empty_cells_as_null") == "6"
        && Entry(report, "error_cells_as_text") == "1" && Entry(report, "cell_source_text_dropped") == "2"
        && Entry(report, "number_spellings_normalized") == "1", "objects report");
    result = bridge::TableToData(table, {bridge::TableShape::arrays, bridge::EmptyCells::text});
    Equal(Json(result.value), R"([["id","when","id","","id_2",2024],[1,"2024-05-06",true,"","#N/A",1.5],["x","","","","",""]])", "arrays");
    result = bridge::TableToData(table, {bridge::TableShape::objects, bridge::EmptyCells::omit});
    Equal(Json(result.value), R"([{"id":1,"when":"2024-05-06","id_2":true,"id_2_2":"#N/A","2024":1.5},{"id":"x"}])", "omit");
    Check(Entry(result.report, "empty_cells_omitted") == "6", "omit report");
    Check(bridge::TableToData(table, {bridge::TableShape::arrays, bridge::EmptyCells::omit}).error == Error::invalid_options, "arrays with omit");
    result = bridge::TableToData({});
    Check(bool(result) && Json(result.value) == "[]", "empty table");
    result = bridge::TableToData(MakeTable({{Cell(K::text, "a"), Cell(K::text, "b")}}));
    Check(bool(result) && Json(result.value) == "[]" && Entry(result.report, "column_names_without_rows_dropped") == "2", "header only");
    Check(bridge::TableToData(MakeTable({{Cell(K::text, "a")}, {Cell(K::text, "\xc3")}})).error == Error::invalid_model, "bad UTF-8 value");
    Check(bridge::TableToData(MakeTable({{Cell(K::text, "\xed\xa0\x80")}})).error == Error::invalid_model, "bad UTF-8 name");
    Check(bridge::TableToData(MakeTable({{Cell(K::text, "a")}, {Cell(static_cast<K>(99), "x")}})).error == Error::invalid_model, "bad cell kind");
    // Thousands of equal names must not take quadratic time.
    Table wide;
    wide.columns = 16384;
    wide.rows.assign(2, std::vector<TableCell>(16384, Cell(K::text, "same")));
    result = bridge::TableToData(wide);
    Check(bool(result) && result.value.array[0].object[16383].name == "same_16384", "repeated names");
}

void DataToTable() {
    const auto csv = [](std::string_view json, bridge::Report* report = nullptr, const std::string& path = {}) {
        const auto result = bridge::DataToTable(Parse(json), {path});
        Check(bool(result), "data to table failed for " + std::string(json) + ": " + std::string(bridge::ErrorCode(result.error)));
        for (const auto& row : result.value.rows) Check(row.size() == result.value.columns, "table is not rectangular");
        if (report) *report = result.report;
        return CsvText(result.value);
    };
    const auto error = [](std::string_view json, const std::string& path = {}) { return bridge::DataToTable(Parse(json), {path}).error; };
    bridge::Report report;
    Equal(csv(R"([{"a":1,"b":true},{"c":null,"a":2.5,"d":{"x":[1,"q\"",{}]}},{"b":[]},{"a":""}])", &report),
        "a,b,c,d\n1,true,,\n2.5,,,\"{\"\"x\"\":[1,\"\"q\\\"\"\"\",{}]}\"\n,[],,\n,,,\n", "objects");
    Check(Entry(report, "data_shape") == "objects" && Entry(report, "nested_values_as_json") == "2" && Entry(report, "null_values_as_empty") == "1"
        && Entry(report, "missing_members_as_empty") == "9" && Entry(report, "empty_text_as_empty") == "1" && Entry(report, "rows") == "5", "objects report");
    Equal(csv(R"([["a","b"],[1],[],[1,2,3]])", &report), "a,b,\n1,,\n,,\n1,2,3\n", "arrays");
    Check(Entry(report, "data_shape") == "arrays" && Entry(report, "ragged_rows_padded") == "3", "arrays report");
    Equal(csv(R"({"name":"x","list":[1,2],"n":-3})", &report), "name,value\nname,x\nlist,\"[1,2]\"\nn,-3\n", "single object");
    Check(Entry(report, "data_shape") == "name_value", "single object report");
    Equal(csv(R"([1,"two",null])", &report), "value\n1\ntwo\n\n", "values");
    Check(Entry(report, "data_shape") == "values", "values report");
    Equal(csv("[]", &report), "", "empty array");
    Check(Entry(report, "data_shape") == "empty", "empty report");
    csv("[{},{}]", &report);
    Check(Entry(report, "rows_without_values_dropped") == "2", "vacant objects");
    csv("[[],[],[]]", &report);
    Check(Entry(report, "rows_without_values_dropped") == "3", "vacant arrays");
    Equal(csv("{}"), "name,value\n", "empty object");
    for (const auto* scalar : {"1", "\"a\"", "null", "true", "1.5"}) Check(error(scalar) == Error::not_table_data, "scalar accepted");
    for (const auto* mixed : {"[{},[]]", "[1,{}]", "[[],null]"}) Check(error(mixed) == Error::mixed_rows, "mixed rows accepted");

    const std::string wrapped = R"({"ok":true,"a/b":{"~":[[0],{"rows":[{"k":7}]}]},"":[{"e":1}]})";
    Equal(csv(wrapped, &report, "/a~1b/~0/1/rows"), "k\n7\n", "data path");
    Check(Entry(report, "data_outside_path_dropped") == "true", "data path report");
    Equal(csv(wrapped, nullptr, "/"), "e\n1\n", "empty member name in the path");
    for (const auto* path : {"/x", "/a~1b/~0/2", "/a~1b/~0/01", "/a~1b/~0/-", "/a~1b/~0/", "/ok/x", "/a~1b/~0/99999999999999999999"})
        Check(error(wrapped, path) == Error::data_path_not_found, "missing path accepted");
    for (const auto* path : {"a", "/~", "/~2", "/a~", "/\xff"}) Check(error(wrapped, path) == Error::data_path_invalid, "bad path accepted");
    Check(error(wrapped, "/ok") == Error::not_table_data, "scalar at path accepted");

    // Kinds that JSON text cannot carry.
    auto rows = Value::Array();
    const auto row = [&](Value value) { auto r = Value::Array(); r.array.push_back(std::move(value)); rows.array.push_back(std::move(r)); };
    const auto raw = [](std::string_view s) { return Value::Bytes(Bytes(s)); };
    row(Value::Timestamp("2024-05-06")); row(Value::Timestamp("2024-05-06T01:02:03Z")); row(raw("ab")); row(raw("abc")); row(raw("a"));
    row(raw("")); row(Value::Real(NAN)); row(Value::Real(-INFINITY)); row(Value::Unsigned(UINT64_MAX)); row(Value::Real(1e21)); row(Value::Real(3));
    const auto typed = bridge::DataToTable(rows);
    Check(bool(typed), "typed values");
    const auto& cells = typed.value.rows;
    Check(cells[0][0] == Cell(CellKind::date, "2024-05-06") && cells[1][0] == Cell(CellKind::text, "2024-05-06T01:02:03Z"), "timestamps");
    Check(cells[2][0] == Cell(CellKind::text, "YWI=") && cells[3][0] == Cell(CellKind::text, "YWJj") && cells[4][0] == Cell(CellKind::text, "YQ==")
        && cells[5][0] == Cell(CellKind::empty, ""), "base64");
    Check(cells[6][0] == Cell(CellKind::text, "NaN") && cells[7][0] == Cell(CellKind::text, "-Infinity"), "non-finite");
    Check(cells[8][0] == Cell(CellKind::number, "18446744073709551615") && cells[9][0] == Cell(CellKind::number, "1e+21")
        && cells[10][0] == Cell(CellKind::number, "3"), "numbers");
    Check(Entry(typed.report, "timestamps_as_text") == "1" && Entry(typed.report, "binary_values_as_base64") == "4"
        && Entry(typed.report, "non_finite_numbers_as_text") == "2", "typed report");

    auto nested = Value::Array();
    nested.array.push_back(rows);
    Check(bridge::DataToTable(nested).error == Error::unrepresentable_number, "NaN inside JSON text accepted");
    auto twice = Value::Object();
    twice.object = {{"a", Value::Integer(1)}, {"a", Value::Integer(2)}};
    Check(bridge::DataToTable(twice).error == Error::duplicate_member, "duplicate member accepted");
    auto list = Value::Array();
    list.array.push_back(twice);
    Check(bridge::DataToTable(list).error == Error::duplicate_member, "duplicate member in a row accepted");
    Value odd;
    odd.kind = static_cast<ValueKind>(77);
    list.array = {odd};
    Check(bridge::DataToTable(list).error == Error::invalid_model, "unknown value kind accepted");
    list.array = {Value::Text("\xc0\x80")};
    Check(bridge::DataToTable(list).error == Error::invalid_model, "bad UTF-8 accepted");
}

void Documents() {
    using K = CellKind;
    const auto table = MakeTable({{Cell(K::text, "n"), Cell(K::text, "d")}, {Cell(K::number, "1.50", "$1.50"), Cell(K::empty, "")}, {Cell(K::text, "z")}});
    auto made = bridge::TableToDocument(table);
    Check(bool(made) && made.value.blocks.size() == 1 && made.value.blocks[0].kind == doc::BlockKind::table, "table block");
    Equal(WriteDump(made.value), "|n|d|\n|1.50||\n|z||\n", "table to document");
    Check(made.value.blocks[0].rows[1][1].empty() && Entry(made.report, "cell_source_text_dropped") == "1" && Entry(made.report, "ragged_rows_padded") == "1", "table to document report");
    made = bridge::TableToDocument(table, {false});
    Equal(WriteDump(made.value), "|column_1|column_2|\n|n|d|\n|1.50||\n|z||\n", "generated header");
    Check(Entry(made.report, "header_row_generated") == "true", "generated header report");
    Check(bridge::TableToDocument({}).error == Error::empty_table, "empty table accepted");
    Check(bridge::TableToDocument(MakeTable({{}, {}})).error == Error::empty_table, "table without columns accepted");

    // Carriage returns become the model's LF breaks; inconsistent cells are refused.
    made = bridge::TableToDocument(MakeTable({{Cell(K::text, "a\r\nb\rc\n\r"), Cell(K::text, "x\ny")}}));
    Check(bool(made), "carriage returns");
    Equal(made.value.blocks[0].rows[0][0].at(0).text, "a\nb\nc\n\n", "line breaks");
    Check(Entry(made.report, "cells_with_line_breaks_normalized") == "1", "line break report");
    for (const auto& odd : {Cell(K::empty, "x"), Cell(static_cast<K>(99), "x")}) {
        Check(bridge::TableToDocument(MakeTable({{odd}})).error == Error::invalid_model, "inconsistent cell accepted by table to document");
        Check(bridge::TableToData(MakeTable({{odd}, {Cell(K::text, "v")}})).error == Error::invalid_model, "inconsistent header cell accepted");
    }
    // The header row's display text is dropped too, and counted.
    const auto dated = bridge::TableToData(MakeTable({{Cell(K::date, "2024-05-06", "45418")}, {Cell(K::number, "1")}}));
    Check(bool(dated) && dated.value.array[0].object[0].name == "2024-05-06" && Entry(dated.report, "cell_source_text_dropped") == "1", "header source text");

    Document document;
    document.blocks.emplace_back().runs.push_back({"intro", {}, false, false});
    auto& first = document.blocks.emplace_back();
    first.kind = doc::BlockKind::table;
    first.rows = {{{{"a", {}, true, false}, {"b", "http://x", false, false}}, {}}, {{{"1.5", {}, false, false}}, {{"True", {}, false, false}}, {{"01", {}, false, false}}}};
    document.blocks.emplace_back().kind = doc::BlockKind::thematic_break;
    auto& second = document.blocks.emplace_back();
    second.kind = doc::BlockKind::table;
    auto got = bridge::DocumentToTable(document);
    Check(bool(got), "document to table");
    Equal(CsvText(got.value), "ab,,\n1.5,True,01\n", "document to table");
    Check(got.value.rows[1][0].kind == K::text && Entry(got.report, "other_blocks_dropped") == "3" && Entry(got.report, "tables_in_document") == "2"
        && Entry(got.report, "cell_links_dropped") == "1" && Entry(got.report, "formatted_runs_flattened") == "1" && Entry(got.report, "ragged_rows_padded") == "1", "document report");
    got = bridge::DocumentToTable(document, {0, true});
    Check(got.value.rows[1][0].kind == K::number && got.value.rows[1][1].kind == K::boolean && got.value.rows[1][2].kind == K::text
        && Entry(got.report, "cells_with_inferred_type") == "2", "inferred types");
    Check(bridge::DocumentToTable(document, {1}).error == Error::empty_table, "empty table block accepted");
    Check(bridge::DocumentToTable(document, {2}).error == Error::table_not_found, "missing table accepted");
    document.blocks.resize(1);
    Check(bridge::DocumentToTable(document).error == Error::no_table, "document without table accepted");
    Check(bridge::DocumentToTable({}).error == Error::no_table, "empty document accepted");

    auto value = Parse(R"({"a":[],"b":{},"c":[1,{"d":"\"\\\u0001\n\u00e9/"}],"e":2.0,"f":1e30,"g":null})");
    value.object.push_back({"t", Value::Timestamp("2024-05-06")});
    value.object.push_back({"x", Value::Bytes(Bytes("abcd"))});
    const auto code = bridge::DataToDocument(value);
    Check(bool(code) && code.value.blocks.size() == 1 && code.value.blocks[0].kind == doc::BlockKind::code_block && code.value.blocks[0].language == "json", "code block");
    Equal(code.value.blocks[0].runs.at(0).text, "{\n  \"a\": [],\n  \"b\": {},\n  \"c\": [\n    1,\n    {\n      \"d\": \"\\\"\\\\\\u0001\\n\xc3\xa9/\"\n    }\n  ],\n"
        "  \"e\": 2.0,\n  \"f\": 1e+30,\n  \"g\": null,\n  \"t\": \"2024-05-06\",\n  \"x\": \"YWJjZA==\"\n}", "pretty JSON");
    Check(Entry(code.report, "timestamps_as_text") == "1" && Entry(code.report, "binary_values_as_base64") == "1", "code report");
    Check(bridge::DataToDocument(Value::Real(INFINITY)).error == Error::unrepresentable_number, "infinity accepted");
    Check(bridge::DataToDocument(Value::Text("\xf5")).error == Error::invalid_model, "bad UTF-8 accepted");
    const auto deep = [](unsigned levels) { Value v = Value::Array(); for (unsigned i = 1; i < levels; ++i) { Value outer = Value::Array(); outer.array.push_back(std::move(v)); v = std::move(outer); } return v; };
    Check(bool(bridge::DataToDocument(deep(256))), "256 levels rejected");
    Check(bridge::DataToDocument(deep(257)).error == Error::depth_limit, "257 levels accepted");
}

// Every budget: the exact need passes, one less fails with its own code.
template <class F> void Boundary(std::uint64_t bridge::Limits::*field, std::uint64_t need, Error error, F&& run, const std::string& what) {
    bridge::Limits limits;
    limits.*field = need;
    Check(run(limits) == Error::none, what + ": exact limit rejected");
    limits.*field = need - 1;
    Check(run(limits) == error, what + ": limit ignored");
}
void Limits() {
    using L = bridge::Limits;
    const Table table = ReadCsv("a,b,c\n1,2,3\n4,5,6\n");
    const auto toData = [&](const L& l) { return bridge::TableToData(table, {}, l).error; };
    const auto toDocument = [&](const L& l) { return bridge::TableToDocument(table, {}, l).error; };
    const auto generated = [&](const L& l) { return bridge::TableToDocument(table, {false}, l).error; };
    const auto rows = Parse(R"([{"a":1,"b":2},{"c":[1,2]}])");
    const auto toTable = [&](const L& l) { return bridge::DataToTable(rows, {}, l).error; };
    const auto pair = [&](const L& l) { return bridge::DataToTable(rows.array[0], {}, l).error; };
    const auto document = bridge::TableToDocument(table).value;
    const auto fromDocument = [&](const L& l) { return bridge::DocumentToTable(document, {}, l).error; };
    const auto code = [&](const L& l) { return bridge::DataToDocument(rows.array[1], l).error; };
    for (const auto& run : std::vector<std::function<Error(const L&)>>{toData, toDocument, toTable, pair, fromDocument}) {
        Boundary(&L::maximumRows, 3, Error::row_limit, run, "rows");
    }
    Boundary(&L::maximumRows, 4, Error::row_limit, generated, "generated header row");
    Boundary(&L::maximumCells, 12, Error::cell_limit, generated, "generated header cells");
    for (const auto& run : std::vector<std::function<Error(const L&)>>{toData, toDocument, toTable, fromDocument}) {
        Boundary(&L::maximumColumns, 3, Error::column_limit, run, "columns");
        Boundary(&L::maximumCells, 9, Error::cell_limit, run, "cells");
    }
    Boundary(&L::maximumNodes, 9, Error::item_limit, toData, "nodes"); // the list, 2 rows, 6 cells
    Boundary(&L::maximumTextBytes, 5, Error::text_limit, toTable, "nested text");
    Boundary(&L::maximumTextBytes, bridge::DataToDocument(rows.array[1]).value.blocks[0].runs[0].text.size(), Error::text_limit, code, "code text");
    for (const auto& run : std::vector<std::function<Error(const L&)>>{toData, toDocument, toTable, pair, fromDocument}) {
        std::uint64_t low = 0, high = 1 << 20; // smallest sufficient model budget
        while (high - low > 1) {
            L limits;
            limits.maximumModelBytes = (low + high) / 2;
            (run(limits) == Error::none ? high : low) = limits.maximumModelBytes;
        }
        Check(high > 9 * 24 && high < (1 << 20), "model budget is not charged");
        Boundary(&L::maximumModelBytes, high, Error::model_limit, run, "model bytes");
    }
    // Sparse union: few source values, a huge rectangle. Must fail before allocating it.
    auto sparse = Value::Array();
    for (int i = 0; i < 4000; ++i) {
        auto row = Value::Object();
        row.object.push_back({"k" + std::to_string(i), Value::Integer(i)});
        sparse.array.push_back(std::move(row));
    }
    Check(bridge::DataToTable(sparse).error == Error::cell_limit, "sparse table accepted");
}

void ThroughRegistry() {
    const auto formats = Formats();
    Check(formats.transforms().size() == 5 && formats.formats().size() == 3, "registration");
    const auto run = [&](const char* from, const char* to, std::string_view source, const std::vector<std::pair<std::string, std::string>>& set = {},
                         const registry::Limits& limits = {}) {
        registry::Options options;
        for (const auto& [name, value] : set) options.set(name, value);
        return formats.convert(from, to, Bytes(source), options, limits);
    };
    const auto good = [&](const char* from, const char* to, std::string_view source, const std::string& expected, const std::string& route,
                          const std::vector<std::pair<std::string, std::string>>& set = {}) {
        const auto result = run(from, to, source, set);
        Check(bool(result), std::string(from) + " to " + to + " failed: " + (result.failure ? result.failure->code : ""));
        Equal(std::string(Text(result.bytes)), expected, std::string(from) + " to " + to);
        Check(result.route == route && !result.report.empty(), "route " + result.route);
        const auto again = run(from, to, source, set);
        Check(again.bytes == result.bytes && again.report == result.report, "not deterministic");
    };
    const auto bad = [&](const char* from, const char* to, std::string_view source, const std::string& code,
                         const std::vector<std::pair<std::string, std::string>>& set = {}, const registry::Limits& limits = {}) {
        const auto result = run(from, to, source, set, limits);
        Check(!result && result.failure->code == code && !result.failure->message.empty(), "expected " + code + ", got " + (result.failure ? result.failure->code : "success"));
    };
    const std::string csv = "a,b\n1,true\n,x\n", json = R"([{"a":1,"b":true},{"a":null,"b":"x"}])";
    good("csv", "json", csv, json, "decode:table:transform:data:encode");
    good("csv", "json", csv, json, "decode:table:transform:data:encode", {{"table_shape", "objects"}, {"empty_cells", "null"}});
    good("csv", "json", csv, R"([["a","b"],[1,true],["","x"]])", "decode:table:transform:data:encode", {{"table_shape", "arrays"}, {"empty_cells", "text"}});
    good("csv", "json", csv, R"([{"a":1,"b":true},{"b":"x"}])", "decode:table:transform:data:encode", {{"empty_cells", "omit"}});
    good("json", "csv", json, csv, "decode:data:transform:table:encode");
    good("json", "csv", R"({"d":)" + json + "}", csv, "decode:data:transform:table:encode", {{"data_path", "/d"}});
    good("csv", "dump", csv, "|a|b|\n|1|true|\n||x|\n", "decode:table:transform:document:encode");
    good("csv", "dump", csv, "|column_1|column_2|\n|a|b|\n|1|true|\n||x|\n", "decode:table:transform:document:encode", {{"header_row", "false"}});
    good("dump", "csv", "text\n|a|b|\n|1|2|\n\n|c|\n", "a,b\n1,2\n", "decode:document:transform:table:encode");
    good("dump", "csv", "text\n|a|b|\n|1|2|\n\n|c|\n", "c\n", "decode:document:transform:table:encode", {{"table_index", "1"}, {"infer_cell_types", "true"}});
    good("json", "dump", "[1]", "```json\n[\n  1\n]\n```\n", "decode:data:transform:document:encode");

    bad("csv", "json", csv, "invalid_options", {{"table_shape", "columns"}});
    bad("csv", "json", csv, "invalid_options", {{"empty_cells", ""}});
    bad("csv", "json", csv, "invalid_options", {{"table_shape", "arrays"}, {"empty_cells", "omit"}});
    bad("csv", "json", csv, "invalid_options", {{"header_row", "true"}});
    bad("csv", "dump", csv, "invalid_options", {{"header_row", "yes"}});
    bad("csv", "dump", csv, "invalid_options", {{"table_shape", "arrays"}});
    bad("dump", "csv", "|a|\n", "invalid_options", {{"table_index", "-1"}});
    bad("dump", "csv", "|a|\n", "invalid_options", {{"table_index", "1000000"}});
    bad("dump", "csv", "|a|\n", "invalid_options", {{"table_index", "0x"}});
    bad("dump", "csv", "|a|\n", "invalid_options", {{"infer_cell_types", "1"}});
    bad("dump", "csv", "|a|\n", "table_not_found", {{"table_index", "999999"}});
    bad("json", "dump", "[1]", "invalid_options", {{"table_index", "0"}});
    bad("json", "csv", "[1]", "data_path_invalid", {{"data_path", "x"}});
    bad("json", "csv", "[1]", "data_path_not_found", {{"data_path", "/x"}});
    bad("json", "csv", "5", "not_table_data");
    bad("json", "csv", "[]", "empty_output"); // the stub writes no bytes for a table without rows
    bad("dump", "csv", "no table\n", "no_table");
    registry::Limits limits;
    limits.maximumItems = 6;
    bad("csv", "json", csv, "item_limit", {}, limits); // list, 2 rows, 4 cells
    limits.maximumItems = 2;
    bad("json", "csv", json, "row_limit", {}, limits);
    limits = {};
    limits.maximumOutputBytes = 8;
    bad("json", "dump", "[1,2]", "text_limit", {}, limits);

    // A model of another kind, or none, is a typed failure rather than a misread.
    for (const auto& transform : formats.transforms()) {
        Check(!transform.notes.empty(), "transform without notes");
        for (const auto& option : transform.options) Check(!option.type.empty() && !option.description.empty(), "undocumented option");
        const auto wrong = transform.from == "table" ? registry::MakeModel("data", Value::Null()) : registry::MakeModel("table", Table{});
        Check(transform.run(wrong, {}, {}).failure->code == "invalid_model", "wrong model kind accepted");
        Check(transform.run(registry::Model{transform.from, nullptr}, {}, {}).failure->code == "invalid_model", "missing model accepted");
    }
}

Value RandomValue(std::mt19937& random, unsigned depth) {
    const auto pick = random() % (depth < 4 ? 14 : 9);
    const auto text = [&] {
        static const char* const pieces[] = {"a", "\"", "\\", "\n", "\xc3\xa9", "\xf0\x9f\x98\x80", ",", "\x01", "\xff", "1", "", "~"};
        std::string s;
        for (unsigned i = random() % 4; i--;) s += pieces[random() % (random() % 40 ? 8 : 12)];
        return s;
    };
    switch (pick) {
        case 0: return Value::Null();
        case 1: return Value::Boolean(random() & 1);
        case 2: return Value::Integer(static_cast<std::int64_t>(random()) - (1ll << 31));
        case 3: return Value::Unsigned(UINT64_MAX - random());
        case 4: return Value::Real(random() % 50 ? std::ldexp(static_cast<double>(random()), static_cast<int>(random() % 200) - 100) : NAN);
        case 5: case 6: return Value::Text(text());
        case 7: return Value::Timestamp(random() & 1 ? "2024-05-06T07:08:09" : text());
        case 8: return Value::Bytes(Bytes(text()));
        default: {
            auto value = pick & 1 ? Value::Array() : Value::Object();
            for (unsigned i = random() % 5; i--;) {
                if (pick & 1) value.array.push_back(RandomValue(random, depth + 1));
                else value.object.push_back({text(), RandomValue(random, depth + 1)});
            }
            return value;
        }
    }
}
void Sweeps() {
    std::mt19937 random(20260101);
    unsigned tables = 0, documents = 0, failures = 0;
    for (int i = 0; i < 20000; ++i) {
        const auto value = RandomValue(random, 0);
        const auto code = bridge::DataToDocument(value);
        if (code) { ++documents; JsonParser(code.value.blocks[0].runs[0].text, false).run(); }
        const auto table = bridge::DataToTable(value);
        if (!table) { ++failures; Check(table.value.rows.empty() && table.report.empty(), "partial result on failure"); continue; }
        ++tables;
        if (table.value.rows.empty()) continue;
        // table -> data (arrays) -> table is a fixed point: cell kinds and values survive.
        const auto back = bridge::TableToData(table.value, {bridge::TableShape::arrays, bridge::EmptyCells::null});
        Check(bool(back), "table from data did not convert back");
        const auto again = bridge::DataToTable(back.value);
        Check(bool(again) && again.value.rows == table.value.rows && again.value.columns == table.value.columns, "table changed on a round trip");
        const auto document = bridge::TableToDocument(table.value);
        Check(bool(document), "table to document");
        const auto flat = bridge::DocumentToTable(document.value);
        Check(bool(flat) && CsvText(flat.value) == CsvText(table.value), "document changed cell text");
    }
    Check(tables > 1000 && documents > 5000 && failures > 1000, "sweep did not cover both outcomes");
    // Random cells, valid or not, never crash; the outcome is a value or a typed failure.
    for (int i = 0; i < 20000; ++i) {
        std::string text;
        for (unsigned n = random() % 12; n--;) text += "0123456789+-.eETZ:- x\xff"[random() % 22];
        const auto kind = static_cast<CellKind>(random() % 7);
        const auto result = bridge::TableToData(MakeTable({{Cell(kind, text)}}), {bridge::TableShape::arrays});
        if (!result) Check(result.error == Error::invalid_model, "unexpected failure for a random cell");
    }
    // Truncated and mutated sources through every route.
    const auto formats = Formats();
    const std::vector<std::pair<std::string, std::string>> seeds = {{"csv", "a,\"b\"\"\",a\n1,2.50,true\n,\"x\ny\",1e5\n"},
        {"json", R"([{"a":1.5,"b":[1,{"c":null}]},{"a":"\u00e9","d":true}])"}, {"dump", "intro\n|a|b|\n|1||\n\n|c|\n"}};
    unsigned converted = 0;
    for (const auto& [from, seed] : seeds)
        for (const auto* to : {"csv", "json", "dump"}) {
            if (!formats.canConvert(from, to)) continue;
            const auto attempt = [&](std::string_view source) {
                const auto result = formats.convert(from, to, Bytes(source));
                Check(result ? !result.bytes.empty() : !result.failure->code.empty() && result.failure->code != "internal_failure", "untyped outcome");
                converted += bool(result);
            };
            for (std::size_t cut = 0; cut <= seed.size(); ++cut) attempt(std::string_view(seed).substr(0, cut));
            for (int i = 0; i < 1500; ++i) {
                auto mutated = seed;
                for (unsigned n = 1 + random() % 3; n--;) mutated[random() % mutated.size()] = static_cast<char>(random());
                attempt(mutated);
            }
        }
    Check(converted > 1000, "mutation sweep never succeeded");
}

// Converts one file through the stubs for tests/oracle.py: --convert FROM TO FILE [NAME=VALUE...]
int Convert(int argc, char** argv) {
    std::ifstream file(argv[4], std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(file), {}};
    registry::Options options;
    for (int i = 5; i < argc; ++i)
        if (const char* equals = std::strchr(argv[i], '=')) options.set(std::string(argv[i], static_cast<std::size_t>(equals - argv[i])), equals + 1);
    const auto result = Formats().convert(argv[2], argv[3], Bytes(source), options);
    if (!result) {
        std::fprintf(stderr, "%s\n", result.failure->code.c_str());
        return 3;
    }
    for (const auto& [name, value] : result.report) std::fprintf(stderr, "%s=%s\n", name.c_str(), value.c_str());
    std::fwrite(result.bytes.data(), 1, result.bytes.size(), stdout);
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    if (argc >= 5 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(bridge::revision).c_str()); return 0; }
    try {
        CellTyping(); TableToData(); DataToTable(); Documents(); Limits(); ThroughRegistry(); Sweeps();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Data bridge checks passed: %u\n", checks);
    return 0;
}
