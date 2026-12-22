#include "arken_fmt_databridge_v1/databridge.hpp"
#include <algorithm>
#include <limits>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace bridge = arken::fmt::databridge;

bridge::Limits Bounded(const registry::Limits& limits) {
    bridge::Limits bounded;
    bounded.maximumRows = std::min<std::uint64_t>(limits.maximumItems, 1'048'576);
    bounded.maximumNodes = limits.maximumItems;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumTextBytes = std::min(limits.maximumOutputBytes, limits.maximumModelBytes);
    return bounded;
}
registry::Decoded Fail(bridge::Error error) {
    return registry::DecodeFailure(std::string(bridge::ErrorCode(error)), std::string(bridge::ErrorMessage(error)));
}
registry::Decoded BadOption(std::string_view name) {
    return registry::DecodeFailure("invalid_options", "The value of option '" + std::string(name) + "' is not admitted.");
}
template <class T> registry::Decoded Finish(std::string_view kind, bridge::Result<T>&& result) {
    if (!result) return Fail(result.error);
    registry::Decoded decoded;
    decoded.report = std::move(result.report);
    decoded.model = registry::MakeModel(kind, std::move(result.value));
    return decoded;
}
bool Holds(const registry::Model& model, std::string_view kind) { return model.value && model.kind == kind; }

registry::Decoded TableToData(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (!Holds(model, registry::kind::table)) return Fail(bridge::Error::invalid_model);
    std::string shape = "objects", empty = "null";
    if (!options.choice("table_shape", {"objects", "arrays"}, shape)) return BadOption("table_shape");
    if (!options.choice("empty_cells", {"null", "text", "omit"}, empty)) return BadOption("empty_cells");
    bridge::TableToDataOptions selected;
    selected.shape = shape == "arrays" ? bridge::TableShape::arrays : bridge::TableShape::objects;
    selected.emptyCells = empty == "omit" ? bridge::EmptyCells::omit : empty == "text" ? bridge::EmptyCells::text : bridge::EmptyCells::null;
    return Finish(registry::kind::data, bridge::TableToData(registry::ModelAs<bridge::Table>(model), selected, Bounded(limits)));
}
registry::Decoded DataToTable(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (!Holds(model, registry::kind::data)) return Fail(bridge::Error::invalid_model);
    bridge::DataToTableOptions selected;
    if (const auto path = options.text("data_path")) selected.dataPath = std::string(*path);
    return Finish(registry::kind::table, bridge::DataToTable(registry::ModelAs<bridge::Value>(model), selected, Bounded(limits)));
}
registry::Decoded TableToDocument(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (!Holds(model, registry::kind::table)) return Fail(bridge::Error::invalid_model);
    bridge::TableToDocumentOptions selected;
    if (!options.boolean("header_row", selected.headerRow)) return BadOption("header_row");
    return Finish(registry::kind::document, bridge::TableToDocument(registry::ModelAs<bridge::Table>(model), selected, Bounded(limits)));
}
registry::Decoded DocumentToTable(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (!Holds(model, registry::kind::document)) return Fail(bridge::Error::invalid_model);
    bridge::DocumentToTableOptions selected;
    std::int64_t index = 0;
    if (!options.integer("table_index", 0, 999'999, index)) return BadOption("table_index");
    if (!options.boolean("infer_cell_types", selected.inferTypes)) return BadOption("infer_cell_types");
    selected.tableIndex = static_cast<std::uint64_t>(index);
    return Finish(registry::kind::table, bridge::DocumentToTable(registry::ModelAs<bridge::Document>(model), selected, Bounded(limits)));
}
registry::Decoded DataToDocument(const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
    if (!Holds(model, registry::kind::data)) return Fail(bridge::Error::invalid_model);
    return Finish(registry::kind::document, bridge::DataToDocument(registry::ModelAs<bridge::Value>(model), Bounded(limits)));
}
} // namespace

void arken_fmt_databridge_register(registry::Registry& target) {
    using registry::kind::data;
    using registry::kind::document;
    using registry::kind::table;
    const auto add = [&](std::string_view from, std::string_view to, std::vector<registry::OptionSpec> options, auto run, std::string notes) {
        registry::Transform transform;
        transform.from = std::string(from);
        transform.to = std::string(to);
        transform.options = std::move(options);
        transform.run = run;
        transform.notes = std::move(notes);
        target.addTransform(std::move(transform));
    };
    add(table, data,
        {{"table_shape", "choice:objects|arrays", "objects", "One object per row named by the header row, or every row as an array."},
         {"empty_cells", "choice:null|text|omit", "null", "Empty cells as null, as empty text, or left out of the row's object (for formats without null)."}},
        TableToData,
        "Typed cells stay typed. Repeated header names gain _2, _3 and empty ones become column_N. Numbers that 64-bit types cannot hold as written stay text.");
    add(data, table,
        {{"data_path", "text", "", "JSON Pointer to the rows inside the data, such as /results/items; empty means the whole value."}},
        DataToTable,
        "A list of objects (header row is the union of names in first-seen order), a list of lists, a list of plain values (one column) or one object (name and value columns). Nested values become compact JSON text. A single plain value and mixed lists are rejected.");
    add(table, document,
        {{"header_row", "boolean", "true", "The first row holds the column names; false adds generated names above it."}},
        TableToDocument, "One table block with the canonical text of every cell.");
    add(document, table,
        {{"table_index", "integer:0..999999", "0", "Zero-based position of the table in the document."},
         {"infer_cell_types", "boolean", "false", "Turn cells that read as JSON numbers or true/false into typed cells."}},
        DocumentToTable, "The text of one table; everything outside it is counted and dropped. A document without a table is rejected.");
    add(data, document, {}, DataToDocument, "One JSON code block, indented by two spaces. NaN and infinities are rejected.");
}
