#include "detail.hpp"
#include <algorithm>
#include <new>

namespace arken::fmt::ipynb {
namespace {
using namespace detail;
namespace doc = arken::document::v1;
constexpr std::size_t npos = std::string_view::npos;

std::string_view TrimEnd(std::string_view s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}
std::string_view TrimBreaks(std::string_view s) { // trailing line breaks, and leading blank lines
    while (!s.empty() && s.back() == '\n') s.remove_suffix(1);
    for (auto end = s.find_first_not_of(" \t"); end != npos && s[end] == '\n'; end = s.find_first_not_of(" \t")) s.remove_prefix(end + 1);
    return s;
}
bool Blank(std::string_view s) { return s.find_first_not_of(" \t\n") == npos; }
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool Python(std::string_view language) {
    std::string lowered;
    for (const char c : language.substr(0, 32)) lowered.push_back(Lower(c));
    for (const std::string_view name : {"", "python", "python2", "python3", "ipython", "ipython2", "ipython3", "micropython"})
        if (lowered == name) return true;
    return false;
}

class Writer {
public:
    explicit Writer(std::uint64_t maximum) : maximum_(maximum) {}
    void put(std::string_view text) {
        if (text.size() > maximum_ - out_.size()) Raise(Error::output_limit);
        out_ += text;
    }
    [[nodiscard]] bool empty() const noexcept { return out_.empty(); }
    std::string take() { return std::move(out_); }
private:
    std::uint64_t maximum_;
    std::string out_;
};

// ---- Markdown ----
// A name that is safe as a fence info string.
std::string_view InfoString(std::string_view language) {
    if (language.empty() || language.size() > 32) return {};
    for (const char c : language)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || std::string_view("_+.#-").find(c) != npos)) return {};
    return language;
}
void Fenced(Writer& out, std::string_view text, std::string_view language) {
    text = TrimBreaks(text);
    std::size_t longest = 0, run = 0;
    for (const char c : text) {
        run = c == '`' ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    const std::string fence(std::max<std::size_t>(3, longest + 1), '`');
    if (!out.empty()) out.put("\n");
    out.put(fence);
    out.put(InfoString(language));
    out.put("\n");
    out.put(text);
    out.put("\n");
    out.put(fence);
    out.put("\n");
}
// Width of a list marker and the spaces after it, 0 when the line has none.
std::size_t ItemMarker(std::string_view line) {
    std::size_t n = 0;
    while (n < line.size() && n < 9 && line[n] >= '0' && line[n] <= '9') ++n;
    if (n >= line.size() || (n ? line[n] != '.' && line[n] != ')' : line[n] != '-' && line[n] != '*' && line[n] != '+')) return 0;
    const auto text = line.find_first_not_of(' ', n + 1);
    return text == npos || text == n + 1 || text > n + 5 ? 0 : text;
}
// The fence that a cell opens at column 0 and never closes, or "". Without its closing line
// the rest of the document would read as code.
std::string OpenFence(std::string_view text) {
    char fence = 0;
    std::size_t length = 0, column = 0;
    std::size_t item = 0; // text column of the list item whose marker the fence follows; it ends with the item
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        auto line = text.substr(at, end - at);
        at = end + 1;
        auto indent = std::min(line.find_first_not_of(' '), line.size());
        line.remove_prefix(indent);
        if (fence && item && indent < item && !Blank(line)) fence = 0;
        std::size_t content = 0;
        if (!fence && indent <= 3)
            if (const auto marker = ItemMarker(line)) {
                line.remove_prefix(marker);
                content = indent + marker;
            }
        if (fence && item) indent -= std::min(indent, item);
        if (indent > 3 || line.empty() || (line[0] != '`' && line[0] != '~')) continue;
        const auto run = std::min(line.find_first_not_of(line[0]), line.size());
        if (fence) {
            if (line[0] == fence && run >= length && Blank(line.substr(run))) fence = 0;
        } else if (run >= 3 && !(line[0] == '`' && line.find('`', run) != npos)) {
            fence = line[0];
            length = run;
            column = content ? content : indent;
            item = content;
        }
    }
    return fence && column == 0 ? std::string(length, fence) : std::string();
}
void Verbatim(Writer& out, std::string_view text, Counts& counts) {
    if (Blank(text)) return;
    if (!out.empty()) out.put("\n");
    text = TrimBreaks(text);
    out.put(text);
    out.put("\n");
    if (const auto fence = OpenFence(text); !fence.empty()) {
        ++counts.closedFences;
        out.put(fence);
        out.put("\n");
    }
}

// ---- Python ----
// Splits a code cell into logical lines (bracketed, triple-quoted and backslash-continued
// lines belong together) and finds those only IPython understands.
struct Logical {
    std::size_t begin = 0, end = 0; // without the final line break
    bool magic = false;             // IPython syntax: %, !, ?, or an assignment from % or !
    char last = 0;                  // last significant character, 0 for a blank or comment line
};
Logical NextLogical(std::string_view s, std::size_t begin) {
    Logical line;
    line.begin = begin;
    std::size_t p = begin;
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
    const char first = p < s.size() ? s[p] : '\n';
    if (first == '%' || first == '!' || first == '?' || first == '/' || first == ',' || first == ';') {
        line.magic = true;
        line.last = first;
        for (;; ++p) {
            p = std::min(s.find('\n', p), s.size());
            if (p >= s.size() || s[p - 1] != '\\') break;
        }
        line.end = p;
        return line;
    }
    int depth = 0;
    bool assigned = false; // the previous significant character was a single '='
    for (; p < s.size(); ++p) {
        const char c = s[p];
        if (c == ' ' || c == '\t') continue;
        if (c == '\n') {
            if (depth == 0) break;
            continue;
        }
        if (c == '#') {
            p = std::min(s.find('\n', p), s.size()) - 1;
            continue;
        }
        if (c == '\\') { // continuation (or an error Python reports itself)
            if (p + 1 < s.size()) ++p;
            continue;
        }
        if (c == '"' || c == '\'') {
            const bool triple = p + 2 < s.size() && s[p + 1] == c && s[p + 2] == c;
            p += triple ? 3 : 1;
            for (; p < s.size(); ++p) {
                if (s[p] == '\\') { ++p; continue; }
                if (!triple && s[p] == '\n') { --p; break; }
                if (s[p] != c) continue;
                if (!triple) break;
                if (p + 2 < s.size() && s[p + 1] == c && s[p + 2] == c) { p += 2; break; }
            }
            line.last = c;
            assigned = false;
            continue;
        }
        if (depth == 0 && assigned && (c == '!' || c == '%')) {
            line.magic = true;
            p = std::min(s.find('\n', p), s.size());
            while (p < s.size() && s[p - 1] == '\\') p = std::min(s.find('\n', p + 1), s.size());
            line.last = c;
            break;
        }
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if ((c == ')' || c == ']' || c == '}') && depth > 0) --depth;
        const char before = p > begin ? s[p - 1] : ' ', after = p + 1 < s.size() ? s[p + 1] : ' ';
        assigned = c == '=' && after != '=' && std::string_view("=!<>+-*/%&|^@:~").find(before) == npos;
        line.last = c;
    }
    line.end = std::min(p, s.size());
    if (line.last == '?') line.magic = true;
    return line;
}
bool Marker(std::string_view line) { // would read as a cell boundary in the percent format
    line = line.substr(std::min(line.find_first_not_of(" \t"), line.size()));
    if (!line.starts_with('#')) return false;
    line = line.substr(1);
    line = line.substr(std::min(line.find_first_not_of(" \t"), line.size()));
    return line == "%%" || line.starts_with("%% ") || line.starts_with("%%\t");
}
template <class F> void EachLine(std::string_view text, F&& f) {
    for (std::size_t at = 0; at <= text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        f(text.substr(at, end - at));
        at = end + 1;
    }
}
void Commented(Writer& out, std::string_view text, Counts& counts) {
    EachLine(text, [&](std::string_view line) {
        if (line == "%%" || line.starts_with("%% ") || line.starts_with("%%\t")) ++counts.cellMarkers; // "# %% ..."
        out.put("#");
        if (!line.empty()) out.put(" ");
        out.put(line);
        out.put("\n");
    });
}
void PythonCode(Writer& out, std::string_view code, Counts& counts) {
    std::size_t at = 0;
    if (code.substr(std::min(code.find_first_not_of(" \t"), code.size())).starts_with("%%")) {
        // A cell magic owns the cell. Its body stays Python only for the magics that run it here.
        const auto end = std::min(code.find('\n'), code.size());
        auto name = code.substr(code.find("%%") + 2, end - code.find("%%") - 2);
        name = name.substr(0, std::min(name.find_first_of(" \t"), name.size()));
        bool python = false;
        for (const std::string_view known : {"time", "timeit", "capture", "prun", "memit", "px"}) python = python || name == known;
        ++counts.magicLines;
        if (!python) return Commented(out, code, counts);
        Commented(out, code.substr(0, end), counts);
        at = end + 1;
    }
    EachLine(code, [&](std::string_view line) { if (Marker(line)) ++counts.cellMarkers; });
    bool block = false; // the previous statement ended with ':' and needs a body
    while (at <= code.size() && !(at == code.size() && at > 0 && code[at - 1] != '\n')) {
        const auto line = NextLogical(code, at);
        const auto text = code.substr(line.begin, line.end - line.begin);
        if (!line.magic) {
            out.put(text);
            out.put("\n");
        } else {
            ++counts.magicLines;
            const auto indent = text.substr(0, std::min(text.find_first_not_of(" \t"), text.size()));
            bool first = true;
            EachLine(text.substr(indent.size()), [&](std::string_view part) {
                out.put(indent);
                out.put(first && block && !indent.empty() ? "pass  # " : "# ");
                out.put(part);
                out.put("\n");
                first = false;
            });
        }
        if (line.last) block = !line.magic && line.last == ':';
        at = line.end + 1;
    }
}

template <class Result, class F> Result Guard(F&& f) noexcept {
    Result result;
    try {
        f(result);
        return result;
    } catch (const Problem& problem) {
        Result failed;
        failed.error = problem.error;
        return failed;
    } catch (...) { // only allocation can fail here
        Result failed;
        failed.error = Error::allocation_failed;
        return failed;
    }
}
} // namespace

TextResult ToMarkdown(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    return Guard<TextResult>([&](TextResult& result) {
        auto book = Read(source, options.includeOutputs, limits);
        Writer out(limits.maximumOutputBytes);
        for (const auto& cell : book.cells) {
            if (cell.kind == CellKind::markdown) Verbatim(out, cell.source, book.counts);
            else if (!Blank(cell.source))
                Fenced(out, cell.source, cell.kind == CellKind::raw ? "text" : cell.language.empty() ? std::string_view(book.language) : std::string_view(cell.language));
            for (const auto& output : cell.outputs) {
                if (output.markdown) Verbatim(out, output.text, book.counts);
                else Fenced(out, output.text, "text");
            }
        }
        if (out.empty()) Raise(Error::empty_notebook);
        result.text = out.take();
        result.language = std::move(book.language);
        result.counts = book.counts;
    });
}

TextResult ToPython(std::span<const std::byte> source, const Limits& limits) noexcept {
    return Guard<TextResult>([&](TextResult& result) {
        auto book = Read(source, false, limits);
        if (!Python(book.language)) Raise(Error::unsupported_language);
        Writer out(limits.maximumOutputBytes);
        for (const auto& cell : book.cells) {
            const auto text = TrimEnd(TrimBreaks(cell.source));
            if (text.empty()) continue;
            if (!out.empty()) out.put("\n");
            if (cell.kind != CellKind::code) {
                out.put(cell.kind == CellKind::raw ? "# %% [raw]\n" : "# %% [markdown]\n");
                Commented(out, text, book.counts);
            } else {
                out.put("# %%\n");
                if (Python(cell.language)) PythonCode(out, text, book.counts);
                else {
                    ++book.counts.foreignCodeCells;
                    Commented(out, text, book.counts);
                }
            }
        }
        if (out.empty()) Raise(Error::empty_notebook);
        result.text = out.take();
        result.language = std::move(book.language);
        result.counts = book.counts;
    });
}

DocumentResult ToDocument(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    return Guard<DocumentResult>([&](DocumentResult& result) {
        auto book = Read(source, options.includeOutputs, limits);
        Budget budget(limits);
        auto& blocks = result.document.blocks;
        const auto code = [&](std::string_view text, std::string_view language) {
            if (Blank(text)) return;
            text = TrimBreaks(text);
            budget.item();
            budget.bytes(sizeof(doc::Run) + text.size());
            doc::Block block;
            block.kind = doc::BlockKind::code_block;
            block.language = language;
            block.runs.push_back(doc::Run{std::string(text), {}, false, false});
            blocks.push_back(std::move(block));
        };
        for (const auto& cell : book.cells) {
            if (cell.kind == CellKind::markdown) ParseMarkdown(cell.source, blocks, budget, book.counts);
            else code(cell.source, cell.kind == CellKind::raw ? "text" : cell.language.empty() ? std::string_view(book.language) : std::string_view(cell.language));
            for (const auto& output : cell.outputs) {
                if (output.markdown) ParseMarkdown(output.text, blocks, budget, book.counts);
                else code(output.text, "text");
            }
        }
        if (blocks.empty()) Raise(Error::empty_notebook);
        result.language = std::move(book.language);
        result.counts = book.counts;
    });
}

bool Sniff(std::span<const std::byte> bytes) noexcept {
    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    const auto first = text.find_first_not_of(" \t\r\n");
    return first != npos && text[first] == '{' && text.find("\"nbformat\"") != npos &&
           (text.find("\"cells\"") != npos || text.find("\"worksheets\"") != npos);
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::invalid_encoding: return "invalid_encoding";
        case Error::truncated: return "truncated";
        case Error::malformed_json: return "malformed_json";
        case Error::depth_limit: return "depth_limit";
        case Error::not_notebook: return "not_notebook";
        case Error::unsupported_version: return "unsupported_version";
        case Error::invalid_notebook: return "invalid_notebook";
        case Error::unsupported_cell: return "unsupported_cell";
        case Error::unsupported_language: return "unsupported_language";
        case Error::empty_notebook: return "empty_notebook";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Notebook converted.";
        case Error::source_limit: return "The notebook is larger than this conversion admits.";
        case Error::invalid_encoding: return "The notebook is not valid UTF-8 text.";
        case Error::truncated: return "The notebook ends in the middle of its JSON text.";
        case Error::malformed_json: return "The notebook is not valid JSON (an unresolved merge conflict is a common cause).";
        case Error::depth_limit: return "The notebook nests JSON values deeper than this conversion admits.";
        case Error::not_notebook: return "The JSON file is not a Jupyter notebook: it has no nbformat version.";
        case Error::unsupported_version: return "Only notebook format versions 2, 3 and 4 are supported.";
        case Error::invalid_notebook: return "The notebook's cells or outputs do not follow its declared format.";
        case Error::unsupported_cell: return "The notebook has a cell type this conversion does not know.";
        case Error::unsupported_language: return "The notebook's code is not Python, so it cannot become a Python file; convert it to Markdown instead.";
        case Error::empty_notebook: return "The notebook has no text to convert.";
        case Error::item_limit: return "The notebook has more cells, outputs or blocks than this conversion admits.";
        case Error::model_limit: return "The notebook's text needs more memory than this conversion admits.";
        case Error::output_limit: return "The converted notebook is larger than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Notebook conversion failed.";
}
} // namespace arken::fmt::ipynb
