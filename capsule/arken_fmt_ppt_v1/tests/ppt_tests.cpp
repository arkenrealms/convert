#include "arken_fmt_ppt_v1/ppt.hpp"
#include "arken_fmt_ppt_v1/src/sample.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace ppt = arken::fmt::ppt;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
namespace make = ppt::sample;
using Data = make::Data;

// Oracle mode: one line per file (code and report), then one line per block with a kind prefix.
std::string Escaped(const std::vector<doc::Run>& runs) {
    std::string out;
    for (const auto& run : runs) {
        if (!run.link.empty()) out += "[" + run.link + "]";
        if (run.bold) out += "<b>";
        if (run.italic) out += "<i>";
        for (const char c : run.text) {
            if (c == '\n') out += "\\n";
            else if (c == '\t') out += "\\t";
            else out.push_back(c);
        }
        if (run.italic) out += "</i>";
        if (run.bold) out += "</b>";
    }
    return out;
}
std::string Render(const doc::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        if (block.kind == doc::BlockKind::table) {
            for (const auto& row : block.rows) {
                out += "T ";
                for (const auto& cell : row) out += "|" + Escaped(cell);
                out += "\n";
            }
            continue;
        }
        const char kind = block.kind == doc::BlockKind::heading ? 'H' : block.kind == doc::BlockKind::paragraph ? 'P' : block.ordered ? 'O' : 'L';
        out += kind + std::to_string(block.level) + " " + Escaped(block.runs) + "\n";
    }
    return out;
}
void Dump(const char* path, bool notes) {
    std::ifstream in(path, std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(in)), {});
    registry::Registry formats;
    arken_fmt_ppt_register(formats);
    registry::Options options;
    options.set("include_notes", notes ? "true" : "false");
    const auto decoded = formats.decoders().front().run(std::as_bytes(std::span(raw)), options, {});
    std::printf("== %s %s", path, decoded ? "ok" : decoded.failure->code.c_str());
    for (const auto& [name, value] : decoded.report)
        if (value != "0" && value != "false") std::printf(" %s=%s", name.c_str(), value.c_str());
    std::printf("\n");
    if (!decoded) return;
    std::printf("%s", Render(registry::ModelAs<doc::Document>(decoded.model)).c_str());
}

unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// ---- record builders (independent of the reader) ----
using make::Join;
using make::Latin1;
using make::Record;
using make::Utf16;
using make::Words;
Data Num(std::uint64_t value, unsigned width) {
    Data out;
    make::Put(out, value, width);
    return out;
}
Data Header(std::uint32_t type) { return Record(0, 0, 3999, Words({type})); }
Data Text8(std::string_view text) { return Record(0, 0, 4008, Latin1(text)); }
Data Text16(std::u16string_view text) { return Record(0, 0, 4000, Utf16(text)); }
Data Placeholder(std::uint32_t id) { return Record(0, 0, 3011, Words({0, id})); }
Data Shape(const Data& text, const Data& client = {}, const Data& extra = {}, std::uint32_t kind = 1, std::uint32_t flags = 0xa00) {
    return Record(15, 0, 0xf004, Join({Record(2, kind, 0xf00a, Words({1, flags})), extra,
        client.empty() ? Data{} : Record(15, 0, 0xf011, client), text.empty() ? Data{} : Record(15, 0, 0xf00d, text)}));
}
Data Group(const Data& shapes, const Data& extra = {}) {
    return Record(15, 0, 0xf003, Join({Record(15, 0, 0xf004, Join({Record(1, 0, 0xf009, Data(16)), Record(2, 0, 0xf00a, Words({1, 1})), extra})), shapes}));
}
Data Drawing(const Data& shapes) { return Record(15, 0, 1036, Record(15, 0, 0xf002, Group(shapes))); }
Data Slide(const Data& shapes, const Data& extra = {}, std::uint32_t master = 0x80000000u, std::uint32_t notes = 0) {
    return Record(15, 0, 1006, Join({Record(2, 0, 1007, Words({1, 0, 0, master, notes, 7})), extra, Drawing(shapes)}));
}
Data Persist(std::uint32_t reference, std::uint32_t id) { return Record(0, 0, 1011, Words({reference, 0, 0, id, 0})); }
Data CString(std::uint32_t instance, std::u16string_view text) { return Record(0, instance, 4026, Utf16(text)); }
Data Tagged(std::u16string_view name, const Data& content) { // ProgTags holding one binary tag
    return Record(15, 0, 5000, Record(15, 0, 5002, Join({CString(0, name), Record(0, 0, 5003, content)})));
}
// Paragraph run: count, level, optional explicit bullet switch.
Data ParagraphRun(std::uint32_t count, std::uint32_t level, int bullet = -1) {
    return Join({Num(count, 4), Num(level, 2), bullet < 0 ? Num(0, 4) : Join({Num(1, 4), Num(unsigned(bullet), 2)})});
}
Data CharacterRun(std::uint32_t count, bool bold, bool italic, std::uint32_t extension = 0) {
    return Join({Num(count, 4), Num(0x3c03, 4), Num((bold ? 1u : 0u) | (italic ? 2u : 0u) | (extension << 10), 2)});
}
Data Style(std::initializer_list<Data> runs) { return Record(0, 0, 4001, Join(runs)); }
Data MasterStyle(std::uint32_t type, std::initializer_list<int> bullets) {
    Data body = Num(bullets.size(), 2);
    std::uint32_t level = 0;
    for (const int bullet : bullets) {
        if (type >= 5) make::Put(body, level, 2);
        ++level;
        body = Join({body, bullet < 0 ? Num(0, 4) : Join({Num(1, 4), Num(unsigned(bullet), 2)}), Num(0, 4)});
    }
    return Record(0, type, 4003, body);
}
struct Deck {
    Data documentExtra;                       // before the slide list
    std::vector<Data> outline;                // per slide: records after its persist atom
    std::vector<Data> slides, masters, notes; // containers
    std::uint32_t firstNumber = 1;
};
// Persist ids: 1 document, then slides, masters, notes. Slide ids 256+, masters 0x80000000+, notes 512+.
Data Stream(const Deck& deck, std::uint32_t& edit) {
    std::uint32_t reference = 2;
    Data list, masters, notes;
    for (std::size_t i = 0; i < deck.slides.size(); ++i)
        list = Join({list, Persist(reference++, 256 + std::uint32_t(i)), i < deck.outline.size() ? deck.outline[i] : Data{}});
    for (std::size_t i = 0; i < deck.masters.size(); ++i) masters = Join({masters, Persist(reference++, 0x80000000u + std::uint32_t(i))});
    for (std::size_t i = 0; i < deck.notes.size(); ++i) notes = Join({notes, Persist(reference++, 512 + std::uint32_t(i))});
    Data stream = Record(15, 0, 1000, Join({Record(1, 0, 1001, Join({Data(32), Num(deck.firstNumber, 2), Data(6)})),
        deck.documentExtra, Record(15, 1, 4080, masters), Record(15, 0, 4080, list), Record(15, 2, 4080, notes)}));
    Data offsets = Words({0});
    for (const auto* parts : {&deck.slides, &deck.masters, &deck.notes})
        for (const auto& part : *parts) {
            make::Put(offsets, stream.size(), 4);
            stream.insert(stream.end(), part.begin(), part.end());
        }
    const auto directory = static_cast<std::uint32_t>(stream.size());
    stream = Join({stream, Record(0, 0, 6002, Join({Num(((offsets.size() / 4) << 20) | 1, 4), offsets}))});
    edit = static_cast<std::uint32_t>(stream.size());
    return Join({stream, Record(0, 0, 4085, Words({256, 0x03000000u, 0, directory, 1, reference, 1}))});
}
Data File(const Data& stream, std::uint32_t edit, bool encrypted = false) {
    return make::Compound({{"PowerPoint Document", stream}, {"Current User", make::CurrentUser(edit, encrypted)}});
}
Data File(const Deck& deck) {
    std::uint32_t edit = 0;
    const auto stream = Stream(deck, edit);
    return File(stream, edit);
}
ppt::Result Expect(const Data& file, const std::string& expected, const std::string& what, bool notes = false) {
    auto result = ppt::Extract(file, {notes});
    Check(bool(result), what + ": " + std::string(ppt::ErrorCode(result.error)));
    const auto text = Render(result.document);
    Check(text == expected, what + ": unexpected model\n" + text);
    return result;
}
void Reject(const Data& file, ppt::Error error, const std::string& what, const ppt::Limits& limits = {}, bool notes = false) {
    const auto result = ppt::Extract(file, {notes}, limits);
    Check(result.error == error && result.document.blocks.empty(), what + ": got " + std::string(ppt::ErrorCode(result.error)));
}

const std::string sampleText = "H1 Slide 1\nH2 First slide\nL0 Point one\xe2\x80\xa6\nL1 Nested point\n";
const std::string sampleRest = "H1 Slide 2\nH2 Second slide\nP0 A text box\n";
void SampleFile() {
    const auto file = make::File();
    auto result = Expect(file, sampleText + sampleRest, "sample");
    Check(result.statistics.slides == 2 && result.statistics.notesDropped == 1 && result.statistics.edits == 1, "sample report");
    result = Expect(file, sampleText + "P0 <b>Notes:</b> Speak slowly\n" + sampleRest, "sample with notes", true);
    Check(result.statistics.notesIncluded == 1 && result.statistics.notesDropped == 0, "notes report");
    Check(ppt::Sniff(file), "sniff");
}

void TextAndLists() {
    Deck deck;
    deck.masters = {Record(15, 0, 1016, Join({MasterStyle(1, {1, -1, 0}), MasterStyle(5, {0}), MasterStyle(4, {0})}))};
    // Title after the body in drawing order still leads; break and Windows-1252 bytes; runs keep bold and italic.
    const auto body = Join({Header(1), Text8("One\rTwo\x0b" "more\rThree\rPlain\r\rFour \x93q\x94"),
        Style({ParagraphRun(4, 0), ParagraphRun(9, 1), ParagraphRun(6, 2), ParagraphRun(7, 0, 0), ParagraphRun(9, 0),
               CharacterRun(4, true, false), CharacterRun(9, false, true), CharacterRun(22, false, false)})});
    deck.slides.push_back(Slide(Join({Shape(body, Placeholder(14)), Shape(Join({Header(0), Text8("A\x0b" "Title")}), Placeholder(13)),
        Shape(Join({Header(5), Text8("Subtitle")}), Placeholder(16)),
        Shape(Join({Header(4), Text16(u"\U0001F600 \xd800 \x0001 caf\u00e9 \xffff.")})) })));
    auto result = Expect(File(deck), "H1 Slide 1\nH2 A Title\nL0 <b>One</b>\nL1 <i>Two\\nmore</i>\nP0 Three\nP0 Plain\n"
        "L0 Four \xe2\x80\x9cq\xe2\x80\x9d\nP0 Subtitle\nP0 \xf0\x9f\x98\x80 \xef\xbf\xbd  caf\xc3\xa9 .\n", "text and lists");
    Check(result.statistics.charactersRepaired == 1 && result.statistics.charactersDropped == 2, "character report");

    // A damaged style keeps the text. Without any master, body text is a list and other text is not.
    deck.masters.clear();
    deck.slides = {Slide(Join({Shape(Join({Header(1), Text8("Body"), Record(0, 0, 4001, Data(5))})), Shape(Text8("No header"))}))};
    result = Expect(File(deck), "H1 Slide 1\nL0 Body\nP0 No header\n", "damaged style");
    Check(result.statistics.damagedStyles == 1, "damaged style report");

    // Automatic numbers: entry 0 is a plain bullet, entry 1 numbered.
    const auto style9 = Record(0, 0, 4012, Join({Words({0, 0, 0}), Words({0x03000000u}), Num(1, 2), Num(3, 2), Num(1, 2), Words({0, 0})}));
    deck.slides = {Slide(Shape(Join({Header(4), Text8("a\rb"), Style({ParagraphRun(4, 0, 1), CharacterRun(2, false, false), CharacterRun(2, false, false, 1)})}),
        Tagged(u"___PPT9", style9)))};
    Expect(File(deck), "H1 Slide 1\nL0 a\nO0 b\n", "numbered list");
    // The same for outline text, whose numbering lives in the document container.
    const auto outline9 = Record(15, 0, 2000, Tagged(u"___PPT9", Record(15, 0, 4014, Join({Record(0, 1, 4015, Words({256, 1})), style9}))));
    deck.documentExtra = outline9;
    deck.outline = {Join({Header(0), Text8("T"), Header(1), Text8("a\rb"),
        Style({ParagraphRun(4, 0, 1), CharacterRun(2, false, false), CharacterRun(2, false, false, 1)})})};
    deck.slides = {Slide(Join({Shape(Record(0, 0, 3998, Words({1}))), Shape(Record(0, 0, 3998, Words({7})))}))};
    result = Expect(File(deck), "H1 Slide 1\nH2 T\nL0 a\nO0 b\n", "outline numbering and unplaced title");
    Check(result.statistics.unplacedOutlineTexts == 1, "unplaced outline report");
}

void ShapesAndTables() {
    const auto anchor = [](std::uint32_t x, std::uint32_t y) { return Record(0, 0, 0xf00f, Words({x, y, x + 10, y + 10})); };
    const auto cell = [&](std::uint32_t x, std::uint32_t y, std::string_view text) {
        return Shape(text.empty() ? Data{} : Join({Header(4), Text8(text)}), {}, anchor(x, y));
    };
    const auto table = Record(3, 1, 0xf122, Join({Num(0x39f, 2), Num(1, 4)}));
    Deck deck;
    deck.slides = {Slide(Join({Group(Join({cell(0, 0, "A1"), cell(10, 0, "B1\rmore"), cell(0, 10, "A2"), cell(10, 10, ""),
            Shape({}, {}, anchor(5, 5), 20)}), table),
        Group(Join({cell(0, 0, "x"), Group(cell(3, 3, "nested"))}))}))};
    auto result = Expect(File(deck), "H1 Slide 1\nT |A1|B1 more\nT |A2|\nP0 x\nP0 nested\n", "table");
    Check(result.statistics.tables == 1, "table report");
    // Content of a cell that the grid cannot hold is reported.
    const auto shapeLink = Record(15, 0, 4082, Record(0, 0, 4083, Join({Words({0, 1}), Num(4, 1), Data(7)})));
    auto linkedTable = deck;
    linkedTable.slides = {Slide(Group(Join({Shape(Join({Header(4), Text8("A1")}), shapeLink, anchor(0, 0)), Shape({}, {}, anchor(10, 0), 75)}), table))};
    result = Expect(File(linkedTable), "H1 Slide 1\nT |A1|\n", "table with dropped content");
    Check(result.statistics.shapeLinksDropped == 1 && result.statistics.picturesDropped == 1, "table dropped content report");

    const auto wordArt = Record(3, 1, 0xf00b, Join({Num(0x80c0, 2), Num(10, 4), Utf16(std::u16string_view(u"Wave\0", 5))}));
    const auto objects = Record(0, 0, 3009, Words({1}));
    deck.slides = {Slide(Join({Shape({}, {}, wordArt), Shape({}, {}, {}, 75), Shape({}, objects, {}, 75),
        Shape(Join({Header(4), Text8("gone")}), {}, {}, 1, 8), Shape(Join({Header(4), Text8("Footer")}), Placeholder(9)),
        Shape(Join({Header(4), Text8("2007")}), Record(0, 0, 1056, Num(8, 1)))}),
        Join({Record(0, 0, 1017, Join({Data(10), Num(4, 2), Data(4)})), Tagged(u"___PPT10", Record(15, 0, 12000, CString(1, u"remark"))),
              Record(15, 3, 4057, Join({Record(0, 0, 4058, Num(0x200000, 4)), CString(2, u"Confidential")}))}))};
    result = Expect(File(deck), "H1 Slide 1\nP0 Wave\n", "dropped content");
    const auto& s = result.statistics;
    Check(s.wordArt == 1 && s.picturesDropped == 1 && s.objectsDropped == 1 && s.deletedShapesSkipped == 1 && s.footerPlaceholdersDropped == 2
        && s.hiddenSlides == 1 && s.commentsDropped == 1 && s.slideFootersDropped == 1, "dropped content report");
}

void LinksAndFields() {
    const auto link = [](std::uint32_t id, std::uint32_t begin, std::uint32_t end) {
        return Join({Record(15, 0, 4082, Record(0, 0, 4083, Join({Words({0, id}), Num(4, 1), Data(7)}))), Record(0, 0, 4063, Words({begin, end}))});
    };
    const auto target = [](std::uint32_t id, std::u16string_view url, std::u16string_view location) {
        return Record(15, 0, 4055, Join({Record(0, 0, 4051, Words({id})), CString(0, u"name"),
            url.empty() ? Data{} : CString(1, url), location.empty() ? Data{} : CString(3, location)}));
    };
    Deck deck;
    deck.firstNumber = 7;
    deck.documentExtra = Record(15, 0, 1033, Join({target(1, u"http://example.org/", u"part"), target(2, u"", u"257,2,Next")}));
    deck.slides = {Slide(Shape(Join({Header(4), Text8("See site or next. *|*|*"), link(2, 12, 16), link(1, 4, 8),
        Record(0, 0, 4056, Words({18})), Record(0, 0, 4088, Words({20})), Record(0, 0, 4090, Words({22}))})),
        Record(15, 3, 4057, CString(2, u"foot")))};
    const auto result = Expect(File(deck), "H1 Slide 1\nP0 See [http://example.org/#part]site or next. 7||foot\n", "links and fields");
    Check(result.statistics.links == 1 && result.statistics.internalLinksDropped == 1 && result.statistics.dateFieldsDropped == 1, "link report");
}

// Small sources whose repeated fields or long link targets describe far more work than their size.
void RepeatedText() {
    const auto field = [](std::uint32_t at) { return Record(0, 0, 4090, Words({at})); };
    const auto linked = [](std::uint32_t id, std::uint32_t begin, std::uint32_t end) {
        return Join({Record(15, 0, 4082, Record(0, 0, 4083, Join({Words({0, id}), Num(4, 1), Data(7)}))), Record(0, 0, 4063, Words({begin, end}))});
    };
    const auto target = [](std::uint32_t id, std::u16string_view url) {
        return Record(15, 0, 4055, Join({Record(0, 0, 4051, Words({id})), CString(1, url)}));
    };
    // Field text keeps characters beyond the basic plane; controls are counted.
    Deck deck;
    deck.slides = {Slide(Shape(Join({Header(4), Text8("*"), field(0)})), Record(15, 3, 4057, CString(2, u"a\U0001F600\xd800\x0001z")))};
    auto result = Expect(File(deck), "H1 Slide 1\nP0 a\xf0\x9f\x98\x80\xef\xbf\xbdz\n", "field characters");
    Check(result.statistics.charactersRepaired == 1 && result.statistics.charactersDropped == 1, "field character report");

    // 40,000 fields that each repeat a footer of 400,000 control characters: 16 billion steps if unchecked.
    constexpr std::uint32_t count = 40'000;
    Data fields;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto one = field(i);
        fields.insert(fields.end(), one.begin(), one.end());
    }
    deck.slides = {Slide(Shape(Join({Header(4), Text8(std::string(count, '*')), fields})), Record(15, 3, 4057, CString(2, std::u16string(400'000, u'\x0001'))))};
    Reject(File(deck), ppt::Error::model_limit, "repeated field text");

    // One link with a 1,000,000 character target over 1,000,000 characters: one run, no comparison per character.
    deck = {};
    deck.documentExtra = Record(15, 0, 1033, Join({target(1, std::u16string(1'000'000, u'u')), target(2, u"http://example.org/"), target(3, u"http://example.org/")}));
    deck.slides = {Slide(Shape(Join({Header(4), Text8(std::string(1'000'000, 'x')), linked(1, 0, 1'000'000)})))};
    result = ppt::Extract(File(deck));
    Check(result && result.document.blocks.size() == 2 && result.document.blocks[1].runs.size() == 1
        && result.document.blocks[1].runs[0].link.size() == 1'000'000, "long link target");
    // Adjacent links to the same target stay one run; text after a link is a run of its own.
    deck.slides = {Slide(Shape(Join({Header(4), Text8("abcd\rab"), linked(2, 0, 2), linked(3, 2, 3), linked(3, 5, 6)})))};
    Expect(File(deck), "H1 Slide 1\nP0 [http://example.org/]abcd\nP0 [http://example.org/]ab\n", "adjacent links");
}

void EditHistory() {
    Deck deck;
    deck.slides = {Slide(Shape(Text8("old")))};
    std::uint32_t first = 0;
    auto stream = Stream(deck, first);
    const auto slideAt = static_cast<std::uint32_t>(stream.size());
    stream = Join({stream, Slide(Shape(Text8("new")))});
    const auto directory = static_cast<std::uint32_t>(stream.size());
    stream = Join({stream, Record(0, 0, 6002, Words({(1u << 20) | 2u, slideAt}))});
    const auto second = static_cast<std::uint32_t>(stream.size());
    const auto edit = [&](std::uint32_t previous) {
        return Join({stream, Record(0, 0, 4085, Words({256, 0x03000000u, previous, directory, 1, 3, 1}))});
    };
    auto result = Expect(File(edit(first), second), "H1 Slide 1\nP0 new\n", "second save wins");
    Check(result.statistics.edits == 2 && !result.statistics.editChainRepaired, "edit report");
    Expect(File(edit(first), first), "H1 Slide 1\nP0 old\n", "current user selects the save");
    // A self-referencing link and a bad current-user offset continue with the nearest edit.
    result = Expect(File(edit(second), second), "H1 Slide 1\nP0 new\n", "cyclic edit chain");
    Check(result.statistics.editChainRepaired && result.statistics.edits == 2, "repair report");
    result = Expect(File(edit(first), 12), "H1 Slide 1\nP0 new\n", "bad current edit");
    Check(result.statistics.editChainRepaired, "repair report");
    result = Expect(make::Compound({{"PowerPoint Document", edit(first)}}), "H1 Slide 1\nP0 new\n", "no current user");
    Check(result.statistics.editChainRepaired, "repair report");
}

void Rejections() {
    using ppt::Error;
    Reject({}, Error::not_compound_file, "empty");
    Reject(Latin1("PK\x03\x04 zip package"), Error::open_xml_package, "zip");
    Reject(make::Compound({{"WordDocument", Data(100)}}), Error::not_presentation, "other document");
    Reject(make::Compound({{"PP40", Data(100)}}), Error::unsupported_version, "PowerPoint 4");
    Reject(make::Compound({{"PowerPoint Document", Join({Words({3, 0xffff}), Data(100)})}}), Error::unsupported_version, "PowerPoint 95");
    Reject(make::Compound({{"EncryptedPackage", Data(100)}, {"EncryptionInfo", Data(100)}}), Error::encrypted, "encrypted OOXML");
    Reject(make::Compound({{"PowerPoint Document", Data(100)}}), Error::corrupt_edit_chain, "no edits");
    Deck deck;
    deck.slides = {Slide(Shape(Text8("text"))), Slide({})};
    std::uint32_t edit = 0;
    const auto stream = Stream(deck, edit);
    Check(bool(ppt::Extract(File(stream, edit))), "base deck");
    Reject(File(stream, edit, true), Error::encrypted, "encrypted token");
    auto bad = Join({Data(stream.begin(), stream.begin() + edit), Record(0, 0, 4085, Words({256, 0, 0, edit - 24, 1, 4, 1, 9}))});
    Reject(File(bad, edit), Error::encrypted, "encryption session");
    const auto patched = [&](std::size_t at, std::uint32_t value) {
        auto copy = stream;
        const auto bytes = Num(value, 4);
        std::copy(bytes.begin(), bytes.end(), copy.begin() + static_cast<std::ptrdiff_t>(at));
        return File(copy, edit);
    };
    const std::size_t directory = edit - 24, entries = directory + 12;
    Reject(patched(edit + 8 + 12, 5), Error::corrupt_edit_chain, "persist directory offset");
    Reject(patched(directory + 8, (9u << 20) | 1u), Error::corrupt_edit_chain, "persist count");
    Reject(patched(edit + 8 + 16, 2), Error::corrupt_document, "document reference");
    Reject(patched(entries + 4, 0), Error::missing_slide, "slide reference");
    const auto firstSlide = std::to_integer<std::uint32_t>(stream[entries + 4]) | (std::to_integer<std::uint32_t>(stream[entries + 5]) << 8);
    Reject(patched(entries + 8, firstSlide), Error::corrupt_document, "slide listed twice");
    Reject(patched(firstSlide + 12, 0x7fffffff), Error::corrupt_record, "record overrun");
    deck.slides.clear();
    Reject(File(deck), Error::no_slides, "no slides");
    deck.slides = {Slide({}, {}, 0x80000000u, 512)};
    Reject(File(deck), Error::missing_slide, "missing notes", {}, true);
    Expect(File(deck), "H1 Slide 1\n", "missing notes are not read by default");
}

void Boundaries() {
    using ppt::Error;
    const auto file = make::File();
    const auto boundary = [&](auto member, Error error, const std::string& what) {
        std::uint64_t low = 0, high = 1u << 24; // smallest accepted value
        while (low < high) {
            const auto middle = (low + high) / 2;
            ppt::Limits limits;
            limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(middle);
            const auto result = ppt::Extract(file, {true}, limits);
            if (result) high = middle;
            else low = middle + 1;
        }
        ppt::Limits limits;
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(low);
        Check(bool(ppt::Extract(file, {true}, limits)), what + " boundary");
        limits.*member -= 1;
        Reject(file, error, what, limits, true);
        return low;
    };
    Check(boundary(&ppt::Limits::maximumSourceBytes, Error::source_limit, "source limit") == file.size(), "source boundary");
    Check(boundary(&ppt::Limits::maximumBlocks, Error::block_limit, "block limit") == 8, "block boundary");
    Check(boundary(&ppt::Limits::maximumSlides, Error::slide_limit, "slide limit") == 2, "slide boundary");
    boundary(&ppt::Limits::maximumRecords, Error::record_limit, "record limit");
    boundary(&ppt::Limits::maximumModelBytes, Error::model_limit, "model limit");
    Data nested = Shape(Text8("deep"));
    for (int i = 0; i < 63; ++i) nested = Group(nested);
    Deck deck;
    deck.slides = {Slide(nested)};
    Expect(File(deck), "H1 Slide 1\nP0 deep\n", "64 nested groups");
    deck.slides = {Slide(Group(nested))};
    Reject(File(deck), Error::nesting_limit, "65 nested groups");
}

void Damage() {
    const auto file = make::File();
    for (std::size_t cut = 0; cut < file.size(); ++cut) {
        const auto result = ppt::Extract(std::span(file).first(cut));
        Check(!result && result.document.blocks.empty(), "truncated file accepted at " + std::to_string(cut));
    }
    Reject(Data(file.begin(), file.end() - 1024), ppt::Error::truncated, "truncated container");
    // Truncated or damaged document stream inside an intact container.
    Deck deck;
    deck.masters = {Record(15, 0, 1016, MasterStyle(1, {1, -1, 0}))};
    deck.outline = {Join({Header(0), Text8("Title"), Header(1), Text16(u"a\rb"), Style({ParagraphRun(4, 1), CharacterRun(4, true, false)})})};
    deck.slides = {Slide(Join({Shape(Record(0, 0, 3998, Words({0}))), Shape(Record(0, 0, 3998, Words({1}))),
        Shape(Join({Header(4), Text8("box *"), Record(0, 0, 4056, Words({4}))}))}), {}, 0x80000000u, 512)};
    deck.notes = {Record(15, 0, 1008, Drawing(Shape(Join({Header(2), Text8("note")}), Placeholder(12))))};
    std::uint32_t edit = 0;
    const auto stream = Stream(deck, edit);
    Expect(File(stream, edit), "H1 Slide 1\nH2 Title\nL1 <b>a</b>\nL1 <b>b</b>\nP0 box 1\nP0 <b>Notes:</b> note\n", "damage base", true);
    for (std::size_t cut = 1; cut < stream.size(); ++cut)
        Check(!ppt::Extract(File(Data(stream.begin(), stream.begin() + static_cast<std::ptrdiff_t>(cut)), edit), {true}), "truncated stream accepted");
    std::uint32_t seed = 20240601;
    const auto random = [&] {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    unsigned accepted = 0;
    for (int round = 0; round < 60000; ++round) {
        auto bytes = round % 3 == 0 ? file : stream;
        for (auto changes = 1 + random() % 4; changes > 0; --changes) {
            const auto at = random() % bytes.size();
            const std::uint32_t choice = random() % 4;
            bytes[at] = choice == 0 ? std::byte{0xff} : choice == 1 ? std::byte{0} : choice == 2 ? std::byte(random() & 0xff)
                : bytes[at] ^ std::byte(1u << (random() % 8));
        }
        const auto result = ppt::Extract(round % 3 == 0 ? bytes : File(bytes, edit), {true});
        Check(result ? !result.document.blocks.empty() : result.document.blocks.empty() && ppt::ErrorCode(result.error) != "unknown", "mutation outcome");
        Check(result.error != ppt::Error::allocation_failed, "mutation allocated without bound");
        accepted += bool(result);
    }
    Check(accepted > 1000 && accepted < 59000, "mutation sweep is not discriminating");
}

void RegistryRoute() {
    registry::Registry formats;
    arken_fmt_ppt_register(formats);
    const auto* info = formats.format("ppt");
    Check(info && formats.formatForFileName("Deck.PPS") == info && formats.formatForFileName("a.pot") == info
        && info->mediaType == "application/vnd.ms-powerpoint" && info->family == "document", "format");
    // A plain rendering stands in for the document encoders, which other capsules own.
    registry::FormatInfo plain;
    plain.id = "plain";
    plain.extensions = {"plain"};
    plain.mediaType = "text/plain";
    formats.addFormat(plain);
    registry::Encoder encoder;
    encoder.format = "plain";
    encoder.model = std::string(registry::kind::document);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded encoded;
        encoded.bytes = Latin1(Render(registry::ModelAs<doc::Document>(model)));
        return encoded;
    };
    formats.addEncoder(encoder);
    Check(formats.samples().size() == 1, "sample missing");
    for (const auto& sample : formats.samples()) {
        Check(sample.format == "ppt" && formats.format("ppt")->sniff(sample.bytes), "sniff");
        const auto converted = formats.convert("ppt", "plain", sample.bytes);
        Check(bool(converted) && converted.bytes == Latin1(sampleText + sampleRest) && converted.route == "decode:document:encode", "route");
        Check(formats.convert("ppt", "plain", sample.bytes).bytes == converted.bytes, "determinism");
        registry::Options options;
        options.set("include_notes", "true");
        Check(formats.convert("ppt", "plain", sample.bytes, options).bytes.size() > converted.bytes.size(), "include_notes");
        options.set("include_notes", "maybe");
        Check(formats.convert("ppt", "plain", sample.bytes, options).failure->code == "invalid_options", "bad option value");
        registry::Options unknown;
        unknown.set("quality", "5");
        Check(formats.convert("ppt", "plain", sample.bytes, unknown).failure->code == "invalid_options", "unknown option");
        registry::Limits limits;
        limits.maximumItems = 3;
        Check(formats.convert("ppt", "plain", sample.bytes, {}, limits).failure->code == "block_limit", "item limit");
        limits = {};
        limits.maximumModelBytes = 1000;
        Check(!formats.convert("ppt", "plain", sample.bytes, {}, limits), "model limit");
    }
}
}
int main(int argc, char** argv) {
    bool dump = false, notes = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(ppt::revision).c_str());
            return 0;
        }
        if (!std::strcmp(argv[i], "--dump")) dump = true;
        else if (!std::strcmp(argv[i], "--notes")) notes = true;
        else if (dump) Dump(argv[i], notes);
    }
    if (dump) return 0;
    try {
        SampleFile();
        TextAndLists();
        ShapesAndTables();
        LinksAndFields();
        RepeatedText();
        EditHistory();
        Rejections();
        Boundaries();
        Damage();
        RegistryRoute();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("PPT format checks passed: %u\n", checks);
    return 0;
}
