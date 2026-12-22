#include "detail.hpp"

namespace arken::fmt::tablemarkup {
namespace {
using namespace detail;
class Output {
public:
    explicit Output(std::uint64_t maximum) : maximum_(maximum) {}
    void operator()(std::string_view s) {
        if (s.size() > maximum_ - text.size()) Fail(Error::output_limit);
        text += s;
    }
    std::string text;

private:
    std::uint64_t maximum_;
};
struct Counts { std::uint64_t lineBreaks = 0, replaced = 0, preformatted = 0; };

void Validate(const Table& table) {
    if (table.rows.empty() || !table.columns) Fail(Error::empty_table);
    for (const auto& row : table.rows) {
        if (row.size() != table.columns) Fail(Error::invalid_model);
        for (const auto& cell : row)
            if (!ValidUtf8(cell.value)) Fail(Error::invalid_text);
    }
}
bool WhiteSpaceAt(std::string_view s, std::size_t i) noexcept {
    return Space(s[i]) || (s[i] == '\xC2' && i + 1 < s.size() && s[i + 1] == '\xA0') || (s[i] == '\xA0' && i && s[i - 1] == '\xC2');
}
// True when white space collapsing would change the text (line feeds become <br> and survive).
bool NeedsPreformatting(std::string_view s) noexcept {
    if (s.empty()) return false;
    if (WhiteSpaceAt(s, 0) || WhiteSpaceAt(s, s.size() - 1)) return true;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (!WhiteSpaceAt(s, i) || s[i] == '\n') continue;
        if (s[i] != ' ' || WhiteSpaceAt(s, i + 1) || WhiteSpaceAt(s, i - 1)) return true;
    }
    return false;
}
void HtmlText(Output& out, std::string_view s, Counts& counts) {
    std::size_t start = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        std::string_view with;
        switch (s[i]) {
        case '&': with = "&amp;"; break;
        case '<': with = "&lt;"; break;
        case '>': with = "&gt;"; break;
        case '\n': with = "<br>"; ++counts.lineBreaks; break;
        case '\r': with = "&#13;"; break;
        case '\0': with = "\xEF\xBF\xBD"; ++counts.replaced; break;
        default: continue;
        }
        out(s.substr(start, i - start));
        out(with);
        start = i + 1;
    }
    out(s.substr(start));
}
void MarkdownText(Output& out, std::string_view s, Counts& counts) {
    // Edge white space would be trimmed from the cell, so it is written as references.
    std::size_t first = 0, last = s.size();
    while (first < s.size() && Space(s[first])) ++first;
    while (last > first && Space(s[last - 1])) --last;
    const auto word = [&](std::size_t i) { return Alpha(s[i]) || Digit(s[i]) || static_cast<unsigned char>(s[i]) >= 0x80; };
    std::size_t start = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const auto byte = static_cast<unsigned char>(c);
        std::string with;
        if (c == '\0') {
            with = "\xEF\xBF\xBD";
            ++counts.replaced;
        } else if (byte < 0x20 || (c == ' ' && (i < first || i >= last))) {
            if (c == '\n') ++counts.lineBreaks;
            with = c == '\n' && i >= first && i < last ? "<br>" : "&#" + std::to_string(byte) + ";";
        } else {
            const char next = i + 1 < s.size() ? s[i + 1] : ' ';
            bool escape = false;
            switch (c) {
            case '\\': case '`': case '*': case '[': case ']': case '~': case '|': escape = true; break;
            case '_': escape = !(i && i + 1 < s.size() && word(i - 1) && word(i + 1)); break;
            case '<': escape = Alpha(next) || Digit(next) || next == '/' || next == '!' || next == '?'; break;
            case '&': escape = Alpha(next) || next == '#'; break;
            default: break;
            }
            if (!escape) continue;
            with = {'\\', c};
        }
        out(s.substr(start, i - start));
        out(with);
        start = i + 1;
    }
    out(s.substr(start));
}
template <class Run> WriteResult Guard(Run run) noexcept {
    WriteResult result;
    try {
        run(result);
        return result;
    } catch (const Failure& failure) {
        result.error = failure.error;
    } catch (...) {
        result.error = Error::allocation_failed;
    }
    result.text.clear();
    result.report.clear();
    return result;
}
void Describe(Report& report, const Table& table, const Counts& counts, bool headerRow) {
    Add(report, "rows_written", table.rows.size() - (headerRow ? 1 : 0));
    report.emplace_back("header_row_written", headerRow ? "true" : "false");
    AddNonZero(report, "line_breaks_written", counts.lineBreaks);
    AddNonZero(report, "nul_characters_replaced", counts.replaced);
}
} // namespace

WriteResult WriteHtml(const Table& table, const HtmlWriteOptions& options, const Limits& limits) noexcept {
    return Guard([&](WriteResult& result) {
        Validate(table);
        Output out(limits.maximumOutputBytes);
        Counts counts;
        if (options.fullDocument)
            out("<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>Table</title>\n</head>\n<body>\n");
        out("<table>\n");
        for (std::size_t r = 0; r < table.rows.size(); ++r) {
            const bool header = options.headerRow && r == 0;
            if (header) out("<thead>\n");
            else if (r == (options.headerRow ? 1u : 0u)) out("<tbody>\n");
            out("<tr>");
            for (const auto& cell : table.rows[r]) {
                out(header ? "<th" : "<td");
                if (NeedsPreformatting(cell.value)) {
                    out(" style=\"white-space: pre-wrap\"");
                    ++counts.preformatted;
                }
                out(">");
                HtmlText(out, cell.value, counts);
                out(header ? "</th>" : "</td>");
            }
            out("</tr>\n");
            if (header) out("</thead>\n");
        }
        if (table.rows.size() > (options.headerRow ? 1u : 0u)) out("</tbody>\n");
        out("</table>\n");
        if (options.fullDocument) out("</body>\n</html>\n");
        Describe(result.report, table, counts, options.headerRow);
        AddNonZero(result.report, "preformatted_cells", counts.preformatted);
        result.text = std::move(out.text);
    });
}
WriteResult WriteMarkdown(const Table& table, const MarkdownWriteOptions& options, const Limits& limits) noexcept {
    return Guard([&](WriteResult& result) {
        Validate(table);
        Output out(limits.maximumOutputBytes);
        Counts counts;
        const std::size_t first = options.headerRow ? 1 : 0;
        // A column is numeric when it holds numbers and otherwise only empty cells.
        std::vector<std::uint8_t> numbers(table.columns, 0), others(table.columns, 0);
        for (auto r = first; r < table.rows.size(); ++r)
            for (std::size_t c = 0; c < table.columns; ++c) {
                const auto kind = table.rows[r][c].kind;
                if (kind == CellKind::number) numbers[c] = 1;
                else if (!table.rows[r][c].value.empty()) others[c] = 1;
            }
        const auto row = [&](const std::vector<TableCell>* cells) {
            out("|");
            for (std::size_t c = 0; c < table.columns; ++c) {
                out(" ");
                if (cells) MarkdownText(out, (*cells)[c].value, counts);
                out(" |");
            }
            out("\n");
        };
        row(options.headerRow ? &table.rows[0] : nullptr);
        out("|");
        std::uint64_t right = 0;
        for (std::size_t c = 0; c < table.columns; ++c) {
            const bool numeric = numbers[c] && !others[c];
            right += numeric;
            out(numeric ? " ---: |" : " --- |");
        }
        out("\n");
        for (auto r = first; r < table.rows.size(); ++r) row(&table.rows[r]);
        Describe(result.report, table, counts, options.headerRow);
        AddNonZero(result.report, "right_aligned_columns", right);
        result.text = std::move(out.text);
    });
}
} // namespace arken::fmt::tablemarkup
