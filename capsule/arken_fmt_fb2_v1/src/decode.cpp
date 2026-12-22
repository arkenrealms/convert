#include "xml.hpp"
#include <algorithm>
#include <iterator>
#include <new>

namespace arken::fmt::fb2 {
namespace {
namespace document = arken::document::v1;
using document::BlockKind;
using document::Run;
using detail::Fail;

enum class El : std::uint8_t {
    other, // read through
    // Containers and leaves of a body.
    body, section, title, epigraph, cite, annotation, poem, stanza, table, row, cell, headerCell, emptyLine,
    paragraph, verse, subtitle, textAuthor, date,
    // Inline.
    strong, emphasis, style, link, strikethrough, sub, sup, code, image, lineBreak,
    // Outside bodies.
    fictionBook, description, titleInfo, author, bookTitle, firstName, middleName, lastName, nickname, coverPage, binary, stylesheet,
};
struct ElementName {
    std::string_view name;
    El el;
};
constexpr ElementName elementNames[] = {
    {"p", El::paragraph}, {"v", El::verse}, {"section", El::section}, {"title", El::title}, {"emphasis", El::emphasis},
    {"strong", El::strong}, {"empty-line", El::emptyLine}, {"a", El::link}, {"image", El::image}, {"binary", El::binary},
    {"sup", El::sup}, {"sub", El::sub}, {"code", El::code}, {"style", El::style}, {"strikethrough", El::strikethrough},
    {"cite", El::cite}, {"stanza", El::stanza}, {"poem", El::poem}, {"subtitle", El::subtitle},
    {"text-author", El::textAuthor}, {"epigraph", El::epigraph}, {"annotation", El::annotation}, {"table", El::table},
    {"tr", El::row}, {"td", El::cell}, {"th", El::headerCell}, {"date", El::date}, {"br", El::lineBreak}, {"body", El::body},
    {"author", El::author}, {"first-name", El::firstName}, {"middle-name", El::middleName}, {"last-name", El::lastName},
    {"nickname", El::nickname}, {"book-title", El::bookTitle}, {"title-info", El::titleInfo}, {"description", El::description},
    {"coverpage", El::coverPage}, {"stylesheet", El::stylesheet}, {"FictionBook", El::fictionBook},
};
El Lookup(std::string_view name) {
    for (const auto& entry : elementNames)
        if (entry.name == name) return entry.el;
    return El::other;
}
bool Blank(std::string_view text) { return std::all_of(text.begin(), text.end(), detail::Space); }
std::string Collapse(std::string_view text) {
    std::string out;
    for (const auto c : text) {
        if (!detail::Space(c)) out.push_back(c);
        else if (!out.empty() && out.back() != ' ') out.push_back(' ');
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
std::string PlainText(const std::vector<Run>& runs) {
    std::string out;
    for (const auto& run : runs) out += run.text;
    return Collapse(out);
}
const std::string* Find(std::span<const detail::Attribute> attributes, std::string_view local) {
    for (const auto& attribute : attributes)
        if (attribute.local == local && !attribute.name.starts_with("xmlns")) return &attribute.value;
    return nullptr;
}

enum class Zone : std::uint8_t { root, description, titleInfo, author, field, flow };
// Where finished lines of text go: straight to a block, or into an enclosing collector.
enum class Mode : std::uint8_t { blocks, title, stanza, cell };

class Builder final : public detail::Handler {
public:
    Builder(const DecodeOptions& options, const Limits& limits, DecodeReport& report)
        : options_(options), limits_(limits), report_(report) {}

    void Start(std::string_view name, std::span<const detail::Attribute> attributes) override {
        if (skip_) {
            ++skip_;
            return;
        }
        const auto el = Lookup(name);
        if (frames_.empty() && el != El::fictionBook) throw Fail{Error::not_fictionbook};
        frames_.push_back({el, zone_, mode_, bold_, italic_, code_, open_, link_, quote_});
        if (frames_.size() == 1) return;
        switch (zone_) {
            case Zone::root: Root(el, attributes); break;
            case Zone::description:
                if (el == El::titleInfo && !titleInfo_) {
                    titleInfo_ = true;
                    zone_ = Zone::titleInfo;
                } else {
                    Skip(report_.metadataDropped);
                }
                break;
            case Zone::titleInfo:
                if (el == El::author) {
                    zone_ = Zone::author;
                    for (auto& part : name_) part.clear();
                } else if (el == El::bookTitle) {
                    zone_ = Zone::field;
                    field_.clear();
                } else if (el == El::annotation && options_.includeAnnotation) {
                    zone_ = Zone::flow;
                    sink_ = &annotation_;
                    ++quote_;
                } else if (el == El::annotation) {
                    Skip(report_.annotationsDropped);
                } else if (el == El::coverPage) {
                    Skip(report_.imagesDropped);
                } else {
                    Skip(report_.metadataDropped);
                }
                break;
            case Zone::author:
                if (el == El::firstName || el == El::middleName || el == El::lastName || el == El::nickname) {
                    zone_ = Zone::field;
                    field_.clear();
                } else {
                    Skip(report_.metadataDropped);
                }
                break;
            case Zone::field: ++report_.unknownElements; break;
            case Zone::flow: Flow(el, attributes); break;
        }
    }
    void End() override {
        if (skip_ > 1) {
            --skip_;
            return;
        }
        skip_ = 0;
        const auto frame = frames_.back();
        if (zone_ == Zone::flow) FlowEnd(frame);
        if (zone_ == Zone::field && frame.zone != Zone::field) FieldEnd(frame.el);
        if (zone_ == Zone::author && frame.zone == Zone::titleInfo) AuthorEnd();
        zone_ = frame.zone;
        mode_ = frame.mode;
        bold_ = frame.bold;
        italic_ = frame.italic;
        code_ = frame.code;
        link_ = frame.link;
        quote_ = frame.quote;
        frames_.pop_back();
    }
    void Text(std::string_view text) override {
        if (skip_) return;
        if (zone_ == Zone::field) {
            Charge(text.size());
            field_ += text;
        } else if (zone_ == Zone::flow) {
            if (!open_) {
                if (Blank(text)) return;
                if (mode_ == Mode::blocks) ++report_.strayText;
                open_ = true;
                explicit_ = false;
            }
            Append(text);
        } else if (!Blank(text)) {
            ++report_.strayTextDropped;
        }
    }

    document::Document Finish() {
        if (!bodies_) throw Fail{Error::missing_body};
        document::Document result;
        auto& blocks = result.blocks;
        if (!bookTitle_.empty()) blocks.push_back(Block(BlockKind::heading, 1, {MakeRun(bookTitle_)}));
        if (!authors_.empty()) blocks.push_back(Block(BlockKind::paragraph, 0, {MakeRun(authors_)}));
        const auto take = [&](std::vector<document::Block>& from) {
            std::move(from.begin(), from.end(), std::back_inserter(blocks));
            from = {};
        };
        take(annotation_);
        take(main_);
        if (!notes_.empty()) {
            blocks.push_back(Block(BlockKind::heading, 2, {MakeRun("Notes")}));
            take(notes_);
        }
        report_.emptyLinesCollapsed = report_.emptyLines - breaks_;
        if (std::none_of(blocks.begin(), blocks.end(), HasText)) throw Fail{Error::no_text}; // also only empty cells or code
        if (blocks.size() > limits_.maximumBlocks) throw Fail{Error::block_limit};
        return result;
    }

private:
    struct Frame {
        El el;
        Zone zone; // the state to restore when the element ends
        Mode mode;
        bool bold, italic, code, open;
        std::uint32_t link;
        std::uint32_t quote;
    };
    struct Piece { // a run of the open paragraph
        std::string text;
        std::uint32_t link;
        bool bold, italic, code;
    };

    void Charge(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes - charged_) throw Fail{Error::model_limit};
        charged_ += bytes;
    }
    // Drops the element that was just pushed, with everything in it.
    void Skip(std::uint64_t& counter) {
        ++counter;
        skip_ = 1;
    }
    static bool HasText(const document::Block& block) {
        const auto text = [](const std::vector<Run>& runs) {
            return std::any_of(runs.begin(), runs.end(), [](const Run& run) { return !Blank(run.text); });
        };
        return text(block.runs) || std::any_of(block.rows.begin(), block.rows.end(),
            [&](const document::Row& row) { return std::any_of(row.begin(), row.end(), text); });
    }
    static Run MakeRun(std::string text, bool bold = false) {
        Run run;
        run.text = std::move(text);
        run.bold = bold;
        return run;
    }
    static document::Block Block(BlockKind kind, std::uint8_t level, std::vector<Run> runs) {
        document::Block block;
        block.kind = kind;
        block.level = level;
        block.runs = std::move(runs);
        return block;
    }

    void Root(El el, std::span<const detail::Attribute> attributes) {
        if (el == El::description) {
            zone_ = Zone::description;
        } else if (el == El::binary) {
            Skip(report_.binariesDropped);
        } else if (el == El::stylesheet) {
            Skip(report_.stylesheetsDropped);
        } else if (el == El::body) {
            StartBody(attributes);
        } else {
            Skip(report_.skippedElements);
        }
    }
    void StartBody(std::span<const detail::Attribute> attributes) {
        ++bodies_;
        noteBody_ = false;
        if (const auto* value = Find(attributes, "name"); value && bodies_ > 1) {
            std::string lowered = Collapse(*value);
            for (auto& c : lowered)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            noteBody_ = lowered == "notes" || lowered == "comments" || lowered == "footnotes";
        }
        zone_ = Zone::flow;
        sink_ = noteBody_ ? &notes_ : &main_;
        discard_ = noteBody_ && !options_.includeNotes;
        noteSections_ = noteText_ = false;
        depth_ = 0;
        noteLabel_.clear();
    }

    void FieldEnd(El el) {
        auto text = Collapse(field_);
        field_.clear();
        if (el == El::bookTitle) {
            if (bookTitle_.empty()) bookTitle_ = std::move(text);
            else ++report_.metadataDropped;
        }
        else if (el == El::firstName) NamePart(0, std::move(text));
        else if (el == El::middleName) NamePart(1, std::move(text));
        else if (el == El::lastName) NamePart(2, std::move(text));
        else if (el == El::nickname) NamePart(3, std::move(text));
    }
    void NamePart(std::size_t part, std::string text) {
        if (!name_[part].empty()) ++report_.metadataDropped; // a repeated part: the last one counts
        name_[part] = std::move(text);
    }
    void AuthorEnd() {
        std::string full;
        for (std::size_t i = 0; i < 3; ++i) {
            if (name_[i].empty()) continue;
            if (!full.empty()) full += ' ';
            full += name_[i];
        }
        if (full.empty()) full = name_[3];
        else if (!name_[3].empty()) ++report_.metadataDropped;
        if (full.empty()) return;
        if (!authors_.empty()) authors_ += ", ";
        authors_ += full;
    }

    // ---- Body content ----
    static bool Leaf(El el) {
        return el == El::paragraph || el == El::verse || el == El::subtitle || el == El::textAuthor || el == El::date;
    }
    void Misplaced() {
        ++report_.misplacedElements;
        frames_.back().el = El::other;
        frames_.back().open = false; // its end closes the paragraph
    }
    void Flow(El el, std::span<const detail::Attribute> attributes) {
        switch (el) {
            case El::strong: bold_ = true; return;
            case El::emphasis: italic_ = true; return;
            case El::code:
                code_ = true;
                sawCode_ = sawCode_ || (open_ && explicit_);
                return;
            case El::style: case El::strikethrough: case El::sub: case El::sup:
                ++report_.formattingDropped;
                return;
            case El::link: StartLink(attributes); return;
            case El::image: {
                ++report_.imagesDropped;
                const auto *alt = Find(attributes, "alt"), *title = Find(attributes, "title");
                if ((alt && !Blank(*alt)) || (title && !Blank(*title))) ++report_.imageDescriptionsDropped;
                return;
            }
            case El::lineBreak: // HTML; FictionBook has no line break
                ++report_.unknownElements;
                if (open_) Append(" ");
                return;
            case El::binary: Skip(report_.binariesDropped); return;
            case El::other: ++report_.unknownElements; return;
            default: break;
        }
        // Everything else begins on a new line.
        FlushParagraph();
        if (Leaf(el)) {
            if (el == El::subtitle) bold_ = true;
            open_ = explicit_ = true;
            return;
        }
        if (el == El::emptyLine) {
            ++report_.emptyLines;
            if (mode_ == Mode::blocks && !quote_ && !discard_) pendingBreak_ = true;
            return;
        }
        if (mode_ == Mode::stanza && el == El::title) {
            EmitCollected(BlockKind::paragraph); // verses before a stanza title
        } else if (mode_ != Mode::blocks) {
            Misplaced(); // a title, verse group or cell holds lines only
            return;
        }
        switch (el) {
            case El::section:
                FlushLabel();
                ++depth_;
                ++report_.sections;
                if (noteBody_) ++(discard_ ? report_.notesDropped : report_.notesIncluded);
                noteSections_ = true;
                codeOpen_ = false;
                break;
            case El::title: mode_ = Mode::title; break;
            case El::epigraph: case El::cite: case El::annotation: ++quote_; break;
            case El::poem: break;
            case El::stanza: mode_ = Mode::stanza; break;
            case El::table:
                if (inTable_) Misplaced();
                else inTable_ = true;
                break;
            case El::row:
                if (!inTable_ || inRow_) {
                    Misplaced();
                } else {
                    inRow_ = true;
                    column_ = 0;
                    row_.clear();
                }
                break;
            case El::cell: case El::headerCell:
                if (!inRow_) {
                    Misplaced();
                } else {
                    mode_ = Mode::cell;
                    columnSpan_ = Span(attributes, "colspan", limits_.maximumTableColumns);
                    rowSpan_ = Span(attributes, "rowspan", 65535);
                }
                break;
            default: Misplaced(); break; // body, author, description, ... inside a body
        }
    }
    void FlowEnd(const Frame& frame) {
        const auto el = frame.el;
        if (el == El::other) {
            if (!frame.open) FlushParagraph();
            return;
        }
        if (el == El::link && link_ && !linkUsed_[link_ - 1]) ++report_.emptyLinksDropped;
        if (el >= El::strong && el <= El::lineBreak) return;
        FlushParagraph();
        switch (el) {
            case El::title: TitleEnd(); break;
            case El::stanza: EmitCollected(BlockKind::paragraph); break;
            case El::cell: case El::headerCell: CellEnd(); break;
            case El::row: RowEnd(); break;
            case El::table: TableEnd(); break;
            case El::section:
                FlushLabel();
                --depth_;
                codeOpen_ = false;
                break;
            case El::body: case El::annotation:
                if (frame.zone == Zone::flow) break;
                FlushLabel();
                if (noteBody_ && noteText_ && !noteSections_) // notes that are not in sections count as one
                    ++(discard_ ? report_.notesDropped : report_.notesIncluded);
                pendingBreak_ = codeOpen_ = discard_ = false;
                break;
            default: break;
        }
    }
    void StartLink(std::span<const detail::Attribute> attributes) {
        link_ = 0;
        const auto* href = Find(attributes, "href");
        const auto* type = Find(attributes, "type");
        if (type && *type == "note") ++report_.noteReferences;
        const auto target = href ? Collapse(*href) : std::string();
        if (target.empty() || target.front() == '#') {
            ++report_.internalLinksDropped;
        } else if (target.size() > limits_.maximumLinkBytes) {
            ++report_.oversizedLinksDropped;
        } else {
            Charge(target.size() + sizeof(std::string));
            links_.push_back(target);
            linkUsed_.push_back(false);
            link_ = static_cast<std::uint32_t>(links_.size()); // fewer than one per source byte
        }
    }
    static std::uint32_t Digits(std::string_view text, std::uint32_t maximum) {
        std::uint32_t value = 0;
        for (const auto c : text) {
            if (c < '0' || c > '9') return 0;
            value = std::min(value * 10 + static_cast<std::uint32_t>(c - '0'), maximum);
        }
        return value;
    }
    static std::uint32_t Span(std::span<const detail::Attribute> attributes, std::string_view name, std::uint32_t maximum) {
        const auto* value = Find(attributes, name);
        return value ? std::max(1u, Digits(Collapse(*value), maximum)) : 1u;
    }

    void Append(std::string_view text) {
        Charge(text.size());
        if (link_ && !linkUsed_[link_ - 1] && !Blank(text)) linkUsed_[link_ - 1] = true;
        if (!pieces_.empty()) {
            auto& last = pieces_.back();
            if (last.link == link_ && last.bold == bold_ && last.italic == italic_ && last.code == code_) {
                last.text += text;
                return;
            }
        }
        Charge(sizeof(Run) + (link_ ? links_[link_ - 1].size() : 0));
        pieces_.push_back({std::string(text), link_, bold_, italic_, code_});
    }
    // Ends the open paragraph and hands its text to the current collector or block list.
    void FlushParagraph() {
        if (!open_) return;
        open_ = false;
        auto pieces = std::move(pieces_);
        pieces_.clear();
        const bool sawCode = std::exchange(sawCode_, false);
        bool text = false, allCode = true;
        for (const auto& piece : pieces)
            if (!Blank(piece.text)) {
                text = true;
                allCode = allCode && piece.code;
            }
        if (mode_ == Mode::blocks && !quote_ && (text ? allCode : sawCode)) {
            std::string line;
            bool gap = false; // white space between two code elements separates them
            for (const auto& piece : pieces) {
                if (!piece.code) {
                    gap = !line.empty();
                    continue;
                }
                if (std::exchange(gap, false)) line += ' ';
                line += piece.text;
                if (piece.bold || piece.italic || piece.link) ++report_.formattingDropped; // code blocks are plain
            }
            EmitCode(std::move(line));
            return;
        }
        if (!text) {
            if (explicit_) ++report_.emptyParagraphsDropped;
            return;
        }
        // White space collapses across runs as in any FictionBook reader; the ends are trimmed.
        std::vector<Run> runs;
        std::uint32_t lastLink = 0;
        bool space = true;
        for (const auto& piece : pieces) {
            if (piece.code) ++report_.inlineCode;
            std::string out;
            out.reserve(piece.text.size());
            for (const auto c : piece.text) {
                if (!detail::Space(c)) {
                    out.push_back(c);
                    space = false;
                } else if (!space) {
                    out.push_back(' ');
                    space = true;
                }
            }
            if (out.empty()) continue;
            if (!runs.empty() && runs.back().bold == piece.bold && runs.back().italic == piece.italic && lastLink == piece.link) {
                runs.back().text += out;
                continue;
            }
            Run run;
            run.text = std::move(out);
            run.bold = piece.bold;
            run.italic = piece.italic;
            if (piece.link) run.link = links_[piece.link - 1];
            lastLink = piece.link;
            runs.push_back(std::move(run));
        }
        if (runs.back().text.back() == ' ') {
            runs.back().text.pop_back();
            if (runs.back().text.empty()) runs.pop_back();
        }
        if (mode_ == Mode::blocks) {
            EmitText(BlockKind::paragraph, std::move(runs));
            return;
        }
        if (!collected_.empty()) {
            Charge(sizeof(Run));
            collected_.push_back(MakeRun("\n"));
        }
        std::move(runs.begin(), runs.end(), std::back_inserter(collected_));
    }

    // ---- Blocks ----
    void Emit(document::Block block) {
        codeOpen_ = false;
        noteText_ = true;
        if (discard_) return;
        const bool heading = block.kind == BlockKind::heading;
        const bool separates = pendingBreak_ && !heading && !sink_->empty() && sink_->back().kind != BlockKind::heading;
        pendingBreak_ = false; // a break beside a heading separates nothing
        Charge(sizeof(document::Block) * (separates ? 2 : 1));
        if (blocks_ + (separates ? 2 : 1) > limits_.maximumBlocks) throw Fail{Error::block_limit};
        if (separates) {
            sink_->push_back(Block(BlockKind::thematic_break, 0, {}));
            ++blocks_;
            ++breaks_;
        }
        sink_->push_back(std::move(block));
        ++blocks_;
    }
    // A paragraph, or a quoted paragraph inside an epigraph, cite or annotation.
    void EmitText(BlockKind kind, std::vector<Run> runs) {
        if (!noteLabel_.empty()) { // "1" and "Text" become "1 Text"
            Charge(sizeof(Run) * (noteLabel_.size() + 1));
            auto labelled = std::exchange(noteLabel_, {});
            labelled.push_back(MakeRun(" "));
            std::move(runs.begin(), runs.end(), std::back_inserter(labelled));
            runs = std::move(labelled);
        }
        Emit(Block(quote_ && kind == BlockKind::paragraph ? BlockKind::block_quote : kind, 0, std::move(runs)));
    }
    void FlushLabel() {
        if (noteLabel_.empty()) return;
        auto label = std::exchange(noteLabel_, {});
        Emit(Block(BlockKind::paragraph, 0, std::move(label)));
    }
    // Consecutive paragraphs made of code only are the lines of one code block.
    void EmitCode(std::string line) {
        FlushLabel();
        noteText_ = true;
        if (discard_) return;
        if (codeOpen_ && !pendingBreak_ && !sink_->empty()) {
            Charge(1);
            auto& text = sink_->back().runs.front().text;
            text += '\n';
            text += line;
            return;
        }
        Charge(sizeof(Run));
        Emit(Block(BlockKind::code_block, 0, {MakeRun(std::move(line))}));
        codeOpen_ = true;
    }
    void EmitCollected(BlockKind kind) {
        if (collected_.empty()) return;
        EmitText(kind, std::exchange(collected_, {}));
    }
    void TitleEnd() {
        auto runs = std::exchange(collected_, {});
        const auto& owner = frames_[frames_.size() - 2]; // the title itself is last
        if (runs.empty()) return;
        if (owner.el == El::section && !noteBody_ && !inTable_) {
            const auto level = depth_ + 1;
            if (level > 6) ++report_.headingLevelsCapped;
            Emit(Block(BlockKind::heading, static_cast<std::uint8_t>(std::min(level, 6u)), std::move(runs)));
            return;
        }
        if (owner.el == El::body && !noteBody_) {
            if (bodies_ == 1 && !bookTitle_.empty() && PlainText(runs) == bookTitle_) {
                ++report_.duplicateTitlesMerged;
                return;
            }
            Emit(Block(BlockKind::heading, 1, std::move(runs)));
            return;
        }
        for (auto& run : runs) run.bold = run.text != "\n" || run.bold;
        if (owner.el == El::section && noteBody_) {
            FlushLabel();
            noteLabel_ = std::move(runs);
            return;
        }
        EmitText(BlockKind::paragraph, std::move(runs));
    }

    // ---- Tables: spans become empty cells, and short rows are padded to a rectangle ----
    void PushCell(document::Cell cell) {
        if (++cells_ > limits_.maximumTableCells) throw Fail{Error::table_limit};
        Charge(sizeof(document::Cell));
        row_.push_back(std::move(cell));
        ++column_;
        if (row_.size() > limits_.maximumTableColumns) throw Fail{Error::table_limit};
    }
    void CellEnd() {
        while (column_ < carried_.size() && carried_[column_]) {
            --carried_[column_];
            PushCell({});
        }
        if (columnSpan_ > 1 || rowSpan_ > 1) ++report_.spansExpanded;
        const auto first = column_;
        PushCell(std::exchange(collected_, {}));
        for (std::uint32_t i = 1; i < columnSpan_; ++i) PushCell({});
        if (rowSpan_ > 1 || first < carried_.size()) {
            if (carried_.size() < first + columnSpan_) carried_.resize(first + columnSpan_);
            for (std::size_t i = first; i < first + columnSpan_; ++i) carried_[i] = rowSpan_ - 1;
        }
    }
    void RowEnd() {
        inRow_ = false;
        while (!carried_.empty() && !carried_.back()) carried_.pop_back();
        while (column_ < carried_.size()) {
            if (carried_[column_]) --carried_[column_];
            PushCell({});
        }
        if (row_.empty()) return;
        Charge(sizeof(document::Row));
        width_ = std::max(width_, row_.size());
        rows_.push_back(std::exchange(row_, {}));
    }
    void TableEnd() {
        inTable_ = false;
        carried_.clear();
        auto rows = std::exchange(rows_, {});
        const auto width = std::exchange(width_, 0);
        if (rows.empty()) {
            ++report_.emptyTablesDropped;
            return;
        }
        for (auto& row : rows) {
            const auto missing = width - row.size();
            if (missing > limits_.maximumTableCells - cells_) throw Fail{Error::table_limit};
            Charge(missing * sizeof(document::Cell));
            cells_ += missing;
            report_.tableCellsPadded += missing;
            row.resize(width);
        }
        FlushLabel();
        document::Block block;
        block.kind = BlockKind::table;
        block.rows = std::move(rows);
        Emit(std::move(block));
    }

    const DecodeOptions& options_;
    const Limits& limits_;
    DecodeReport& report_;
    std::vector<Frame> frames_;
    std::uint64_t skip_ = 0; // open elements of a dropped subtree
    Zone zone_ = Zone::root;
    Mode mode_ = Mode::blocks;
    std::uint64_t charged_ = 0, blocks_ = 0, breaks_ = 0;
    // Description.
    bool titleInfo_ = false;
    std::string field_, name_[4], bookTitle_, authors_;
    // Bodies.
    std::vector<document::Block> annotation_, main_, notes_;
    std::vector<document::Block>* sink_ = &main_;
    std::uint64_t bodies_ = 0;
    std::uint32_t depth_ = 0, quote_ = 0;
    bool noteSections_ = false, noteText_ = false; // seen in the open body
    bool noteBody_ = false, discard_ = false, pendingBreak_ = false, codeOpen_ = false;
    std::vector<Run> collected_, noteLabel_;
    // The open paragraph.
    std::vector<Piece> pieces_;
    bool open_ = false, explicit_ = false, sawCode_ = false, bold_ = false, italic_ = false, code_ = false;
    std::vector<std::string> links_;
    std::vector<bool> linkUsed_; // the link has text
    std::uint32_t link_ = 0; // 1-based index into links_, 0 for none
    // The open table.
    bool inTable_ = false, inRow_ = false;
    std::vector<document::Row> rows_;
    document::Row row_;
    std::vector<std::uint32_t> carried_; // rows still covered by a cell above, per column
    std::uint32_t columnSpan_ = 1, rowSpan_ = 1;
    std::size_t column_ = 0, width_ = 0;
    std::uint64_t cells_ = 0;
};
}

DecodeResult Decode(std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits) noexcept {
    DecodeResult result;
    try {
        if (source.size() > limits.maximumSourceBytes) throw Fail{Error::source_limit};
        const auto text = detail::DecodeSource(source);
        result.report.encoding = text.encoding;
        result.report.encodingDeclarationIgnored = text.declarationIgnored;
        Builder builder(options, limits, result.report);
        result.report.namedEntities = detail::ParseXml(text.text, limits, builder);
        result.document = builder.Finish();
    } catch (const Fail& failure) {
        result = {};
        result.error = failure.error;
    } catch (...) {
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}

bool Sniff(std::span<const std::byte> source) noexcept {
    // The start of the file as ASCII; UTF-16 loses its zero bytes. Long licence comments precede some roots.
    char head[4096];
    std::size_t size = 0;
    for (std::size_t i = 0; i < source.size() && i < 8192 && size < sizeof head; ++i)
        if (source[i] != std::byte{0}) head[size++] = static_cast<char>(source[i]);
    std::string_view text(head, size);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    else if (text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff")) text.remove_prefix(2);
    while (!text.empty() && detail::Space(text.front())) text.remove_prefix(1);
    if (!text.starts_with("<")) return false;
    for (std::size_t at = text.find("FictionBook"); at != std::string_view::npos; at = text.find("FictionBook", at + 1)) {
        const auto after = at + 11 < text.size() ? text[at + 11] : '\0';
        if (!detail::Space(after) && after != '>') continue;
        if (at && text[at - 1] == '<') return true;
        const auto open = text.substr(0, at).rfind('<'); // <prefix:FictionBook
        if (at && text[at - 1] == ':' && open != std::string_view::npos
            && text.substr(open, at - open).find_first_of(" \t\r\n>!?") == std::string_view::npos)
            return true;
    }
    return false;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::invalid_encoding: return "invalid_encoding";
        case Error::invalid_character: return "invalid_character";
        case Error::malformed_xml: return "malformed_xml";
        case Error::truncated: return "truncated";
        case Error::doctype_rejected: return "doctype_rejected";
        case Error::unknown_entity: return "unknown_entity";
        case Error::depth_limit: return "depth_limit";
        case Error::attribute_limit: return "attribute_limit";
        case Error::not_fictionbook: return "not_fictionbook";
        case Error::missing_body: return "missing_body";
        case Error::no_text: return "no_text";
        case Error::block_limit: return "block_limit";
        case Error::model_limit: return "model_limit";
        case Error::table_limit: return "table_limit";
        case Error::invalid_option: return "invalid_options";
        case Error::invalid_model: return "invalid_model";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "No error.";
        case Error::source_limit: return "The FictionBook file is larger than this conversion admits.";
        case Error::unsupported_encoding: return "The FictionBook file declares a character encoding that is not supported; save it as UTF-8.";
        case Error::invalid_encoding: return "The FictionBook file holds bytes that are not valid in its character encoding.";
        case Error::invalid_character: return "The FictionBook file holds a control character that XML does not allow.";
        case Error::malformed_xml: return "The FictionBook file is not well-formed XML.";
        case Error::truncated: return "The FictionBook file ends before the document does; it is probably truncated.";
        case Error::doctype_rejected: return "The FictionBook file has a document type declaration, which is not accepted.";
        case Error::unknown_entity: return "The FictionBook file uses an entity that is neither an XML nor an HTML character name.";
        case Error::depth_limit: return "The FictionBook file nests elements too deeply.";
        case Error::attribute_limit: return "An element of the FictionBook file has too many attributes.";
        case Error::not_fictionbook: return "The file is XML, but its root element is not FictionBook.";
        case Error::missing_body: return "The FictionBook file has no body.";
        case Error::no_text: return "The book holds no text.";
        case Error::block_limit: return "The book has more paragraphs than this conversion admits.";
        case Error::model_limit: return "The book's text needs more memory than this conversion admits.";
        case Error::table_limit: return "A table of the book has more cells or columns than this conversion admits.";
        case Error::invalid_option: return "The language option must be a language tag such as en or pt-BR.";
        case Error::invalid_model: return "The document holds text that is not valid UTF-8.";
        case Error::output_limit: return "The FictionBook file would be larger than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Unknown error.";
}
}
