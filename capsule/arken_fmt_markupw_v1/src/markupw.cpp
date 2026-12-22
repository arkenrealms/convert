#include "detail.hpp"
#include <new>

namespace arken::fmt::markupw {
namespace {
using namespace detail;
using Kind = doc::BlockKind;

WriterPointer Make(Syntax syntax, Out& out, Counts& counts, const Settings& settings) {
    switch (syntax) {
        case Syntax::rst: return MakeRst(out, counts, settings);
        case Syntax::asciidoc: return MakeAsciidoc(out, counts, settings);
        case Syntax::org: return MakeOrg(out, counts, settings);
        case Syntax::mediawiki: return MakeMediawiki(out, counts, settings);
        case Syntax::textile: return MakeTextile(out, counts, settings);
        case Syntax::dokuwiki: return MakeDokuwiki(out, counts, settings);
        case Syntax::jira: return MakeJira(out, counts, settings);
        case Syntax::bbcode: return MakeBbcode(out, counts, settings);
    }
    throw Abort{Error::invalid_document};
}

// Line separators of the text, as the writers will split it: every line costs far more memory than its bytes.
std::uint64_t LineBreaks(std::string_view s) {
    std::uint64_t count = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        count += (c >= '\n' && c <= '\f') || (c == '\r' && s.substr(i + 1, 1) != "\n") || (c == '\xC2' && s.substr(i + 1, 1) == "\x85")
            || (c == '\xE2' && (s.substr(i + 1, 2) == "\x80\xA8" || s.substr(i + 1, 2) == "\x80\xA9"));
    }
    return count;
}
// Counts blocks, runs, line breaks, padded cells and text before any of them is copied.
void Admit(const doc::Document& document, const Limits& limits) {
    if (document.blocks.size() > limits.maximumItems) throw Abort{Error::item_limit};
    std::uint64_t runs = 0, cells = 0, text = 0, breaks = 0;
    const auto add = [](std::uint64_t& total, std::uint64_t amount, std::uint64_t limit, Error error) {
        if (amount > limit - total) throw Abort{error};
        total += amount;
    };
    const auto admitRuns = [&](const std::vector<doc::Run>& list) {
        add(runs, list.size(), limits.maximumItems, Error::item_limit);
        for (const auto& run : list) {
            add(text, run.text.size(), limits.maximumTextBytes, Error::text_limit);
            add(text, run.link.size(), limits.maximumTextBytes, Error::text_limit);
            add(breaks, LineBreaks(run.text), limits.maximumItems, Error::item_limit);
        }
    };
    for (const auto& block : document.blocks) {
        if (static_cast<unsigned>(block.kind) > static_cast<unsigned>(Kind::code_block)) throw Abort{Error::invalid_document};
        admitRuns(block.runs);
        std::uint64_t widest = 1;
        for (const auto& row : block.rows) widest = std::max<std::uint64_t>(widest, row.size());
        if (block.rows.size() > limits.maximumItems / widest) throw Abort{Error::item_limit};
        add(cells, widest * block.rows.size(), limits.maximumItems, Error::item_limit);
        for (const auto& row : block.rows)
            for (const auto& cell : row) admitRuns(cell);
    }
}

class Driver {
public:
    Driver(Writer& writer, Counts& counts, const Settings& settings) : writer_(writer), counts_(counts), settings_(settings) {}
    void run(const doc::Document& document) {
        writer_.begin(document);
        for (const auto& block : document.blocks) step(block);
        if (first_) throw Abort{Error::empty_document};
        close(false, Kind::paragraph);
        if (pendingBreak_) ++counts_.thematicBreaksDropped;
        writer_.end();
    }
private:
    void step(const doc::Block& block) {
        switch (block.kind) {
            case Kind::thematic_break:
                if (first_ || pendingBreak_) ++counts_.thematicBreaksDropped;
                else pendingBreak_ = true;
                return;
            case Kind::code_block: {
                Code code;
                BuildCode(block, counts_, code);
                if (code.lines.empty()) break;
                open(block.kind);
                ++counts_.codeBlocks;
                writer_.code(code);
                return;
            }
            case Kind::table: {
                Table table;
                build(block, table);
                if (table.rows.empty()) break;
                open(block.kind);
                ++counts_.tables;
                writer_.table(table);
                return;
            }
            default: {
                const auto content = BuildInline(block.runs, counts_);
                if (content.empty()) break;
                text(block, content);
                return;
            }
        }
        ++counts_.emptyBlocksDropped;
    }
    void text(const doc::Block& block, const Inline& content) {
        if (block.kind == Kind::heading) {
            const unsigned level = std::clamp<unsigned>(block.level, 1, 6);
            while (!headings_.empty() && headings_.back() >= level) headings_.pop_back();
            headings_.push_back(level);
            open(block.kind);
            ++counts_.headings;
            writer_.heading(content, level, static_cast<unsigned>(headings_.size()));
        } else if (block.kind == Kind::list_item) {
            auto item = place(block);
            open(block.kind, &item);
            ++counts_.listItems;
            writer_.item(content, item);
        } else if (block.kind == Kind::block_quote) {
            const bool continues = !first_ && previous_ == Kind::block_quote && !pendingBreak_;
            open(block.kind);
            ++counts_.blockQuotes;
            writer_.quote(content, !continues);
        } else {
            open(block.kind);
            ++counts_.paragraphs;
            writer_.paragraph(content);
        }
    }
    ListItem place(const doc::Block& block) {
        if (first_ || previous_ != Kind::list_item || pendingBreak_) list_.clear();
        ListItem item;
        item.level = std::min<std::size_t>({block.level, list_.size(), 8});
        if (item.level != block.level) ++counts_.listLevelsAdjusted;
        item.ordered = block.ordered;
        list_.resize(std::min(list_.size(), item.level + 1));
        if (list_.size() == item.level + 1 && list_.back().ordered != block.ordered) {
            if (item.level && !writer_.mixesSiblingKinds()) {
                item.ordered = list_.back().ordered;
                ++counts_.listKindsAdjusted;
            } else {
                list_.pop_back();
                item.switched = true;
            }
        }
        item.starts = list_.size() == item.level;
        if (item.starts) list_.push_back({item.ordered, 0});
        item.number = ++list_.back().count;
        for (const auto& open : list_) item.path.push_back(open.ordered);
        return item;
    }
    void close(bool continues, Kind next) {
        if (first_ || (continues && previous_ == next)) return;
        if (previous_ == Kind::list_item || previous_ == Kind::block_quote) writer_.leave(previous_);
    }
    void open(Kind kind, const ListItem* item = nullptr) {
        close(!pendingBreak_, kind);
        if (pendingBreak_) {
            pendingBreak_ = false;
            if (writer_.admitsBreakAfter(previous_)) {
                writer_.between(previous_, Kind::thematic_break, nullptr);
                writer_.thematicBreak();
                ++counts_.thematicBreaks;
                previous_ = Kind::thematic_break;
            } else ++counts_.thematicBreaksDropped;
        }
        if (!first_) writer_.between(previous_, kind, item);
        first_ = false;
        previous_ = kind;
    }
    void build(const doc::Block& block, Table& table) {
        for (const auto& row : block.rows) table.columns = std::max(table.columns, row.size());
        bool visible = false;
        for (const auto& row : block.rows) {
            auto& cells = table.rows.emplace_back();
            cells.reserve(table.columns);
            for (const auto& cell : row) {
                cells.push_back(BuildInline(cell, counts_));
                visible = visible || !cells.back().empty();
            }
            cells.resize(table.columns);
        }
        if (!visible) { table.rows.clear(); return; }
        for (const auto& row : block.rows) counts_.tableCellsPadded += table.columns - row.size();
        table.header = settings_.tableHeader && table.rows.size() > 1;
    }

    struct OpenList { bool ordered; std::uint64_t count; };
    Writer& writer_;
    Counts& counts_;
    const Settings& settings_;
    std::vector<unsigned> headings_;
    std::vector<OpenList> list_;
    Kind previous_ = Kind::paragraph;
    bool first_ = true, pendingBreak_ = false;
};
}

EncodeResult Encode(Syntax syntax, const doc::Document& document, const Settings& settings, const Limits& limits) noexcept {
    EncodeResult result;
    try {
        Admit(document, limits);
        Out out(limits.maximumOutputBytes);
        const auto writer = Make(syntax, out, result.counts, settings);
        Driver(*writer, result.counts, settings).run(document);
        out.put('\n');
        result.text = out.take();
        return result;
    } catch (const Abort& abort) { result.error = abort.error; }
    catch (const std::bad_alloc&) { result.error = Error::allocation_failed; }
    catch (...) { result.error = Error::allocation_failed; } // std::length_error
    result.text.clear();
    result.counts = {};
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_text: return "invalid_text";
        case Error::invalid_document: return "invalid_document";
        case Error::empty_document: return "empty_document";
        case Error::item_limit: return "item_limit";
        case Error::text_limit: return "text_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "No error.";
        case Error::invalid_text: return "The document holds text that is not valid UTF-8.";
        case Error::invalid_document: return "The document holds a block of an unknown kind.";
        case Error::empty_document: return "The document holds no text to write.";
        case Error::item_limit: return "The document holds more blocks, text runs, lines or table cells than this conversion admits.";
        case Error::text_limit: return "The document holds more text than this conversion admits.";
        case Error::output_limit: return "The converted file is larger than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Unknown error.";
}
} // namespace arken::fmt::markupw
