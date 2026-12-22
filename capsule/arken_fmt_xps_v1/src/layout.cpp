#include "detail.hpp"
#include <algorithm>
#include <cmath>

// Reading order from positions (see NOTES.md, "Reading order"). tests/xps_reference.py is an
// independent implementation of the same rule; keep the constants equal.
namespace arken::fmt::xps::detail {
namespace {
using arken::document::v1::Run;
constexpr double baselineTolerance = 0.6;   // of the smaller font size: one line
constexpr double scriptTolerance = 0.45;    // of the larger font size, for super- and subscripts at least half as large
constexpr double wordGap = 0.15;            // of the smaller font size: a space
constexpr double overlapGap = 0.5;          // backwards by more than this: unrelated text, a space
constexpr double columnGap = 2.0;           // of the larger font size: a tab
constexpr double paragraphSpacing = 1.8;    // baseline distance over font size
constexpr double spacingGrowth = 1.3;       // over the paragraph's first baseline distance
constexpr double sizeChange = 1.25;         // font size ratio between lines
constexpr double duplicateOffset = 0.15;    // of the font size: over-printed copies

struct Item {
    GlyphRun run;
    double start = 0, end = 0, base = 0;
};
struct Line {
    std::vector<Item*> items;
    double base = 0, size = 0;
};
double SameLine(double a, double b) {
    const double low = std::min(a, b), high = std::max(a, b);
    return high <= 2 * low ? std::max(baselineTolerance * low, scriptTolerance * high) : baselineTolerance * low;
}
char32_t FirstCharacter(std::string_view s) { char32_t c = 0; (void)DecodeUtf8(s, 0, c); return c; }
char32_t LastCharacter(std::string_view s) {
    char32_t c = 0;
    if (s.empty()) return 0;
    auto p = s.size() - 1;
    while (p && (static_cast<unsigned char>(s[p]) & 0xc0) == 0x80) --p;
    (void)DecodeUtf8(s, p, c);
    return c;
}
bool Space(char32_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0xa0 || c == 0x3000; }
bool Blank(std::string_view s) {
    char32_t c = 0;
    for (std::size_t p = 0; p < s.size(); p += DecodeUtf8(s, p, c)) {
        (void)DecodeUtf8(s, p, c);
        if (!Space(c)) return false;
    }
    return true;
}
bool Unspaced(char32_t c) { // scripts written without spaces between words
    return (c >= 0x2e80 && c <= 0x9fff) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff00 && c <= 0xffef) || (c >= 0x20000 && c <= 0x3ffff);
}
bool Bullet(char32_t c) {
    return c == 0x2022 || c == 0x2023 || c == 0x25aa || c == 0x25a0 || c == 0x25cf || c == 0x25cb || c == 0x25e6 || c == 0xb7 || c == 0xf0b7 || c == 0xf0a7;
}
// "1. ", "12) ", "a) ": a numbered item starts its own paragraph.
bool Numbered(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size() && i < 3 && s[i] >= '0' && s[i] <= '9') ++i;
    if (i > 2) return false;
    const bool letter = i == 0 && !s.empty() && ((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z'));
    if (letter) i = 1;
    return i > 0 && i + 1 < s.size() && (s[i] == ')' || (s[i] == '.' && !letter)) && (s[i + 1] == ' ' || s[i + 1] == '\t');
}
std::uint64_t Characters(std::string_view s) {
    std::uint64_t n = 0;
    for (const char c : s) n += (static_cast<unsigned char>(c) & 0xc0) != 0x80;
    return n;
}

class Builder {
public:
    Builder(Session& session, const std::vector<std::string>& links) : session_(session), links_(links) {}
    void text(const GlyphRun& run) {
        const std::string_view link = run.link >= 0 ? std::string_view(links_[static_cast<std::size_t>(run.link)]) : std::string_view();
        if (runs.empty() || runs.back().link != link || runs.back().bold != run.bold || runs.back().italic != run.italic) {
            // Every run carries its own copy of the target.
            if (link.size() > session_.textLeft) Fail(Error::text_limit);
            session_.textLeft -= link.size();
            Run next;
            next.link = std::string(link);
            next.bold = run.bold;
            next.italic = run.italic;
            runs.push_back(std::move(next));
        }
        runs.back().text += run.text;
    }
    // A separator belongs to the run before it, unless that run is a link the next one leaves.
    void separator(char c, const GlyphRun& next) {
        if (runs.empty()) return;
        const bool leaves = !runs.back().link.empty() && (next.link < 0 || links_[static_cast<std::size_t>(next.link)] != runs.back().link);
        if (leaves) runs.emplace_back();
        runs.back().text.push_back(c);
    }
    std::vector<Run> runs;

private:
    Session& session_;
    const std::vector<std::string>& links_;
};

void Trim(std::vector<Run>& runs) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!runs.empty()) {
        auto& t = runs.back().text;
        while (!t.empty() && blank(t.back())) t.pop_back();
        if (!t.empty()) break;
        runs.pop_back();
    }
    std::size_t first = 0;
    for (; first < runs.size(); ++first) {
        auto& t = runs[first].text;
        std::size_t n = 0;
        while (n < t.size() && blank(t[n])) ++n;
        t.erase(0, n);
        if (!t.empty()) break;
    }
    runs.erase(runs.begin(), runs.begin() + static_cast<std::ptrdiff_t>(first));
}

// Visual (left to right) to logical order: the line's direction is that of most of its
// characters; groups of the other direction keep their own order.
void Reorder(std::vector<Item*>& items, bool& rightToLeft) {
    std::uint64_t left = 0, right = 0;
    for (const auto* item : items) (item->run.rightToLeft ? right : left) += Characters(item->run.text);
    rightToLeft = right > left;
    if (!right) return;
    if (rightToLeft) std::reverse(items.begin(), items.end());
    for (std::size_t i = 0; i < items.size();) {
        auto j = i;
        while (j < items.size() && items[j]->run.rightToLeft != rightToLeft) ++j;
        std::reverse(items.begin() + static_cast<std::ptrdiff_t>(i), items.begin() + static_cast<std::ptrdiff_t>(j));
        i = j + 1;
    }
}
}

std::vector<LaidParagraph> LayOut(Session& session, Page&& page) {
    std::vector<LaidParagraph> out;
    // One flow per rotation (whole degrees): upright text first, then by first appearance.
    std::vector<int> angles;
    std::vector<std::vector<Item>> flows;
    angles.push_back(0);
    flows.emplace_back();
    constexpr double pi = 3.14159265358979323846;
    for (auto& run : page.runs) {
        int angle = 0;
        if (run.dy != 0 || run.dx < 0) {
            angle = static_cast<int>(std::lround(std::atan2(run.dy, run.dx) * 180 / pi));
            angle = (angle + 360) % 360;
        }
        std::size_t flow = 0;
        while (flow < angles.size() && angles[flow] != angle) ++flow; // at most 360
        if (flow == angles.size()) {
            angles.push_back(angle);
            flows.emplace_back();
        }
        if (angle) ++session.counts.rotatedRuns;
        const double u = angle == 90 ? 0 : angle == 270 ? 0 : angle == 180 ? -1 : angle ? std::cos(angle * pi / 180) : 1;
        const double v = angle == 90 ? 1 : angle == 270 ? -1 : angle == 180 ? 0 : angle ? std::sin(angle * pi / 180) : 0;
        Item item;
        const double origin = run.x * u + run.y * v;
        item.base = run.y * u - run.x * v;
        item.start = run.rightToLeft ? origin - run.width : origin;
        item.end = run.rightToLeft ? origin : origin + run.width;
        item.run = std::move(run);
        flows[flow].push_back(std::move(item));
    }
    for (std::size_t f = 0; f < flows.size(); ++f) {
        auto& flow = flows[f];
        std::stable_sort(flow.begin(), flow.end(), [](const Item& a, const Item& b) { return a.base < b.base; });
        std::vector<Line> lines;
        for (auto& item : flow) {
            if (lines.empty() || item.base - lines.back().base > SameLine(item.run.size, lines.back().size)) {
                lines.emplace_back();
                lines.back().base = item.base;
                lines.back().size = item.run.size;
            } else if (item.run.size > lines.back().size) {
                lines.back().base = item.base;
                lines.back().size = item.run.size;
            }
            lines.back().items.push_back(&item);
        }
        LaidParagraph paragraph;
        Builder builder(session, page.links);
        std::map<std::int64_t, std::uint64_t> sizes; // characters per size in half units
        double previousBase = 0, previousSize = 0, previousStart = 0, beforeStart = 0, firstSpacing = 0;
        bool previousColumns = false;
        const auto finish = [&] {
            Trim(builder.runs);
            if (!builder.runs.empty()) {
                paragraph.runs = std::move(builder.runs);
                std::uint64_t most = 0;
                for (const auto& [size, characters] : sizes)
                    if (characters >= most) { most = characters; paragraph.size = double(size) / 2; }
                out.push_back(std::move(paragraph));
            }
            paragraph = {};
            builder.runs.clear();
            sizes.clear();
        };
        for (auto& line : lines) {
            auto& items = line.items;
            std::stable_sort(items.begin(), items.end(), [](const Item* a, const Item* b) { return a->start < b->start; });
            // Over-printed copies (shadows, fake bold) of the same text.
            std::vector<Item*> kept;
            for (auto* item : items) {
                bool duplicate = false;
                for (std::size_t back = 0; back < 8 && back < kept.size() && !duplicate; ++back) {
                    const auto* other = kept[kept.size() - 1 - back];
                    const double near = duplicateOffset * std::min(item->run.size, other->run.size);
                    duplicate = std::fabs(item->start - other->start) <= near && std::fabs(item->base - other->base) <= near && item->run.text == other->run.text;
                }
                if (duplicate) ++session.counts.duplicateRuns;
                else kept.push_back(item);
            }
            bool blank = true;
            for (const auto* item : kept) blank = blank && Blank(item->run.text);
            if (blank) continue;
            double lineStart = 0;
            for (const auto* item : kept)
                if (!Blank(item->run.text)) { lineStart = item->start; break; }
            bool rightToLeft = false;
            Reorder(kept, rightToLeft);
            // Separators within the line.
            std::vector<char> gaps(kept.size(), 0);
            bool columns = false;
            for (std::size_t i = 1; i < kept.size(); ++i) {
                const auto& a = *kept[i - 1];
                const auto& b = *kept[i];
                const double gap = std::max(a.start, b.start) == b.start ? b.start - a.end : a.start - b.end;
                const double low = std::min(a.run.size, b.run.size), high = std::max(a.run.size, b.run.size);
                if (gap > columnGap * high) { gaps[i] = '\t'; columns = true; }
                else if ((gap > wordGap * low || gap < -overlapGap * high) && !Space(LastCharacter(a.run.text)) && !Space(FirstCharacter(b.run.text))) gaps[i] = ' ';
            }
            const auto first = FirstCharacter(kept.front()->run.text);
            std::string head; // enough of the line to recognise an item number split over runs
            for (std::size_t i = 0; i < kept.size() && head.size() < 5; ++i) {
                if (gaps[i]) head.push_back(gaps[i]);
                head.append(kept[i]->run.text, 0, 5);
            }
            bool fresh = paragraph.lines == 0;
            const double spacing = line.base - previousBase;
            if (!fresh) {
                const double high = std::max(line.size, previousSize), low = std::min(line.size, previousSize);
                fresh = spacing > paragraphSpacing * high || high > sizeChange * low || Bullet(first) || Numbered(head)
                    || (paragraph.lines >= 2 && spacing > spacingGrowth * firstSpacing)
                    || (paragraph.lines >= 2 && !rightToLeft && lineStart - previousStart > line.size && std::fabs(previousStart - beforeStart) < 0.2 * line.size);
            }
            if (fresh) finish();
            else {
                if (paragraph.lines == 1) firstSpacing = spacing;
                const auto last = builder.runs.empty() ? U' ' : LastCharacter(builder.runs.back().text);
                if (columns || previousColumns) builder.separator('\n', kept.front()->run);
                else if (!Space(last) && !Space(first) && !(Unspaced(last) && Unspaced(first))) builder.separator(' ', kept.front()->run);
            }
            for (std::size_t i = 0; i < kept.size(); ++i) {
                const auto& run = kept[i]->run;
                if (gaps[i]) builder.separator(gaps[i], run);
                builder.text(run);
                const auto characters = Characters(run.text);
                paragraph.characters += characters;
                sizes[static_cast<std::int64_t>(std::llround(std::min(run.size, 1e9) * 2))] += characters;
            }
            ++paragraph.lines;
            beforeStart = previousStart;
            previousBase = line.base;
            previousSize = line.size;
            previousStart = lineStart;
            previousColumns = columns;
        }
        finish();
    }
    return out;
}
} // namespace arken::fmt::xps::detail
