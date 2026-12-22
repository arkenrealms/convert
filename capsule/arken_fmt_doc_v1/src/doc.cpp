#include "detail.hpp"
#include <algorithm>
#include <new>
#include <stdexcept>

namespace arken::fmt::doc {
namespace {
using namespace detail;
namespace model = arken::document::v1;

constexpr std::uint32_t noLink = 0xffffffffu;
constexpr std::size_t maximumInstruction = 64 * 1024;

struct Header {
    Region styles, characterPages, paragraphPages, sections, fonts, pieces, lists, overrides;
    std::uint32_t textStart = 0;
    std::uint32_t mainCharacters = 0;
    bool secondTable = false, wideText = false;
};
struct Piece {
    std::uint32_t begin = 0, end = 0; // character positions
    std::uint32_t offset = 0;         // byte offset in WordDocument
    bool compressed = false;
    std::uint32_t prm = 0;
};

std::string Lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
bool HasText(const std::vector<model::Run>& runs) {
    for (const auto& run : runs)
        for (const char c : run.text)
            if (c != ' ' && c != '\t' && c != '\n') return true;
    return false;
}
// Splits a field instruction into words; a quoted word keeps its blanks and unescapes \" and \\.
struct Word { std::string text; bool quoted = false; };
std::vector<Word> Words(std::string_view s) {
    std::vector<Word> words;
    for (std::size_t p = 0; p < s.size() && words.size() < 32;) {
        if (s[p] == ' ' || s[p] == '\t' || s[p] == '\n') {
            ++p;
            continue;
        }
        Word word;
        if (s[p] == '"') {
            word.quoted = true;
            for (++p; p < s.size() && s[p] != '"'; ++p) {
                if (s[p] == '\\' && p + 1 < s.size() && (s[p + 1] == '"' || s[p + 1] == '\\')) ++p;
                word.text.push_back(s[p]);
            }
            ++p;
        } else {
            while (p < s.size() && s[p] != ' ' && s[p] != '\t' && s[p] != '\n' && s[p] != '"') word.text.push_back(s[p++]);
        }
        words.push_back(std::move(word));
    }
    return words;
}

class Reader {
public:
    Reader(Streams& streams, const Header& header, const Limits& limits, DecodeResult& result)
        : streams_(streams), header_(header), limits_(limits), stats_(result.stats), document_(result.document),
          format_(streams, limits, result.stats) {}

    void run() {
        readPieces();
        format_.loadStyles(header_.styles);
        format_.loadParagraphPages(header_.paragraphPages);
        format_.loadCharacterPages(header_.characterPages);
        format_.loadLists(header_.lists, header_.overrides);
        format_.loadFonts(header_.fonts);
        format_.loadSections(header_.sections, header_.mainCharacters);
        readText();
        matchFields();
        build();
    }

private:
    // ---- Pieces and text ----
    void readPieces() {
        const Bytes word = streams_.word;
        if (!header_.pieces.size) {
            // Some writers leave the piece table out of files that were never fast-saved.
            if (stats_.fastSaved) Fail(Error::corrupt_piece_table);
            ++stats_.anomalies;
            if (header_.mainCharacters) pieces_.push_back({0, header_.mainCharacters, header_.textStart, !header_.wideText, 0});
        } else {
            if (!Inside(streams_.table, header_.pieces.offset, header_.pieces.size)) Fail(Error::corrupt_piece_table);
            const Bytes b = streams_.table.subspan(header_.pieces.offset, header_.pieces.size);
            std::size_t at = 0;
            while (at < b.size() && U8(b, at) == 1) { // property lists that pieces refer to
                if (!Inside(b, at, 3) || !Inside(b, at + 3, U16(b, at + 1))) Fail(Error::corrupt_piece_table);
                const std::size_t size = U16(b, at + 1);
                format_.charge(sizeof(Change));
                Change change;
                format_.interpret(b.subspan(at + 3, size), change);
                pieceLists_.push_back(change);
                at += 3 + size;
            }
            if (!Inside(b, at, 5) || U8(b, at) != 2) Fail(Error::corrupt_piece_table);
            const std::size_t size = U32(b, at + 1);
            at += 5;
            if (!Inside(b, at, size) || size < 4 || (size - 4) % 12) Fail(Error::corrupt_piece_table);
            const std::size_t count = (size - 4) / 12;
            std::uint32_t begin = U32(b, at);
            if (begin) Fail(Error::corrupt_piece_table);
            for (std::size_t i = 0; i < count && begin < header_.mainCharacters; ++i) {
                Piece piece;
                piece.begin = begin;
                piece.end = U32(b, at + (i + 1) * 4);
                if (piece.end < piece.begin) Fail(Error::corrupt_piece_table);
                begin = piece.end;
                if (piece.end == piece.begin) continue;
                piece.end = std::min(piece.end, header_.mainCharacters);
                const std::size_t record = at + (count + 1) * 4 + i * 8;
                const std::uint32_t fc = U32(b, record + 2);
                piece.compressed = (fc & 0x40000000u) != 0;
                piece.offset = (fc & 0x3fffffffu) / (piece.compressed ? 2 : 1);
                piece.prm = U16(b, record + 6);
                pieces_.push_back(piece);
            }
            if (begin < header_.mainCharacters) Fail(Error::corrupt_piece_table);
            // Text past the stories that the header declares (they end with one extra mark).
            const std::uint64_t stored = U32(b, at + count * 4);
            const std::uint64_t others = stats_.footnoteCharacters + stats_.headerCharacters + stats_.macroCharacters + stats_.annotationCharacters
                + stats_.endnoteCharacters + stats_.textBoxCharacters + stats_.headerTextBoxCharacters;
            const std::uint64_t declared = header_.mainCharacters + others + 1;
            if (stored > declared) stats_.unassignedCharacters = stored - declared;
        }
        for (const auto& piece : pieces_)
            if (!Inside(word, piece.offset, std::uint64_t(piece.end - piece.begin) * (piece.compressed ? 1 : 2))) Fail(Error::corrupt_piece_table);
        stats_.pieces = pieces_.size();
    }
    void readText() {
        text_.reserve(header_.mainCharacters);
        for (const auto& piece : pieces_)
            for (std::uint32_t i = 0; i < piece.end - piece.begin; ++i)
                text_.push_back(static_cast<char16_t>(piece.compressed ? FromWindows1252(static_cast<std::uint8_t>(U8(streams_.word, piece.offset + i)))
                                                                       : U16(streams_.word, piece.offset + std::size_t(i) * 2)));
        stats_.characters = text_.size();
    }
    std::uint32_t offsetOf(const Piece& piece, std::uint32_t cp) const {
        return piece.offset + (cp - piece.begin) * (piece.compressed ? 1 : 2);
    }
    // ---- Fields ----
    struct Insert { std::uint32_t at; std::string text; };
    struct LinkSpan { std::uint32_t begin, end, link; };
    void matchFields() {
        hidden_.assign(text_.size(), 0);
        struct Open { std::uint32_t begin; std::uint32_t separator; };
        std::vector<Open> open;
        constexpr std::uint32_t none = 0xffffffffu;
        const auto hide = [&](std::uint32_t begin, std::uint32_t end) { std::fill(hidden_.begin() + begin, hidden_.begin() + end + 1, std::uint8_t(1)); };
        for (std::uint32_t cp = 0; cp < text_.size(); ++cp) {
            const auto c = text_[cp];
            if (c == 0x13) {
                if (open.size() >= limits_.maximumFieldDepth) Fail(Error::field_depth_limit);
                open.push_back({cp, none});
            } else if (c == 0x14) {
                if (open.empty() || open.back().separator != none) ++stats_.unmatchedFieldMarks;
                else open.back().separator = cp;
            } else if (c == 0x15) {
                if (open.empty()) {
                    ++stats_.unmatchedFieldMarks;
                    continue;
                }
                const auto field = open.back();
                open.pop_back();
                ++stats_.fields;
                const std::uint32_t last = field.separator == none ? cp : field.separator;
                hide(field.begin, interpretField(field.begin, field.separator != none, last, cp));
            }
        }
        // A field that never ends hides nothing: its marks are dropped and its text is kept.
        for (const auto& field : open) stats_.unmatchedFieldMarks += field.separator == none ? 1 : 2;
        std::stable_sort(links_.begin(), links_.end(), [](const auto& x, const auto& y) { return x.begin < y.begin; });
    }
    std::string instruction(std::uint32_t begin, std::uint32_t end) const {
        std::string out;
        for (auto cp = begin; cp < end && out.size() < maximumInstruction; ++cp) {
            if (hidden_[cp]) continue;
            char32_t c = text_[cp];
            if (c == 0x0d || c == 0x0b || c == 0x09) c = ' ';
            if (c < 0x20) continue;
            if (c >= 0xd800 && c < 0xdc00 && cp + 1 < end && (text_[cp + 1] & 0xfc00) == 0xdc00)
                c = 0x10000 + ((c - 0xd800) << 10) + (text_[++cp] - 0xdc00);
            else if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
            AppendUtf8(out, c);
        }
        return out;
    }
    // Returns the last position to hide: normally the end of the instruction. `separator` is the end mark
    // when the field has no result.
    std::uint32_t interpretField(std::uint32_t begin, bool hasResult, std::uint32_t separator, std::uint32_t end) {
        const auto code = instruction(begin + 1, separator);
        if (!hasResult) ++stats_.fieldsWithoutResult;
        if (code.size() >= maximumInstruction) return separator;
        const auto words = Words(code);
        if (words.empty()) return separator;
        const auto name = Lower(words[0].text);
        if (hasResult && name == "hyperlink") {
            std::string target, anchor;
            for (std::size_t i = 1; i < words.size(); ++i) {
                const auto& word = words[i];
                if (!word.quoted && word.text.size() == 2 && word.text[0] == '\\') {
                    const char s = Lower(word.text)[1];
                    if (s == 'l' && i + 1 < words.size()) anchor = words[i + 1].text;
                    if (s == 'l' || s == 'o' || s == 't') ++i;
                } else if (target.empty()) {
                    target = word.text;
                }
            }
            if (target.empty()) {
                ++stats_.internalLinks;
                return separator;
            }
            if (!anchor.empty() && target.find('#') == std::string::npos) target += "#" + anchor;
            charge(target.size());
            links_.push_back({separator, end, static_cast<std::uint32_t>(targets_.size())});
            targets_.push_back(std::move(target));
            ++stats_.links;
        } else if (!hasResult && name == "symbol" && words.size() > 1) {
            std::uint32_t value = 0;
            const auto& digits = words[1].text;
            const bool hex = digits.size() > 2 && digits[0] == '0' && (digits[1] | 0x20) == 'x';
            const auto parsed = std::from_chars(digits.data() + (hex ? 2 : 0), digits.data() + digits.size(), value, hex ? 16 : 10);
            if (parsed.ec != std::errc{} || value < 0x20 || value > 0xffff) return separator;
            std::string font;
            bool unicode = false;
            for (std::size_t i = 2; i < words.size(); ++i) {
                const auto option = Lower(words[i].text);
                if (option == "\\f" && i + 1 < words.size()) font = words[++i].text;
                else if (option == "\\u") unicode = true;
            }
            char32_t c = FromSymbolFont(font, value);
            if (c) ++stats_.symbolsMapped;
            else c = value < 0x100 && !unicode ? FromWindows1252(static_cast<std::uint8_t>(value)) : value;
            if ((c >= 0x7f && c < 0xa0) || (c >= 0xd800 && c < 0xe000) || c >= 0xfffe) return separator;
            if (c >= 0xe000 && c < 0xf900) ++stats_.symbolsUnmapped;
            Insert insert{end, {}};
            AppendUtf8(insert.text, c);
            inserts_.push_back(std::move(insert));
            --stats_.fieldsWithoutResult;
            return end - 1; // the character appears at the end mark
        } else if (!hasResult && (name == "macrobutton" || name == "gotobutton") && words.size() > 2) {
            // The button's caption is the rest of the instruction, after the macro or bookmark name.
            auto cp = begin + 1;
            const auto skip = [&](bool blanks) {
                while (cp < end && (hidden_[cp] || (text_[cp] == u' ') == blanks)) ++cp;
            };
            skip(true);
            skip(false);
            skip(true);
            skip(false);
            skip(true);
            --stats_.fieldsWithoutResult;
            return cp - 1;
        }
        return separator;
    }

    // ---- Model ----
    void charge(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes - modelBytes_) Fail(Error::text_limit);
        modelBytes_ += bytes;
    }
    void countItem() {
        if (++items_ > limits_.maximumItems) Fail(Error::item_limit);
        charge(sizeof(model::Block));
    }
    void push(model::Block&& block) {
        countItem();
        document_.blocks.push_back(std::move(block));
    }

    struct Attributes {
        bool bold = false, italic = false;
        std::uint32_t link = noLink;
        bool operator==(const Attributes&) const = default;
    };
    void append(std::string_view text, const Attributes& attributes) {
        charge(text.size());
        if (runs_.empty() || !(attributes == lastAttributes_)) {
            const std::string_view target = attributes.link == noLink ? std::string_view() : std::string_view(targets_[attributes.link]);
            charge(sizeof(model::Run) + target.size());
            runs_.push_back({std::string(), std::string(target), attributes.bold, attributes.italic});
            lastAttributes_ = attributes;
        }
        runs_.back().text.append(text);
    }

    struct Paragraph {
        ParagraphChange properties; // style and direct properties combined
        const Style* style = nullptr;
        std::uint32_t heading = 0, depth = 0;
        bool known = false;
    };
    Paragraph paragraphAt(std::uint32_t cp) {
        const Piece& piece = pieceAt(cp);
        const auto* run = format_.paragraphAt(offsetOf(piece, cp));
        ParagraphChange direct;
        if (run) direct = run->change;
        if (piece.prm) direct.apply(changeOf(piece).paragraph);
        Paragraph p;
        p.known = run != nullptr;
        p.style = &format_.style(direct.istd == unset ? 0 : direct.istd);
        p.properties = p.style->fullParagraph;
        p.heading = p.style->heading;
        if (direct.outline >= 0 && !(p.style->sti >= 1 && p.style->sti <= 9)) p.heading = direct.outline < 9 ? std::uint32_t(direct.outline) + 1 : 0;
        p.properties.apply(direct);
        const auto& q = p.properties;
        p.depth = q.itap != unset && q.itap > 0 ? std::uint32_t(q.itap) : q.inTable == 1 ? 1 : 0;
        return p;
    }
    const Piece& pieceAt(std::uint32_t cp) {
        // Positions move forward except for the look-ahead to a paragraph's end.
        if (cp < pieces_[cursor_].begin || cp >= pieces_[cursor_].end) {
            const auto it = std::upper_bound(pieces_.begin(), pieces_.end(), cp, [](std::uint32_t value, const Piece& piece) { return value < piece.begin; });
            cursor_ = static_cast<std::size_t>(it - pieces_.begin()) - 1;
        }
        return pieces_[cursor_];
    }
    const Change& changeOf(const Piece& piece) {
        if (prmValue_ != piece.prm) {
            prmChange_ = format_.pieceChange(piece.prm, pieceLists_);
            prmValue_ = piece.prm;
        }
        return prmChange_;
    }

    struct Look { // effective character formatting
        bool bold = false, italic = false, deleted = false, hidden = false;
        std::int32_t font = -1, symbolFont = -1, symbol = -1;
    };
    // Formatting at `cp`, and the end of the range in which it is certain to stay the same.
    Look lookAt(std::uint32_t cp, const Paragraph& paragraph, std::uint32_t& until) {
        const Piece& piece = pieceAt(cp);
        const auto offset = offsetOf(piece, cp);
        const auto* run = format_.characterAt(offset);
        CharacterChange direct;
        until = cp + 1;
        if (run) {
            direct = run->change;
            until = std::min<std::uint64_t>(piece.end, cp + std::max<std::uint64_t>(1, (std::uint64_t(run->end) - offset) / (piece.compressed ? 1 : 2)));
        }
        if (piece.prm) direct.apply(changeOf(piece).character);
        const Style& base = *paragraph.style;
        Look look;
        look.bold = base.bold;
        look.italic = base.italic;
        look.font = base.font;
        if (direct.istd > 0) {
            const Style& style = format_.style(direct.istd);
            if (style.kind == 2) {
                look.bold ^= style.bold;
                look.italic ^= style.italic;
                if (style.font >= 0) look.font = style.font;
            }
        }
        const auto toggle = [](bool& value, std::int16_t change) {
            if (change == 0x81) value = !value;
            else if (change >= 0 && change != 0x80) value = change != 0;
        };
        toggle(look.bold, direct.bold);
        toggle(look.italic, direct.italic);
        // The look of a heading style is not emphasis.
        if (paragraph.heading && !paragraph.depth) {
            look.bold = look.bold && !base.bold;
            look.italic = look.italic && !base.italic;
        }
        look.deleted = direct.deleted == 1;
        look.hidden = direct.hidden == 1 || direct.hidden == 0x81;
        if (direct.font >= 0) look.font = direct.font;
        look.symbolFont = direct.symbolFont;
        look.symbol = direct.special == 1 || direct.symbol >= 0 ? direct.symbol : -1;
        return look;
    }

    void content(std::uint32_t begin, std::uint32_t end, const Paragraph& paragraph) {
        Look look;
        std::uint32_t until = begin;
        std::string text;
        for (auto cp = begin; cp < end; ++cp) {
            while (nextLink_ < links_.size() && links_[nextLink_].begin <= cp) activeLinks_.push_back(nextLink_++);
            while (!activeLinks_.empty() && links_[activeLinks_.back()].end <= cp) activeLinks_.pop_back();
            const char16_t c = text_[cp];
            if (hidden_[cp]) continue;
            while (nextInsert_ < inserts_.size() && inserts_[nextInsert_].at < cp) ++nextInsert_; // inside another instruction
            const bool insert = nextInsert_ < inserts_.size() && inserts_[nextInsert_].at == cp;
            if (cp >= until) look = lookAt(cp, paragraph, until);
            Attributes attributes{look.bold, look.italic, activeLinks_.empty() ? noLink : links_[activeLinks_.back()].link};
            text.clear();
            if (look.deleted) { // also the character of a deleted SYMBOL field
                ++stats_.deletedCharacters;
                continue;
            }
            if (insert) {
                text = inserts_[nextInsert_++].text;
            } else {
                translate(cp, end, c, look, text);
                // The second half of a surrogate pair was consumed with the first.
                if (c >= 0xd800 && c < 0xdc00 && text.size() == 4) ++cp;
            }
            if (text.empty()) continue;
            if (look.hidden) ++stats_.hiddenCharacters;
            append(text, attributes);
        }
    }
    void translate(std::uint32_t cp, std::uint32_t end, char16_t c, const Look& look, std::string& out) {
        if (look.symbol >= 0 && (c == 0x28 || c < 0x20)) {
            symbol(static_cast<std::uint32_t>(look.symbol), format_.font(look.symbolFont), out);
            return;
        }
        // Imported text sometimes keeps plain 8-bit codes under a symbol font.
        if (c > 0x20 && c < 0x100 && look.font > 0) {
            if (const auto mapped = FromSymbolFont(format_.font(look.font), c)) {
                stats_.symbolsMapped += mapped != static_cast<char32_t>(c);
                AppendUtf8(out, mapped);
                return;
            }
        }
        if (c >= 0x20 && c < 0x7f) {
            out.push_back(static_cast<char>(c));
            return;
        }
        switch (c) {
        case 0x01: ++stats_.pictures; return;
        case 0x02: ++stats_.noteReferences; return;
        case 0x05: ++stats_.annotationReferences; return;
        case 0x08: ++stats_.drawings; return;
        case 0x09: out = "\t"; return;
        case 0x0a:
        case 0x0b: out = "\n"; return;
        case 0x0e: ++stats_.columnBreaks; out = "\n"; return;
        case 0x13:
        case 0x14:
        case 0x15: return; // counted by matchFields
        case 0x1e: out = "\u2011"; return;
        case 0x1f: ++stats_.optionalHyphens; return;
        default: break;
        }
        if (c < 0x20 || (c >= 0x7f && c < 0xa0)) {
            ++stats_.controlCharacters;
            return;
        }
        if (c >= 0xf020 && c <= 0xf0ff) {
            symbol(c, format_.font(look.font), out);
            return;
        }
        if (c >= 0xd800 && c < 0xdc00 && cp + 1 < end && (text_[cp + 1] & 0xfc00) == 0xdc00) {
            AppendUtf8(out, 0x10000 + ((char32_t(c) - 0xd800) << 10) + (text_[cp + 1] - 0xdc00));
            return;
        }
        if ((c >= 0xd800 && c < 0xe000) || c >= 0xfffe) {
            ++stats_.invalidCharacters;
            out = "\ufffd";
            return;
        }
        AppendUtf8(out, c);
    }
    void symbol(std::uint32_t c, std::string_view font, std::string& out) {
        if (const auto mapped = FromSymbolFont(font, c)) {
            ++stats_.symbolsMapped;
            AppendUtf8(out, mapped);
            return;
        }
        if (c < 0xf000 && c >= 0x20 && !(c >= 0x7f && c < 0xa0) && !(c >= 0xd800 && c < 0xe000)) { // ordinary font: the code is the character
            AppendUtf8(out, c);
            return;
        }
        if (c < 0xe000 || c >= 0xfffe) {
            ++stats_.invalidCharacters;
            out += "\ufffd";
            return;
        }
        ++stats_.symbolsUnmapped; // stays in the private use area
        AppendUtf8(out, c);
    }

    // ---- Tables ----
    void endCellParagraph(std::string_view separator) {
        if (HasText(runs_)) {
            if (cellHasText_) {
                charge(sizeof(model::Run) + separator.size());
                cell_.push_back({std::string(separator), std::string(), false, false});
            }
            for (auto& run : runs_) cell_.push_back(std::move(run));
            cellHasText_ = true;
        }
        runs_.clear();
    }
    void endCell() {
        endCellParagraph(cellSeparator_);
        cellSeparator_ = "\n";
        countItem();
        charge(sizeof(model::Cell));
        row_.push_back(std::move(cell_));
        cell_.clear();
        cellHasText_ = false;
    }
    void endRow() {
        if (HasText(runs_) || cellHasText_) endCell(); // text between the last cell mark and the row mark
        runs_.clear();
        if (row_.empty()) return;
        charge(sizeof(model::Row));
        rows_.push_back(std::move(row_));
        row_.clear();
    }
    void closeTable() {
        if (!row_.empty() || cellHasText_) {
            ++stats_.anomalies;
            auto pending = std::move(runs_);
            runs_.clear();
            endRow();
            runs_ = std::move(pending);
        }
        if (rows_.empty()) return;
        model::Block block;
        block.kind = model::BlockKind::table;
        block.rows = std::move(rows_);
        rows_.clear();
        ++stats_.tables;
        push(std::move(block));
    }

    void endParagraph(const Paragraph& paragraph) {
        if (!HasText(runs_)) {
            ++stats_.emptyParagraphs;
            runs_.clear();
            return;
        }
        model::Block block;
        const auto& p = paragraph.properties;
        const std::int32_t ilfo = p.ilfo == unset ? 0 : p.ilfo;
        const bool oldList = ilfo == 2047 || (p.ilfo == unset && p.oldNumbering >= 0 && p.oldNumbering != 255);
        const std::int32_t list = ilfo == -2047 || ilfo == 2047 ? 0 : ilfo < 0 ? -ilfo : ilfo;
        if (paragraph.heading) {
            block.kind = model::BlockKind::heading;
            block.level = static_cast<std::uint8_t>(std::min<std::uint32_t>(paragraph.heading, 6));
            stats_.clampedHeadings += paragraph.heading > 6;
            stats_.numberedHeadings += list > 0 || oldList;
            ++stats_.headings;
        } else if (list > 0 || oldList) {
            block.kind = model::BlockKind::list_item;
            const std::uint32_t level = p.ilvl < 0 ? 0 : std::min<std::uint32_t>(static_cast<std::uint32_t>(p.ilvl), 8);
            block.level = static_cast<std::uint8_t>(level);
            const auto format = list > 0 ? format_.numberFormat(list, level)
                : p.oldNumbering >= 0    ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(p.oldNumbering))
                                         : std::nullopt;
            // Word 6 records use 11 and above for bullets and unnumbered text.
            block.ordered = format && (list > 0 ? *format != 23 && *format != 255 : *format < 10);
            ++stats_.listItems;
        } else {
            ++stats_.paragraphs;
        }
        block.runs = std::move(runs_);
        runs_.clear();
        push(std::move(block));
    }

    void build() {
        const auto size = static_cast<std::uint32_t>(text_.size());
        const auto terminator = [&](std::uint32_t cp) {
            const auto c = text_[cp];
            return !hidden_[cp] && (c == 0x0d || c == 0x07 || c == 0x0c);
        };
        for (std::uint32_t begin = 0; begin < size;) {
            auto end = begin;
            while (end < size && !terminator(end)) ++end;
            const Paragraph paragraph = paragraphAt(end < size ? end : size - 1);
            const char16_t mark = end < size ? text_[end] : u'\r';
            const bool inTable = paragraph.depth > 0 || mark == 0x07;
            if (!inTable) closeTable();
            content(begin, end, paragraph);
            begin = end + 1;
            if (!inTable) {
                endParagraph(paragraph);
                if (mark == 0x0c) {
                    if (format_.continuousBreak(end)) {
                        ++stats_.continuousSections;
                    } else {
                        ++stats_.pageBreaks;
                        model::Block block;
                        block.kind = model::BlockKind::thematic_break;
                        push(std::move(block));
                    }
                }
                continue;
            }
            const auto& p = paragraph.properties;
            if (paragraph.depth > 1 && mark != 0x07) { // nested tables are flattened into the outer cell
                if (p.innerRowEnd == 1) {
                    endCellParagraph(cellSeparator_);
                    cellSeparator_ = "\n";
                } else if (p.innerCell == 1) {
                    ++stats_.nestedTableCells;
                    endCellParagraph(cellSeparator_);
                    cellSeparator_ = "\t";
                } else {
                    endCellParagraph(cellSeparator_);
                    cellSeparator_ = "\n";
                }
            } else if (mark == 0x07) {
                // Without properties two marks in a row are the best evidence for a row end.
                const bool rowEnd = p.rowEnd == 1 || (!paragraph.known && runs_.empty() && !cellHasText_ && !row_.empty());
                if (rowEnd) endRow();
                else endCell();
            } else {
                if (mark == 0x0c) ++stats_.pageBreaks; // a break inside a cell is only a line break
                endCellParagraph(cellSeparator_);
                cellSeparator_ = "\n";
            }
        }
        closeTable();
    }

    Streams& streams_;
    const Header& header_;
    const Limits& limits_;
    Stats& stats_;
    model::Document& document_;
    Formatting format_;
    std::vector<Piece> pieces_;
    std::vector<Change> pieceLists_;
    std::u16string text_;
    std::vector<std::uint8_t> hidden_; // 1 = inside a field instruction
    std::vector<LinkSpan> links_;
    std::vector<std::string> targets_;
    std::vector<Insert> inserts_;
    std::vector<std::size_t> activeLinks_;
    std::size_t nextLink_ = 0, nextInsert_ = 0, cursor_ = 0;
    std::uint32_t prmValue_ = 0;
    Change prmChange_;
    std::uint64_t modelBytes_ = 0, items_ = 0;
    std::vector<model::Run> runs_;
    Attributes lastAttributes_;
    model::Cell cell_;
    bool cellHasText_ = false;
    std::string_view cellSeparator_ = "\n";
    model::Row row_;
    std::vector<model::Row> rows_;
};

Header ReadHeader(Bytes w, Stats& stats) {
    if (w.size() < 34) Fail(Error::corrupt_header);
    const std::uint32_t magic = U16(w, 0), version = U16(w, 2);
    if (magic != 0xa5ec) {
        // Word 1, 2, 6 and 95 and their East Asian editions.
        for (const std::uint32_t old : {0xa5dcu, 0xa5dbu, 0xa59bu, 0xa59cu, 0xa697u, 0xa699u, 0xa598u, 0xa599u})
            if (magic == old) Fail(Error::unsupported_version);
        Fail(Error::corrupt_header);
    }
    if (version < 0xc0) Fail(Error::unsupported_version);
    const std::uint32_t flags = U16(w, 10);
    if (flags & 0x8100) Fail(Error::encrypted);
    stats.nFib = version;
    stats.codePageLanguage = U16(w, 6);
    stats.isTemplate = flags & 1;
    stats.fastSaved = flags & 4;
    Header header;
    header.secondTable = flags & 0x200;
    header.wideText = flags & 0x1000;
    header.textStart = U32(w, 24);
    std::size_t at = 32;
    at += 2 + std::size_t(U16(w, at)) * 2;
    if (!Inside(w, at, 2)) Fail(Error::corrupt_header);
    const std::size_t longs = at + 2, longCount = U16(w, at);
    at = longs + longCount * 4;
    if (longCount < 11 || !Inside(w, at, 2)) Fail(Error::corrupt_header);
    const std::size_t pairs = at + 2, pairCount = U16(w, at);
    if (pairCount < 34 || !Inside(w, pairs, pairCount * 8)) Fail(Error::corrupt_header);
    const auto story = [&](std::size_t index) {
        const std::uint32_t value = U32(w, longs + index * 4);
        if (value > 0x7fffffffu) Fail(Error::corrupt_header);
        return value;
    };
    header.mainCharacters = story(3);
    stats.footnoteCharacters = story(4);
    stats.headerCharacters = story(5);
    stats.macroCharacters = story(6);
    stats.annotationCharacters = story(7);
    stats.endnoteCharacters = story(8);
    stats.textBoxCharacters = story(9);
    stats.headerTextBoxCharacters = story(10);
    const auto region = [&](std::size_t index) {
        return index < pairCount ? Region{U32(w, pairs + index * 8), U32(w, pairs + index * 8 + 4)} : Region{};
    };
    header.styles = region(1);
    header.sections = region(6);
    header.characterPages = region(12);
    header.paragraphPages = region(13);
    header.fonts = region(15);
    header.pieces = region(33);
    header.lists = region(73);
    header.overrides = region(74);
    // Later versions append their real number after the pairs.
    const std::size_t extra = pairs + pairCount * 8;
    if (Inside(w, extra, 4) && U16(w, extra) && U16(w, extra + 2) > version) stats.nFib = U16(w, extra + 2);
    return header;
}

std::vector<std::byte> Read(const cfb::File& file, const char* name, Error missing, DecodeResult& result) {
    auto read = file.read(name);
    if (read) return std::move(read.bytes);
    if (read.error == cfb::Error::not_found || read.error == cfb::Error::not_a_stream) Fail(missing);
    if (read.error == cfb::Error::allocation_failed) Fail(Error::allocation_failed);
    result.containerCode = cfb::ErrorCode(read.error);
    result.containerMessage = cfb::ErrorMessage(read.error);
    Fail(Error::container);
}

void DecodeInto(Bytes source, const Limits& limits, DecodeResult& result) {
    if (source.size() > limits.maximumSourceBytes) Fail(Error::source_limit);
    if (!cfb::HasSignature(source)) {
        // Word for DOS, Word 1 and 2 and Write files have no container.
        if (source.size() >= 32) {
            const auto magic = U16(source, 0);
            if (magic == 0xa5db || magic == 0xa59b || magic == 0xa59c || magic == 0xbe31 || magic == 0xbe32) Fail(Error::unsupported_version);
        }
        Fail(Error::wrong_magic);
    }
    cfb::Limits container;
    container.maximumSourceBytes = limits.maximumSourceBytes;
    container.maximumStreamBytes = limits.maximumSourceBytes;
    const auto opened = cfb::Open(source, container);
    if (!opened) {
        if (opened.error == cfb::Error::allocation_failed) Fail(Error::allocation_failed);
        result.containerCode = cfb::ErrorCode(opened.error);
        result.containerMessage = cfb::ErrorMessage(opened.error);
        Fail(Error::container);
    }
    const auto& file = opened.file;
    if (!file.contains("WordDocument")) Fail(file.contains("EncryptedPackage") ? Error::encrypted : Error::not_word_document);
    const auto word = Read(file, "WordDocument", Error::not_word_document, result);
    const auto header = ReadHeader(word, result.stats);
    if (header.mainCharacters > limits.maximumCharacters) Fail(Error::text_limit);
    // Each character needs at least one byte somewhere, and pieces rarely share text.
    if (header.mainCharacters > std::uint64_t(word.size()) * 4) Fail(Error::corrupt_header);
    const auto table = Read(file, header.secondTable ? "1Table" : "0Table", Error::missing_table_stream, result);
    result.stats.macros = file.contains("Macros") || file.contains("_VBA_PROJECT_CUR");
    if (const auto pool = file.find("ObjectPool"); pool != cfb::noEntry) result.stats.embeddedObjects = file.entries()[pool].children.size();
    Streams streams;
    streams.word = word;
    streams.table = table;
    streams.file = &file;
    Reader(streams, header, limits, result).run();
}
} // namespace

DecodeResult Decode(Bytes source, const Limits& limits) noexcept {
    DecodeResult result;
    Error error = Error::none;
    try {
        DecodeInto(source, limits, result);
        return result;
    } catch (const Failed& failed) {
        error = failed.error;
    } catch (const std::bad_alloc&) {
        error = Error::allocation_failed;
    } catch (const std::length_error&) {
        error = Error::allocation_failed;
    }
    result.error = error;
    result.document.blocks.clear();
    result.stats = {};
    return result;
}

bool Sniff(Bytes source) noexcept {
    if (!cfb::HasSignature(source)) return false;
    const auto opened = cfb::Open(source);
    return opened && opened.file.contains("WordDocument");
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::wrong_magic: return "wrong_magic";
    case Error::container: return "container";
    case Error::not_word_document: return "not_word_document";
    case Error::unsupported_version: return "unsupported_version";
    case Error::encrypted: return "encrypted";
    case Error::corrupt_header: return "corrupt_header";
    case Error::missing_table_stream: return "missing_table_stream";
    case Error::corrupt_piece_table: return "corrupt_piece_table";
    case Error::corrupt_formatting: return "corrupt_formatting";
    case Error::corrupt_styles: return "corrupt_styles";
    case Error::text_limit: return "text_limit";
    case Error::item_limit: return "item_limit";
    case Error::work_limit: return "work_limit";
    case Error::field_depth_limit: return "field_depth_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::source_limit: return "The document exceeds the source size limit.";
    case Error::wrong_magic: return "This is not a Word 97-2003 document: the OLE compound file signature is missing.";
    case Error::container: return "The compound file that holds the document is damaged.";
    case Error::not_word_document: return "The compound file does not hold a Word document.";
    case Error::unsupported_version: return "Documents of Word 95 and older are not supported; save the file as Word 97-2003 or DOCX first.";
    case Error::encrypted: return "The document is password protected; remove the password in Word first.";
    case Error::corrupt_header: return "The document header (FIB) is damaged.";
    case Error::missing_table_stream: return "The table stream named by the document header is missing.";
    case Error::corrupt_piece_table: return "The piece table that locates the text is damaged.";
    case Error::corrupt_formatting: return "A formatting table of the document is damaged.";
    case Error::corrupt_styles: return "The style sheet of the document is damaged.";
    case Error::text_limit: return "The document text exceeds the size limit.";
    case Error::item_limit: return "The document has more paragraphs and table cells than the limit allows.";
    case Error::work_limit: return "The document holds more formatting data than the limit allows.";
    case Error::field_depth_limit: return "Fields are nested more deeply than the limit allows.";
    case Error::allocation_failed: return "There is not enough memory to read the document.";
    }
    return "Unknown error.";
}
} // namespace arken::fmt::doc
