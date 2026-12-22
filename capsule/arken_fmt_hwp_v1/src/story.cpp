#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::hwp {
std::vector<std::pair<std::string_view, std::uint64_t>> Entries(const Statistics& s) {
    return {{"sections", s.sections}, {"paragraphs", s.paragraphs}, {"headings", s.headings}, {"list_items", s.listItems},
        {"tables", s.tables}, {"cells", s.cells}, {"merged_cells", s.mergedCells},
        {"nested_tables_flattened", s.nestedTablesFlattened}, {"captions", s.captions}, {"text_boxes", s.textBoxes},
        {"equations_as_script", s.equationsAsScript}, {"links", s.links},
        {"empty_paragraphs_dropped", s.emptyParagraphsDropped}, {"footnotes_dropped", s.footnotesDropped},
        {"endnotes_dropped", s.endnotesDropped}, {"headers_dropped", s.headersDropped}, {"footers_dropped", s.footersDropped},
        {"hidden_comments_dropped", s.hiddenCommentsDropped}, {"memos_dropped", s.memosDropped},
        {"master_pages_dropped", s.masterPagesDropped}, {"pictures_dropped", s.picturesDropped},
        {"ole_objects_dropped", s.oleObjectsDropped}, {"drawings_dropped", s.drawingsDropped},
        {"videos_dropped", s.videosDropped}, {"charts_dropped", s.chartsDropped},
        {"form_controls_dropped", s.formControlsDropped}, {"page_numbers_dropped", s.pageNumbersDropped},
        {"layout_controls_dropped", s.layoutControlsDropped}, {"numbers_as_digits", s.numbersAsDigits},
        {"tracked_deletions_dropped", s.trackedDeletionsDropped}, {"reserved_characters_dropped", s.reservedCharactersDropped},
        {"characters_repaired", s.charactersRepaired}, {"unresolved_styles", s.unresolvedStyles},
        {"unknown_objects", s.unknownObjects}, {"unlisted_sections", s.unlistedSections}};
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::not_hwp: return "not_hwp";
    case Error::not_hwpx: return "not_hwpx";
    case Error::unsupported_version: return "unsupported_version";
    case Error::password_protected: return "password_protected";
    case Error::distribution_document: return "distribution_document";
    case Error::drm_protected: return "drm_protected";
    case Error::invalid_container: return "invalid_container";
    case Error::missing_stream: return "missing_stream";
    case Error::corrupt_stream: return "corrupt_stream";
    case Error::corrupt_record: return "corrupt_record";
    case Error::corrupt_text: return "corrupt_text";
    case Error::corrupt_table: return "corrupt_table";
    case Error::invalid_package: return "invalid_package";
    case Error::unsupported_package: return "unsupported_package";
    case Error::encrypted_package: return "encrypted_package";
    case Error::missing_part: return "missing_part";
    case Error::xml_malformed: return "xml_malformed";
    case Error::expansion_limit: return "expansion_limit";
    case Error::record_limit: return "record_limit";
    case Error::depth_limit: return "depth_limit";
    case Error::item_limit: return "item_limit";
    case Error::model_limit: return "model_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::source_limit: return "The document is larger than this conversion admits.";
    case Error::not_hwp: return "The file is not an HWP 5 document.";
    case Error::not_hwpx: return "The file is not an HWPX package.";
    case Error::unsupported_version: return "Only HWP 5.x documents are supported. Save the document again with a current version of Hangul.";
    case Error::password_protected: return "The document is protected with a password.";
    case Error::distribution_document: return "This is a protected distribution document: its text is stored encrypted and is not read.";
    case Error::drm_protected: return "The document is protected with DRM or a certificate.";
    case Error::invalid_container: return "The compound file that holds the document is damaged.";
    case Error::missing_stream: return "The document lacks a required stream.";
    case Error::corrupt_stream: return "A compressed part of the document is damaged.";
    case Error::corrupt_record: return "The record structure of the document is damaged.";
    case Error::corrupt_text: return "The text of a paragraph is damaged.";
    case Error::corrupt_table: return "A table of the document is damaged.";
    case Error::invalid_package: return "The ZIP package that holds the document is damaged.";
    case Error::unsupported_package: return "The ZIP package uses a feature that is not supported.";
    case Error::encrypted_package: return "The document package is encrypted.";
    case Error::missing_part: return "The document package lacks a required part.";
    case Error::xml_malformed: return "An XML part of the document is not well-formed.";
    case Error::expansion_limit: return "The decompressed document is larger than this conversion admits.";
    case Error::record_limit: return "The document has more records than this conversion admits.";
    case Error::depth_limit: return "Tables, text boxes or elements are nested too deeply.";
    case Error::item_limit: return "The document has more paragraphs or table cells than this conversion admits.";
    case Error::model_limit: return "The document text is larger than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "The conversion failed.";
}

namespace detail {
namespace {
bool Blank(std::string_view text) { return text.find_first_not_of(" \t\n") == std::string_view::npos; }

void Append(doc::Cell& cell, std::string_view text) {
    if (cell.empty()) cell.emplace_back();
    cell.back().text += text;
}
void AppendRuns(doc::Cell& cell, std::vector<doc::Run>& runs) {
    for (auto& run : runs) cell.push_back(std::move(run));
}
// A model cell holds runs only: paragraphs are joined by line breaks, a nested table becomes
// tab-separated lines.
doc::Cell Flatten(Context& context, Blocks& blocks) {
    doc::Cell cell;
    bool first = true;
    for (auto& block : blocks) {
        if (!first) Append(cell, "\n");
        first = false;
        if (block.kind != doc::BlockKind::table) {
            AppendRuns(cell, block.runs);
            continue;
        }
        ++context.stats.nestedTablesFlattened;
        for (std::size_t r = 0; r < block.rows.size(); ++r) {
            if (r) Append(cell, "\n");
            for (std::size_t c = 0; c < block.rows[r].size(); ++c) {
                if (c) Append(cell, "\t");
                AppendRuns(cell, block.rows[r][c]);
            }
        }
    }
    return cell;
}
}

std::uint32_t OutlineStyleLevel(std::string_view name) noexcept {
    constexpr std::string_view korean = "\xea\xb0\x9c\xec\x9a\x94", english = "Outline"; // 개요
    if (name.starts_with(korean)) name.remove_prefix(korean.size());
    else if (name.starts_with(english)) name.remove_prefix(english.size());
    else return 0;
    while (name.starts_with(' ')) name.remove_prefix(1);
    if (name.empty() || name.size() > 2) return 0;
    std::uint32_t level = 0;
    for (const char c : name) {
        if (c < '0' || c > '9') return 0;
        level = level * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return level <= 10 ? level : 0;
}

void Paragraph::text(std::string_view value, bool bold, bool italic, const Link& link) {
    if (value.empty()) return;
    context_.budget.memory(value.size());
    if (!runs_.empty()) {
        auto& last = runs_.back();
        if (last.bold == bold && last.italic == italic && (link == lastLink_ || (link && last.link == *link))) {
            lastLink_ = link;
            last.text += value;
            return;
        }
    }
    context_.budget.memory(sizeof(doc::Run) + (link ? link->size() : 0));
    auto& run = runs_.emplace_back();
    run.text = value;
    run.bold = bold;
    run.italic = italic;
    if (link) run.link = *link;
    lastLink_ = link;
}
bool Paragraph::flush() {
    const bool blank = std::all_of(runs_.begin(), runs_.end(), [](const doc::Run& run) { return Blank(run.text); });
    if (blank) {
        runs_.clear();
        return false;
    }
    context_.budget.item(1);
    context_.budget.memory(sizeof(doc::Block));
    doc::Block block;
    if (kind_.head == Head::outline) {
        block.kind = doc::BlockKind::heading;
        block.level = static_cast<std::uint8_t>(std::min<std::uint32_t>(kind_.level, 5) + 1);
        ++context_.stats.headings;
    } else if (kind_.head != Head::none) {
        block.kind = doc::BlockKind::list_item;
        block.level = static_cast<std::uint8_t>(std::min<std::uint32_t>(kind_.level, 8));
        block.ordered = kind_.head == Head::number;
        ++context_.stats.listItems;
    } else {
        ++context_.stats.paragraphs;
    }
    block.runs = std::move(runs_);
    runs_.clear();
    sink_.push_back(std::move(block));
    produced_ = true;
    return true;
}
void Paragraph::table(std::uint64_t rows, std::uint64_t columns, std::vector<CellContent> cells, Blocks caption, bool captionFirst) {
    flush();
    produced_ = true;
    if (!caption.empty()) ++context_.stats.captions;
    const auto addCaption = [&] {
        for (auto& block : caption) sink_.push_back(std::move(block));
    };
    if (captionFirst) addCaption();
    if (cells.empty() && rows && columns) Fail(Error::corrupt_table, "A table holds no cells.");
    if (!cells.empty()) {
        if (!rows || !columns || rows > 65535 || columns > 65535) Fail(Error::corrupt_table);
        context_.budget.item(1 + rows + rows * columns);
        context_.budget.memory(sizeof(doc::Block) + rows * (sizeof(doc::Row) + columns * sizeof(doc::Cell)));
        doc::Block block;
        block.kind = doc::BlockKind::table;
        block.rows.assign(static_cast<std::size_t>(rows), doc::Row(static_cast<std::size_t>(columns)));
        std::vector<bool> taken(static_cast<std::size_t>(rows * columns), false);
        for (auto& cell : cells) {
            if (cell.row >= rows || cell.column >= columns) Fail(Error::corrupt_table, "A table cell lies outside its table.");
            const auto index = static_cast<std::size_t>(cell.row * columns + cell.column);
            if (taken[index]) Fail(Error::corrupt_table, "Two table cells share one position.");
            taken[index] = true;
            if (cell.rowSpan > 1 || cell.columnSpan > 1) ++context_.stats.mergedCells;
            block.rows[static_cast<std::size_t>(cell.row)][static_cast<std::size_t>(cell.column)] = Flatten(context_, cell.blocks);
        }
        context_.stats.cells += cells.size();
        ++context_.stats.tables;
        sink_.push_back(std::move(block));
    }
    if (!captionFirst) addCaption();
}
void Paragraph::end() {
    flush();
    if (!produced_ && following_.empty()) ++context_.stats.emptyParagraphsDropped;
    for (auto& block : following_) sink_.push_back(std::move(block));
    following_.clear();
}

void AppendUtf8(std::string& out, char32_t value) {
    const auto put = [&](char32_t byte) { out.push_back(static_cast<char>(static_cast<unsigned char>(byte))); };
    if (value < 0x80) {
        put(value);
    } else if (value < 0x800) {
        put(0xc0 | (value >> 6));
        put(0x80 | (value & 0x3f));
    } else if (value < 0x10000) {
        put(0xe0 | (value >> 12));
        put(0x80 | ((value >> 6) & 0x3f));
        put(0x80 | (value & 0x3f));
    } else {
        put(0xf0 | (value >> 18));
        put(0x80 | ((value >> 12) & 0x3f));
        put(0x80 | ((value >> 6) & 0x3f));
        put(0x80 | (value & 0x3f));
    }
}
void Utf16Decoder::unit(std::uint32_t value) {
    if (value >= 0xdc00 && value < 0xe000 && high_) {
        AppendUtf8(out_, static_cast<char32_t>(0x10000 + ((high_ - 0xd800) << 10) + (value - 0xdc00)));
        high_ = 0;
        return;
    }
    flush();
    if (value >= 0xd800 && value < 0xdc00) {
        high_ = value;
    } else if (value >= 0xdc00 && value < 0xe000) {
        AppendUtf8(out_, 0xfffd);
        ++stats_.charactersRepaired;
    } else {
        AppendUtf8(out_, static_cast<char32_t>(value));
    }
}
void Utf16Decoder::flush() {
    if (!high_) return;
    high_ = 0;
    AppendUtf8(out_, 0xfffd);
    ++stats_.charactersRepaired;
}
std::string DecodeUtf16(Bytes bytes, Statistics& stats) {
    std::string out;
    Utf16Decoder decoder(out, stats);
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        const auto value = U16(bytes, i);
        if (value == '\r') { // CR LF or a lone CR is one line break
            decoder.unit('\n');
            if (i + 3 < bytes.size() && U16(bytes, i + 2) == '\n') i += 2;
        } else if (value < 0x20 && value != '\t' && value != '\n') {
            ++stats.reservedCharactersDropped;
        } else {
            decoder.unit(value);
        }
    }
    decoder.flush();
    return out;
}
std::string LinkTarget(std::string_view command) {
    std::string out;
    for (std::size_t i = 0; i < command.size() && command[i] != ';'; ++i) {
        if (command[i] == '\\' && i + 1 < command.size()) ++i;
        out.push_back(command[i]);
    }
    return out;
}
void AddAutomaticNumber(Paragraph& paragraph, Statistics& stats, std::uint32_t number, std::string_view prefix, std::string_view suffix,
                        bool plainDigits, bool bold, bool italic, const Link& link) {
    if (!plainDigits) ++stats.numbersAsDigits;
    std::string text(prefix);
    text += std::to_string(number);
    text += suffix;
    paragraph.text(text, bold, italic, link);
}
} // namespace detail
} // namespace arken::fmt::hwp
