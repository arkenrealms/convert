#include "detail.hpp"
#include <algorithm>
#include <array>
#include <unordered_map>

namespace arken::fmt::docxw {
namespace {
namespace doc = arken::document::v1;
namespace kit = doc::kit;
using detail::Failed;
using detail::Part;

// Word's own limit; a wider table makes Word report the file as corrupt.
constexpr std::size_t maximumColumns = 63;

// Which numbering instance an item belongs to, so that Word shows the numbers the other
// serializers print: a list restarts after any other block, a bullet ends the ordered
// sequence of its level, and a shallower item ends every deeper one.
class Lists {
public:
    explicit Lists(std::vector<detail::Sequence>& sequences) : sequences_(sequences) {}
    void end() { open_.fill(0); }
    std::uint64_t item(std::uint8_t level, bool ordered) {
        std::fill(open_.begin() + level + 1, open_.end(), 0);
        if (!ordered) {
            open_[level] = 0;
            return 1;
        }
        ++clock_;
        if (!open_[level]) {
            // All ordered lists share one definition and therefore Word's counters. Below an
            // ordered item counted since this level was last used, the level restarts by itself;
            // a deeper item in between would already have counted the level it skipped.
            const auto shallower = level ? *std::max_element(last_.begin(), last_.begin() + level) : 0;
            if (level && open_[level - 1] && shallower > *std::max_element(last_.begin() + level, last_.end())) {
                open_[level] = open_[level - 1];
            } else {
                sequences_.push_back({level});
                open_[level] = sequences_.size() + 1;
            }
        }
        last_[level] = clock_;
        return open_[level];
    }

private:
    std::vector<detail::Sequence>& sequences_;
    std::array<std::uint64_t, 9> open_{}, last_{}; // numbering id and time of last use per level
    std::uint64_t clock_ = 0;
};

class Writer {
public:
    Writer(const Options& options, const Limits& limits, Report& report)
        : limits_(limits), report_(report), body_(limits.maximumPartBytes), lists_(sequences_),
          geometry_(detail::PageGeometry(options.pageSize)) {}

    void document(const doc::Document& document) {
        if (document.blocks.size() > limits_.maximumBlocks) throw Failed{Error::block_limit};
        body_.raw("<w:document xmlns:w=\"").raw(detail::wordNamespace).raw("\" xmlns:r=\"").raw(detail::officeRelationships).raw("\"><w:body>");
        for (const auto& block : document.blocks) add(block);
        // Word needs a paragraph after a table that ends the body, and one in an empty body.
        if (afterTable_ || !started_) body_.raw("<w:p/>");
        body_.raw("<w:sectPr><w:pgSz w:w=\"").number(geometry_.pageWidth).raw("\" w:h=\"").number(geometry_.pageHeight).raw("\"/><w:pgMar");
        for (const std::string_view side : {"top", "right", "bottom", "left"})
            body_.raw(" w:").raw(side).raw("=\"").number(geometry_.margin).raw("\"");
        body_.raw(" w:header=\"720\" w:footer=\"720\" w:gutter=\"0\"/></w:sectPr></w:body></w:document>");
    }
    [[nodiscard]] const Part& body() const noexcept { return body_; }
    [[nodiscard]] const std::vector<detail::Sequence>& sequences() const noexcept { return sequences_; }
    [[nodiscard]] const std::vector<std::string_view>& links() const noexcept { return targets_; }

private:
    void add(const doc::Block& block) {
        if (block.kind != doc::BlockKind::list_item) lists_.end();
        switch (block.kind) {
            case doc::BlockKind::paragraph: paragraph({}, block.runs); return;
            case doc::BlockKind::block_quote: paragraph("Quote", block.runs); return;
            case doc::BlockKind::heading: {
                const auto level = std::clamp<unsigned>(block.level, 1, 6);
                report_.levelsClamped += level != block.level;
                paragraph("Heading" + std::to_string(level), block.runs);
                return;
            }
            case doc::BlockKind::list_item: {
                const auto level = std::min<std::uint8_t>(block.level, 8);
                report_.levelsClamped += level != block.level;
                open("ListParagraph", level, lists_.item(level, block.ordered));
                runs(block.runs);
                body_.raw("</w:p>");
                return;
            }
            case doc::BlockKind::thematic_break:
                open("HorizontalRule");
                body_.raw("</w:p>");
                return;
            case doc::BlockKind::code_block: code(block); return;
            case doc::BlockKind::table: table(block.rows); return;
        }
        throw Failed{Error::invalid_document};
    }
    void open(std::string_view style, std::uint8_t level = 0, std::uint64_t numbering = 0) {
        body_.raw("<w:p>");
        const bool spaced = afterTable_ && !style.starts_with("Heading");
        if (!style.empty() || spaced) {
            body_.raw("<w:pPr>");
            if (!style.empty()) body_.raw("<w:pStyle w:val=\"").raw(style).raw("\"/>");
            if (numbering) body_.raw("<w:numPr><w:ilvl w:val=\"").number(level).raw("\"/><w:numId w:val=\"").number(numbering).raw("\"/></w:numPr>");
            if (spaced) body_.raw("<w:spacing w:before=\"160\"/>");
            body_.raw("</w:pPr>");
        }
        started_ = true;
        afterTable_ = false;
    }
    void paragraph(std::string_view style, const std::vector<doc::Run>& content) {
        open(style);
        runs(content);
        body_.raw("</w:p>");
    }
    void code(const doc::Block& block) {
        open("SourceCode");
        report_.codeLanguagesDropped += !block.language.empty();
        // One run, so that a CRLF split between model runs still is one line break.
        std::string joined;
        for (const auto& run : block.runs) {
            if (run.text.size() > limits_.maximumPartBytes - std::min<std::uint64_t>(limits_.maximumPartBytes, joined.size()))
                throw Failed{Error::part_limit};
            joined += run.text;
            report_.codeFormattingDropped += run.bold || run.italic || !run.link.empty();
        }
        run(joined, false, false, false);
        body_.raw("</w:p>");
    }

    void runs(const std::vector<doc::Run>& content) {
        for (std::size_t i = 0; i < content.size();) {
            auto end = i + 1;
            while (end < content.size() && content[end].link == content[i].link) ++end;
            const auto& link = content[i].link;
            const auto relationship = link.empty() ? 0 : resolve(link);
            if (!link.empty()) ++(relationship ? report_.hyperlinks : report_.linksAsText);
            if (relationship) body_.raw("<w:hyperlink r:id=\"rId").number(relationship).raw("\" w:history=\"1\">");
            bool empty = true;
            for (; i < end; ++i) {
                empty = empty && content[i].text.empty();
                run(content[i].text, content[i].bold, content[i].italic, relationship != 0);
            }
            // A link without text would be invisible: show its address, as the Markdown writer does.
            if (relationship && empty) {
                const std::string_view shown = targets_[relationship - detail::firstLinkRelationship];
                run(shown[6] == ':' ? shown.substr(7) : shown, false, false, true); // "mailto:" in any case
            }
            if (relationship) body_.raw("</w:hyperlink>");
        }
    }
    // The relationship number of a link, or 0 when it stays plain text.
    std::uint64_t resolve(const std::string& link) {
        if (const auto known = links_.find(link); known != links_.end()) {
            report_.linksNormalized += known->second.changed;
            return known->second.relationship;
        }
        auto target = LinkTarget(link);
        if (target.empty()) return 0;
        const bool changed = target != link;
        const auto [entry, added] = relationships_.try_emplace(std::move(target), 0);
        if (added) {
            if (targets_.size() >= limits_.maximumLinks) throw Failed{Error::link_limit};
            entry->second = detail::firstLinkRelationship + targets_.size();
            targets_.push_back(entry->first); // unordered_map keys never move
        }
        // Bounded: only links that resolve are remembered, and spellings of one target are few.
        if (links_.size() < 2 * std::uint64_t{limits_.maximumLinks}) links_.emplace(link, Known{entry->second, changed});
        report_.linksNormalized += changed;
        return entry->second;
    }

    void run(std::string_view text, bool bold, bool italic, bool link) {
        if (text.empty()) return;
        body_.raw("<w:r>");
        if (bold || italic || link) {
            body_.raw("<w:rPr>");
            if (link) body_.raw("<w:rStyle w:val=\"Hyperlink\"/>");
            if (bold) body_.raw("<w:b/><w:bCs/>");
            if (italic) body_.raw("<w:i/><w:iCs/>");
            body_.raw("</w:rPr>");
        }
        while (!text.empty()) {
            const auto stop = std::min(text.find_first_of("\n\r\t"), text.size());
            plain(text.substr(0, stop));
            if (stop == text.size()) break;
            const char c = text[stop];
            text.remove_prefix(stop + 1);
            if (c == '\t') {
                body_.raw("<w:tab/>");
                continue;
            }
            if (c == '\r') {
                ++report_.carriageReturns;
                if (text.starts_with('\n')) text.remove_prefix(1);
            }
            body_.raw("<w:br/>");
        }
        body_.raw("</w:r>");
    }
    void plain(std::string_view text) {
        while (!text.empty()) { // pieces that any reader's text node limit admits
            const auto piece = text.substr(0, Part::boundary(text, 1024 * 1024));
            body_.raw("<w:t xml:space=\"preserve\">");
            report_.charactersReplaced += body_.text(piece);
            body_.raw("</w:t>");
            text.remove_prefix(piece.size());
        }
    }

    void table(const std::vector<doc::Row>& rows) {
        // Only rows with cells go on: each part of a split table visits every one of them, and
        // the part budget bounds that work only for rows that write something.
        std::size_t columns = 0;
        std::vector<const doc::Row*> kept;
        for (const auto& row : rows) {
            columns = std::max(columns, row.size());
            if (!row.empty()) kept.push_back(&row);
        }
        report_.emptyRowsDropped += rows.size() - kept.size();
        if (!columns) {
            ++report_.emptyTablesDropped;
            return;
        }
        report_.tablesSplit += columns > maximumColumns;
        for (std::size_t first = 0; first < columns; first += maximumColumns)
            table(kept, first, std::min(columns - first, maximumColumns));
    }
    void table(const std::vector<const doc::Row*>& rows, std::size_t first, std::size_t columns) {
        // Without a paragraph between them Word joins adjacent tables.
        if (afterTable_) body_.raw("<w:p/>");
        const auto widths = columnWidths(rows, first, columns);
        body_.raw("<w:tbl><w:tblPr><w:tblStyle w:val=\"TableGrid\"/><w:tblW w:w=\"5000\" w:type=\"pct\"/>"
                  "<w:tblLook w:val=\"0620\" w:firstRow=\"1\" w:lastRow=\"0\" w:firstColumn=\"0\" w:lastColumn=\"0\" w:noHBand=\"1\" w:noVBand=\"1\"/>"
                  "</w:tblPr><w:tblGrid>");
        for (std::size_t c = 0; c < columns; ++c) body_.raw("<w:gridCol w:w=\"").number(widths[c]).raw("\"/>");
        body_.raw("</w:tblGrid>");
        bool header = rows.size() > 1; // a table that is only its header has nothing to repeat above
        for (const auto* source : rows) {
            const auto& row = *source;
            // A row that ends before this part of a split table keeps its place with an empty cell.
            const auto cells = std::clamp<std::size_t>(row.size() > first ? row.size() - first : 0, 1, columns);
            body_.raw("<w:tr>");
            if (header || cells < columns) {
                body_.raw("<w:trPr>");
                if (cells < columns) body_.raw("<w:gridAfter w:val=\"").number(columns - cells).raw("\"/>");
                if (header) body_.raw("<w:tblHeader/>");
                body_.raw("</w:trPr>");
            }
            header = false;
            for (std::size_t c = 0; c < cells; ++c) {
                body_.raw("<w:tc><w:tcPr><w:tcW w:w=\"").number(widths[c]).raw("\" w:type=\"dxa\"/></w:tcPr><w:p>");
                if (first + c < row.size()) runs(row[first + c]);
                body_.raw("</w:p></w:tc>");
            }
            body_.raw("</w:tr>");
        }
        body_.raw("</w:tbl>");
        started_ = afterTable_ = true;
    }
    // Shares of the text width by the longest content of each column, within bounds. Word
    // recomputes them from the content; other consumers use them as they are.
    [[nodiscard]] std::array<std::uint32_t, maximumColumns> columnWidths(
        const std::vector<const doc::Row*>& rows, std::size_t first, std::size_t columns) const {
        std::array<std::uint64_t, maximumColumns> weight;
        weight.fill(6);
        for (const auto* source : rows) {
            const auto& row = *source;
            for (std::size_t c = 0; c < columns && first + c < row.size(); ++c) {
                std::uint64_t length = 0;
                for (const auto& run : row[first + c]) {
                    length += run.text.size();
                    if (length >= 48) break;
                }
                weight[c] = std::max<std::uint64_t>(weight[c], std::min<std::uint64_t>(length, 48));
            }
        }
        std::uint64_t total = 0;
        for (std::size_t c = 0; c < columns; ++c) total += weight[c];
        const std::uint64_t available = geometry_.pageWidth - 2 * geometry_.margin;
        std::array<std::uint32_t, maximumColumns> widths{};
        for (std::size_t c = 0; c < columns; ++c) widths[c] = static_cast<std::uint32_t>(available * weight[c] / total);
        return widths;
    }

    struct Known {
        std::uint64_t relationship;
        bool changed;
    };
    const Limits& limits_;
    Report& report_;
    Part body_;
    std::vector<detail::Sequence> sequences_;
    Lists lists_;
    detail::Geometry geometry_;
    std::unordered_map<std::string, Known> links_;
    std::unordered_map<std::string, std::uint64_t> relationships_;
    std::vector<std::string_view> targets_; // in relationship order; views of relationships_ keys
    bool started_ = false, afterTable_ = false;
};

// Valid UTF-8 that XML can carry, on one line.
bool PlainLine(std::string_view text) {
    return bool(kit::EscapeXmlText(text)) && text.find_first_of("\t\n\r") == std::string_view::npos;
}
Error Check(const Options& options) {
    const auto characters = std::count_if(options.font.begin(), options.font.end(),
        [](char c) { return (static_cast<unsigned char>(c) & 0xc0) != 0x80; });
    if (characters < 1 || characters > 31 || !PlainLine(options.font) || options.font.find_first_of(",;") != std::string::npos
        || options.font.front() == ' ' || options.font.back() == ' ')
        return Error::invalid_font;
    if (options.fontSize < 6 || options.fontSize > 72) return Error::invalid_font_size;
    if (options.title.size() > 1024 || !PlainLine(options.title)) return Error::invalid_title;
    if (options.author.size() > 1024 || !PlainLine(options.author)) return Error::invalid_author;
    return Error::none;
}
void Build(const doc::Document& document, const Options& options, const Limits& limits, EncodeResult& result) {
    if (const auto error = Check(options); error != Error::none) throw Failed{error};
    Writer writer(options, limits, result.report);
    writer.document(document);

    kit::ZipWriteOptions zip;
    zip.maximumOutputBytes = limits.maximumOutputBytes;
    kit::ZipWriter package(zip);
    const auto part = [&](std::string_view name, const auto& write) {
        Part text(limits.maximumPartBytes);
        write(text);
        (void)package.Add(name, text.bytes()); // the first failure sticks until Finish
    };
    part("[Content_Types].xml", detail::WriteContentTypes);
    part("_rels/.rels", detail::WritePackageRelationships);
    (void)package.Add("word/document.xml", writer.body().bytes());
    part("word/_rels/document.xml.rels", [&](Part& out) { detail::WriteDocumentRelationships(out, writer.links()); });
    part("word/styles.xml", [&](Part& out) { detail::WriteStyles(out, options); });
    part("word/numbering.xml", [&](Part& out) { detail::WriteNumbering(out, writer.sequences()); });
    part("word/settings.xml", detail::WriteSettings);
    part("docProps/core.xml", [&](Part& out) { detail::WriteCoreProperties(out, options); });
    auto finished = package.Finish();
    if (finished.error == doc::Error::allocation_failed) throw Failed{Error::allocation_failed};
    if (!finished) throw Failed{Error::output_limit}; // the only other failure fixed names and bounded parts leave
    result.bytes = std::move(finished.bytes);
}
}

EncodeResult Encode(const doc::Document& document, const Options& options, const Limits& limits) noexcept {
    EncodeResult result;
    try {
        Build(document, options, limits, result);
        return result;
    } catch (const Failed& failed) {
        result = {};
        result.error = failed.error;
    } catch (...) { // only the standard library's allocation and length failures are left
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_font:
        case Error::invalid_font_size:
        case Error::invalid_title:
        case Error::invalid_author: return "invalid_options";
        case Error::invalid_document: return "invalid_document";
        case Error::block_limit: return "block_limit";
        case Error::link_limit: return "link_limit";
        case Error::part_limit: return "part_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "No error.";
        case Error::invalid_font: return "font must be one font name of 1 to 31 characters without commas or semicolons.";
        case Error::invalid_font_size: return "font_size must be a whole number of points from 6 to 72.";
        case Error::invalid_title: return "title must be one line of valid text of at most 1024 bytes.";
        case Error::invalid_author: return "author must be one line of valid text of at most 1024 bytes.";
        case Error::invalid_document: return "The document holds a block of an unknown kind.";
        case Error::block_limit: return "The document has more blocks than this conversion admits.";
        case Error::link_limit: return "The document links to more different addresses than this conversion admits.";
        case Error::part_limit: return "The document is too large to write as DOCX.";
        case Error::output_limit: return "The DOCX file is larger than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Unknown DOCX writer error.";
}
} // namespace arken::fmt::docxw
