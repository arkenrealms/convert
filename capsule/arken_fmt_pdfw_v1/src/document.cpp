#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::pdfw {
namespace {
using namespace detail;
namespace model = arken::document::v1;

enum class Kind : std::uint8_t { glyph, space, tab, newline, softHyphen };
enum class Break : std::uint8_t { none, after, never }; // may a line end after this character

// One character ready for layout. font: 0..11 standard, 12.. embedded.
struct Char {
    char32_t scalar = 0;
    std::uint32_t link = 0; // 1-based index into links_, 0 = none
    std::uint16_t code = 0, width = 0;
    std::uint8_t font = 0;
    Kind kind = Kind::glyph;
    bool oblique = false;
    Break lineBreak = Break::none;
};
using Text = std::vector<Char>;
struct Line { std::size_t begin = 0, end = 0; bool hyphen = false; };
struct Style { std::uint8_t family = helvetica0; bool bold = false, code = false, cell = false; };
constexpr std::uint8_t sansFont = standardFontCount, sansBoldFont = sansFont + 1, monoFont = sansFont + 2, fontCount = sansFont + 3;

bool In(char32_t c, char32_t first, char32_t last) { return c >= first && c <= last; }
bool Invisible(char32_t c) { // default-ignorable format characters: no visible mark of their own
    return In(c, 0x200B, 0x200F) || In(c, 0x202A, 0x202E) || In(c, 0x2060, 0x206F) || c == 0xFEFF || In(c, 0xFE00, 0xFE0F)
        || c == 0x034F || c == 0x061C || In(c, 0x180B, 0x180E) || In(c, 0xE0000, 0xE0FFF);
}
bool RightToLeft(char32_t c) {
    return In(c, 0x0590, 0x08FF) || In(c, 0xFB1D, 0xFDFF) || In(c, 0xFE70, 0xFEFE) || In(c, 0x10800, 0x10FFF) || In(c, 0x1E800, 0x1EFFF);
}
bool Complex(char32_t c) { // reordering, conjuncts or stacked marks need a shaping engine
    return In(c, 0x0900, 0x109F) || In(c, 0x1100, 0x11FF) || In(c, 0x1700, 0x18AF) || In(c, 0x1900, 0x1CFF) || In(c, 0xA800, 0xABFF)
        || In(c, 0xD7B0, 0xD7FF) || In(c, 0x11000, 0x11FFF);
}
bool Combining(char32_t c) {
    return In(c, 0x0300, 0x036F) || In(c, 0x0483, 0x0489) || In(c, 0x1AB0, 0x1AFF) || In(c, 0x1DC0, 0x1DFF) || In(c, 0x20D0, 0x20FF) || In(c, 0xFE20, 0xFE2F);
}
bool Ideographic(char32_t c) {
    return In(c, 0x2E80, 0x9FFF) || In(c, 0xA000, 0xA4CF) || In(c, 0xAC00, 0xD7A3) || In(c, 0xF900, 0xFAFF) || In(c, 0xFE30, 0xFE4F)
        || In(c, 0xFF00, 0xFFEF) || In(c, 0x1F300, 0x1FAFF) || In(c, 0x20000, 0x3FFFF);
}
bool ClosingMark(char32_t c) { // must not begin a line
    return c == 0x3001 || c == 0x3002 || c == 0xFF0C || c == 0xFF0E || c == 0xFF01 || c == 0xFF1F || c == 0xFF1A || c == 0xFF1B || c == 0xFF09
        || c == 0x300D || c == 0x300F || c == 0x3009 || c == 0x300B || c == 0x3011 || c == 0x3015 || c == 0x30FC || Combining(c);
}
bool Symbol(char32_t c) { return In(c, 0x2000, 0x2BFF) || In(c, 0xE000, 0xF8FF) || c >= 0x10000 || Ideographic(c); }
bool WordCharacter(char32_t c) { return In(c, 'a', 'z') || In(c, 'A', 'Z') || c >= 0xC0; }

// A link target that may become an action: http, https, mailto, ftp or tel, percent-encoded
// to printable ASCII. Empty when the target is anything else (relative, script, file, ...).
std::string SafeUri(std::string_view target) {
    while (!target.empty() && static_cast<unsigned char>(target.front()) <= 0x20) target.remove_prefix(1);
    while (!target.empty() && static_cast<unsigned char>(target.back()) <= 0x20) target.remove_suffix(1);
    if (target.size() > 2048) return {};
    const auto colon = target.find(':');
    if (colon == std::string_view::npos) return {};
    std::string scheme(target.substr(0, colon));
    for (auto& c : scheme)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (scheme != "http" && scheme != "https" && scheme != "mailto" && scheme != "ftp" && scheme != "tel") return {};
    if (target.size() == colon + 1) return {};
    std::string out;
    for (const char c : target) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || byte >= 0x7F || std::string_view("\"<>\\^`{|}").find(c) != std::string_view::npos) {
            out += '%';
            AppendHex(out, byte, 2);
        } else out += c;
    }
    return out;
}

class Layout {
public:
    Layout(const DocumentOptions& options, const Limits& limits, Statistics& statistics)
        : options_(options), limits_(limits), statistics_(statistics), file_(limits.maximumOutputBytes),
          sans_("DejaVuSans", DejaVuSans(), false, false), sansBold_("DejaVuSans-Bold", DejaVuSansBold(), false, true),
          mono_("DejaVuSansMono", DejaVuSansMono(), true, false) {
        page_ = Dimensions(options.pageSize);
        if (options.landscape) std::swap(page_.width, page_.height);
        size_ = Unit{options.fontSize} * 100;
        const Unit margin = Millimetres(options.marginMm);
        left_ = margin;
        width_ = page_.width - 2 * margin;
        top_ = page_.height - margin;
        bottom_ = options.pageNumbers ? std::max(margin, Millimetres(12)) : margin;
        const Unit least = std::max(72 * point, 4 * Leading(size_));
        if (width_ < least || top_ - bottom_ < least) Stop(Error::invalid_options);
        family_ = options.family == FontFamily::times ? times0 : options.family == FontFamily::courier ? courier0 : helvetica0;
        resources_ = file_.reserve();
    }
    std::vector<std::byte> run(const model::Document& document) {
        CheckBudgets(document);
        const model::Block* previous = nullptr;
        for (const auto& block : document.blocks) {
            links_.clear();
            if (block.kind != model::BlockKind::list_item) counters_.clear();
            add(block, previous);
            previous = &block;
        }
        if (!open_) openPage(); // an empty document is one blank page
        closePage();
        statistics_.pages = file_.pages();
        writeFonts();
        const auto outline = writeOutline();
        return file_.finish(options_.metadata, outline);
    }

private:
    static Unit Leading(Unit size) { return size * 1250; } // 1.25 em
    static Unit Em(Unit size, Unit thousandths) { return size * thousandths; }

    void CheckBudgets(const model::Document& document) const {
        std::uint64_t text = 0, items = 0;
        const auto runs = [&](const std::vector<model::Run>& list) {
            items += list.size();
            for (const auto& run : list) text += run.text.size();
            if (text > limits_.maximumTextBytes) Stop(Error::text_limit);
            if (items > limits_.maximumItems) Stop(Error::item_limit);
        };
        for (const auto& block : document.blocks) {
            ++items;
            if (block.kind == model::BlockKind::code_block) // a tab becomes up to four characters
                for (const auto& run : block.runs) text += 3 * static_cast<std::uint64_t>(std::count(run.text.begin(), run.text.end(), '\t'));
            runs(block.runs);
            for (const auto& row : block.rows) {
                if (row.size() > limits_.maximumColumns) Stop(Error::column_limit);
                items += 1 + row.size();
                for (const auto& cell : row) runs(cell);
            }
            if (items > limits_.maximumItems) Stop(Error::item_limit);
        }
    }

    // ---- characters ----
    Embedded& embedded(std::uint8_t font) { return font == monoFont ? mono_ : font == sansBoldFont ? sansBold_ : sans_; }
    static std::uint8_t fallback(std::uint8_t standard) {
        return standard >= courier0 ? monoFont : standard & 1 ? sansBoldFont : sansFont;
    }
    // Appends the runs' characters with fonts chosen. `count` is false when the same text is
    // shaped a second time, so the statistics stay exact.
    void shape(const std::vector<model::Run>& runs, const Style& style, bool count, Text& out) {
        const auto start = out.size();
        Statistics scratch;
        auto& tally = count ? statistics_ : scratch;
        std::size_t column = 0;
        const model::Run* linked = nullptr;
        std::uint32_t link = 0;
        bool afterReturn = false;
        for (const auto& run : runs) {
            Char prototype;
            if (style.code) prototype.font = courier0;
            else prototype.font = static_cast<std::uint8_t>(style.family + (style.bold || run.bold ? 1 : 0) + (run.italic ? 2 : 0));
            if (!style.code && !run.link.empty() && !run.text.empty()) {
                if (!linked || linked->link != run.link) {
                    linked = &run;
                    link = 0;
                    if (auto uri = SafeUri(run.link); !uri.empty()) {
                        links_.push_back(std::move(uri));
                        link = static_cast<std::uint32_t>(links_.size());
                        ++tally.links;
                    } else ++tally.linksDropped;
                }
                prototype.link = link;
            } else if (!run.text.empty()) linked = nullptr;
            const std::string_view text = run.text;
            for (std::size_t at = 0; at < text.size();) {
                bool bad = false;
                char32_t c = NextScalar(text, at, bad);
                if (bad) ++tally.invalidUtf8Replaced;
                Char next = prototype;
                const bool lineFeedOfPair = c == '\n' && afterReturn;
                afterReturn = c == '\r';
                if (lineFeedOfPair) continue;
                if (c == '\n' || c == '\r' || c == 0x0B || c == 0x0C || c == 0x85 || c == 0x2028 || c == 0x2029) {
                    next.kind = Kind::newline;
                    column = 0;
                } else if (c == '\t') {
                    next.kind = style.code || style.cell ? Kind::space : Kind::tab;
                    if (next.kind == Kind::space) {
                        next.scalar = ' ';
                        next.code = ' ';
                        next.width = StandardWidth(next.font, ' ');
                        for (std::size_t n = style.code ? 4 - column % 4 : 1; n > 0; --n) {
                            out.push_back(next);
                            ++column;
                        }
                        continue;
                    }
                } else if (c < 0x20 || In(c, 0x7F, 0x9F)) {
                    ++tally.controlCharactersDropped;
                    continue;
                } else if (Invisible(c)) {
                    ++tally.invisibleCharactersDropped;
                    if (c == 0x200B && out.size() > start) out.back().lineBreak = Break::after;
                    continue;
                } else if (c == 0xAD) {
                    if (style.code) { ++tally.invisibleCharactersDropped; continue; }
                    next.kind = Kind::softHyphen;
                } else if (c == ' ' || In(c, 0x2000, 0x200A) || c == 0x205F || c == 0x3000 || c == 0x1680) {
                    if (c != ' ') ++tally.spacesNormalized;
                    next.kind = Kind::space;
                    c = ' ';
                } else if (c == 0x202F) {
                    ++tally.spacesNormalized;
                    c = 0xA0;
                } else if (c == 0x2010 || c == 0x2011) {
                    ++tally.hyphensNormalized;
                    next.lineBreak = c == 0x2010 ? Break::after : Break::never; // U+2011 is the non-breaking hyphen
                    c = '-';
                }
                if (c >= 0xFB00 && c <= 0xFB04) { // Latin f-ligatures: plain letters keep the word in one font
                    ++tally.ligaturesExpanded;
                    constexpr std::string_view letters[] = {"ff", "fi", "fl", "ffi", "ffl"};
                    const auto expansion = letters[c - 0xFB00];
                    for (const char letter : expansion.substr(0, expansion.size() - 1)) {
                        next.scalar = static_cast<unsigned char>(letter);
                        next.oblique = run.italic && !style.code;
                        out.push_back(next);
                        ++column;
                    }
                    c = static_cast<unsigned char>(expansion.back());
                }
                if (RightToLeft(c)) ++tally.rightToLeftCharacters;
                else if (Complex(c)) ++tally.complexScriptCharacters;
                else if (Combining(c)) ++tally.combiningMarks;
                next.scalar = c;
                next.oblique = run.italic && !style.code;
                out.push_back(next);
                ++column;
            }
        }
        // Fonts: a word (or a whole code block) that needs the embedded font for a letter uses
        // it throughout; a lone symbol switches only itself.
        for (auto i = start; i < out.size();) {
            auto end = i + 1;
            if (style.code) end = out.size();
            else if (out[i].kind != Kind::glyph && out[i].kind != Kind::softHyphen) {
                if (out[i].kind == Kind::space) encode(out[i], false, tally);
                ++i;
                continue;
            } else while (end < out.size() && (out[end].kind == Kind::glyph || out[end].kind == Kind::softHyphen)) ++end;
            bool whole = false;
            for (auto k = i; k < end && !whole; ++k) {
                const auto& c = out[k];
                if (c.kind != Kind::glyph || WinAnsi(c.scalar)) continue;
                whole = (style.code || !Symbol(c.scalar)) && embedded(fallback(c.font)).has(c.scalar);
            }
            for (; i < end; ++i)
                if (out[i].kind == Kind::glyph || out[i].kind == Kind::space) encode(out[i], whole, tally);
        }
        for (auto i = start; i + 1 < out.size(); ++i) {
            const auto c = out[i].scalar, following = out[i + 1].scalar;
            if (out[i].kind != Kind::glyph || out[i + 1].kind != Kind::glyph) continue;
            if (c == '-' && i > start && WordCharacter(out[i - 1].scalar) && WordCharacter(following) && out[i].lineBreak != Break::never)
                out[i].lineBreak = Break::after;
            if (c == 0x2013 || c == 0x2014) out[i].lineBreak = Break::after;
            if ((Ideographic(c) || Ideographic(following)) && !ClosingMark(following)) out[i].lineBreak = Break::after;
        }
    }
    void encode(Char& c, bool preferEmbedded, Statistics& tally) {
        const auto ansi = WinAnsi(c.scalar);
        auto font = fallback(c.font);
        if (ansi && !(preferEmbedded && embedded(font).has(c.scalar))) {
            c.code = ansi;
            c.width = StandardWidth(c.font, ansi);
            c.oblique = false; // the standard italic face is already chosen
            usedStandard_[c.font] = true;
            return;
        }
        if (!embedded(font).has(c.scalar)) {
            // Each face holds characters the others lack (Mono: APL symbols, Bold: some styled letters).
            const std::uint8_t others[] = {sansFont, monoFont, sansBoldFont};
            const auto* other = std::find_if(std::begin(others), std::end(others), [&](std::uint8_t f) { return embedded(f).has(c.scalar); });
            if (other != std::end(others)) font = *other;
            else if (embedded(font).substitutes(c.scalar)) ++tally.lettersSubstituted;
            else ++tally.missingGlyphs;
        }
        c.font = font;
        const auto encoded = embedded(c.font).code(c.scalar);
        c.code = encoded.cid;
        c.width = encoded.width;
    }
    void shapePlain(std::string_view ascii, std::uint8_t font, Text& out) {
        for (const char ch : ascii) {
            Char c;
            c.scalar = static_cast<unsigned char>(ch);
            c.code = static_cast<unsigned char>(ch);
            c.font = font;
            c.width = StandardWidth(font, static_cast<std::uint8_t>(ch));
            out.push_back(c);
        }
        usedStandard_[font] = true;
    }

    // ---- lines ----
    static constexpr Unit tabStop = 36 * point;
    static Unit advance(const Char& c, Unit x, Unit size) {
        switch (c.kind) {
            case Kind::tab: return (x / tabStop + 1) * tabStop - x;
            case Kind::newline:
            case Kind::softHyphen: return 0;
            case Kind::glyph:
            case Kind::space: break;
        }
        return c.width * size;
    }
    // Greedy filling. A word wider than the line is broken between characters.
    std::vector<Line> wrap(const Text& text, Unit width, Unit size, bool byCharacter, std::uint64_t& broken) const {
        std::vector<Line> lines;
        std::size_t start = 0, candidate = 0;
        bool hyphen = false; // the candidate break shows a hyphen
        Unit x = 0;
        const Unit hyphenWidth = (family_ == courier0 ? 600 : 333) * size;
        // Every line takes one leading of some page, so more lines than this cannot be placed.
        const auto most = static_cast<std::uint64_t>((top_ - bottom_) / Leading(size) + 1) * limits_.maximumPages;
        const auto finish = [&](std::size_t end, std::size_t next, bool dash) {
            auto last = end;
            while (last > start && text[last - 1].kind != Kind::glyph) --last;
            if (lines.size() >= most) Stop(Error::page_limit);
            lines.push_back({start, last, dash});
            start = candidate = next;
            hyphen = false;
            x = 0;
        };
        for (std::size_t i = 0; i < text.size();) {
            const auto& c = text[i];
            if (c.kind == Kind::newline) {
                finish(i, i + 1, false);
                ++i;
                continue;
            }
            const Unit step = advance(c, x, size);
            if (c.kind == Kind::softHyphen) {
                if (x + hyphenWidth <= width && i > start) { candidate = i + 1; hyphen = true; }
                ++i;
                continue;
            }
            if ((c.kind == Kind::glyph || byCharacter) && x + step > width && i > start) {
                if (candidate > start && !byCharacter) finish(candidate, candidate, hyphen);
                else {
                    ++broken;
                    finish(i, i, false);
                }
                i = start;
                continue;
            }
            x += step;
            ++i;
            if (c.kind != Kind::glyph || c.lineBreak == Break::after) { candidate = i; hyphen = false; }
        }
        if (start < text.size()) finish(text.size(), text.size(), false);
        return lines;
    }
    static Unit measure(const Text& text, Unit size) {
        Unit x = 0;
        for (const auto& c : text) x += advance(c, x, size);
        return x;
    }

    // ---- pages ----
    void openPage() {
        if (file_.pages() >= limits_.maximumPages) Stop(Error::page_limit);
        pageId_ = file_.beginPage();
        y_ = top_;
        open_ = fresh_ = true;
        content_.clear();
        annotations_.clear();
        color_ = "";
    }
    void closePage() {
        if (options_.pageNumbers) {
            Text number;
            shapePlain(std::to_string(file_.pages()), family_, number);
            const Unit size = std::min<Unit>(size_, 900);
            drawLine(number, {0, number.size(), false}, (page_.width - measure(number, size)) / 2, bottom_ / 2, size, "0.35 g");
        }
        const int contents = file_.reserve();
        file_.stream(contents, "", content_);
        std::string entries = "/Resources " + std::to_string(resources_) + " 0 R /Contents " + std::to_string(contents) + " 0 R";
        if (!annotations_.empty()) {
            entries += " /Annots [";
            for (std::size_t i = 0; i < annotations_.size(); ++i) entries += (i ? " " : "") + std::to_string(annotations_[i]) + " 0 R";
            entries += "]";
        }
        file_.endPage(pageId_, page_, entries);
        open_ = false;
    }
    void nextPage() {
        if (open_) closePage();
        openPage();
    }
    // Makes sure `height` is available, starting a new page when the current one has content.
    void ensure(Unit height) {
        if (!open_) openPage();
        if (!fresh_ && y_ - height < bottom_) nextPage();
    }
    void space(Unit height) {
        if (open_ && !fresh_) y_ -= height;
    }
    void rectangle(Unit x, Unit y, Unit width, Unit height) {
        for (const auto value : {x, y, width, height}) {
            AppendLength(content_, value);
            content_ += ' ';
        }
        content_ += "re ";
    }

    // ---- drawing ----
    void drawLine(const Text& text, const Line& line, Unit x, Unit baseline, Unit size, std::string_view color) {
        Unit pen = x, linkStart = 0;
        std::uint32_t link = 0;
        const auto endLink = [&] {
            if (link) annotate(link, linkStart, pen, baseline, size);
            link = 0;
        };
        bool open = false;
        for (auto i = line.begin; i < line.end;) {
            const auto& first = text[i];
            if (first.link != link) {
                endLink();
                link = first.link;
                linkStart = pen;
            }
            if (first.kind != Kind::glyph && first.kind != Kind::space) {
                pen += advance(first, pen - x, size);
                ++i;
                continue;
            }
            auto end = i;
            const Unit from = pen;
            while (end < line.end && text[end].font == first.font && text[end].oblique == first.oblique && text[end].link == first.link
                   && (text[end].kind == Kind::glyph || text[end].kind == Kind::space)) {
                pen += text[end].width * size;
                ++end;
            }
            if (!open) content_ += "BT\n";
            open = true;
            show(text, i, end, from, baseline, size, first.link ? std::string_view("0.02 0.27 0.68 rg") : color);
            i = end;
        }
        endLink();
        if (line.hyphen && line.end > line.begin) {
            Text dash;
            shapePlain("-", text[line.end - 1].font < standardFontCount ? text[line.end - 1].font : family_, dash);
            if (!open) content_ += "BT\n";
            open = true;
            show(dash, 0, 1, pen, baseline, size, color);
        }
        if (open) content_ += "ET\n";
    }
    void show(const Text& text, std::size_t begin, std::size_t end, Unit x, Unit y, Unit size, std::string_view color) {
        if (color_ != color) {
            content_ += color;
            content_ += '\n';
            color_ = color;
        }
        const auto& first = text[begin];
        content_ += "/F" + std::to_string(first.font) + " ";
        AppendLength(content_, size * 1000);
        content_ += first.oblique ? " Tf 1 0 0.2126 1 " : " Tf 1 0 0 1 ";
        AppendLength(content_, x);
        content_ += ' ';
        AppendLength(content_, y);
        content_ += " Tm ";
        if (first.font < standardFontCount) {
            content_ += '(';
            for (auto i = begin; i < end; ++i) {
                const char c = static_cast<char>(text[i].code);
                if (c == '(' || c == ')' || c == '\\') content_ += '\\';
                content_ += c;
            }
            content_ += ") Tj\n";
        } else {
            content_ += '<';
            for (auto i = begin; i < end; ++i) AppendHex(content_, text[i].code, 4);
            content_ += "> Tj\n";
        }
    }
    void annotate(std::uint32_t link, Unit from, Unit to, Unit baseline, Unit size) {
        if (to <= from) return;
        std::string uri;
        for (const char c : links_[link - 1]) {
            if (c == '(' || c == ')') uri += '\\';
            uri += c;
        }
        std::string body = "<< /Type /Annot /Subtype /Link /Border [0 0 0] /F 4 /Rect [";
        AppendLength(body, from);
        body += ' ';
        AppendLength(body, baseline - Em(size, 220));
        body += ' ';
        AppendLength(body, to);
        body += ' ';
        AppendLength(body, baseline + Em(size, 800));
        body += "] /A << /S /URI /URI (" + uri + ") >> >>";
        const int id = file_.reserve();
        file_.object(id, body);
        annotations_.push_back(id);
    }
    // Draws one line at the cursor and moves down.
    void put(const Text& text, const Line& line, Unit x, Unit size, std::string_view color) {
        drawLine(text, line, x, y_ - Em(size, 950), size, color);
        y_ -= Leading(size);
        fresh_ = false;
    }

    // ---- blocks ----
    void add(const model::Block& block, const model::Block* previous) {
        using model::BlockKind;
        ++statistics_.blocks;
        const bool sameKind = previous && previous->kind == block.kind;
        const Unit gap = Em(size_, 600);
        if (block.kind == BlockKind::table) { table(block); return; }
        if (block.kind == BlockKind::thematic_break) {
            space(gap);
            const Unit height = Em(size_, 600);
            ensure(height);
            content_ += "q 0.6 G 0.75 w ";
            AppendLength(content_, left_);
            content_ += ' ';
            AppendLength(content_, y_ - height / 2);
            content_ += " m ";
            AppendLength(content_, left_ + width_);
            content_ += ' ';
            AppendLength(content_, y_ - height / 2);
            content_ += " l S Q\n";
            y_ -= height;
            fresh_ = false;
            return;
        }
        Text text;
        Style style;
        style.family = family_;
        style.bold = block.kind == BlockKind::heading;
        style.code = block.kind == BlockKind::code_block;
        shape(block.runs, style, true, text);
        // Counting happens before the emptiness test so list numbering matches the TXT writer.
        const std::size_t level = std::min<std::size_t>(block.level, 8);
        std::uint64_t number = 0;
        if (block.kind == BlockKind::list_item) {
            counters_.resize(level + 1, 0);
            number = block.ordered ? ++counters_[level] : counters_[level] = 0;
        }
        if (std::none_of(text.begin(), text.end(), [](const Char& c) { return c.kind == Kind::glyph; })) {
            ++statistics_.emptyBlocks;
            if (block.kind != BlockKind::list_item) return;
        }
        switch (block.kind) {
            case BlockKind::heading: heading(block, text); break;
            case BlockKind::list_item: listItem(block, text, level, number, sameKind); break;
            case BlockKind::block_quote: {
                const Unit indent = Em(size_, 1200);
                const auto lines = wrap(text, width_ - indent, size_, false, statistics_.wordsBroken);
                space(gap);
                bool joined = sameKind;
                for (const auto& line : lines) {
                    ensure(Leading(size_));
                    const Unit above = joined && !fresh_ ? gap : 0;
                    joined = false;
                    content_ += "q 0.75 g ";
                    rectangle(left_ + Em(size_, 200), y_ - Leading(size_), 2 * point, Leading(size_) + above);
                    content_ += "f Q\n";
                    put(text, line, left_ + indent, size_, "0.3 g");
                }
                break;
            }
            case BlockKind::code_block: {
                if (!block.language.empty()) ++statistics_.codeLanguagesDropped;
                const Unit size = std::max<Unit>(size_ * 9 / 10, 400), pad = Em(size, 500);
                const auto lines = wrap(text, width_ - 2 * pad, size, true, statistics_.codeLinesWrapped);
                space(gap);
                for (std::size_t i = 0; i < lines.size(); ++i) {
                    const bool first = i == 0, last = i + 1 == lines.size();
                    const Unit before = first ? pad / 2 : 0, after = last ? pad / 2 : 0, height = Leading(size) + before + after;
                    ensure(height);
                    content_ += "q 0.95 g ";
                    rectangle(left_, y_ - height, width_, height);
                    content_ += "f Q\n";
                    y_ -= before;
                    put(text, lines[i], left_ + pad, size, "0 g");
                    y_ -= after;
                }
                break;
            }
            case BlockKind::paragraph:
            case BlockKind::table:
            case BlockKind::thematic_break: {
                space(gap);
                for (const auto& line : wrap(text, width_, size_, false, statistics_.wordsBroken)) {
                    ensure(Leading(size_));
                    put(text, line, left_, size_, "0 g");
                }
                break;
            }
        }
    }
    void heading(const model::Block& block, const Text& text) {
        constexpr Unit scale[] = {200, 160, 130, 115, 100, 90};
        const auto level = std::clamp<std::size_t>(block.level, 1, 6);
        Unit size = size_ * scale[level - 1] / 100;
        size = std::min(size, std::max((top_ - bottom_) / 5000, size_)); // never dominate a small page
        const auto lines = wrap(text, width_, size, false, statistics_.wordsBroken);
        space(Em(size, 800));
        // Keep the heading together with the first two lines after it.
        const auto together = static_cast<Unit>(std::min<std::size_t>(lines.size(), 3));
        ensure(std::min(together * Leading(size) + 2 * Leading(size_) + Em(size_, 600), top_ - bottom_));
        std::string title;
        for (const auto& run : block.runs) {
            title += run.text;
            if (title.size() > 4096) break;
        }
        for (auto& c : title)
            if (static_cast<unsigned char>(c) < 0x20) c = ' ';
        std::size_t end = 0;
        for (int count = 0; end < title.size() && count < 250; ++count) {
            bool bad = false;
            (void)NextScalar(title, end, bad);
        }
        title.resize(end);
        bookmarks_.push_back({TextString(title), level, pageId_, y_});
        for (const auto& line : lines) {
            ensure(Leading(size));
            put(text, line, left_, size, "0 g");
        }
    }
    void listItem(const model::Block& block, const Text& text, std::size_t level, std::uint64_t number, bool continued) {
        Text marker;
        if (block.ordered) shapePlain(std::to_string(number) + ".", family_, marker);
        else {
            constexpr char bullets[] = {'\x95', '\x96', '\xB7'}; // bullet, en dash, middle dot in WinAnsi
            shapePlain(std::string_view(&bullets[level % 3], 1), family_, marker);
        }
        const Unit indent = std::min(static_cast<Unit>(level) * Em(size_, 1600), width_ / 2);
        const Unit hang = std::min(std::max(Em(size_, 1600), measure(marker, size_) + Em(size_, 500)), width_ / 4);
        const auto lines = wrap(text, width_ - indent - hang, size_, false, statistics_.wordsBroken);
        space(Em(size_, continued ? 150 : 600));
        ensure(Leading(size_));
        drawLine(marker, {0, marker.size(), false}, left_ + indent, y_ - Em(size_, 950), size_, "0 g");
        if (lines.empty()) y_ -= Leading(size_);
        fresh_ = false;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (i) ensure(Leading(size_));
            put(text, lines[i], left_ + indent + hang, size_, "0 g");
        }
    }

    // ---- tables ----
    void table(const model::Block& block) {
        std::size_t columns = 0;
        for (const auto& row : block.rows) columns = std::max(columns, row.size());
        if (!columns) { ++statistics_.emptyBlocks; return; }
        Style style;
        style.family = family_;
        style.cell = true;
        // Widths in 1/1000 em: the longest unbreakable piece and the longest line of each column.
        std::vector<Unit> narrow(columns, 0), wide(columns, 0);
        const Unit room = width_ / size_; // the content width in 1/1000 em at the document size
        Text text;
        for (const auto& row : block.rows) {
            links_.clear();
            for (std::size_t c = 0; c < row.size(); ++c) {
                text.clear();
                shape(row[c], style, true, text);
                Unit piece = 0, line = 0;
                for (const auto& ch : text) {
                    if (ch.kind == Kind::newline) piece = line = 0;
                    else if (ch.kind != Kind::softHyphen) {
                        piece = ch.kind == Kind::glyph ? piece + ch.width : 0;
                        line += ch.width;
                    }
                    narrow[c] = std::max(narrow[c], std::min(piece, room / 3));
                    wide[c] = std::max(wide[c], line);
                    if (ch.lineBreak == Break::after) piece = 0;
                }
            }
        }
        Unit size = size_, pad = 0, total = 0;
        for (const auto value : narrow) total += value;
        for (const Unit percent : {100, 90, 80, 70, 60}) {
            size = std::min(size_, std::max<Unit>(size_ * percent / 100, 500));
            pad = Em(size, 350);
            if (total * size + static_cast<Unit>(columns) * 2 * pad <= width_) break;
        }
        if (size != size_) ++statistics_.tablesShrunk;
        const auto perGroup = static_cast<std::size_t>(std::max<Unit>(1, width_ / (2 * pad + Em(size, 2500))));
        if (columns > perGroup) ++statistics_.tablesSplitByColumns;
        // Every column group repeats every row, at least one line high: refuse what cannot fit
        // before setting tens of thousands of pages.
        const auto rowsPerPage = static_cast<std::uint64_t>((top_ - bottom_) / (Leading(size) + pad) + 1);
        const std::uint64_t groups = (columns + perGroup - 1) / perGroup;
        if (groups * block.rows.size() / rowsPerPage > limits_.maximumPages) Stop(Error::page_limit);
        for (std::size_t first = 0; first < columns; first += perGroup) {
            const auto count = std::min(perGroup, columns - first);
            const auto widths = allocate(std::span(narrow).subspan(first, count), std::span(wide).subspan(first, count), size, pad);
            space(Em(size_, 600));
            for (const auto& row : block.rows) tableRow(row, first, widths, style, size, pad);
        }
    }
    // Column widths including padding: natural widths when they fit, otherwise the longest
    // words plus a share of the rest, otherwise a proportional squeeze.
    std::vector<Unit> allocate(std::span<const Unit> narrow, std::span<const Unit> wide, Unit size, Unit pad) const {
        const Unit room = width_ - static_cast<Unit>(narrow.size()) * 2 * pad, floor = Em(size, 1000);
        std::vector<Unit> least, most;
        Unit sumLeast = 0, sumMost = 0;
        for (std::size_t c = 0; c < narrow.size(); ++c) {
            // One unit of slack keeps a cell whose text is exactly as wide as the column on one line.
            least.push_back(std::max(narrow[c] * size + 1, floor));
            most.push_back(std::max(std::min(wide[c], width_ / size) * size + 1, least.back()));
            sumLeast += least.back();
            sumMost += most.back();
        }
        std::vector<Unit> out;
        for (std::size_t c = 0; c < least.size(); ++c) {
            Unit width = most[c];
            if (sumMost > room) {
                // Each factor is below 1.5e9 units, so the products stay below 2^63.
                if (sumLeast <= room) width = least[c] + (room - sumLeast) * (most[c] - least[c]) / (sumMost - sumLeast);
                else {
                    const Unit spare = room - static_cast<Unit>(least.size()) * floor;
                    width = floor + (spare > 0 ? spare * (least[c] - floor) / (sumLeast - static_cast<Unit>(least.size()) * floor) : 0);
                }
            }
            out.push_back(width + 2 * pad);
        }
        return out;
    }
    void tableRow(const model::Row& row, std::size_t firstColumn, const std::vector<Unit>& widths, const Style& style, Unit size, Unit pad) {
        links_.clear();
        std::vector<Text> texts(widths.size());
        std::vector<std::vector<Line>> lines(widths.size());
        std::size_t rowLines = 1;
        for (std::size_t c = 0; c < widths.size() && firstColumn + c < row.size(); ++c) {
            shape(row[firstColumn + c], style, false, texts[c]);
            lines[c] = wrap(texts[c], widths[c] - 2 * pad, size, false, statistics_.wordsBroken);
            rowLines = std::max(rowLines, lines[c].size());
        }
        const Unit leading = Leading(size);
        for (std::size_t done = 0; done < rowLines;) {
            if (!open_) openPage();
            const Unit need = static_cast<Unit>(rowLines - done) * leading + pad;
            // A row moves to the next page whole unless it is taller than a page.
            if (!fresh_ && need > y_ - bottom_ && (need <= top_ - bottom_ || y_ - bottom_ < 3 * leading + pad)) nextPage();
            const auto fit = static_cast<std::size_t>(std::max<Unit>(1, (y_ - bottom_ - pad) / leading));
            const auto part = std::min(fit, rowLines - done);
            const Unit height = static_cast<Unit>(part) * leading + pad;
            content_ += "q 0.55 G 0.5 w ";
            Unit x = left_;
            for (const auto width : widths) {
                rectangle(x, y_ - height, width, height);
                x += width;
            }
            content_ += "S Q\n";
            x = left_;
            for (std::size_t c = 0; c < widths.size(); ++c) {
                for (auto k = done; k < std::min(done + part, lines[c].size()); ++k)
                    drawLine(texts[c], lines[c][k], x + pad, y_ - pad / 2 - static_cast<Unit>(k - done) * leading - Em(size, 950), size, "0 g");
                x += widths[c];
            }
            y_ -= height;
            fresh_ = false;
            done += part;
        }
    }

    // ---- document objects ----
    void writeFonts() {
        std::string fonts;
        const auto add = [&](std::uint8_t font, int id) { fonts += " /F" + std::to_string(font) + " " + std::to_string(id) + " 0 R"; };
        for (std::uint8_t font = 0; font < standardFontCount; ++font) {
            if (!usedStandard_[font]) continue;
            const int id = file_.reserve();
            file_.object(id, "<< /Type /Font /Subtype /Type1 /BaseFont /" + std::string(StandardFontName(font)) + " /Encoding /WinAnsiEncoding >>");
            add(font, id);
            ++statistics_.standardFonts;
        }
        for (const auto font : {sansFont, sansBoldFont, monoFont}) {
            auto& face = embedded(font);
            if (!face.used()) continue;
            const int id = file_.reserve();
            face.write(file_, id);
            add(font, id);
            ++statistics_.embeddedFonts;
            statistics_.embeddedCharacters += face.characters();
        }
        file_.object(resources_, "<< /Font <<" + fonts + " >> >>");
    }
    // Bookmarks from the headings, nested by level; deeper levels start collapsed.
    std::string writeOutline() {
        const auto count = bookmarks_.size();
        statistics_.bookmarks = count;
        if (!count) return {};
        constexpr std::size_t none = ~std::size_t{0};
        struct Node { std::size_t parent = ~std::size_t{0}, previous = ~std::size_t{0}, next = ~std::size_t{0}, first = ~std::size_t{0}, last = ~std::size_t{0}, children = 0; int id = 0; };
        std::vector<Node> nodes(count + 1); // the last one is the root
        std::vector<std::size_t> path;
        const auto root = count;
        nodes[root].id = file_.reserve();
        for (std::size_t i = 0; i < count; ++i) {
            nodes[i].id = file_.reserve();
            while (!path.empty() && bookmarks_[path.back()].level >= bookmarks_[i].level) path.pop_back();
            auto& parent = nodes[path.empty() ? root : path.back()];
            nodes[i].parent = path.empty() ? root : path.back();
            nodes[i].previous = parent.last;
            if (parent.last != none) nodes[parent.last].next = i;
            else parent.first = i;
            parent.last = i;
            ++parent.children;
            path.push_back(i);
        }
        const auto link = [&](std::string& body, std::string_view key, std::size_t node) {
            if (node == none) return;
            body += " /" + std::string(key) + " " + std::to_string(nodes[node].id) + " 0 R";
        };
        for (std::size_t i = 0; i < count; ++i) {
            const auto& node = nodes[i];
            std::string body = "<< /Title " + bookmarks_[i].title;
            link(body, "Parent", node.parent);
            link(body, "Prev", node.previous);
            link(body, "Next", node.next);
            link(body, "First", node.first);
            link(body, "Last", node.last);
            if (node.children) body += " /Count -" + std::to_string(node.children);
            body += " /Dest [" + std::to_string(bookmarks_[i].page) + " 0 R /XYZ 0 ";
            AppendLength(body, bookmarks_[i].y);
            file_.object(node.id, body + " null] >>");
        }
        std::string body = "<< /Type /Outlines";
        link(body, "First", nodes[root].first);
        link(body, "Last", nodes[root].last);
        file_.object(nodes[root].id, body + " /Count " + std::to_string(nodes[root].children) + " >>");
        return "/Outlines " + std::to_string(nodes[root].id) + " 0 R";
    }

    struct Bookmark { std::string title; std::size_t level; int page; Unit y; };
    const DocumentOptions& options_;
    const Limits& limits_;
    Statistics& statistics_;
    File file_;
    Embedded sans_, sansBold_, mono_;
    Size page_{};
    Unit size_ = 0, left_ = 0, width_ = 0, top_ = 0, bottom_ = 0, y_ = 0;
    std::uint8_t family_ = helvetica0;
    std::array<bool, standardFontCount> usedStandard_{};
    std::vector<std::string> links_;
    std::vector<std::uint64_t> counters_;
    std::vector<Bookmark> bookmarks_;
    std::vector<int> annotations_;
    std::string content_;
    std::string_view color_; // always one of the literals passed to show()
    int resources_ = 0, pageId_ = 0;
    bool open_ = false, fresh_ = false;
};
}
Result WriteDocument(const model::Document& document, const DocumentOptions& options, const Limits& limits) noexcept {
    Result result;
    try {
        if (options.fontSize < 6 || options.fontSize > 72 || options.marginMm > 100 || options.pageSize == PageSize::image) Stop(Error::invalid_options);
        CheckMetadata(options.metadata);
        Layout layout(options, limits, result.statistics);
        result.bytes = layout.run(document);
    } catch (const Abort& stop) {
        result = {};
        result.error = stop.error;
    } catch (...) {
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}
} // namespace arken::fmt::pdfw
