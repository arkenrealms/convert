#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Writes small Word 97 binary documents for the registry samples and the tests. It is not a
// product encoder: it covers exactly the structures the reader has to be tested against.
namespace arken::fmt::doc::builder {
using Buffer = std::vector<std::byte>;
inline void Put(Buffer& out, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out.push_back(std::byte(i < 8 ? (value >> (8 * i)) & 0xff : 0));
}
inline void Set(Buffer& out, std::size_t at, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out[at + i] = std::byte((value >> (8 * i)) & 0xff);
}
inline void Join(Buffer& out, const Buffer& more) { out.insert(out.end(), more.begin(), more.end()); }
// One property record; `value` is written with the operand size that the code implies.
inline Buffer Sprm(std::uint32_t code, std::uint64_t value) {
    constexpr unsigned size[8] = {1, 1, 2, 4, 2, 2, 1, 3};
    Buffer out;
    Put(out, code, 2);
    Put(out, value, size[code >> 13]);
    return out;
}
inline Buffer operator+(Buffer left, const Buffer& right) {
    Join(left, right);
    return left;
}

struct Span { std::size_t begin, size; Buffer properties; };
struct Paragraph {
    std::u16string text; // with its mark
    std::uint32_t style = 0;
    Buffer properties;
    std::vector<Span> spans; // character formatting, in order, not overlapping
};
struct StyleSpec {
    std::uint32_t sti = 0x0ffe, kind = 1, base = 0x0fff;
    Buffer paragraph, character;
    bool used = true;
};
struct Section { std::uint32_t begin; std::uint32_t breakKind; };
struct Spec {
    std::vector<Paragraph> paragraphs;
    std::u16string otherStories; // stored after the main text
    std::uint32_t storyLengths[7] = {}; // footnote, header, macro, annotation, endnote, text box, header text box
    std::vector<StyleSpec> styles{{0, 1, 0x0fff, {}, {}, true}};
    std::vector<Section> sections;
    std::vector<std::vector<std::uint8_t>> lists;          // number formats per level (1 or 9 levels)
    std::vector<std::u16string> fonts{u"Times New Roman"};
    std::size_t pieceCharacters = 0; // 0: one piece; otherwise pieces of this size in reverse file order
    bool wideOnly = false, writePieces = true;
    std::uint32_t piecePrm = 0;     // Prm of every piece
    std::vector<Buffer> pieceProperties;
    std::uint32_t magic = 0xa5ec, version = 0xc1, flags = 0x1000;
    bool firstTable = false; // 0Table instead of 1Table
    Buffer data;             // "Data" stream
    std::vector<std::pair<std::string, Buffer>> extraStreams;
};

// Version 3 compound file with every stream in ordinary sectors (padded to the 4096-byte cutoff).
inline Buffer CompoundFile(std::vector<std::pair<std::string, Buffer>> streams) {
    constexpr std::uint32_t end = 0xfffffffeu, none = 0xffffffffu;
    const std::size_t directorySectors = (streams.size() + 1 + 3) / 4;
    std::size_t sectors = directorySectors;
    for (auto& stream : streams) {
        if (stream.second.size() < 4096) stream.second.resize(4096);
        sectors += (stream.second.size() + 511) / 512;
    }
    std::size_t fatSectors = 1;
    while (fatSectors * 128 < sectors + fatSectors) ++fatSectors;
    std::vector<std::uint32_t> fat(fatSectors * 128, none);
    for (std::size_t i = 0; i < fatSectors; ++i) fat[i] = 0xfffffffdu;
    Buffer out(512 * (1 + fatSectors + sectors));
    Set(out, 0, 0xe11ab1a1e011cfd0ull, 8);
    Set(out, 24, 0x3e, 2);
    Set(out, 26, 3, 2);
    Set(out, 28, 0xfffe, 2);
    Set(out, 30, 9, 2);
    Set(out, 32, 6, 2);
    Set(out, 44, fatSectors, 4);
    Set(out, 48, fatSectors, 4);
    Set(out, 56, 4096, 4);
    Set(out, 60, end, 4);
    Set(out, 68, end, 4);
    for (std::size_t i = 0; i < 109; ++i) Set(out, 76 + i * 4, i < fatSectors ? i : none, 4);
    std::size_t next = fatSectors;
    const auto chain = [&](std::size_t count) {
        const auto first = next;
        for (std::size_t i = 0; i < count; ++i, ++next) fat[next] = i + 1 < count ? static_cast<std::uint32_t>(next + 1) : end;
        return first;
    };
    const std::size_t directory = 512 * (1 + chain(directorySectors));
    const auto entry = [&](std::size_t id, std::string_view name, unsigned type, std::uint32_t right, std::uint32_t child, std::size_t start, std::size_t size) {
        const std::size_t at = directory + id * 128;
        for (std::size_t i = 0; i < name.size(); ++i) Set(out, at + i * 2, static_cast<unsigned char>(name[i]), 2);
        Set(out, at + 64, (name.size() + 1) * 2, 2);
        Set(out, at + 66, type, 1);
        Set(out, at + 67, 1, 1);
        Set(out, at + 68, none, 4);
        Set(out, at + 72, right, 4);
        Set(out, at + 76, child, 4);
        Set(out, at + 116, start, 4);
        Set(out, at + 120, size, 4);
    };
    entry(0, "Root Entry", 5, none, streams.empty() ? none : 1, end, 0);
    for (std::size_t i = 0; i < streams.size(); ++i) {
        const auto& bytes = streams[i].second;
        const auto first = chain((bytes.size() + 511) / 512);
        entry(i + 1, streams[i].first, 2, i + 1 < streams.size() ? static_cast<std::uint32_t>(i + 2) : none, none, first, bytes.size());
        std::copy(bytes.begin(), bytes.end(), out.begin() + static_cast<std::ptrdiff_t>(512 * (1 + first)));
    }
    for (std::size_t id = streams.size() + 1; id < directorySectors * 4; ++id) {
        Set(out, directory + id * 128 + 68, none, 4);
        Set(out, directory + id * 128 + 72, none, 4);
        Set(out, directory + id * 128 + 76, none, 4);
    }
    for (std::size_t i = 0; i < fat.size(); ++i) Set(out, 512 + i * 4, fat[i], 4);
    return out;
}

inline Buffer Build(const Spec& spec) {
    constexpr std::size_t textStart = 1024;
    Buffer word(textStart), table;
    std::u16string text;
    for (const auto& paragraph : spec.paragraphs) text += paragraph.text;
    const std::size_t mainCharacters = text.size();
    text += spec.otherStories;
    if (!spec.otherStories.empty()) text += u'\r';

    // Text: pieces of alternating width, written back to front so that positions and offsets differ.
    struct Part { std::size_t begin, end, offset; bool narrow; };
    std::vector<Part> parts;
    const std::size_t step = spec.pieceCharacters ? spec.pieceCharacters : std::max<std::size_t>(text.size(), 1);
    for (std::size_t at = 0; at < text.size(); at += step) {
        Part part{at, std::min(text.size(), at + step), 0, !spec.wideOnly && (parts.size() % 2 == 0)};
        for (std::size_t i = part.begin; i < part.end; ++i) part.narrow = part.narrow && text[i] < 0x80;
        parts.push_back(part);
    }
    std::vector<std::size_t> offsets(text.size() + 1);
    for (std::size_t k = parts.size(); k-- > 0;) {
        auto& part = parts[k];
        if (word.size() & 1) word.push_back(std::byte{0});
        part.offset = word.size();
        for (std::size_t i = part.begin; i < part.end; ++i) {
            offsets[i] = word.size();
            Put(word, text[i], part.narrow ? 1 : 2);
        }
    }
    const auto width = [&](std::size_t cp) { return parts[cp / step].narrow ? std::size_t(1) : std::size_t(2); };

    // Property runs as contiguous byte ranges: split at piece borders, sorted by file offset.
    struct Run { std::size_t begin, end; Buffer record; };
    const auto pages = [&](std::vector<Run> runs, std::size_t entryBytes) {
        std::vector<Run> pieces;
        for (const auto& run : runs)
            for (std::size_t at = run.begin; at < run.end;) {
                const std::size_t end = std::min(run.end, (at / step + 1) * step);
                pieces.push_back({offsets[at], offsets[end - 1] + width(end - 1), run.record});
                at = end;
            }
        std::sort(pieces.begin(), pieces.end(), [](const Run& x, const Run& y) { return x.begin < y.begin; });
        std::vector<std::pair<std::size_t, std::size_t>> index; // first byte, page number
        std::size_t last = textStart;
        for (std::size_t at = 0; at < pieces.size();) {
            while (word.size() % 512) word.push_back(std::byte{0});
            Buffer page(512);
            std::vector<Run> chosen;
            std::size_t bottom = 510;
            while (at < pieces.size()) {
                const std::size_t size = pieces[at].record.size(), place = (bottom - size) & ~std::size_t(1);
                if (size + 2 > bottom || (chosen.size() + 2) * 4 + (chosen.size() + 1) * entryBytes > place || chosen.size() >= 20) break;
                std::copy(pieces[at].record.begin(), pieces[at].record.end(), page.begin() + static_cast<std::ptrdiff_t>(place));
                if (size) bottom = place;
                chosen.push_back({pieces[at].begin, pieces[at].end, Buffer{std::byte(size ? place / 2 : 0)}});
                ++at;
            }
            const std::size_t count = chosen.size();
            for (std::size_t i = 0; i < count; ++i) {
                Set(page, i * 4, chosen[i].begin, 4);
                Set(page, i * 4 + 4, chosen[i].end, 4);
                page[(count + 1) * 4 + i * entryBytes] = chosen[i].record[0];
            }
            page[511] = std::byte(count);
            index.push_back({chosen.front().begin, word.size() / 512});
            last = chosen.back().end;
            Join(word, page);
        }
        const std::size_t begin = table.size();
        for (const auto& [first, page] : index) Put(table, first, 4);
        Put(table, last, 4);
        for (const auto& [first, page] : index) Put(table, page, 4);
        return std::pair{begin, index.empty() ? std::size_t(0) : table.size() - begin};
    };
    std::vector<Run> paragraphs, characters;
    std::size_t cp = 0;
    for (const auto& paragraph : spec.paragraphs) {
        Buffer body;
        Put(body, paragraph.style, 2);
        Join(body, paragraph.properties);
        Buffer record;
        if (body.size() % 2) {
            Put(record, (body.size() + 1) / 2, 1);
        } else {
            Put(record, 0, 1);
            Put(record, body.size() / 2, 1);
        }
        Join(record, body);
        paragraphs.push_back({cp, cp + paragraph.text.size(), record});
        std::size_t at = 0;
        const auto plain = [&](std::size_t end) {
            if (end > at) characters.push_back({cp + at, cp + end, {}});
        };
        for (const auto& span : paragraph.spans) {
            plain(span.begin);
            Buffer chpx;
            Put(chpx, span.properties.size(), 1);
            Join(chpx, span.properties);
            characters.push_back({cp + span.begin, cp + span.begin + span.size, chpx});
            at = span.begin + span.size;
        }
        plain(paragraph.text.size());
        cp += paragraph.text.size();
    }
    Buffer fib(textStart);
    const auto region = [&](std::size_t index, std::pair<std::size_t, std::size_t> where) {
        Set(fib, 0x9a + index * 8, where.first, 4);
        Set(fib, 0x9a + index * 8 + 4, where.second, 4);
    };
    region(12, pages(characters, 1));
    region(13, pages(paragraphs, 13));

    std::size_t begin = table.size(); // style sheet
    Put(table, 18, 2);
    Put(table, spec.styles.size(), 2);
    Put(table, 10, 2);
    Put(table, 0, 14);
    for (const auto& style : spec.styles) {
        if (!style.used) {
            Put(table, 0, 2);
            continue;
        }
        Buffer s;
        Put(s, style.sti, 2);
        Put(s, style.kind | (style.base << 4), 2);
        Put(s, style.kind == 2 ? 1 : 2, 2);
        Put(s, 0, 4);
        Put(s, 1, 2);
        Put(s, 'S', 2);
        Put(s, 0, 2);
        if (style.kind != 2) {
            Put(s, style.paragraph.size() + 2, 2);
            Put(s, 0, 2);
            Join(s, style.paragraph);
            if (s.size() % 2) Put(s, 0, 1);
        }
        Put(s, style.character.size(), 2);
        Join(s, style.character);
        if (s.size() % 2) Put(s, 0, 1);
        Put(table, s.size(), 2);
        Join(table, s);
    }
    region(1, {begin, table.size() - begin});

    if (!spec.sections.empty()) {
        std::vector<std::size_t> records;
        for (const auto& section : spec.sections) {
            records.push_back(word.size());
            const auto list = Sprm(0x3009, section.breakKind);
            Put(word, list.size(), 2);
            Join(word, list);
        }
        begin = table.size();
        for (const auto& section : spec.sections) Put(table, section.begin, 4);
        Put(table, mainCharacters, 4);
        for (const auto record : records) {
            Put(table, 0, 2);
            Put(table, record, 4);
            Put(table, 0, 6);
        }
        region(6, {begin, table.size() - begin});
    }
    if (!spec.lists.empty()) {
        begin = table.size();
        Put(table, spec.lists.size(), 2);
        for (std::size_t i = 0; i < spec.lists.size(); ++i) {
            Put(table, 1000 + i, 4);
            Put(table, 0, 22);
            Put(table, spec.lists[i].size() == 1 ? 1 : 0, 2);
        }
        region(73, {begin, table.size() - begin});
        for (const auto& list : spec.lists)
            for (const auto format : list) {
                Put(table, 1, 4);
                Put(table, format, 1);
                Put(table, 0, 23);
                Put(table, 2, 2);
                Put(table, 0, 2);
                Put(table, '.', 2);
            }
        begin = table.size();
        Put(table, spec.lists.size(), 4);
        for (std::size_t i = 0; i < spec.lists.size(); ++i) {
            Put(table, 1000 + i, 4);
            Put(table, 0, 12);
        }
        for (std::size_t i = 0; i < spec.lists.size(); ++i) Put(table, 0xffffffffu, 4);
        region(74, {begin, table.size() - begin});
    }
    begin = table.size(); // fonts
    Put(table, spec.fonts.size(), 2);
    Put(table, 0, 2);
    for (const auto& font : spec.fonts) {
        Put(table, 39 + (font.size() + 1) * 2, 1);
        for (int i = 0; i < 39; ++i) Put(table, 0, 1);
        for (const auto c : font) Put(table, c, 2);
        Put(table, 0, 2);
    }
    region(15, {begin, table.size() - begin});
    if (spec.writePieces) {
        begin = table.size();
        for (const auto& list : spec.pieceProperties) {
            Put(table, 1, 1);
            Put(table, list.size(), 2);
            Join(table, list);
        }
        Put(table, 2, 1);
        Put(table, 4 + parts.size() * 12, 4);
        for (const auto& part : parts) Put(table, part.begin, 4);
        Put(table, text.size(), 4);
        for (const auto& part : parts) {
            Put(table, 0, 2);
            Put(table, part.narrow ? (part.offset * 2) | 0x40000000u : part.offset, 4);
            Put(table, spec.piecePrm, 2);
        }
        region(33, {begin, table.size() - begin});
    }

    Set(fib, 0, spec.magic, 2);
    Set(fib, 2, spec.version, 2);
    Set(fib, 6, 0x409, 2);
    Set(fib, 10, spec.flags | (spec.firstTable ? 0u : 0x200u), 2);
    Set(fib, 24, textStart, 4);
    Set(fib, 28, word.size(), 4);
    Set(fib, 32, 14, 2);
    Set(fib, 62, 22, 2);
    Set(fib, 64, word.size(), 4);
    Set(fib, 64 + 12, mainCharacters, 4);
    for (std::size_t i = 0; i < 7; ++i) Set(fib, 64 + 16 + i * 4, spec.storyLengths[i], 4);
    Set(fib, 0x98, 93, 2);
    std::copy(fib.begin(), fib.end(), word.begin());

    std::vector<std::pair<std::string, Buffer>> streams{{spec.firstTable ? "0Table" : "1Table", table}, {"WordDocument", word}};
    if (!spec.data.empty()) streams.push_back({"Data", spec.data});
    for (const auto& stream : spec.extraStreams) streams.push_back(stream);
    return CompoundFile(std::move(streams));
}

// Heading, emphasis, link, bullet and numbered items, table, page break; mixed piece widths.
inline Spec FeatureSpec() {
    Spec spec;
    spec.styles = {{0, 1, 0x0fff, {}, {}, true},
                   {1, 1, 0, {}, Sprm(0x0835, 1), true},
                   {2, 1, 0, {}, Sprm(0x0835, 1), true}};
    spec.lists = {{23}, {0, 4, 2, 0, 4, 2, 0, 4, 2}};
    const auto cell = Sprm(0x2416, 1), rowEnd = Sprm(0x2416, 1) + Sprm(0x2417, 1);
    spec.paragraphs = {
        {u"Sample report\r", 1, {}, {}},
        {u"Plain, bold and italic text \u2014 caf\u00e9.\r", 0, {}, {{7, 4, Sprm(0x0835, 1)}, {16, 6, Sprm(0x0836, 1)}}},
        {u"See \u0013 HYPERLINK \"https://example.com/\" \u0014the site\u0015 now.\r", 0, {}, {}},
        {u"Details\r", 2, {}, {}},
        {u"First\r", 0, Sprm(0x460b, 1), {}},
        {u"Second\r", 0, Sprm(0x460b, 2), {}},
        {u"Second, nested\r", 0, Sprm(0x460b, 2) + Sprm(0x260a, 1), {}},
        {u"Name\u0007", 0, cell, {}},
        {u"Value\u0007", 0, cell, {}},
        {u"\u0007", 0, rowEnd, {}},
        {u"Alpha\u0007", 0, cell, {}},
        {u"1\u0007", 0, cell, {}},
        {u"\u0007", 0, rowEnd, {}},
        {u"Line one\u000bline two\u000c", 0, {}, {}},
        {u"After the page break.\r", 0, {}, {}},
    };
    spec.pieceCharacters = 50;
    return spec;
}
} // namespace arken::fmt::doc::builder
