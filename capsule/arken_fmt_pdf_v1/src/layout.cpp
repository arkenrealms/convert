#include "layout.hpp"
#include "arken_fmt_pdf_v1/object.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>

// Reading-order reconstruction. Glyphs are grouped by writing direction and rotated so text
// runs along u and lines stack along v. Glyphs -> words (gaps) -> fragments (words on one
// baseline without a column-sized gap) -> regions (recursive whitespace cuts, columns only
// where both sides hold prose) -> rows -> paragraphs.
namespace arken::fmt::pdf::detail {
namespace {
constexpr double kAbove = 0.75, kBelow = 0.25; // line box around the baseline, in glyph sizes
constexpr double kPi = 3.14159265358979323846;

char32_t FirstScalar(std::string_view s) {
    if (s.empty()) return 0;
    const auto b = [&](std::size_t i) { return i < s.size() ? static_cast<unsigned char>(s[i]) : 0u; };
    if (b(0) < 0x80) return b(0);
    if (b(0) < 0xe0) return (b(0) & 31) << 6 | (b(1) & 63);
    if (b(0) < 0xf0) return (b(0) & 15) << 12 | (b(1) & 63) << 6 | (b(2) & 63);
    return (b(0) & 7) << 18 | (b(1) & 63) << 12 | (b(2) & 63) << 6 | (b(3) & 63);
}
std::size_t LastStart(std::string_view s) {
    std::size_t i = s.size();
    while (i > 0 && (static_cast<unsigned char>(s[--i]) & 0xc0) == 0x80) {}
    return i;
}
char32_t LastScalar(std::string_view s) { return s.empty() ? 0 : FirstScalar(s.substr(LastStart(s))); }
std::size_t Scalars(std::string_view s) {
    return static_cast<std::size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xc0) != 0x80; }));
}
bool IsRtl(char32_t c) { return (c >= 0x590 && c < 0x900) || (c >= 0xfb1d && c < 0xfe00) || (c >= 0xfe70 && c < 0xff00); }
bool IsArabicDigit(char32_t c) { return (c >= 0x660 && c < 0x66a) || (c >= 0x6f0 && c < 0x6fa); }
bool IsCjk(char32_t c) { return (c >= 0x2e80 && c < 0x3130) || (c >= 0x3190 && c < 0xa000) || (c >= 0xf900 && c < 0xfb00) || (c >= 0xff00 && c < 0xffa0) || (c >= 0x20000 && c < 0x40000); }
bool IsLower(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 0xdf && c < 0x100 && c != 0xf7); }
bool IsLetter(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c != 0xd7 && c != 0xf7 && !(c >= 0x2000 && c < 0x2e80) && c != 0xfffd); }
bool IsBullet(char32_t c) { return c == 0x2022 || c == 0x25e6 || c == 0x25aa || c == 0x25cf || c == 0x25cb || c == 0x25a0 || c == 0x2023 || c == 0x2043 || c == 0xb7 || c == 0xf0b7 || c == 0xf0a7; }
int Direction(char32_t c) { // 1 right to left, 0 left to right, -1 neutral
    if (IsArabicDigit(c) || (c >= '0' && c <= '9')) return 0;
    if (IsRtl(c)) return 1;
    return IsLetter(c) ? 0 : -1;
}
struct Word {
    double u0 = 0, u1 = 0, v = 0, size = 0;
    std::uint32_t begin = 0, end = 0; // positions in the group's glyph list
    std::uint32_t root = 0;
    std::int32_t link = -1;
    bool dropped = false;
};
double Overlap(double v1, double s1, double v2, double s2) {
    const double top = std::max(v1 - kAbove * s1, v2 - kAbove * s2), bottom = std::min(v1 + kBelow * s1, v2 + kBelow * s2);
    return (bottom - top) / std::max(1e-9, std::min(s1, s2));
}
template <class T> double Median(std::vector<T>& values, double fallback) {
    if (values.empty()) return fallback;
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}
}

struct Layout::Unit { std::string_view text; std::int32_t link; bool bold, italic; };
struct Layout::Fragment {
    double u0 = 0, u1 = 0, v = 0, size = 0;
    double firstWidth = 0; // first word in reading direction
    std::size_t characters = 0;
    bool rtl = false;
    std::vector<arken::document::v1::Run> runs;
    [[nodiscard]] double top() const { return v - kAbove * size; }
    [[nodiscard]] double bottom() const { return v + kBelow * size; }
};

void Layout::page(const PageText& text) {
    if (options_.pageBreaks && !paragraphs_.empty()) pendingBreak_ = true;
    std::map<int, std::vector<std::uint32_t>> groups;
    for (std::uint32_t i = 0; i < text.glyphs.size(); ++i) {
        const auto& g = text.glyphs[i];
        int key = static_cast<int>(std::lround(std::atan2(static_cast<double>(g.uy), static_cast<double>(g.ux)) * 180 / kPi / 5));
        key = (key + 72) % 72;
        if (g.vertical) key += 100;
        groups[key].push_back(i);
    }
    for (auto& [key, glyphs] : groups) group(text, glyphs); // upright text (key 0) first
}
void Layout::group(const PageText& page, std::vector<std::uint32_t>& list) {
    const auto& glyphs = page.glyphs;
    double c = static_cast<double>(glyphs[list[0]].ux), s = static_cast<double>(glyphs[list[0]].uy);
    if (std::fabs(s) < 0.045) { c = c < 0 ? -1 : 1; s = 0; }
    else if (std::fabs(c) < 0.045) { s = s < 0 ? -1 : 1; c = 0; }
    const auto textOf = [&](std::uint32_t position) {
        const auto& g = glyphs[list[position]];
        return std::string_view(page.text).substr(g.textAt, g.textSize);
    };

    // Words, in content order.
    std::vector<Word> words;
    for (std::uint32_t i = 0; i < list.size(); ++i) {
        const auto& g = glyphs[list[i]];
        const double size = static_cast<double>(g.size);
        const double start = g.x * c + g.y * s, stop = (g.x + g.dx) * c + (g.y + g.dy) * s;
        const double u0 = std::min(start, stop), u1 = std::max(start, stop);
        const double v = -g.x * s + g.y * c + (g.vertical ? kBelow * size : 0);
        sizes_[static_cast<int>(std::lround(std::min(size, 10000.0) * 2))] += Scalars(textOf(i));
        if (!words.empty()) {
            auto& w = words.back();
            const double gap = u0 - w.u1, reference = std::max(size, w.size);
            if (!glyphs[list[i - 1]].spaceAfter && std::fabs(v - w.v) < 0.12 * reference && size < 1.2 * w.size && w.size < 1.2 * size
                && gap < 0.1 * reference && gap > -0.35 * reference && u1 >= w.u1 - 0.05 * reference) {
                w.u1 = std::max(w.u1, u1);
                w.end = i + 1;
                continue;
            }
        }
        Word w;
        w.u0 = u0; w.u1 = u1; w.v = v; w.size = size; w.begin = i; w.end = i + 1;
        words.push_back(w);
    }
    if (!page.links.empty()) {
        // Links by horizontal band of the page; a band holds at most 64.
        double low = page.links[0].y0, high = low;
        for (const auto& link : page.links) { low = std::min(low, link.y0); high = std::max(high, link.y1); }
        const double band = std::max(1e-6, (high - low) / 256);
        const auto bandOf = [&](double y) { return static_cast<std::size_t>(std::clamp((y - low) / band, 0.0, 255.0)); };
        std::vector<std::vector<std::int32_t>> bands(256);
        for (std::size_t i = 0; i < page.links.size(); ++i)
            for (auto b = bandOf(page.links[i].y0); b <= bandOf(page.links[i].y1); ++b)
                if (bands[b].size() < 64) bands[b].push_back(static_cast<std::int32_t>(i));
        for (auto& w : words) {
            const double u = (w.u0 + w.u1) / 2, v = w.v - 0.25 * w.size, x = u * c - v * s, y = u * s + v * c;
            if (y < low || y > high) continue;
            for (const auto i : bands[bandOf(y)]) {
                const auto& link = page.links[static_cast<std::size_t>(i)];
                if (x >= link.x0 && x <= link.x1 && y >= link.y0 && y <= link.y1) { w.link = i; break; }
            }
        }
    }

    // Fragments: link every word to the nearest word before it on the same baseline.
    std::stable_sort(words.begin(), words.end(), [](const Word& a, const Word& b) { return a.u0 < b.u0; });
    std::vector<double> sizes;
    sizes.reserve(words.size());
    for (const auto& w : words) sizes.push_back(w.size);
    const double rowHeight = std::max(0.01, Median(sizes, 10));
    const auto sameText = [&](const Word& a, const Word& b) {
        if (a.end - a.begin != b.end - b.begin) return false;
        for (std::uint32_t i = 0; i < a.end - a.begin; ++i)
            if (textOf(a.begin + i) != textOf(b.begin + i)) return false;
        return true;
    };
    std::unordered_map<std::int64_t, std::vector<std::uint32_t>> rows;
    for (std::uint32_t i = 0; i < words.size(); ++i) {
        auto& w = words[i];
        w.root = i;
        const auto first = static_cast<std::int64_t>(std::floor((w.v - kAbove * w.size) / rowHeight));
        const auto last = static_cast<std::int64_t>(std::floor((w.v + kBelow * w.size) / rowHeight));
        const auto step = std::max<std::int64_t>(1, (last - first + 7) / 8);
        double best = -1e300;
        std::uint32_t chosen = i;
        for (auto r = first; r <= last && !w.dropped; r += step) {
            const auto it = rows.find(r);
            if (it == rows.end()) continue;
            const auto& candidates = it->second;
            for (std::size_t k = candidates.size(), seen = 0; k > 0 && seen < 32; ++seen) {
                const auto index = candidates[--k];
                const auto& p = words[index];
                if (Overlap(p.v, p.size, w.v, w.size) < 0.5) continue;
                const double reference = std::max(p.size, w.size);
                if (std::fabs(p.u0 - w.u0) < 0.2 * reference && std::fabs(p.v - w.v) < 0.2 * reference && sameText(p, w)) {
                    w.dropped = true; // struck twice (imitated bold or a shadow)
                    statistics_.duplicateGlyphs += w.end - w.begin;
                    if (glyphs[list[w.end - 1]].spaceAfter && glyphs[list[p.end - 1]].spaceAfter == false) words[index].u1 = std::max(p.u1, w.u1);
                    break;
                }
                const double gap = w.u0 - p.u1;
                if (gap > 1.2 * reference || gap < -1.0 * reference || p.u1 <= best) continue;
                best = p.u1;
                chosen = index;
            }
        }
        if (w.dropped) continue;
        w.root = words[chosen].root;
        for (auto r = first; r <= last; r += step) rows[r].push_back(i);
    }
    rows.clear();
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> members;
    for (std::uint32_t i = 0; i < words.size(); ++i)
        if (!words[i].dropped) members[words[i].root].push_back(i);
    std::vector<Fragment> fragments;
    fragments.reserve(members.size());
    std::vector<Unit> units;
    std::uint64_t linkBytes = 0; // every run carries its own copy of the link
    for (std::uint32_t root = 0; root < words.size(); ++root) {
        const auto it = members.find(root);
        if (it == members.end()) continue;
        const auto& own = it->second;
        Fragment f;
        f.u0 = words[own[0]].u0;
        f.u1 = words[own[0]].u1;
        double weight = -1;
        units.clear();
        std::size_t rtl = 0, ltr = 0;
        const Word* previous = nullptr;
        // Text letterspaced through TJ: single glyphs whose usual gap is clearly below a space.
        double wordGap = 0.1;
        if (own.size() >= 5) {
            std::vector<double> gaps;
            std::size_t single = 0;
            for (std::size_t k = 0; k < own.size(); ++k) {
                const auto& w = words[own[k]];
                single += w.end - w.begin == 1 && IsLetter(FirstScalar(textOf(w.begin)));
                if (k == 0) continue;
                const auto& p = words[own[k - 1]];
                if (!glyphs[list[p.end - 1]].spaceAfter) gaps.push_back((w.u0 - p.u1) / std::max(w.size, p.size));
            }
            if (gaps.size() >= 4 && single * 5 >= own.size() * 4) {
                const auto low = gaps.begin() + static_cast<std::ptrdiff_t>(gaps.size() / 4);
                std::nth_element(gaps.begin(), low, gaps.end());
                if (*low > 0.1 && *low < 0.2) wordGap = *low + 0.1;
            }
        }
        for (const auto index : own) {
            const auto& w = words[index];
            f.u1 = std::max(f.u1, w.u1);
            const double own_ = w.size * (w.u1 - w.u0 + 0.01 * w.size);
            if (own_ > weight) { weight = own_; f.v = w.v; f.size = w.size; }
            if (previous && (glyphs[list[previous->end - 1]].spaceAfter || glyphs[list[w.begin]].spaceBefore || w.u0 - previous->u1 > wordGap * std::max(w.size, previous->size)))
                units.push_back({" ", previous->link == w.link ? w.link : -1, false, false});
            for (auto i = w.begin; i < w.end; ++i) {
                const auto& g = glyphs[list[i]];
                units.push_back({textOf(i), w.link, g.bold, g.italic});
                const int direction = Direction(FirstScalar(textOf(i)));
                if (direction == 1) ++rtl;
                else if (direction == 0) ++ltr;
                if (g.spaceAfter && i + 1 < w.end) units.push_back({" ", w.link, g.bold, g.italic});
            }
            previous = &w;
        }
        f.firstWidth = words[own[0]].u1 - words[own[0]].u0;
        if (rtl) {
            // Glyphs are in visual order. Split into directional runs, neutrals joining equal
            // neighbours or the base direction, and restore logical order.
            f.rtl = rtl >= ltr;
            if (f.rtl) f.firstWidth = words[own.back()].u1 - words[own.back()].u0;
            const int base = f.rtl ? 1 : 0;
            std::vector<int> direction(units.size());
            for (std::size_t i = 0; i < units.size(); ++i) direction[i] = Direction(FirstScalar(units[i].text));
            for (std::size_t i = 0; i < units.size();) {
                if (direction[i] >= 0) { ++i; continue; }
                std::size_t j = i;
                while (j < units.size() && direction[j] < 0) ++j;
                const int left = i ? direction[i - 1] : base, right = j < units.size() ? direction[j] : base;
                for (; i < j; ++i) direction[i] = left == right ? left : base;
            }
            std::vector<Unit> logical;
            logical.reserve(units.size());
            std::vector<std::pair<std::size_t, std::size_t>> runs;
            for (std::size_t i = 0; i < units.size();) {
                std::size_t j = i;
                while (j < units.size() && direction[j] == direction[i]) ++j;
                runs.emplace_back(i, j);
                i = j;
            }
            if (f.rtl) std::reverse(runs.begin(), runs.end());
            for (const auto& [from, to] : runs) {
                if (direction[from] == 1) for (auto i = to; i > from; --i) logical.push_back(units[i - 1]);
                else logical.insert(logical.end(), units.begin() + static_cast<std::ptrdiff_t>(from), units.begin() + static_cast<std::ptrdiff_t>(to));
            }
            units.swap(logical);
        }
        const Unit* last = nullptr;
        for (const auto& unit : units) {
            const bool sameStyle = last && last->link == unit.link && ((last->bold == unit.bold && last->italic == unit.italic) || (unit.text == " " && last->link == unit.link));
            if (!sameStyle) {
                arken::document::v1::Run run;
                run.bold = unit.bold;
                run.italic = unit.italic;
                if (unit.link >= 0) {
                    const auto& target = page.links[static_cast<std::size_t>(unit.link)].target;
                    linkBytes += target.size();
                    if (linkBytes > limits_.maximumTextBytes) Fail(Error::text_limit);
                    run.link = target;
                }
                f.runs.push_back(std::move(run));
                last = &unit;
            }
            f.runs.back().text += unit.text;
            f.characters += Scalars(unit.text);
        }
        fragments.push_back(std::move(f));
    }

    // Regions.
    struct Region { std::size_t begin, end; unsigned depth; std::uint32_t flow; };
    std::vector<Fragment*> order;
    order.reserve(fragments.size());
    for (auto& f : fragments) order.push_back(&f);
    std::vector<Region> stack{{0, order.size(), 0, 0}};
    std::uint32_t flows = 0, flow = 0;
    std::vector<Fragment*> pending;
    const auto flush = [&] {
        if (pending.empty()) return;
        std::stable_sort(pending.begin(), pending.end(), [](const Fragment* a, const Fragment* b) { return a->v < b->v; });
        std::vector<std::vector<Fragment*>> lines;
        double left = pending[0]->u0, right = pending[0]->u1;
        for (auto* f : pending) {
            left = std::min(left, f->u0);
            right = std::max(right, f->u1);
            if (!lines.empty() && Overlap(lines.back()[0]->v, lines.back()[0]->size, f->v, f->size) > 0.5) lines.back().push_back(f);
            else lines.push_back({f});
        }
        for (auto& line : lines) {
            std::stable_sort(line.begin(), line.end(), [](const Fragment* a, const Fragment* b) { return a->u0 < b->u0; });
            if (std::count_if(line.begin(), line.end(), [](const Fragment* f) { return f->rtl; }) * 2 > static_cast<std::ptrdiff_t>(line.size()))
                std::reverse(line.begin(), line.end());
        }
        emit(lines, left, right);
        pending.clear();
    };
    while (!stack.empty()) {
        const auto region = stack.back();
        stack.pop_back();
        const auto begin = order.begin() + static_cast<std::ptrdiff_t>(region.begin), end = order.begin() + static_cast<std::ptrdiff_t>(region.end);
        const std::size_t count = region.end - region.begin;
        bool cut = false;
        if (count > 1 && region.depth < 40) {
            sizes.clear();
            for (auto it = begin; it != end; ++it) sizes.push_back((*it)->size);
            const double size = Median(sizes, 10);
            if (count >= 6) {
                std::stable_sort(begin, end, [](const Fragment* a, const Fragment* b) { return a->u0 < b->u0; });
                std::vector<std::size_t> characters(count + 1, 0);
                for (std::size_t i = 0; i < count; ++i) characters[i + 1] = characters[i] + (*(begin + static_cast<std::ptrdiff_t>(i)))->characters;
                double reach = (*begin)->u1, widest = 0.8 * size;
                std::size_t at = 0;
                for (std::size_t i = 1; i < count; ++i) {
                    const auto* f = *(begin + static_cast<std::ptrdiff_t>(i));
                    const double gap = f->u0 - reach;
                    // Prose on both sides: at least three pieces averaging a dozen characters.
                    if (gap > widest && i >= 3 && count - i >= 3 && characters[i] >= 12 * i && characters[count] - characters[i] >= 12 * (count - i)) {
                        widest = gap;
                        at = i;
                    }
                    reach = std::max(reach, f->u1);
                }
                if (at) {
                    Region first{region.begin, region.begin + at, region.depth + 1, ++flows};
                    Region second{region.begin + at, region.end, region.depth + 1, ++flows};
                    std::size_t rightToLeft = 0;
                    for (auto it = begin; it != end; ++it) rightToLeft += (*it)->rtl;
                    if (rightToLeft * 2 > count) std::swap(first, second);
                    stack.push_back(second);
                    stack.push_back(first);
                    cut = true;
                }
            }
            if (!cut) {
                std::stable_sort(begin, end, [](const Fragment* a, const Fragment* b) { return a->top() < b->top(); });
                double reach = (*begin)->bottom(), largest = 0;
                std::vector<double> gaps(count, 0);
                for (std::size_t i = 1; i < count; ++i) {
                    const auto* f = *(begin + static_cast<std::ptrdiff_t>(i));
                    gaps[i] = f->top() - reach;
                    largest = std::max(largest, gaps[i]);
                    reach = std::max(reach, f->bottom());
                }
                if (largest > 0.25 * size) {
                    std::size_t stop = region.end;
                    for (std::size_t i = count; i-- > 1;)
                        if (gaps[i] >= 0.9 * largest) {
                            stack.push_back({region.begin + i, stop, region.depth + 1, region.flow});
                            stop = region.begin + i;
                        }
                    stack.push_back({region.begin, stop, region.depth + 1, region.flow});
                    cut = true;
                }
            }
        }
        if (cut) continue;
        if (region.flow != flow) { flush(); flow = region.flow; }
        pending.insert(pending.end(), begin, end);
    }
    flush();
}

void Layout::emit(std::vector<std::vector<Fragment*>>& rows, double, double) {
    struct Row { double u0, u1, v, size, first; bool multiple, rtl, bullet, leader; std::size_t characters; };
    std::vector<Row> lines;
    lines.reserve(rows.size());
    for (const auto& row : rows) {
        Row line{row[0]->u0, row[0]->u1, row[0]->v, row[0]->size, row[0]->firstWidth, row.size() > 1, row[0]->rtl,
                 IsBullet(FirstScalar(row[0]->runs[0].text)), false, 0};
        double widest = 0;
        for (const auto* f : row) {
            line.u0 = std::min(line.u0, f->u0);
            line.u1 = std::max(line.u1, f->u1);
            line.characters += f->characters;
            for (const auto& run : f->runs) // a table of contents entry ends its line
                line.leader = line.leader || run.text.find("....") != std::string::npos || run.text.find(". . . .") != std::string::npos;
            if (f->u1 - f->u0 > widest) { widest = f->u1 - f->u0; line.v = f->v; line.size = f->size; }
        }
        lines.push_back(line);
    }
    std::vector<double> steps;
    for (std::size_t i = 1; i < lines.size(); ++i) steps.push_back(lines[i].v - lines[i - 1].v);
    const double typical = Median(steps, 0);

    const auto append = [&](Paragraph& paragraph, const std::string& text, bool bold, bool italic, const std::string& link) {
        if (text.empty()) return;
        textBytes_ += text.size();
        if (paragraph.runs.empty() || paragraph.runs.back().bold != bold || paragraph.runs.back().italic != italic || paragraph.runs.back().link != link) {
            arken::document::v1::Run run;
            run.bold = bold;
            run.italic = italic;
            run.link = link;
            textBytes_ += link.size() + 32;
            paragraph.runs.push_back(std::move(run));
        }
        if (textBytes_ > limits_.maximumTextBytes) Fail(Error::text_limit);
        paragraph.runs.back().text += text;
    };
    bool firstOfParagraph = true;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& line = lines[i];
        bool start = i == 0, hardBreak = false;
        if (!start) {
            const auto& before = lines[i - 1];
            const double step = line.v - before.v, size = std::max(line.size, before.size);
            // Would the first word of this line have fitted on the previous one?
            double left = before.u0, right = before.u1;
            for (std::size_t k = i > 8 ? i - 8 : 0; k < std::min(lines.size(), i + 8); ++k)
                if (std::fabs(lines[k].size - before.size) < 0.15 * before.size) { left = std::min(left, lines[k].u0); right = std::max(right, lines[k].u1); }
            const double room = before.rtl ? before.u0 - left : right - before.u1;
            const bool brief = room > line.first + 0.35 * size;
            const double indent = before.rtl ? before.u1 - line.u1 : line.u0 - before.u0;
            if (line.size > 1.15 * before.size || before.size > 1.15 * line.size) start = true;
            else if (step > 2.6 * size || step > 1.3 * std::min(typical, 2 * size) + 0.05 * size) start = true;
            else if (line.bullet) start = true;
            else if (indent > 0.8 * size && !line.multiple && !before.multiple) {
                const bool returns = i + 1 < lines.size() && std::fabs(before.rtl ? lines[i + 1].u1 - before.u1 : lines[i + 1].u0 - before.u0) < 0.4 * size;
                start = !firstOfParagraph && (brief || returns);
                hardBreak = brief;
            } else if (indent < -0.8 * size && !firstOfParagraph && !line.multiple && !before.multiple) start = true;
            else hardBreak = brief;
            hardBreak = hardBreak || line.multiple || before.multiple || before.leader;
        }
        if (start) {
            breaks_ += pendingBreak_;
            if (paragraphs_.size() + breaks_ >= limits_.maximumBlocks) Fail(Error::text_limit);
            paragraphs_.emplace_back();
            paragraphs_.back().size = line.size;
            paragraphs_.back().breakBefore = pendingBreak_;
            pendingBreak_ = false;
            firstOfParagraph = true;
        } else {
            firstOfParagraph = false;
        }
        auto& paragraph = paragraphs_.back();
        if (!start) {
            auto& tail = paragraph.runs.back();
            const auto next = FirstScalar(rows[i][0]->runs[0].text);
            const auto last = LastScalar(tail.text);
            const bool hyphen = last == '-' || last == 0x2010 || last == 0xad;
            const auto beforeHyphen = hyphen ? LastScalar(std::string_view(tail.text).substr(0, LastStart(tail.text))) : 0;
            if (!line.multiple && !lines[i - 1].multiple && hyphen && (IsLower(beforeHyphen) || last == 0xad) && IsLower(next)) {
                tail.text.resize(LastStart(tail.text));
                ++statistics_.hyphensJoined;
            } else if (hardBreak) tail.text += '\n';
            else if (!(IsCjk(last) && IsCjk(next))) tail.text += ' ';
        }
        ++paragraph.lines;
        paragraph.characters += line.characters;
        for (std::size_t k = 0; k < rows[i].size(); ++k) {
            if (k) paragraph.runs.back().text += '\t';
            for (const auto& run : rows[i][k]->runs) append(paragraph, run.text, run.bold, run.italic, run.link);
        }
    }
}

arken::document::v1::Document Layout::finish() {
    arken::document::v1::Document document;
    int body = 0;
    std::uint64_t most = 0;
    for (const auto& [size, count] : sizes_)
        if (count > most) { most = count; body = size; }
    for (auto& paragraph : paragraphs_) {
        if (paragraph.breakBefore) {
            arken::document::v1::Block separator;
            separator.kind = arken::document::v1::BlockKind::thematic_break;
            document.blocks.push_back(std::move(separator));
        }
        arken::document::v1::Block block;
        const double ratio = body ? paragraph.size * 2 / body : 1;
        if (options_.detectHeadings && ratio >= 1.15 && paragraph.characters <= 200 && paragraph.lines <= 4) {
            const bool letters = std::any_of(paragraph.runs.begin(), paragraph.runs.end(), [](const auto& run) {
                for (std::size_t i = 0; i < run.text.size(); ++i)
                    if ((static_cast<unsigned char>(run.text[i]) & 0xc0) != 0x80 && IsLetter(FirstScalar(std::string_view(run.text).substr(i)))) return true;
                return false;
            });
            if (letters) {
                block.kind = arken::document::v1::BlockKind::heading;
                block.level = ratio >= 1.8 ? 1 : ratio >= 1.4 ? 2 : 3;
                for (auto& run : paragraph.runs) std::replace_if(run.text.begin(), run.text.end(), [](char ch) { return ch == '\n' || ch == '\t'; }, ' ');
                ++statistics_.headings;
            }
        }
        if (block.kind == arken::document::v1::BlockKind::paragraph) ++statistics_.paragraphs;
        block.runs = std::move(paragraph.runs);
        document.blocks.push_back(std::move(block));
    }
    paragraphs_.clear();
    return document;
}
} // namespace arken::fmt::pdf::detail
