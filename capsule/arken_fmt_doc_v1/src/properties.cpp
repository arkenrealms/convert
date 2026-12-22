#include "detail.hpp"
#include <algorithm>
#include <type_traits>

namespace arken::fmt::doc::detail {
namespace {
template <class T> void Take(T& target, T value, T absent) {
    if (value != absent) target = value;
}
constexpr std::uint32_t pageBytes = 512;
// Prm0: the 7-bit index of the few single-byte properties that concern this reader.
std::uint32_t ShortProperty(std::uint32_t index) {
    switch (index) {
    case 0x0c: return 0x260a; // sprmPIlvl
    case 0x18: return 0x2416; // sprmPFInTable
    case 0x19: return 0x2417; // sprmPFTtp
    case 0x41: return 0x0800; // sprmCFRMarkDel
    case 0x53: return 0x2a33; // sprmCPlain
    case 0x55: return 0x0835; // sprmCFBold
    case 0x56: return 0x0836; // sprmCFItalic
    case 0x5c: return 0x083c; // sprmCFVanish
    case 0x75: return 0x0855; // sprmCFSpec
    default: return 0;
    }
}
}

void ParagraphChange::apply(const ParagraphChange& o) {
    Take(istd, o.istd, unset);
    Take(ilfo, o.ilfo, unset);
    Take(itap, o.itap, unset);
    Take<std::int16_t>(ilvl, o.ilvl, -1);
    Take<std::int16_t>(outline, o.outline, -1);
    Take<std::int16_t>(oldNumbering, o.oldNumbering, -1);
    Take<std::int8_t>(inTable, o.inTable, -1);
    Take<std::int8_t>(rowEnd, o.rowEnd, -1);
    Take<std::int8_t>(innerCell, o.innerCell, -1);
    Take<std::int8_t>(innerRowEnd, o.innerRowEnd, -1);
}
void CharacterChange::apply(const CharacterChange& o) {
    Take(istd, o.istd, -1);
    Take(font, o.font, -1);
    Take(symbolFont, o.symbolFont, -1);
    Take(symbol, o.symbol, -1);
    Take<std::int16_t>(bold, o.bold, -1);
    Take<std::int16_t>(italic, o.italic, -1);
    Take<std::int16_t>(hidden, o.hidden, -1);
    Take<std::int16_t>(deleted, o.deleted, -1);
    Take<std::int16_t>(special, o.special, -1);
}

void Formatting::charge(std::uint64_t bytes) {
    if (bytes > limits_.maximumPropertyBytes - work_) Fail(Error::work_limit);
    work_ += bytes;
}

void Formatting::interpret(Bytes b, Change& change, unsigned depth) {
    charge(b.size());
    auto& p = change.paragraph;
    auto& c = change.character;
    for (std::size_t at = 0; at + 2 <= b.size();) {
        const std::uint32_t code = U16(b, at);
        at += 2;
        // Operand size from the top three bits; 6 is length-prefixed.
        static constexpr std::uint8_t fixed[8] = {1, 1, 2, 4, 2, 2, 0, 3};
        std::uint64_t size = fixed[code >> 13], skip = 0;
        if ((code >> 13) == 6) {
            if (at >= b.size()) {
                ++stats_.anomalies;
                return;
            }
            size = U8(b, at);
            skip = 1;
            if (code == 0xd608) { // sprmTDefTable: 16-bit length that counts one byte too many
                if (at + 2 > b.size()) {
                    ++stats_.anomalies;
                    return;
                }
                size = U16(b, at);
                size = size ? size - 1 : 0;
                skip = 2;
            } else if (code == 0xc615 && size == 255) { // sprmPChgTabs: the length follows from its two counts
                const std::size_t deleted = at + 1;
                const std::size_t added = deleted < b.size() ? deleted + 1 + U8(b, deleted) * 4 : b.size();
                if (added >= b.size()) {
                    ++stats_.anomalies;
                    return;
                }
                size = added + 1 + U8(b, added) * 3 - deleted;
            }
        }
        if (!Inside(b, at + skip, size)) {
            ++stats_.anomalies;
            return;
        }
        const Bytes v = b.subspan(at + skip, size);
        at += static_cast<std::size_t>(skip + size);
        switch (code) {
        case 0x4600: p.istd = static_cast<std::int32_t>(U16(v, 0)); break;
        case 0x260a: p.ilvl = static_cast<std::int16_t>(U8(v, 0)); break;
        case 0x460b: p.ilfo = static_cast<std::int16_t>(U16(v, 0)); break;
        case 0x2640: p.outline = static_cast<std::int16_t>(U8(v, 0)); break;
        case 0x2416: p.inTable = U8(v, 0) ? 1 : 0; break;
        case 0x2417: p.rowEnd = U8(v, 0) ? 1 : 0; break;
        case 0x244b: p.innerCell = U8(v, 0) ? 1 : 0; break;
        case 0x244c: p.innerRowEnd = U8(v, 0) ? 1 : 0; break;
        case 0x6649: p.itap = static_cast<std::int32_t>(U32(v, 0) & 0x7fffffff); break;
        case 0xc63e: // sprmPAnld80: list record of documents that came from Word 6/95
            if (!v.empty()) p.oldNumbering = static_cast<std::int16_t>(U8(v, 0));
            break;
        case 0x6645:
        case 0x6646: { // the real property list is in the Data stream
            if (depth) {
                ++stats_.anomalies;
                break;
            }
            if (!streams_.dataRead) {
                streams_.dataRead = true;
                auto read = streams_.file->read("Data");
                if (read) streams_.data = std::move(read.bytes);
            }
            const Bytes data(streams_.data);
            const std::uint32_t where = U32(v, 0);
            if (!Inside(data, where, 2) || !Inside(data, std::uint64_t(where) + 2, U16(data, where))) {
                ++stats_.anomalies;
                break;
            }
            interpret(data.subspan(where + 2, U16(data, where)), change, 1);
            break;
        }
        case 0x0835: c.bold = static_cast<std::int16_t>(U8(v, 0)); break;
        case 0x0836: c.italic = static_cast<std::int16_t>(U8(v, 0)); break;
        case 0x083c: c.hidden = static_cast<std::int16_t>(U8(v, 0)); break;
        case 0x0800: c.deleted = static_cast<std::int16_t>(U8(v, 0)); break;
        case 0x0855: c.special = static_cast<std::int16_t>(U8(v, 0)); break;
        case 0x2a33: c.bold = c.italic = c.hidden = 0x80; break; // sprmCPlain
        case 0x4a30: c.istd = static_cast<std::int32_t>(U16(v, 0)); break;
        case 0x4a4f:
            if (c.font < 0) c.font = static_cast<std::int32_t>(U16(v, 0));
            break;
        case 0x4a51: c.font = static_cast<std::int32_t>(U16(v, 0)); break;
        case 0x6a09:
            c.symbolFont = static_cast<std::int32_t>(U16(v, 0));
            c.symbol = static_cast<std::int32_t>(U16(v, 2));
            break;
        default: break; // layout, colours, borders, ...
        }
    }
}

Change Formatting::pieceChange(std::uint32_t prm, const std::vector<Change>& lists) {
    if (prm & 1) {
        if ((prm >> 1) < lists.size()) return lists[prm >> 1];
        ++stats_.anomalies;
        return {};
    }
    Change change;
    if (const auto code = ShortProperty((prm >> 1) & 0x7f)) {
        const std::byte grpprl[3] = {std::byte(code & 0xff), std::byte(code >> 8), std::byte(prm >> 8)};
        interpret(grpprl, change);
    }
    return change;
}

Bytes Formatting::tableRegion(Region region, Error error) const {
    if (!Inside(streams_.table, region.offset, region.size)) Fail(error);
    return streams_.table.subspan(region.offset, region.size);
}

void Formatting::loadStyles(Region region) {
    if (!region.size) return;
    const Bytes b = tableRegion(region, Error::corrupt_styles);
    if (b.size() < 2) Fail(Error::corrupt_styles);
    const std::size_t header = U16(b, 0);
    if (header < 4 || !Inside(b, 2, header)) Fail(Error::corrupt_styles);
    const std::uint32_t count = U16(b, 2), baseBytes = U16(b, 4);
    if (count > 4095 || baseBytes < 10) Fail(Error::corrupt_styles);
    styles_.resize(count);
    std::size_t at = 2 + header;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!Inside(b, at, 2)) {
            if (at < b.size()) ++stats_.anomalies;
            break; // trailing empty slots are sometimes left out
        }
        const std::size_t size = U16(b, at);
        at += 2;
        if (!Inside(b, at, size)) { // seen at the end of real style sheets; paragraphs of the lost styles stay plain
            ++stats_.anomalies;
            break;
        }
        const Bytes s = b.subspan(at, size);
        at += size;
        if (!size) continue; // unused slot
        if (size < std::size_t(baseBytes) + 2) {
            ++stats_.anomalies;
            continue;
        }
        auto& style = styles_[i];
        style.used = true;
        style.sti = U16(s, 0) & 0x0fff;
        style.kind = U16(s, 2) & 15;
        style.base = U16(s, 2) >> 4;
        const std::uint32_t properties = U16(s, 4) & 15;
        std::size_t p = baseBytes + 2 + std::size_t(U16(s, baseBytes)) * 2 + 2; // name, then its terminator
        for (std::uint32_t k = 0; k < properties; ++k) {
            p += p & 1;
            if (!Inside(s, p, 2)) {
                if (p < s.size()) ++stats_.anomalies;
                break;
            }
            const std::size_t bytes = U16(s, p);
            p += 2;
            if (!Inside(s, p, bytes)) {
                ++stats_.anomalies;
                break;
            }
            Bytes list = s.subspan(p, bytes);
            p += bytes;
            // Order of the property lists: paragraph styles paragraph, character; table styles table, paragraph, character.
            const bool paragraph = (style.kind == 1 && k == 0) || (style.kind == 3 && k == 1) || (style.kind == 4 && k == 0);
            if (paragraph) {
                if (list.size() < 2) continue;
                list = list.subspan(2); // its own style index
            }
            Change change;
            interpret(list, change);
            if (paragraph) style.paragraph = change.paragraph;
            else if ((style.kind == 1 && k == 1) || (style.kind == 2 && k == 0)) style.character = change.character;
        }
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        auto& style = styles_[i];
        if (!style.used) continue;
        std::uint32_t chain[16] = {};
        std::size_t length = 0;
        for (std::uint32_t k = i; k < count && styles_[k].used && length < 16; k = styles_[k].base) chain[length++] = k;
        while (length--) {
            const auto& step = styles_[chain[length]];
            style.fullParagraph.apply(step.paragraph);
            if (step.sti >= 1 && step.sti <= 9) style.heading = step.sti;
            else if (step.sti == 62) style.heading = 1; // Title
            else if (step.paragraph.outline >= 0) style.heading = step.paragraph.outline < 9 ? std::uint32_t(step.paragraph.outline) + 1 : 0;
            const auto toggle = [](bool& value, std::int16_t change) {
                if (change == 0 || change == 1) value = change == 1;
                else if (change == 0x81) value = !value;
            };
            toggle(style.bold, step.character.bold);
            toggle(style.italic, step.character.italic);
            if (step.character.font >= 0) style.font = step.character.font;
        }
    }
}

template <class T, class F> void Formatting::loadPages(Region region, std::vector<FormattedRun<T>>& runs, F&& decode) {
    if (!region.size) return;
    const Bytes b = tableRegion(region, Error::corrupt_formatting);
    if (b.size() < 12 || (b.size() - 4) % 8) Fail(Error::corrupt_formatting);
    const std::size_t count = (b.size() - 4) / 8;
    constexpr bool paragraph = std::is_same_v<T, ParagraphChange>;
    constexpr std::size_t entryBytes = paragraph ? 13 : 1;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint64_t page = std::uint64_t(U32(b, (count + 1) * 4 + i * 4) & 0x3fffff) * pageBytes;
        if (!Inside(streams_.word, page, pageBytes)) Fail(Error::corrupt_formatting);
        charge(pageBytes);
        const Bytes f = streams_.word.subspan(static_cast<std::size_t>(page), pageBytes);
        const std::size_t n = U8(f, pageBytes - 1);
        if (!n || (n + 1) * 4 + n * entryBytes > pageBytes - 1) Fail(Error::corrupt_formatting);
        charge(n * sizeof(FormattedRun<T>));
        for (std::size_t k = 0; k < n; ++k) {
            FormattedRun<T> run;
            run.begin = U32(f, k * 4);
            run.end = U32(f, k * 4 + 4);
            if (run.end <= run.begin) {
                if (run.end < run.begin) ++stats_.anomalies;
                continue;
            }
            const std::size_t at = U8(f, (n + 1) * 4 + k * entryBytes) * 2;
            if (at) decode(f, at, run.change);
            runs.push_back(run);
        }
    }
    const auto before = [](const auto& x, const auto& y) { return x.begin < y.begin; };
    if (!std::is_sorted(runs.begin(), runs.end(), before)) std::stable_sort(runs.begin(), runs.end(), before);
}
void Formatting::loadParagraphPages(Region region) {
    loadPages(region, paragraphs_, [&](Bytes page, std::size_t at, ParagraphChange& change) {
        // Length in words: one byte counting from itself, or a zero byte and a second length byte.
        std::size_t size = U8(page, at) * 2;
        ++at;
        if (size) --size;
        else if (at < page.size()) size = U8(page, at++) * 2;
        if (size < 2 || !Inside(page, at, size)) {
            ++stats_.anomalies;
            return;
        }
        Change full;
        interpret(page.subspan(at + 2, size - 2), full);
        if (full.paragraph.istd == unset) full.paragraph.istd = static_cast<std::int32_t>(U16(page, at));
        change = full.paragraph;
    });
}
void Formatting::loadCharacterPages(Region region) {
    loadPages(region, characters_, [&](Bytes page, std::size_t at, CharacterChange& change) {
        const std::size_t size = U8(page, at);
        if (!Inside(page, at + 1, size)) {
            ++stats_.anomalies;
            return;
        }
        Change full;
        interpret(page.subspan(at + 1, size), full);
        change = full.character;
    });
}

std::size_t Formatting::level(Bytes b, std::size_t at, std::uint8_t& format) const {
    if (!Inside(b, at, 28)) return 0;
    format = static_cast<std::uint8_t>(U8(b, at + 4));
    at += 28 + std::size_t(U8(b, at + 24)) + U8(b, at + 25);
    if (!Inside(b, at, 2)) return 0;
    const std::size_t text = std::size_t(U16(b, at)) * 2;
    return Inside(b, at + 2, text) ? at + 2 + text : 0;
}
// Damaged list tables never lose text: lists they do not describe become bullet items.
void Formatting::loadLists(Region lists, Region overrides) {
    const Bytes t = streams_.table;
    if (lists.size >= 2 && Inside(t, lists.offset, lists.size)) {
        const Bytes b = t.subspan(lists.offset);
        const std::size_t count = U16(b, 0);
        std::size_t at = lists.size; // the levels follow the list headers, outside the declared size
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t header = 2 + i * 28;
            if (header + 28 > lists.size) {
                ++stats_.anomalies;
                break;
            }
            List list;
            const std::size_t levels = U8(b, header + 26) & 1 ? 1 : 9;
            for (std::size_t k = 0; k < levels && at; ++k) {
                std::uint8_t format = 0;
                at = level(b, at, format);
                if (at) list.formats.push_back(format);
            }
            if (!at) {
                ++stats_.anomalies;
                break;
            }
            lists_.emplace(static_cast<std::int32_t>(U32(b, header)), std::move(list));
        }
    } else if (lists.size) {
        ++stats_.anomalies;
    }
    if (!overrides.size) return;
    if (overrides.size < 4 || !Inside(t, overrides.offset, overrides.size)) {
        ++stats_.anomalies;
        return;
    }
    const Bytes b = t.subspan(overrides.offset, overrides.size);
    const std::size_t count = U32(b, 0);
    if (count > (b.size() - 4) / 16) {
        ++stats_.anomalies;
        return;
    }
    std::size_t at = 4 + count * 16;
    for (std::size_t i = 0; i < count; ++i) {
        Override entry;
        entry.list = static_cast<std::int32_t>(U32(b, 4 + i * 16));
        const std::size_t levels = U8(b, 4 + i * 16 + 12);
        if (at && Inside(b, at, 4)) {
            at += 4;
            for (std::size_t k = 0; k < levels && at; ++k) {
                if (!Inside(b, at, 8)) {
                    at = 0;
                    break;
                }
                const std::uint32_t flags = U32(b, at + 4);
                at += 8;
                if (flags & 0x20) {
                    std::uint8_t format = 0;
                    at = level(b, at, format);
                    if (at) entry.formats[flags & 15] = format;
                }
            }
            if (!at) ++stats_.anomalies;
        } else {
            at = 0;
        }
        overrides_.push_back(std::move(entry));
    }
}
std::optional<std::uint32_t> Formatting::numberFormat(std::int32_t ilfo, std::uint32_t level) const {
    if (ilfo < 1 || std::size_t(ilfo) > overrides_.size()) return std::nullopt;
    const auto& entry = overrides_[std::size_t(ilfo) - 1];
    if (const auto found = entry.formats.find(level); found != entry.formats.end()) return found->second;
    const auto list = lists_.find(entry.list);
    if (list == lists_.end() || list->second.formats.empty()) return std::nullopt;
    const auto& formats = list->second.formats;
    return level < formats.size() ? formats[level] : formats.back();
}

void Formatting::loadFonts(Region region) {
    if (region.size < 4 || !Inside(streams_.table, region.offset, region.size)) return;
    const Bytes b = streams_.table.subspan(region.offset, region.size);
    const std::size_t count = U16(b, 0);
    std::size_t at = 4;
    for (std::size_t i = 0; i < count && at < b.size(); ++i) {
        const std::size_t size = U8(b, at) + 1;
        std::string name;
        if (Inside(b, at, size)) {
            for (std::size_t p = at + 40; p + 2 <= at + size; p += 2) {
                const auto c = U16(b, p);
                if (!c) break;
                AppendUtf8(name, c >= 0xd800 && c < 0xe000 ? 0xfffd : c);
            }
        }
        fonts_.push_back(std::move(name));
        at += size;
    }
}
std::string_view Formatting::font(std::int32_t index) const {
    return index >= 0 && std::size_t(index) < fonts_.size() ? std::string_view(fonts_[std::size_t(index)]) : std::string_view();
}

void Formatting::loadSections(Region region, std::uint32_t characters) {
    if (!region.size) return;
    const Bytes b = tableRegion(region, Error::corrupt_formatting);
    if (b.size() < 20 || (b.size() - 4) % 16) Fail(Error::corrupt_formatting);
    const std::size_t count = (b.size() - 4) / 16;
    for (std::size_t i = 1; i < count; ++i) { // the first section has no break before it
        const std::uint32_t begin = U32(b, i * 4), sepx = U32(b, (count + 1) * 4 + i * 12 + 2);
        if (!begin || begin > characters || sepx == 0xffffffffu) continue;
        if (!Inside(streams_.word, sepx, 2)) {
            ++stats_.anomalies;
            continue;
        }
        const std::size_t size = U16(streams_.word, sepx);
        if (!Inside(streams_.word, std::uint64_t(sepx) + 2, size)) {
            ++stats_.anomalies;
            continue;
        }
        // Only sprmSBkc matters; walk the list with the generic operand sizes.
        const Bytes list = streams_.word.subspan(std::size_t(sepx) + 2, size);
        charge(size);
        static constexpr std::uint8_t fixed[8] = {1, 1, 2, 4, 2, 2, 0, 3};
        for (std::size_t at = 0; at + 3 <= list.size();) {
            const std::uint32_t code = U16(list, at);
            if (code == 0x3009) {
                if (U8(list, at + 2) == 0) continuous_.push_back(begin - 1);
                break;
            }
            at += 2 + ((code >> 13) == 6 ? 1 + U8(list, at + 2) : fixed[code >> 13]);
        }
    }
    std::sort(continuous_.begin(), continuous_.end());
}
bool Formatting::continuousBreak(std::uint32_t cp) const {
    return std::binary_search(continuous_.begin(), continuous_.end(), cp);
}

namespace {
template <class T> const FormattedRun<T>* Find(const std::vector<FormattedRun<T>>& runs, std::uint32_t offset) {
    auto it = std::upper_bound(runs.begin(), runs.end(), offset, [](std::uint32_t value, const auto& run) { return value < run.begin; });
    if (it == runs.begin()) return nullptr;
    --it;
    return offset < it->end ? &*it : nullptr;
}
}
const FormattedRun<ParagraphChange>* Formatting::paragraphAt(std::uint32_t offset) const { return Find(paragraphs_, offset); }
const FormattedRun<CharacterChange>* Formatting::characterAt(std::uint32_t offset) const { return Find(characters_, offset); }
const Style& Formatting::style(std::int32_t istd) const {
    static const Style none;
    return istd >= 0 && std::size_t(istd) < styles_.size() ? styles_[std::size_t(istd)] : none;
}
} // namespace arken::fmt::doc::detail
