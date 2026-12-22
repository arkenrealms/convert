#include "detail.hpp"
#include <algorithm>
#include <charconv>

// Bounded JSON reading without a tree: one pass validates the whole text (strict RFC 8259
// plus the NaN/Infinity tokens Python writes), later passes walk only the members a notebook
// needs, so a file of plot data costs no memory beyond its source bytes.
namespace arken::fmt::ipynb::detail {
void AppendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) out.push_back(static_cast<char>(c));
    else if (c < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    }
}

namespace {
constexpr std::size_t npos = std::string_view::npos;

void CheckUtf8(std::string_view s) {
    const auto at = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    for (std::size_t i = 0; i < s.size();) {
        const unsigned c = at(i);
        if (c < 0x80) { ++i; continue; }
        const std::size_t length = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
        if (length == 0) Raise(Error::invalid_encoding);
        if (s.size() - i < length) Raise(Error::truncated);
        for (std::size_t k = 1; k < length; ++k)
            if ((at(i + k) & 0xc0) != 0x80) Raise(Error::invalid_encoding);
        const unsigned second = at(i + 1);
        if ((c == 0xe0 && second < 0xa0) || (c == 0xed && second > 0x9f) || (c == 0xf0 && second < 0x90) ||
            (c == 0xf4 && second > 0x8f))
            Raise(Error::invalid_encoding);
        i += length;
    }
}

class Json {
public:
    Json(std::string_view text, std::uint32_t depth) : s_(text), depth_(std::min(depth, 4096u)) {}

    [[nodiscard]] std::size_t space(std::size_t p) const noexcept {
        while (p < s_.size() && (s_[p] == ' ' || s_[p] == '\n' || s_[p] == '\r' || s_[p] == '\t')) ++p;
        return p;
    }
    [[nodiscard]] std::string_view text() const noexcept { return s_; }
    [[nodiscard]] char at(std::size_t p) const {
        if (p >= s_.size()) Raise(Error::truncated);
        return s_[p];
    }
    // Position after the value at `p` (which must be its first byte). Iterative.
    [[nodiscard]] std::size_t skip(std::size_t p) const {
        std::string open; // closing bracket of each open container
        for (;;) {
            const char c = at(p);
            if (c == '{' || c == '[') {
                if (open.size() >= depth_) Raise(Error::depth_limit);
                open.push_back(c == '{' ? '}' : ']');
                p = space(p + 1);
                if (at(p) == open.back()) { open.pop_back(); ++p; }
                else {
                    if (c == '{') p = key(p);
                    continue;
                }
            } else if (c == '"') p = string(p);
            else p = scalar(p);
            // After a complete value: close containers or move to the next member.
            for (;;) {
                if (open.empty()) return p;
                p = space(p);
                const char next = at(p);
                if (next == open.back()) { open.pop_back(); ++p; continue; }
                if (next != ',') Raise(Error::malformed_json);
                p = space(p + 1);
                if (open.back() == '}') p = key(p);
                break;
            }
        }
    }
    // f(name, value position) for each member of the object at `p`. Long names come as "".
    template <class F> void members(std::size_t p, F&& f) const {
        p = space(p + 1);
        while (at(p) != '}') {
            const auto end = string(p);
            std::string name;
            if (end - p <= 256) decode(p, name, nullptr);
            p = space(space(end) + 1);
            f(std::string_view(name), p);
            p = space(skip(p));
            if (at(p) == ',') p = space(p + 1);
        }
    }
    template <class F> void elements(std::size_t p, F&& f) const {
        p = space(p + 1);
        while (at(p) != ']') {
            f(p);
            p = space(skip(p));
            if (at(p) == ',') p = space(p + 1);
        }
    }
    // Appends the string at `p`. Unpaired surrogates become U+FFFD and are counted.
    void decode(std::size_t p, std::string& out, Counts* counts) const {
        const std::size_t end = string(p) - 1;
        ++p;
        const auto unit = [&](std::size_t q) {
            std::uint32_t value = 0;
            std::from_chars(s_.data() + q, s_.data() + q + 4, value, 16);
            return value;
        };
        while (p < end) {
            const auto escape = std::min(s_.substr(0, end).find('\\', p), end);
            out.append(s_.substr(p, escape - p));
            p = escape;
            if (p >= end) break;
            const char c = s_[p + 1];
            p += 2;
            switch (c) {
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t value = unit(p);
                    p += 4;
                    if (value >= 0xd800 && value <= 0xdbff && end - p >= 6 && s_[p] == '\\' && s_[p + 1] == 'u') {
                        const auto low = unit(p + 2);
                        if (low >= 0xdc00 && low <= 0xdfff) {
                            value = 0x10000 + ((value - 0xd800) << 10) + (low - 0xdc00);
                            p += 6;
                        }
                    }
                    if (value >= 0xd800 && value <= 0xdfff) {
                        value = 0xfffd;
                        if (counts) ++counts->replacedCharacters;
                    }
                    AppendUtf8(out, value);
                    break;
                }
                default: out.push_back(c); // '"', '\\' or '/': checked by string()
            }
        }
    }

private:
    [[nodiscard]] std::size_t key(std::size_t p) const {
        if (at(p) != '"') Raise(Error::malformed_json);
        p = space(string(p));
        if (at(p) != ':') Raise(Error::malformed_json);
        return space(p + 1);
    }
    [[nodiscard]] std::size_t string(std::size_t p) const {
        for (++p;; ++p) {
            const char c = at(p);
            if (c == '"') return p + 1;
            if (static_cast<unsigned char>(c) < 0x20) Raise(Error::malformed_json);
            if (c != '\\') continue;
            const char e = at(++p);
            if (e == 'u') {
                for (int k = 0; k < 4; ++k) {
                    const char h = at(++p);
                    if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F'))) Raise(Error::malformed_json);
                }
            } else if (std::string_view("\"\\/bfnrt").find(e) == npos) Raise(Error::malformed_json);
        }
    }
    [[nodiscard]] std::size_t scalar(std::size_t p) const {
        for (const std::string_view word : {"true", "false", "null", "NaN", "Infinity", "-Infinity"}) {
            const auto rest = s_.substr(p, word.size());
            if (rest == word) return p + word.size();
            if (!rest.empty() && rest.size() < word.size() && word.starts_with(rest) && rest != "-") Raise(Error::truncated);
        }
        const auto digits = [&] {
            const char first = at(p);
            if (first < '0' || first > '9') Raise(Error::malformed_json);
            while (p < s_.size() && s_[p] >= '0' && s_[p] <= '9') ++p;
        };
        if (at(p) == '-') ++p;
        if (at(p) == '0') ++p;
        else digits();
        if (p < s_.size() && s_[p] == '.') { ++p; digits(); }
        if (p < s_.size() && (s_[p] == 'e' || s_[p] == 'E')) {
            ++p;
            if (at(p) == '+' || at(p) == '-') ++p;
            digits();
        }
        return p;
    }
    std::string_view s_;
    std::uint32_t depth_;
};

// Line breaks become LF; terminal escape sequences (outputs only) and control characters other
// than tab and LF are removed; U+FFFE/U+FFFF, which XML cannot hold, become U+FFFD.
void Clean(std::string& text, bool terminal, Counts& counts) {
    std::size_t to = 0;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '\r') {
            i += i + 1 < text.size() && text[i + 1] == '\n' ? 2 : 1;
            text[to++] = '\n';
            continue;
        }
        if (c == 0x1b && terminal) {
            ++counts.ansiSequences;
            if (++i >= text.size()) break;
            const char kind = text[i++];
            if (kind == '[') { // CSI: parameters, then one final byte
                while (i < text.size() && text[i] >= 0x20 && text[i] <= 0x3f) ++i;
                if (i < text.size() && text[i] >= 0x40 && text[i] <= 0x7e) ++i;
            } else if (kind == ']') { // OSC: up to BEL or ESC backslash, on one line
                auto end = i;
                while (end < text.size() && text[end] != 0x07 && text[end] != 0x1b && text[end] != '\n') ++end;
                if (end < text.size() && text[end] == 0x07) i = end + 1;
                else if (end + 1 < text.size() && text[end] == 0x1b && text[end + 1] == '\\') i = end + 2;
            } else if (kind == '(' || kind == ')') { // character set selection
                if (i < text.size() && text[i] >= 0x20 && text[i] < 0x7f) ++i;
            } else if (kind < 0x30 || kind > 0x7e) --i; // a lone ESC: the next character is text
            continue;
        }
        if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f) { ++counts.controlCharacters; ++i; continue; }
        if (c == 0xef && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xbf &&
            static_cast<unsigned char>(text[i + 2]) >= 0xbe) {
            text[to++] = static_cast<char>(0xef);
            text[to++] = static_cast<char>(0xbf);
            text[to++] = static_cast<char>(0xbd);
            i += 3;
            ++counts.replacedCharacters;
            continue;
        }
        text[to++] = text[i++];
    }
    text.resize(to);
}
bool Blank(std::string_view text) { return text.find_first_not_of(" \t\n") == npos; }

class Reader {
public:
    Reader(std::string_view text, bool outputs, const Limits& limits)
        : json_(text, limits.maximumDepth), withOutputs_(outputs), limits_(limits), textBudget_(limits.maximumModelBytes) {
        const auto start = json_.space(0);
        const auto end = json_.space(json_.skip(start));
        if (end != text.size()) Raise(Error::malformed_json);
        if (json_.at(start) != '{') Raise(Error::not_notebook);
        root_ = start;
    }
    Notebook read() {
        std::size_t cells = npos, worksheets = npos, metadata = npos, major = npos, minor = npos;
        json_.members(root_, [&](std::string_view name, std::size_t p) {
            if (name == "cells") cells = p;
            else if (name == "worksheets") worksheets = p;
            else if (name == "metadata") metadata = p;
            else if (name == "nbformat") major = p;
            else if (name == "nbformat_minor") minor = p;
        });
        auto& counts = book_.counts;
        if (major == npos) Raise(Error::not_notebook);
        if (!integer(major, counts.major)) Raise(Error::invalid_notebook);
        if (counts.major < 2 || counts.major > 4) Raise(Error::unsupported_version);
        if (minor != npos && json_.at(minor) != 'n' && !integer(minor, counts.minor)) Raise(Error::invalid_notebook);
        if (metadata != npos && json_.at(metadata) == '{') notebookMetadata(metadata);
        if (counts.major == 4) {
            if (cells == npos || json_.at(cells) != '[') Raise(Error::invalid_notebook);
            json_.elements(cells, [&](std::size_t p) { cell(p); });
        } else {
            if (worksheets == npos || json_.at(worksheets) != '[') Raise(Error::invalid_notebook);
            json_.elements(worksheets, [&](std::size_t sheet) {
                std::size_t list = npos;
                if (json_.at(sheet) == '{')
                    json_.members(sheet, [&](std::string_view name, std::size_t p) { if (name == "cells") list = p; });
                if (list == npos || json_.at(list) != '[') Raise(Error::invalid_notebook);
                json_.elements(list, [&](std::size_t p) { cell(p); });
            });
            // Old notebooks name the language per code cell only.
            if (book_.language.empty())
                for (const auto& item : book_.cells)
                    if (item.kind == CellKind::code && !item.language.empty()) { book_.language = item.language; break; }
        }
        return std::move(book_);
    }

private:
    bool integer(std::size_t p, std::int64_t& out) const {
        const auto text = raw(p);
        std::int64_t value = 0;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value < 0 || value > 1'000'000) return false;
        out = value;
        return true;
    }
    std::string_view raw(std::size_t p) const { return json_.text().substr(p, json_.skip(p) - p); }
    std::string shortText(std::size_t p) {
        std::string out;
        if (p == npos || json_.at(p) != '"' || raw(p).size() > 256) return out;
        json_.decode(p, out, nullptr);
        Clean(out, false, scratch_);
        return out;
    }
    std::string member(std::size_t object, std::string_view wanted) {
        std::size_t found = npos;
        if (object != npos && json_.at(object) == '{')
            json_.members(object, [&](std::string_view name, std::size_t p) { if (name == wanted) found = p; });
        return shortText(found);
    }
    void notebookMetadata(std::size_t metadata) {
        std::size_t info = npos, kernel = npos;
        json_.members(metadata, [&](std::string_view name, std::size_t p) {
            if (name == "language_info") info = p;
            else if (name == "kernelspec") kernel = p;
            else if (name == "widgets" && json_.at(p) == '{') ++book_.counts.widgetStates;
        });
        book_.language = member(info, "name");
        if (book_.language.empty()) book_.language = member(kernel, "language");
        if (!book_.language.empty()) return;
        const auto name = member(kernel, "name"); // "python3", "ir", "julia-1.9": the kernel's directory name
        if (name.starts_with("python")) book_.language = "python";
        else if (name == "ir") book_.language = "R";
        else if (name.starts_with("julia")) book_.language = "julia";
    }
    // A string or a list of strings. False when the value has another type.
    bool multiline(std::size_t p, std::string& out, bool traceback = false) {
        const auto before = out.size();
        if (json_.at(p) == '"') json_.decode(p, out, &book_.counts);
        else if (json_.at(p) == '[') {
            // nbformat 2, and some nbformat 3 writers, saved lines without their line breaks.
            bool valid = true, first = true, separate = traceback || book_.counts.major == 2;
            json_.elements(p, [&](std::size_t line) {
                if (json_.at(line) != '"') { valid = false; return; }
                if (!first && separate) out.push_back('\n');
                json_.decode(line, out, &book_.counts);
                if (first && !traceback && book_.counts.major == 3)
                    separate = out.size() == before || (out.back() != '\n' && out.back() != '\r');
                first = false;
            });
            if (!valid) return false;
        } else return false;
        const std::uint64_t added = out.size() - before;
        if (added > textBudget_) Raise(Error::model_limit);
        textBudget_ -= added;
        return true;
    }
    void cell(std::size_t p) {
        auto& counts = book_.counts;
        if (json_.at(p) != '{') Raise(Error::invalid_notebook);
        if (counts.cells >= limits_.maximumItems) Raise(Error::item_limit);
        ++counts.cells;
        std::size_t source = npos, input = npos, outputs = npos, attachments = npos, metadata = npos, level = npos, language = npos;
        std::string type;
        json_.members(p, [&](std::string_view name, std::size_t at) {
            if (name == "cell_type") type = shortText(at);
            else if (name == "source") source = at;
            else if (name == "input") input = at;
            else if (name == "outputs") outputs = at;
            else if (name == "attachments") attachments = at;
            else if (name == "metadata") metadata = at;
            else if (name == "level") level = at;
            else if (name == "language") language = at;
        });
        Cell result;
        std::int64_t heading = 0;
        const bool old = counts.major < 4;
        if (type == "code") { result.kind = CellKind::code; ++counts.codeCells; }
        else if (type == "markdown" || (old && type == "html")) { result.kind = CellKind::markdown; ++counts.markdownCells; }
        else if (type == "raw" || (old && type == "plaintext")) { result.kind = CellKind::raw; ++counts.rawCells; }
        else if (old && type == "heading") {
            result.kind = CellKind::markdown;
            ++counts.markdownCells;
            heading = 1;
            if (level != npos && !integer(level, heading)) Raise(Error::invalid_notebook);
            heading = std::clamp<std::int64_t>(heading, 1, 6);
        } else if (type.empty()) Raise(Error::invalid_notebook);
        else Raise(Error::unsupported_cell);

        if (result.kind == CellKind::code && old) source = input != npos ? input : source;
        // Old writers left the text out of an empty cell; nbformat 4 requires it.
        if (source == npos || json_.at(source) == 'n') {
            if (!old) Raise(Error::invalid_notebook);
        } else if (!multiline(source, result.source)) Raise(Error::invalid_notebook);
        Clean(result.source, false, counts);
        if (heading) {
            std::string line(static_cast<std::size_t>(heading), '#');
            line.push_back(' ');
            for (const char c : result.source) line.push_back(c == '\n' ? ' ' : c);
            result.source = Blank(result.source) ? std::string() : std::move(line);
        }
        if (result.kind == CellKind::code) {
            if (old) result.language = shortText(language);
            else if (metadata != npos && json_.at(metadata) == '{') {
                std::size_t vscode = npos;
                json_.members(metadata, [&](std::string_view name, std::size_t at) { if (name == "vscode") vscode = at; });
                result.language = member(vscode, "languageId");
            }
            if (outputs != npos && json_.at(outputs) != 'n') {
                if (json_.at(outputs) != '[') Raise(Error::invalid_notebook);
                Stream stream;
                json_.elements(outputs, [&](std::size_t at) { output(at, result, stream); });
                endStream(result, stream);
            }
        }
        if (attachments != npos && json_.at(attachments) == '{')
            json_.members(attachments, [&](std::string_view, std::size_t) { ++counts.attachments; });
        if (Blank(result.source)) ++counts.emptyCells;
        book_.cells.push_back(std::move(result));
    }
    // One MIME representation. nbformat 2 and 3 used short names for the same types.
    struct Texts { std::size_t plain = npos, markdown = npos, latex = npos; };
    void representation(std::string_view name, std::size_t at, Texts& texts) {
        auto& counts = book_.counts;
        if (name == "text/plain" || name == "text") texts.plain = at;
        else if (name == "text/markdown") texts.markdown = at;
        else if (name == "text/latex" || name == "latex") texts.latex = at;
        else if (name.starts_with("image/") || name == "png" || name == "jpeg" || name == "svg") ++counts.images;
        else if (name == "text/html" || name == "html") ++counts.html;
        else ++counts.otherRepresentations;
    }
    // Consecutive pieces of one stream are one text: kernels flush at arbitrary points, so a piece
    // may be a lone line break or end inside an escape sequence. Cleaned once, when it is complete.
    struct Stream { std::string name, text; std::uint64_t pieces = 0; };
    void endStream(Cell& cell, Stream& stream) {
        if (stream.pieces == 0) return;
        Clean(stream.text, true, book_.counts);
        if (Blank(stream.text)) book_.counts.outputsWithoutText += stream.pieces;
        else {
            book_.counts.outputsWritten += stream.pieces;
            cell.outputs.push_back(Output{false, std::move(stream.text)});
        }
        stream = {};
    }
    void output(std::size_t p, Cell& cell, Stream& stream) {
        auto& counts = book_.counts;
        if (json_.at(p) != '{') Raise(Error::invalid_notebook);
        if (counts.outputs >= limits_.maximumItems) Raise(Error::item_limit);
        ++counts.outputs;
        if (!withOutputs_) { ++counts.outputsExcluded; return; }
        const bool old = counts.major < 4;
        std::string type, name, errorName, errorValue;
        std::size_t text = npos, data = npos, traceback = npos;
        json_.members(p, [&](std::string_view key, std::size_t at) {
            if (key == "output_type") type = shortText(at);
            else if (key == (old ? "stream" : "name")) name = shortText(at);
            else if (key == "text") text = at;
            else if (key == "data") data = at;
            else if (key == "traceback") traceback = at;
            else if (key == "ename" && json_.at(at) == '"') errorName.clear(), json_.decode(at, errorName, &counts);
            else if (key == "evalue" && json_.at(at) == '"') errorValue.clear(), json_.decode(at, errorValue, &counts);
        });
        if (type == "stream") {
            if (name.empty()) name = "stdout";
            // nbformat 2 lost the line break that ended each piece, so its pieces stay apart.
            if (stream.name != name || counts.major == 2) endStream(cell, stream);
            stream.name = std::move(name);
            ++stream.pieces;
            if (text == npos || !multiline(text, stream.text)) Raise(Error::invalid_notebook);
            return;
        }
        endStream(cell, stream);
        Output result;
        if (type == "error" || type == "pyerr") {
            if (traceback != npos && json_.at(traceback) != 'n' && !multiline(traceback, result.text, true)) Raise(Error::invalid_notebook);
            if (Blank(result.text)) {
                result.text = errorName;
                if (!errorName.empty() && !errorValue.empty()) result.text += ": ";
                result.text += errorValue;
            }
        } else if (type == "display_data" || type == "execute_result" || type == "pyout" || type == "update_display_data") {
            Texts texts;
            if (old) {
                json_.members(p, [&](std::string_view key, std::size_t at) {
                    if (key != "output_type" && key != "metadata" && key != "prompt_number" && json_.at(at) != 'n') representation(key, at, texts);
                });
            } else {
                if (data == npos || json_.at(data) != '{') Raise(Error::invalid_notebook);
                json_.members(data, [&](std::string_view key, std::size_t at) { representation(key, at, texts); });
            }
            const auto read = [&](std::size_t at) {
                if (at != npos && !multiline(at, result.text)) Raise(Error::invalid_notebook);
            };
            read(texts.plain);
            // Rich text wins over nothing, and Markdown or LaTeX over IPython's object placeholder.
            const bool placeholder = Blank(result.text) || result.text.starts_with("<IPython.core.display.");
            if (texts.markdown != npos) {
                if (texts.latex != npos) ++counts.otherRepresentations;
                if (texts.plain != npos && !placeholder) ++counts.otherRepresentations;
                result.text.clear();
                result.markdown = true;
                read(texts.markdown);
            } else if (texts.latex != npos && placeholder) {
                result.text.clear();
                result.markdown = true;
                read(texts.latex);
            } else if (texts.latex != npos) ++counts.otherRepresentations;
        } else {
            ++counts.unknownOutputs;
            return;
        }
        Clean(result.text, !result.markdown, counts);
        if (Blank(result.text)) { ++counts.outputsWithoutText; return; }
        ++counts.outputsWritten;
        cell.outputs.push_back(std::move(result));
    }

    Json json_;
    bool withOutputs_;
    const Limits& limits_;
    std::uint64_t textBudget_;
    std::size_t root_ = 0;
    Notebook book_;
    Counts scratch_;
};
} // namespace

Notebook Read(std::span<const std::byte> source, bool outputs, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) Raise(Error::source_limit);
    std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
    CheckUtf8(text);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    return Reader(text, outputs, limits).read();
}
} // namespace arken::fmt::ipynb::detail
