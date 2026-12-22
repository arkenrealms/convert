#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::texw::detail {
namespace {
constexpr char32_t replacement = 0xFFFD;
// Strict UTF-8: no overlong forms, surrogates or values above U+10FFFF.
std::optional<char32_t> Strict(std::string_view s, std::size_t& at) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const unsigned lead = byte(at);
    if (lead < 0x80) { ++at; return lead; }
    const std::size_t more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : 1;
    if (lead < 0xC2 || lead > 0xF4 || s.size() - at <= more) return std::nullopt;
    char32_t c = lead & (0x3Fu >> more);
    for (std::size_t i = 1; i <= more; ++i) {
        if ((byte(at + i) & 0xC0u) != 0x80u) return std::nullopt;
        c = (c << 6) | (byte(at + i) & 0x3Fu);
    }
    if ((more == 2 && c < 0x800) || (more == 3 && c < 0x10000) || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return std::nullopt;
    at += more + 1;
    return c;
}
bool LineBreak(char32_t c) { return (c >= 0x0A && c <= 0x0D) || c == 0x85 || c == 0x2028 || c == 0x2029; }
bool Unwritable(char32_t c) {
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0xFEFF || (c >= 0xFDD0 && c <= 0xFDEF) || (c & 0xFFFE) == 0xFFFE;
}
// Classified characters: '\n' for any line break (CRLF is one), '\t', or a writable character.
template <class F> void Scan(std::string_view text, Counts& counts, F&& visit) {
    for (std::size_t at = 0; at < text.size();) {
        const auto decoded = Strict(text, at);
        if (!decoded) {
            ++at;
            ++counts.invalidBytesReplaced;
            visit(replacement);
            continue;
        }
        auto c = *decoded;
        if (LineBreak(c)) {
            if (c == U'\r' && at < text.size() && text[at] == '\n') ++at;
            c = U'\n';
        } else if (c != U'\t' && Unwritable(c)) {
            ++counts.controlCharactersDropped;
            continue;
        }
        visit(c);
    }
}
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool HasScheme(std::string_view url, std::string_view scheme) {
    if (url.size() <= scheme.size()) return false;
    for (std::size_t i = 0; i < scheme.size(); ++i)
        if (Lower(url[i]) != scheme[i]) return false;
    return true;
}
bool AllowedLink(std::string_view url) {
    return HasScheme(url, "http://") || HasScheme(url, "https://") || HasScheme(url, "mailto:");
}
bool Hex(char c) { return (c >= '0' && c <= '9') || (Lower(c) >= 'a' && Lower(c) <= 'f'); }
// Percent-encodes everything outside the URI character set and a '%' that starts no escape.
std::string Destination(std::string_view url) {
    static constexpr std::string_view safe = "-._~:/?#[]@!$&'()*+,;=";
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    for (std::size_t i = 0; i < url.size(); ++i) {
        const char c = url[i];
        const auto u = static_cast<unsigned char>(c);
        if (AsciiLetter(u) || AsciiDigit(u) || (u < 0x80 && safe.find(c) != std::string_view::npos)
            || (c == '%' && url.size() - i > 2 && Hex(url[i + 1]) && Hex(url[i + 2]))) {
            out.push_back(c);
            continue;
        }
        out.push_back('%');
        out.push_back(digits[u >> 4]);
        out.push_back(digits[u & 15]);
    }
    return out;
}
bool Blank(std::string_view s) { return s.find_first_not_of(" \t\n\r\v\f") == std::string_view::npos; }

// Collapses whitespace and merges equal styles while characters arrive.
class Builder {
public:
    explicit Builder(Inline& target) : target_(target) {}
    void add(char32_t c, const Style& style) {
        if (c == U' ' || c == U'\t') { space_ = true; return; }
        if (c == U'\n') { ++breaks_; return; }
        if (!target_.spans.empty() && (space_ || breaks_)) {
            const auto& last = target_.spans.back().style;
            // Only what stays open across the gap (links hold bold, bold holds italic) covers it.
            Style between;
            if (last.link == style.link) {
                between.link = style.link;
                between.bold = last.bold && style.bold;
                between.italic = last.italic && style.italic && last.bold == style.bold;
            }
            if (breaks_) {
                target_.breaks = true;
                for (; breaks_; --breaks_) push(U'\n', between);
            } else {
                push(U' ', between);
            }
        }
        space_ = false;
        breaks_ = 0;
        push(c, style);
    }

private:
    void push(char32_t c, const Style& style) {
        if (target_.spans.empty() || !(target_.spans.back().style == style)) target_.spans.push_back({style, {}});
        AppendUtf8(target_.spans.back().text, c);
        ++target_.length;
    }
    Inline& target_;
    bool space_ = false;
    std::uint64_t breaks_ = 0;
};
}

char32_t Next(std::string_view text, std::size_t& at) noexcept {
    const auto c = Strict(text, at);
    if (!c) { ++at; return replacement; } // unreachable for normalized text
    return *c;
}
void AppendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
        return;
    }
    const int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
    out.push_back(static_cast<char>((more == 1 ? 0xC0u : more == 2 ? 0xE0u : 0xF0u) | (c >> (6 * more))));
    for (int i = more - 1; i >= 0; --i) out.push_back(static_cast<char>(0x80u | ((c >> (6 * i)) & 0x3Fu)));
}
Inline PlainInline(std::string_view text) {
    Inline result;
    Builder builder(result);
    for (std::size_t at = 0; at < text.size();) builder.add(Next(text, at), {});
    return result;
}
std::string ExpandTabs(const std::string& code, std::uint64_t limit, Counts& counts) {
    if (code.find('\t') == std::string::npos) return code;
    std::string out;
    std::size_t column = 0;
    for (std::size_t at = 0; at < code.size();) {
        if (out.size() > limit) throw Abort{Error::output_limit};
        const auto c = Next(code, at);
        if (c == U'\t') {
            const auto width = 8 - column % 8;
            out.append(width, ' ');
            column += width;
            ++counts.codeTabsExpanded;
            continue;
        }
        column = c == U'\n' ? 0 : column + 1;
        AppendUtf8(out, c);
    }
    return out;
}

void Writer::charge(std::uint64_t n) {
    if (n > limits_.maximumItems - items_) throw Abort{Error::item_limit};
    items_ += n;
}
Inline Writer::normalize(const std::vector<document::Run>& runs, bool flatten) {
    charge(runs.size());
    Inline result;
    Builder builder(result);
    for (std::size_t i = 0; i < runs.size();) {
        // One link target at a time, however the source split its runs.
        const auto& target = runs[i].link;
        auto j = i + 1;
        while (j < runs.size() && runs[j].link == target) ++j;
        int link = -1;
        if (!target.empty()) {
            if (AllowedLink(target)) {
                link = static_cast<int>(result.links.size());
                result.links.push_back(Destination(target));
            } else {
                ++counts_.linksDropped;
            }
        }
        const auto add = [&](std::string_view text, const Style& style) {
            Scan(text, counts_, [&](char32_t c) {
                if (c == U'\n' && flatten) {
                    ++counts_.lineBreaksFlattened;
                    c = U' ';
                }
                builder.add(c, style);
            });
        };
        const auto before = result.length;
        for (auto k = i; k < j; ++k) add(runs[k].text, Style{runs[k].bold, runs[k].italic, link});
        if (link >= 0 && result.length == before) {
            // A link without text shows its address.
            const auto& shown = result.links.back();
            add(HasScheme(shown, "mailto:") ? std::string_view(shown).substr(7) : std::string_view(shown), Style{false, false, link});
        }
        i = j;
    }
    return result;
}
std::string Writer::codeText(const document::Block& block) {
    charge(block.runs.size());
    std::string joined;
    for (const auto& run : block.runs) {
        // Joined first: a line break or character may be split between runs.
        if (run.text.size() > limits_.maximumOutputBytes - std::min<std::uint64_t>(joined.size(), limits_.maximumOutputBytes))
            throw Abort{Error::output_limit};
        joined += run.text;
        if (run.bold || run.italic || !run.link.empty()) ++counts_.codeFormattingDropped;
    }
    std::string text;
    Scan(joined, counts_, [&](char32_t c) { AppendUtf8(text, c); });
    while (!text.empty() && text.back() == '\n') text.pop_back();
    if (Blank(text)) text.clear();
    return text;
}
void Writer::closeLists(std::size_t keep) {
    while (lists_.size() > keep) {
        closeItem();
        closeList(lists_.back().ordered);
        lists_.pop_back();
    }
}
void Writer::listItem(unsigned level, bool ordered, const Inline& text) {
    // Depth grows one step at a time; an output with a nesting limit keeps the item at the
    // deepest level that can hold its kind.
    auto depth = std::min<std::size_t>(level, lists_.size());
    while (depth > 0 && !(depth < lists_.size() && lists_[depth].ordered == ordered) && !canOpen(depth, ordered)) --depth;
    if (depth != level) ++counts_.listLevelsAdjusted;
    if (lists_.empty()) beforeBlock();
    closeLists(depth + 1);
    if (lists_.size() == depth + 1) {
        if (lists_.back().ordered == ordered) closeItem();
        else closeLists(depth);
    }
    if (lists_.size() == depth) {
        openList(ordered);
        lists_.push_back({ordered, 0});
    }
    const auto number = ++lists_.back().number;
    item(ordered, number, text);
}
std::string Writer::run(const document::Document& source) {
    using Kind = document::BlockKind;
    charge(source.blocks.size());
    begin(source);
    bool quoting = false, written = false;
    const auto leave = [&](Kind next) {
        if (next != Kind::list_item) closeLists(0);
        if (quoting && next != Kind::block_quote) {
            closeQuote();
            quoting = false;
        }
        written = true;
    };
    for (const auto& block : source.blocks) {
        switch (block.kind) {
        case Kind::paragraph:
        case Kind::heading:
        case Kind::list_item:
        case Kind::block_quote: {
            const auto text = normalize(block.runs, block.kind == Kind::heading);
            if (text.empty()) {
                ++counts_.emptyBlocksSkipped;
                break;
            }
            leave(block.kind);
            if (block.kind == Kind::list_item) {
                listItem(block.level, block.ordered, text);
            } else if (block.kind == Kind::block_quote) {
                if (!quoting) {
                    beforeBlock();
                    openQuote();
                }
                quoteParagraph(text, !quoting);
                quoting = true;
            } else {
                beforeBlock();
                if (block.kind == Kind::heading) heading(std::clamp<unsigned>(block.level, 1, 6), text);
                else paragraph(text);
            }
            break;
        }
        case Kind::thematic_break:
            leave(block.kind);
            beforeBlock();
            thematicBreak();
            break;
        case Kind::code_block: {
            const auto text = codeText(block);
            if (text.empty()) {
                ++counts_.emptyBlocksSkipped;
                break;
            }
            leave(block.kind);
            beforeBlock();
            code(text, block.language);
            break;
        }
        case Kind::table: {
            Table grid;
            bool visible = false;
            charge(block.rows.size());
            grid.rows.reserve(block.rows.size());
            for (const auto& row : block.rows) {
                charge(row.size());
                if (row.size() > limits_.maximumTableColumns) throw Abort{Error::table_limit};
                grid.columns = std::max(grid.columns, row.size());
                Row cells;
                cells.reserve(row.size());
                for (const auto& cell : row) {
                    cells.push_back(normalize(cell, false));
                    visible = visible || !cells.back().empty();
                }
                grid.rows.push_back(std::move(cells));
            }
            if (!visible) {
                ++counts_.emptyBlocksSkipped;
                break;
            }
            for (const auto& row : grid.rows)
                if (row.size() < grid.columns) ++counts_.raggedTableRows;
            grid.header = options_.tableHeader && grid.rows.size() > 1;
            leave(block.kind);
            beforeBlock();
            table(grid);
            break;
        }
        default:
            throw Abort{Error::invalid_model};
        }
    }
    if (!written) throw Abort{Error::empty_document};
    leave(Kind::paragraph);
    return finish();
}
namespace {
// One line of valid, writable UTF-8.
bool OptionText(std::string_view text, std::size_t maximum) {
    if (text.size() > maximum) return false;
    for (std::size_t at = 0; at < text.size();) {
        const auto c = Strict(text, at);
        if (!c || LineBreak(*c) || Unwritable(*c)) return false;
    }
    return true;
}
Error Validate(const Options& o) {
    if (o.documentClass != "article" && o.documentClass != "report" && o.documentClass != "book") return Error::invalid_document_class;
    if (!OptionText(o.title, 1024)) return Error::invalid_title;
    if (!OptionText(o.author, 1024)) return Error::invalid_author;
    if (!OptionText(o.name, 128) || Blank(o.name)) return Error::invalid_name;
    // 1..9 with an optional suffix such as "3p", or the traditional "l" and "n".
    if (o.section.empty() || o.section.size() > 8) return Error::invalid_section;
    for (const char c : o.section)
        if (!(AsciiLetter(static_cast<unsigned char>(c)) || AsciiDigit(static_cast<unsigned char>(c)))) return Error::invalid_section;
    if (!AsciiDigit(static_cast<unsigned char>(o.section[0])) && o.section != "l" && o.section != "n") return Error::invalid_section;
    return Error::none;
}
}
} // namespace arken::fmt::texw::detail

namespace arken::fmt::texw {
Result Write(Format format, const arken::document::v1::Document& source, const Options& options, const Limits& limits) noexcept {
    Result result;
    try {
        result.error = detail::Validate(options);
        if (result.error != Error::none) return result;
        auto writer = format == Format::latex ? detail::MakeLatex(options, limits)
            : format == Format::typst         ? detail::MakeTypst(options, limits)
            : format == Format::docbook       ? detail::MakeDocbook(options, limits)
                                              : detail::MakeMan(options, limits);
        result.text = writer->run(source);
        result.counts = writer->counts();
    } catch (const detail::Abort& abort) {
        result = {};
        result.error = abort.error;
    } catch (...) { // only allocation can fail here
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::invalid_document_class:
    case Error::invalid_title:
    case Error::invalid_author:
    case Error::invalid_name:
    case Error::invalid_section: return "invalid_options";
    case Error::invalid_model: return "invalid_model";
    case Error::empty_document: return "empty_document";
    case Error::item_limit: return "item_limit";
    case Error::table_limit: return "table_limit";
    case Error::output_limit: return "output_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "internal_failure";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "No error.";
    case Error::invalid_document_class: return "document_class must be article, report or book.";
    case Error::invalid_title: return "title must be one line of at most 1024 bytes without control characters.";
    case Error::invalid_author: return "author must be one line of at most 1024 bytes without control characters.";
    case Error::invalid_name: return "name must be one nonempty line of at most 128 bytes without control characters.";
    case Error::invalid_section: return "section must be a manual section such as 1, 8, 3p, n or l (at most 8 letters and digits).";
    case Error::invalid_model: return "The document contains a block kind this writer does not know.";
    case Error::empty_document: return "The document has no text to write.";
    case Error::item_limit: return "The document has more blocks, runs and table cells than this conversion admits.";
    case Error::table_limit: return "A table has more columns than this conversion admits (256 in LaTeX, else 1024).";
    case Error::output_limit: return "The converted file is larger than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "The conversion failed unexpectedly.";
}
}
