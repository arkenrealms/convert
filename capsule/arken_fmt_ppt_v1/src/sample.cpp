#include "arken_fmt_ppt_v1/src/sample.hpp"
#include <algorithm>

namespace arken::fmt::ppt::sample {
void Put(Data& out, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out.push_back(std::byte((value >> (8 * i)) & 0xff));
}
Data Join(std::initializer_list<Data> parts) {
    Data out;
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}
Data Record(std::uint32_t version, std::uint32_t instance, std::uint32_t type, const Data& body) {
    Data out;
    Put(out, version | (instance << 4), 2);
    Put(out, type, 2);
    Put(out, body.size(), 4);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
Data Words(std::initializer_list<std::uint32_t> values) {
    Data out;
    for (const auto value : values) Put(out, value, 4);
    return out;
}
Data Utf16(std::u16string_view text) {
    Data out;
    for (const auto unit : text) Put(out, unit, 2);
    return out;
}
Data Latin1(std::string_view text) {
    Data out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}

Data Compound(const std::vector<Stream>& streams) {
    constexpr std::uint32_t end = 0xfffffffeu, none = 0xffffffffu, sector = 512;
    std::vector<std::uint32_t> fat, miniFat, starts;
    Data body, mini; // body: sectors after the header
    const auto chain = [&](const Data& bytes) {
        const auto first = static_cast<std::uint32_t>(fat.size());
        const auto count = static_cast<std::uint32_t>((bytes.size() + sector - 1) / sector);
        for (std::uint32_t i = 0; i < count; ++i) fat.push_back(i + 1 == count ? end : first + i + 1);
        body.insert(body.end(), bytes.begin(), bytes.end());
        body.resize(fat.size() * sector);
        return first;
    };
    for (const auto& stream : streams) {
        if (stream.bytes.size() >= 4096) {
            starts.push_back(chain(stream.bytes));
            continue;
        }
        const auto first = static_cast<std::uint32_t>(miniFat.size());
        const auto count = static_cast<std::uint32_t>((stream.bytes.size() + 63) / 64);
        for (std::uint32_t i = 0; i < count; ++i) miniFat.push_back(i + 1 == count ? end : first + i + 1);
        mini.insert(mini.end(), stream.bytes.begin(), stream.bytes.end());
        mini.resize(miniFat.size() * 64);
        starts.push_back(first);
    }
    std::uint32_t miniStart = end, miniFatStart = end, miniFatSectors = 0;
    if (!mini.empty()) {
        miniStart = chain(mini);
        Data table;
        for (const auto entry : miniFat) Put(table, entry, 4);
        while (table.size() % sector) Put(table, none, 4);
        miniFatSectors = static_cast<std::uint32_t>(table.size() / sector);
        miniFatStart = chain(table);
    }
    Data directory;
    const auto entry = [&](std::string_view name, std::uint32_t kind, std::uint32_t right, std::uint32_t child,
                           std::uint32_t start, std::uint64_t size) {
        const auto at = directory.size();
        for (const char c : name) Put(directory, static_cast<unsigned char>(c), 2);
        directory.resize(at + 64);
        Put(directory, (name.size() + 1) * 2, 2);
        Put(directory, kind, 1);
        Put(directory, 1, 1);
        Put(directory, none, 4);
        Put(directory, right, 4);
        Put(directory, child, 4);
        directory.resize(at + 116);
        Put(directory, start, 4);
        Put(directory, size, 8);
    };
    entry("Root Entry", 5, none, streams.empty() ? none : 1, miniStart, mini.size());
    for (std::uint32_t i = 0; i < streams.size(); ++i)
        entry(streams[i].name, 2, i + 1 == streams.size() ? none : i + 2, none, starts[i], streams[i].bytes.size());
    while (directory.size() % sector) {
        const auto at = directory.size();
        directory.resize(at + 68);
        Put(directory, none, 4);
        Put(directory, none, 4);
        Put(directory, none, 4);
        directory.resize(at + 128);
    }
    const auto directoryStart = chain(directory);
    std::uint32_t fatSectors = 1;
    while ((fat.size() + fatSectors) * 4 > std::size_t(fatSectors) * sector) ++fatSectors;
    const auto fatStart = static_cast<std::uint32_t>(fat.size());
    for (std::uint32_t i = 0; i < fatSectors; ++i) fat.push_back(0xfffffffdu);
    for (const auto value : fat) Put(body, value, 4);
    while (body.size() % sector) Put(body, none, 4);

    Data out;
    Put(out, 0xe11ab1a1e011cfd0ull, 8);
    out.resize(24);
    Put(out, 0x3e, 2);
    Put(out, 3, 2);
    Put(out, 0xfffe, 2);
    Put(out, 9, 2);
    Put(out, 6, 2);
    out.resize(44);
    Put(out, fatSectors, 4);
    Put(out, directoryStart, 4);
    Put(out, 0, 4);
    Put(out, 4096, 4);
    Put(out, miniFatStart, 4);
    Put(out, miniFatSectors, 4);
    Put(out, end, 4);
    Put(out, 0, 4);
    for (std::uint32_t i = 0; i < 109; ++i) Put(out, i < fatSectors ? fatStart + i : none, 4);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

Data CurrentUser(std::uint32_t editOffset, bool encrypted) {
    Data body;
    Put(body, 20, 4);
    Put(body, encrypted ? 0xf3d1c4dfu : 0xe391c05fu, 4);
    Put(body, editOffset, 4);
    Put(body, 5, 2);
    Put(body, 0x3f4, 2);
    Put(body, 3, 1);
    Put(body, 0, 3);
    body = Join({body, Latin1("Arken"), Words({8})});
    return Record(0, 0, 0xff6, body);
}

namespace {
Data Header(std::uint32_t type) { return Record(0, 0, 0xf9f, Words({type})); }
Data Placeholder(std::uint32_t id) { return Record(0, 0, 0xbc3, Words({0xffffffffu, id})); }
Data Shape(std::uint32_t id, const Data& text, const Data& client) {
    return Record(15, 0, 0xf004, Join({Record(2, 1, 0xf00a, Words({1024 + id, 0xa00})),
        client.empty() ? Data{} : Record(15, 0, 0xf011, client), Record(15, 0, 0xf00d, text)}));
}
Data Drawing(const Data& shapes) {
    const auto group = Record(15, 0, 0xf004, Join({Record(1, 0, 0xf009, Data(16)), Record(2, 0, 0xf00a, Words({1024, 5}))}));
    return Record(15, 0, 0x40c, Record(15, 0, 0xf002,
        Join({Record(0, 1, 0xf008, Words({4, 1028})), Record(15, 0, 0xf003, Join({group, shapes}))})));
}
Data SlideAtom(std::uint32_t notes) {
    return Record(2, 0, 0x3ef, Words({1, 0x0e0d, 0, 0x80000000u, notes, 7}));
}
Data Persist(std::uint32_t reference, std::uint32_t texts, std::uint32_t id) {
    return Record(0, 0, 0x3f3, Words({reference, 4, texts, id, 0}));
}
}

Data File() {
    const auto outlineReference = [](std::uint32_t index) { return Record(0, 0, 0xf9e, Words({index})); };
    // Paragraph runs: 11 characters at level 0, then 13 (with the final mark) at level 1.
    Data style;
    Put(style, 11, 4); Put(style, 0, 2); Put(style, 0, 4);
    Put(style, 13, 4); Put(style, 1, 2); Put(style, 0, 4);
    Put(style, 24, 4); Put(style, 0, 4);
    const auto document = Record(15, 0, 0x3e8, Join({
        Record(1, 0, 0x3e9, Join({Words({5760, 4320, 4320, 5760, 1, 2, 0, 0}), Words({1, 0})})),
        Record(15, 0, 0xff0, Join({
            Persist(2, 2, 256), Header(0), Record(0, 0, 0xfa8, Latin1("First slide")),
            Header(1), Record(0, 0, 0xfa0, Utf16(u"Point one\u2026\rNested point")), Record(0, 0, 0xfa1, style),
            Persist(3, 1, 257), Header(0), Record(0, 0, 0xfa8, Latin1("Second slide"))})),
        Record(15, 2, 0xff0, Persist(4, 0, 256)),
        Record(0, 0, 0x3ea, {})}));
    const auto first = Record(15, 0, 0x3ee, Join({SlideAtom(256), Drawing(Join({
        Shape(1, outlineReference(0), Placeholder(13)), Shape(2, outlineReference(1), Placeholder(14))}))}));
    const auto second = Record(15, 0, 0x3ee, Join({SlideAtom(0), Drawing(Join({
        Shape(1, outlineReference(0), Placeholder(13)),
        Shape(2, Join({Header(4), Record(0, 0, 0xfa8, Latin1("A text box"))}), {})}))}));
    const auto notes = Record(15, 0, 0x3f0, Join({Record(1, 0, 0x3f1, Words({256, 0})), Drawing(
        Shape(1, Join({Header(2), Record(0, 0, 0xfa8, Latin1("Speak slowly"))}), Placeholder(12)))}));
    Data stream;
    std::vector<std::uint32_t> offsets;
    for (const auto* part : {&document, &first, &second, &notes}) {
        offsets.push_back(static_cast<std::uint32_t>(stream.size()));
        stream.insert(stream.end(), part->begin(), part->end());
    }
    const auto directory = static_cast<std::uint32_t>(stream.size());
    stream = Join({stream, Record(0, 0, 0x1772, Words({(4u << 20) | 1u, offsets[0], offsets[1], offsets[2], offsets[3]}))});
    const auto edit = static_cast<std::uint32_t>(stream.size());
    stream = Join({stream, Record(0, 0, 0xff5, Words({257, 0x03000000u, 0, directory, 1, 5, 1}))});
    return Compound({{"PowerPoint Document", stream}, {"Current User", CurrentUser(edit)}});
}
} // namespace arken::fmt::ppt::sample
